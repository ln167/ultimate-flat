#pragma once
// Evaluation session logging — writes session.json with proper escaping.
// See: docs/superpowers/specs/2026-03-26-eval-system-design.md Section 4.

#include "eval/scenario.h"
#include <string>
#include <vector>
#include <unordered_map>
#include <chrono>

struct EvalRecord {
    // Scenario identity
    std::string scenario_id;
    uint16_t scenario_version = 1;
    uint32_t scenario_hash = 0;
    std::string category;
    uint32_t seed = 0;

    // Runner outcome
    RunnerStatus runner_status = RunnerStatus::COMPLETED;
    std::string abort_reason;

    // Human evaluation (filled during visual mode, defaults for headless)
    std::string verdict = "unreviewed";   // pass, fail, skip, unreviewed
    std::vector<std::string> tags;
    std::string notes;

    // Automated gate
    GateResult gate;

    // Metrics
    std::unordered_map<std::string, float> metrics;

    // Capture info
    int capture_frame = -1;
    std::string capture_reason = "final_frame";

    // Timing
    float warmup_ms = 0.0f;
    float sim_ms = 0.0f;
    int total_frames = 0;

    // Artifacts (filename → relative path within session dir)
    std::unordered_map<std::string, std::string> artifacts;
};

struct EvalSession {
    // Session metadata
    std::string timestamp;    // ISO 8601
    float duration_sec = 0.0f;
    std::string build_type;
    std::string git_hash;
    std::string git_dirty;    // "true", "false", "unknown"

    // Evaluations
    std::vector<EvalRecord> evaluations;

    // Summary (computed at write time)
    int total = 0;
    int pass_count = 0;
    int fail_count = 0;
    int skip_count = 0;
    int unreviewed_count = 0;
    int abort_count = 0;
    int auto_gate_failures = 0;

    // Session directory path
    std::string session_dir;

    // Timer
    std::chrono::steady_clock::time_point start_time;
};

// Create a new session. Makes the directory. Starts the timer.
EvalSession begin_session();

// Record an evaluation into the session.
void record_evaluation(EvalSession& session, const EvalRecord& record);

// Compute summary and write session.json.
void write_session(EvalSession& session);

// Get the session directory for saving artifacts.
const std::string& get_session_dir(const EvalSession& session);
