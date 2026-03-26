#include "eval/session_log.h"
#include "eval/json_writer.h"
#include "build_info.h"
#include "log.h"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <string>

namespace fs = std::filesystem;

// ── git_dirty detection ──

static std::string detect_git_dirty() {
    // Use _popen on Windows, popen on POSIX
#ifdef _WIN32
    FILE* pipe = _popen("git status --porcelain 2>NUL", "r");
#else
    FILE* pipe = popen("git status --porcelain 2>/dev/null", "r");
#endif
    if (!pipe) return "unknown";

    char buf[256];
    bool has_output = false;
    while (std::fgets(buf, sizeof(buf), pipe)) {
        if (buf[0] != '\0' && buf[0] != '\n') {
            has_output = true;
            break;
        }
    }

#ifdef _WIN32
    _pclose(pipe);
#else
    pclose(pipe);
#endif

    return has_output ? "true" : "false";
}

// ── Timestamp helpers ──

static std::string iso_timestamp() {
    auto now = std::chrono::system_clock::now();
    auto t = std::chrono::system_clock::to_time_t(now);
    struct tm tm_buf;
#ifdef _WIN32
    localtime_s(&tm_buf, &t);
#else
    localtime_r(&t, &tm_buf);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S", &tm_buf);
    return buf;
}

static std::string dir_timestamp() {
    auto now = std::chrono::system_clock::now();
    auto t = std::chrono::system_clock::to_time_t(now);
    struct tm tm_buf;
#ifdef _WIN32
    localtime_s(&tm_buf, &t);
#else
    localtime_r(&t, &tm_buf);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d_%H%M%S", &tm_buf);
    return buf;
}

// ── Session lifecycle ──

EvalSession begin_session() {
    EvalSession session;
    session.timestamp = iso_timestamp();
    session.build_type = ENGINE_BUILD_TYPE ? ENGINE_BUILD_TYPE : "unknown";
    session.git_hash = ENGINE_BUILD_GIT_HASH ? ENGINE_BUILD_GIT_HASH : "unknown";
    session.git_dirty = detect_git_dirty();
    session.start_time = std::chrono::steady_clock::now();

    // Create session directory
    std::string dir_name = dir_timestamp();
    session.session_dir = "test_results/eval_sessions/" + dir_name;
    fs::create_directories(session.session_dir);

    LOG_INFO("eval session started: {}", session.session_dir);
    return session;
}

void record_evaluation(EvalSession& session, const EvalRecord& record) {
    session.evaluations.push_back(record);
}

const std::string& get_session_dir(const EvalSession& session) {
    return session.session_dir;
}

// ── Write session.json ──

void write_session(EvalSession& session) {
    // Compute duration
    auto elapsed = std::chrono::steady_clock::now() - session.start_time;
    session.duration_sec = std::chrono::duration<float>(elapsed).count();

    // Compute summary
    session.total = static_cast<int>(session.evaluations.size());
    session.pass_count = 0;
    session.fail_count = 0;
    session.skip_count = 0;
    session.unreviewed_count = 0;
    session.abort_count = 0;
    session.auto_gate_failures = 0;

    for (const auto& e : session.evaluations) {
        if (e.verdict == "pass") session.pass_count++;
        else if (e.verdict == "fail") session.fail_count++;
        else if (e.verdict == "skip") session.skip_count++;
        else session.unreviewed_count++;

        if (e.runner_status != RunnerStatus::COMPLETED &&
            e.runner_status != RunnerStatus::HEADLESS_ONLY) {
            session.abort_count++;
        }
        if (!e.gate.pass) session.auto_gate_failures++;
    }

    // Write JSON
    std::string path = session.session_dir + "/session.json";
    FILE* f = std::fopen(path.c_str(), "w");
    if (!f) {
        LOG_ERROR("failed to write session.json: {}", path);
        return;
    }

    JsonWriter w(f);
    w.begin_object();

    // session metadata
    w.key("session");
    w.begin_object();
    w.kv("timestamp", session.timestamp);
    w.kv("duration_sec", session.duration_sec);
    w.kv("build_type", session.build_type);
    w.kv("git_hash", session.git_hash);
    w.kv("git_dirty", session.git_dirty);
    w.kv("eval_version", EVAL_VERSION);
    w.end_object();

    // summary
    w.key("summary");
    w.begin_object();
    w.kv("total", session.total);
    w.kv("pass", session.pass_count);
    w.kv("fail", session.fail_count);
    w.kv("skip", session.skip_count);
    w.kv("unreviewed", session.unreviewed_count);
    w.kv("abort", session.abort_count);
    w.kv("auto_gate_failures", session.auto_gate_failures);
    w.end_object();

    // evaluations array
    w.key("evaluations");
    w.begin_array();

    for (const auto& e : session.evaluations) {
        w.begin_object();

        // Identity
        w.kv("scenario_id", e.scenario_id);
        w.kv("scenario_version", static_cast<int>(e.scenario_version));
        w.kv("scenario_hash", e.scenario_hash);
        w.kv("category", e.category);
        w.kv("seed", e.seed);

        // Runner status
        w.kv("runner_status", runner_status_name(e.runner_status));
        if (e.abort_reason.empty()) {
            w.kv_null("abort_reason");
        } else {
            w.kv("abort_reason", e.abort_reason);
        }

        // Human evaluation
        w.kv("verdict", e.verdict);

        w.key("tags");
        w.begin_array();
        for (const auto& tag : e.tags) w.value_string(tag);
        w.end_array();

        w.kv("notes", e.notes);

        // Auto gate
        w.key("auto_gate");
        w.begin_object();
        w.kv("pass", e.gate.pass);
        w.kv("summary", e.gate.summary);
        w.key("failed_checks");
        w.begin_array();
        for (const auto& fc : e.gate.failed_checks) w.value_string(fc);
        w.end_array();
        w.end_object();

        // Metrics
        w.key("metrics");
        w.begin_object();
        for (const auto& [name, val] : e.metrics) {
            w.kv(name.c_str(), val);
        }
        w.end_object();

        // Capture
        w.key("capture");
        w.begin_object();
        w.kv("frame", e.capture_frame);
        w.kv("reason", e.capture_reason);
        w.end_object();

        // Timing
        w.key("timing");
        w.begin_object();
        w.kv("warmup_ms", e.warmup_ms);
        w.kv("sim_ms", e.sim_ms);
        w.kv("total_frames", e.total_frames);
        w.end_object();

        // Artifacts
        w.key("artifacts");
        w.begin_object();
        for (const auto& [key, val] : e.artifacts) {
            w.kv(key.c_str(), val);
        }
        w.end_object();

        w.end_object(); // end evaluation
    }

    w.end_array();  // end evaluations
    w.end_object(); // end root

    std::fclose(f);
    LOG_INFO("session.json written: {} ({} evaluations)", path, session.total);
}
