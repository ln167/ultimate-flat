#pragma once
// MFD Visual Evaluation System — Scenario definitions and registry.
// See: docs/superpowers/specs/2026-03-26-eval-system-design.md

#include "mfd/simulation.h"
#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

// ── Eval system version ──
constexpr int EVAL_VERSION = 1;

// ── Scenario category ──

enum class ScenarioCategory : uint8_t {
    TOOL_MATERIAL,
    RIGID_BODY,
    END_TO_END,
    REGRESSION,
};

const char* scenario_category_name(ScenarioCategory cat);

// ── Metrics ──

struct ScenarioMetrics {
    std::unordered_map<std::string, float> values;

    void record(const std::string& name, float val) { values[name] = val; }

    float get(const std::string& name, float fallback = 0.0f) const {
        auto it = values.find(name);
        return (it != values.end()) ? it->second : fallback;
    }
};

// ── Gate result ──

struct GateResult {
    bool pass = true;
    std::string summary;
    std::vector<std::string> failed_checks;
};

// ── Runner status ──

enum class RunnerStatus : uint8_t {
    COMPLETED,
    ABORTED_NAN,
    ABORTED_TIMEOUT,
    ABORTED_BLOWUP,
    HEADLESS_ONLY,
};

const char* runner_status_name(RunnerStatus s);

// ── Scenario context ──

struct TrackedRegion {
    uint32_t region_id;
    Vec3 center;          // world-space center of original block
    Vec3 half_extents;    // world-space half-extents of original block
};

struct ScenarioContext {
    Simulation* sim = nullptr;
    ScenarioMetrics metrics;
    int current_frame = 0;
    int total_frames = 0;
    bool topology_dirty = false;
    uint32_t seed = 42;  // deterministic seed — used by scenario randomization

    RunnerStatus status = RunnerStatus::COMPLETED;
    std::string abort_reason;

    // Block/region tracking for building blocks
    struct BlockInfo {
        int x0, y0, z0;  // origin corner in cell coords
        int sx, sy, sz;   // size in cells
    };
    std::unordered_map<uint32_t, BlockInfo> tracked_blocks;
    std::vector<TrackedRegion> tracked_regions;
    uint32_t next_block_id = 1;
    uint32_t next_region_id = 1;

    // Dynamic screenshot capture
    int capture_frame_override = -1;
    std::string capture_reason_override;

    void abort(RunnerStatus s, const std::string& reason) {
        status = s;
        abort_reason = reason;
    }

    void mark_capture(int frame, const char* reason) {
        capture_frame_override = frame;
        capture_reason_override = reason;
    }
};

// ── Scenario definition ──

struct ScenarioDef {
    // Identity
    const char* id;
    const char* name;
    ScenarioCategory category;
    const char* description;
    std::span<const char* const> tags;

    // Reproducibility
    uint32_t seed = 0;
    uint16_t version = 1;
    bool ci_smoke = false;

    // Timing
    int warmup_frames = 0;
    int frames = 20;
    int capture_frame = -1;       // -1 = last frame
    int capture_window = 1;
    const char* capture_reason = "final_frame";

    // Functions
    void (*setup)(ScenarioContext&) = nullptr;
    void (*tick)(ScenarioContext&, int frame) = nullptr;
    void (*evaluate)(ScenarioContext&) = nullptr;
    GateResult (*auto_gate)(const ScenarioMetrics&) = nullptr;

    // Structured metadata for display
    const char* material = "";        // "Stone", "Wood", "Shale"
    const char* tool = "";            // "Sledgehammer", "Pickaxe", "Wedge"
    const char* environment = "";     // "On soil ground", "Floating", "Cliff face"
    const char* test_question = "";   // "Does damage accumulate?" "Do fragments feel heavy?"

    // Human eval guidance
    const char* eval_prompt = "";
};

// ── Registry ──

void register_scenario(const ScenarioDef& def);
const std::vector<ScenarioDef>& all_scenarios();
const ScenarioDef* find_scenario(const char* id);
std::vector<const ScenarioDef*> find_by_category(ScenarioCategory cat);
std::vector<const ScenarioDef*> find_by_tag(const char* tag);

// Stable hash from id + version + seed + frames + category.
// NOT from function pointers (ASLR makes those unstable).
uint32_t compute_scenario_hash(const ScenarioDef& def);
