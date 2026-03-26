#include "mfd/bench_tracker.h"
#include "build_info.h"
#include "log.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>

namespace fs = std::filesystem;

void BenchmarkRun::begin(const char* experiment_name, const char* description) {
    experiment_name_ = experiment_name;
    description_ = description ? description : "";
    config_.clear();
    metrics_.clear();
    auto now = std::chrono::steady_clock::now();
    begin_ns_ = now.time_since_epoch().count();
}

void BenchmarkRun::set_config(const char* key, double value) {
    // Store numeric value as string representation (written unquoted in JSON)
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.6g", value);
    config_.push_back({key, buf, false});
}

void BenchmarkRun::set_config(const char* key, const char* value) {
    config_.push_back({key, value, true});
}

void BenchmarkRun::record(const char* metric, double value) {
    metrics_.push_back({metric, value});
}

void BenchmarkRun::save() {
    // Compute elapsed time
    auto now = std::chrono::steady_clock::now();
    long long end_ns = now.time_since_epoch().count();
    elapsed_ms_ = static_cast<double>(end_ns - begin_ns_) / 1'000'000.0;

    // Timestamp for filename and JSON
    auto wall_now = std::chrono::system_clock::now();
    auto time_t = std::chrono::system_clock::to_time_t(wall_now);
    char time_buf[64];
    std::strftime(time_buf, sizeof(time_buf), "%Y-%m-%dT%H:%M:%SZ", std::gmtime(&time_t));

    // Filename-safe timestamp
    char file_ts[64];
    std::strftime(file_ts, sizeof(file_ts), "%Y%m%d_%H%M%S", std::gmtime(&time_t));

    // Build output path
    const char* hash = ENGINE_BUILD_GIT_HASH;
    // Take first 8 chars of git hash for filename
    char short_hash[16] = {};
    std::strncpy(short_hash, hash, 8);
    short_hash[8] = '\0';

    fs::path dir = "test_results/lab_notebook";
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) {
        LOG_ERROR("bench_tracker: failed to create directory {}: {}", dir.string(), ec.message());
        return;
    }

    std::string filename = experiment_name_ + "_" + file_ts + "_" + short_hash + ".json";
    fs::path filepath = dir / filename;

    FILE* f = std::fopen(filepath.string().c_str(), "w");
    if (!f) {
        LOG_ERROR("bench_tracker: failed to open {} for writing", filepath.string());
        return;
    }

    std::fprintf(f, "{\n");
    std::fprintf(f, "  \"version\": 1,\n");
    std::fprintf(f, "  \"experiment\": \"%s\",\n", experiment_name_.c_str());
    std::fprintf(f, "  \"description\": \"%s\",\n", description_.c_str());
    std::fprintf(f, "  \"timestamp\": \"%s\",\n", time_buf);
    std::fprintf(f, "  \"git_hash\": \"%s\",\n", hash);
    std::fprintf(f, "  \"build_type\": \"%s\",\n", ENGINE_BUILD_TYPE);
    std::fprintf(f, "  \"elapsed_ms\": %.3f,\n", elapsed_ms_);

    // Config
    std::fprintf(f, "  \"config\": {\n");
    for (size_t i = 0; i < config_.size(); ++i) {
        const auto& c = config_[i];
        if (c.is_string) {
            std::fprintf(f, "    \"%s\": \"%s\"", c.key.c_str(), c.value.c_str());
        } else {
            std::fprintf(f, "    \"%s\": %s", c.key.c_str(), c.value.c_str());
        }
        std::fprintf(f, "%s\n", i + 1 < config_.size() ? "," : "");
    }
    std::fprintf(f, "  },\n");

    // Metrics
    std::fprintf(f, "  \"metrics\": {\n");
    for (size_t i = 0; i < metrics_.size(); ++i) {
        const auto& m = metrics_[i];
        std::fprintf(f, "    \"%s\": %.6g", m.name.c_str(), m.value);
        std::fprintf(f, "%s\n", i + 1 < metrics_.size() ? "," : "");
    }
    std::fprintf(f, "  }\n");

    std::fprintf(f, "}\n");
    std::fclose(f);

    LOG_INFO("bench_tracker: saved {}", filepath.string());
}
