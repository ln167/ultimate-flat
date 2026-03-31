#pragma once
// Variant Testing Framework -- Core types.
// See: docs/variant-framework-spec.md
//
// Domain-agnostic. Works for solver algorithms, animation techniques,
// parameter sweeps, or anything that can be run and compared.

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

// ── Config value (typed, not float-only) ──

struct ConfigValue {
    enum Type : uint8_t { INT, FLOAT, BOOL } type;
    union {
        int as_int;
        float as_float;
        bool as_bool;
    };

    static ConfigValue make_int(int v)     { ConfigValue c; c.type = INT;   c.as_int = v;   return c; }
    static ConfigValue make_float(float v) { ConfigValue c; c.type = FLOAT; c.as_float = v; return c; }
    static ConfigValue make_bool(bool v)   { ConfigValue c; c.type = BOOL;  c.as_bool = v;  return c; }
};

struct ConfigOverride {
    const char* key;
    ConfigValue value;
};

// ── Dispatch function pointer (solver domain) ──
// Defined in mfd/simulation.h as SolverDispatchFn.
// Typed per-domain. NOT void*.

#include "mfd/simulation.h" // for SolverDispatchFn, SolverState, BondSystem, SolverWorkers

// ── Variant definition ──

struct VariantDef {
    const char* name;               // e.g. "baseline", "packed_brick"
    const char* description;        // one-line description

    // Function variant: replaces dispatch point.
    // nullptr = use default (config-only variant).
    SolverDispatchFn solver_fn = nullptr;

    // Optional: called once before running to prepare variant-specific state.
    void (*prepare)(SolverState& state, BondSystem& bonds) = nullptr;
    void (*cleanup)(SolverState& state, BondSystem& bonds) = nullptr;

    // Config overrides (applied to SimConfig before running).
    const ConfigOverride* overrides = nullptr;
    int override_count = 0;

    // Experimental variants are prototypes/placeholders that don't produce
    // trustworthy physics. They are excluded from comparison rankings and
    // never flagged as "faster than baseline" in the table.
    bool experimental = false;
};

// ── Scenario adapter ──
// Wraps existing ScenarioDef for the variant runner.

struct ScenarioContext;
struct ScenarioDef;

struct VariantScenario {
    const char* name;               // e.g. "sledge_strike"
    const ScenarioDef* source;      // existing eval scenario
    uint32_t seed = 42;
    int frames = 0;                 // 0 = use scenario default
};

// ── Run record (C7: one file per run) ──

struct CoreMetrics {
    float total_ms = 0.0f;
    float ms_per_frame = 0.0f;
    bool tests_pass = true;
    bool gates_pass = true;
};

struct DomainMetrics {
    uint32_t bonds = 0;
    uint32_t fragment_count = 0;
    float fragment_count_delta_pct = 0.0f;
    float constraint_rms = 0.0f;
    float substep_us = 0.0f;
};

struct ProfilerMetrics {
    uint64_t predict_cycles = 0;
    uint64_t bond_solve_cycles = 0;
    uint64_t velocity_update_cycles = 0;
};

struct HumanEval {
    enum Verdict : uint8_t { UNREVIEWED, GOOD, WRONG, SKIP } verdict = UNREVIEWED;
    std::string notes;
    int blind_position = -1;        // -1 = not blind mode
};

struct RunRecord {
    // Meta (std::string to avoid dangling pointer risk -- RunRecord is not hot-path)
    int schema_version = 1;
    std::string experiment;
    std::string variant;
    std::string scenario;
    uint32_t seed = 0;
    std::string git_hash;
    std::string build_type;
    std::string timestamp;

    // Config overrides applied
    std::vector<ConfigOverride> config_overrides;

    // Classification
    bool experimental = false;  // copied from VariantDef at run time

    // Metrics
    CoreMetrics core;
    DomainMetrics domain;
    ProfilerMetrics profiler;
    HumanEval human;

    // Capture
    std::string capture_path;
};

// ── Experiment definition ──

struct ExperimentDef {
    const char* name;               // e.g. "solver_comparison"
    const char* description;

    // Scenarios to test against (C8: multiple scenarios)
    const VariantScenario* scenarios = nullptr;
    int scenario_count = 0;

    // Variants to compare
    const VariantDef* variants = nullptr;
    int variant_count = 0;

    // Repetitions for statistical significance
    int repetitions = 5;
};

// ── Variant registry ──

void register_variant(const VariantDef& v);
const VariantDef* find_variant(const char* name);
int get_variant_count();
const VariantDef* get_variants();
