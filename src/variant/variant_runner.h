#pragma once
// Variant Runner -- runs one variant on one scenario through the real game loop.
// See: docs/variant-framework-spec.md, Section 5 (Master Flow)
//
// The runner:
//   1. Inits world (same setup, same seed) [C1]
//   2. Sets dispatch point to variant's function
//   3. Runs N frames through real Simulation::step() [Rule 2: Same Game Loop]
//   4. Collects machine metrics
//   5. Returns RunRecord

#include "variant/variant.h"
#include "mfd/simulation.h"
#include <string>

struct VariantRunConfig {
    float dt = 1.0f / 60.0f;
    bool collect_profiler = true;
    bool capture_frames = false;         // save per-frame state for replay grid
    std::string capture_dir = "captures"; // directory for capture files
};

// Run one variant on one scenario. Returns a RunRecord with metrics.
// The Simulation is owned by the caller and must be initialized.
RunRecord run_variant(
    const VariantDef& variant,
    const VariantScenario& scenario,
    const VariantRunConfig& run_cfg = {}
);

// Apply config overrides from a variant to a SimConfig.
void apply_config_overrides(SimConfig& cfg, const ConfigOverride* overrides, int count);

// Run a full experiment: all variants x all scenarios x repetitions.
// Returns all RunRecords.
std::vector<RunRecord> run_experiment(const ExperimentDef& experiment,
                                      const VariantRunConfig& run_cfg = {});
