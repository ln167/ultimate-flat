#include "test_report.h"
#include "build_info.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

// ============================================================================
// RunningStats
// ============================================================================

void RunningStats::record(float frame_ms) {
    total_frames++;
    sum_frame_ms += frame_ms;
    if (frame_ms < min_frame_ms) min_frame_ms = frame_ms;
    if (frame_ms > max_frame_ms) max_frame_ms = frame_ms;
    if (frame_ms > hitch_threshold_ms) hitches++;
    if (frame_ms > severe_threshold_ms) severe_hitches++;

    // Histogram
    int bin = (int) (frame_ms / HISTOGRAM_BIN_WIDTH);
    if (bin >= 0 && bin < HISTOGRAM_BINS) {
        histogram[bin]++;
    } else if (bin >= HISTOGRAM_BINS) {
        histogram[HISTOGRAM_BINS - 1]++; // overflow bin
    }
}

float RunningStats::avg() const {
    return total_frames > 0 ? (float) (sum_frame_ms / total_frames) : 0.0f;
}

float RunningStats::p99() const {
    if (total_frames == 0) return 0.0f;
    int target = (int) std::ceil(total_frames * 0.99);
    int cumulative = 0;
    for (int i = 0; i < HISTOGRAM_BINS; ++i) {
        cumulative += histogram[i];
        if (cumulative >= target) {
            return (i + 1) * HISTOGRAM_BIN_WIDTH; // upper edge of bin
        }
    }
    return HISTOGRAM_BINS * HISTOGRAM_BIN_WIDTH; // overflow
}

void RunningStats::reset() {
    total_frames = 0;
    min_frame_ms = 1000.0f;
    max_frame_ms = 0.0f;
    sum_frame_ms = 0.0;
    hitches = 0;
    severe_hitches = 0;
    std::memset(histogram, 0, sizeof(histogram));
}

// ============================================================================
// TestReport
// ============================================================================

void TestReport::record_frame(const FrameSample& s) {
    frame_stats.record(s.frame_ms);
    frame_log.push_back(s);
    while (frame_log.size() > MAX_SAMPLES) {
        frame_log.pop_front();
    }
}

void TestReport::add_counter(const char* name, double value) {
    for (auto& c : counters) {
        if (c.name == name) {
            c.count++;
            c.total += value;
            return;
        }
    }
    counters.push_back({name, 1, value});
}

const NamedCounter* TestReport::get_counter(const char* name) const {
    for (const auto& c : counters) {
        if (c.name == name) return &c;
    }
    return nullptr;
}

void TestReport::reset() {
    frame_stats.reset();
    counters.clear();
    frame_log.clear();
}

void TestReport::write_json(const char* path, const char* script_name) const {
    FILE* f = std::fopen(path, "w");
    if (!f) return;

    // Timestamp via chrono
    auto now = std::chrono::system_clock::now();
    auto time_t = std::chrono::system_clock::to_time_t(now);
    char time_buf[64];
    std::strftime(time_buf, sizeof(time_buf), "%Y-%m-%dT%H:%M:%SZ", std::gmtime(&time_t));

    std::fprintf(f, "{\n");
    std::fprintf(f, "  \"version\": 1,\n");
    std::fprintf(f, "  \"timestamp\": \"%s\",\n", time_buf);
    std::fprintf(f, "  \"git_hash\": \"%s\",\n", ENGINE_BUILD_GIT_HASH);
    std::fprintf(f, "  \"build_type\": \"%s\",\n", ENGINE_BUILD_TYPE);
    if (script_name) {
        // Escape backslashes for valid JSON
        std::string escaped;
        for (const char* p = script_name; *p; ++p) {
            if (*p == '\\') escaped += "\\\\";
            else if (*p == '"') escaped += "\\\"";
            else escaped += *p;
        }
        std::fprintf(f, "  \"script\": \"%s\",\n", escaped.c_str());
    }

    // Summary
    std::fprintf(f, "  \"summary\": {\n");
    std::fprintf(f, "    \"total_frames\": %d,\n", frame_stats.total_frames);
    std::fprintf(f, "    \"avg_frame_ms\": %.3f,\n", frame_stats.avg());
    std::fprintf(f, "    \"p99_frame_ms\": %.3f,\n", frame_stats.p99());
    std::fprintf(f, "    \"min_frame_ms\": %.3f,\n", frame_stats.min_frame_ms);
    std::fprintf(f, "    \"max_frame_ms\": %.3f,\n", frame_stats.max_frame_ms);
    std::fprintf(f, "    \"hitches\": %d,\n", frame_stats.hitches);
    std::fprintf(f, "    \"severe_hitches\": %d\n", frame_stats.severe_hitches);
    std::fprintf(f, "  },\n");

    // Counters
    std::fprintf(f, "  \"counters\": {\n");
    for (size_t i = 0; i < counters.size(); ++i) {
        const auto& c = counters[i];
        std::fprintf(f, "    \"%s\": { \"count\": %d, \"total\": %.3f, \"avg\": %.3f }%s\n",
                     c.name.c_str(), c.count, c.total, c.avg(),
                     i + 1 < counters.size() ? "," : "");
    }
    std::fprintf(f, "  },\n");

    // Frame samples (ring buffer)
    std::fprintf(f, "  \"frame_samples\": [\n");
    for (size_t i = 0; i < frame_log.size(); ++i) {
        const auto& s = frame_log[i];
        std::fprintf(f,
                     "    {\"frame\": %zu, \"frame_ms\": %.3f, \"update_ms\": %.3f, "
                     "\"render_ms\": %.3f, \"c0\": %d, \"c1\": %d, \"c2\": %d, \"c3\": %d}%s\n",
                     i, s.frame_ms, s.update_ms, s.render_ms, s.custom_int[0], s.custom_int[1],
                     s.custom_int[2], s.custom_int[3], i + 1 < frame_log.size() ? "," : "");
    }
    std::fprintf(f, "  ]\n");

    std::fprintf(f, "}\n");
    std::fclose(f);
}
