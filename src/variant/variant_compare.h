#pragma once
// Variant comparison -- prints a comparison table from RunRecords.
// See: docs/variant-framework-spec.md, Section 5 (Master Flow: COMPARISON)

#include "variant/variant.h"
#include <vector>

// Print a comparison table to stdout from a set of run records.
// If baseline_record is non-null, baseline-relative gates are applied:
//   frag_delta_pct < max_frag_delta, rms_ratio < max_rms_ratio
// Variants that fail these gates are marked DRIFT (physics divergence).
void print_comparison_table(const std::vector<RunRecord>& records);

// Apply baseline-relative gates to all records in a set.
// Finds the "baseline" record per scenario, then computes delta metrics
// and sets gates_pass = false for variants that exceed thresholds.
// Experimental variants are always excluded from ranking (marked EXP).
struct BaselineGateConfig {
    float max_frag_delta_pct = 10.0f;  // max fragment count deviation from baseline
    float max_bond_delta_pct = 10.0f;  // max bond count deviation from baseline
    float max_rms_ratio = 2.0f;        // max constraint_rms / baseline_rms
};

void apply_baseline_gates(std::vector<RunRecord>& records,
                          const BaselineGateConfig& gate_cfg = {});

// Write run record to JSON file.
bool write_run_record_json(const RunRecord& record, const char* path);
