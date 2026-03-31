// Variant comparison -- prints comparison tables, applies baseline-relative gates,
// and writes JSON run records.
#include "variant/variant_compare.h"
#include <cstdio>
#include <cmath>
#include <algorithm>
#include <string>
#include <map>

// ── Baseline-relative gates ──
// After all variants run, find the baseline per scenario and compute deltas.
// Variants exceeding thresholds get gates_pass = false automatically.

void apply_baseline_gates(std::vector<RunRecord>& records,
                          const BaselineGateConfig& gate_cfg) {
    // Group by scenario
    std::map<std::string, std::vector<RunRecord*>> by_scenario;
    for (auto& r : records) {
        by_scenario[r.scenario].push_back(&r);
    }

    for (auto& [scenario, recs] : by_scenario) {
        // Find baseline record for this scenario
        RunRecord* baseline = nullptr;
        for (auto* r : recs) {
            if (r->variant == "baseline" && r->core.tests_pass) {
                baseline = r;
                break;
            }
        }
        if (!baseline) continue; // no baseline to compare against

        uint32_t base_frags = baseline->domain.fragment_count;
        uint32_t base_bonds = baseline->domain.bonds;
        float base_rms = baseline->domain.constraint_rms;

        for (auto* r : recs) {
            if (r->variant == "baseline") continue;

            // Experimental variants: don't gate them (they're already excluded from ranking)
            // but still compute delta metrics for visibility
            float frag_delta = (base_frags > 0)
                ? std::abs(static_cast<float>(r->domain.fragment_count) -
                          static_cast<float>(base_frags)) /
                  static_cast<float>(base_frags) * 100.0f
                : 0.0f;

            float bond_delta = (base_bonds > 0)
                ? std::abs(static_cast<float>(r->domain.bonds) -
                          static_cast<float>(base_bonds)) /
                  static_cast<float>(base_bonds) * 100.0f
                : 0.0f;

            float rms_ratio = (base_rms > 1e-8f)
                ? r->domain.constraint_rms / base_rms
                : 1.0f;

            r->domain.fragment_count_delta_pct = frag_delta;

            // Apply gates for production variants only
            if (!r->experimental) {
                bool frag_ok = frag_delta <= gate_cfg.max_frag_delta_pct;
                bool bond_ok = bond_delta <= gate_cfg.max_bond_delta_pct;
                bool rms_ok = rms_ratio <= gate_cfg.max_rms_ratio;

                if (!frag_ok || !bond_ok || !rms_ok) {
                    r->core.gates_pass = false;
                }
            }
        }
    }
}

// ── Comparison table ──

void print_comparison_table(const std::vector<RunRecord>& records) {
    if (records.empty()) {
        std::printf("No records to compare.\n");
        return;
    }

    // Group by scenario
    std::map<std::string, std::vector<const RunRecord*>> by_scenario;
    for (const auto& r : records) {
        by_scenario[r.scenario].push_back(&r);
    }

    for (const auto& [scenario, recs] : by_scenario) {
        std::printf("\n=== Scenario: %s ===\n", scenario.c_str());
        std::printf("%-20s %6s %10s %10s %8s %8s %10s %8s\n",
                    "Variant", "Status", "ms/frame", "total_ms", "bonds", "frags", "rms", "frag_d%");
        std::printf("%-20s %6s %10s %10s %8s %8s %10s %8s\n",
                    "--------------------", "------", "----------", "----------",
                    "--------", "--------", "----------", "--------");

        // Find baseline for speedup computation
        float baseline_ms = 0.0f;
        for (const auto* r : recs) {
            if (r->variant == "baseline" && r->core.tests_pass && r->core.gates_pass) {
                baseline_ms = r->core.ms_per_frame;
                break;
            }
        }
        if (baseline_ms <= 0.0f && !recs.empty()) {
            baseline_ms = recs[0]->core.ms_per_frame;
        }

        for (const auto* r : recs) {
            // Status logic:
            //   EXP  = experimental variant (excluded from ranking)
            //   DRIFT = production variant that failed baseline-relative gates
            //   FAIL = tests or scenario gates failed
            //   OK   = production variant that passed all gates
            const char* status;
            if (r->experimental) {
                status = "EXP";
            } else if (!r->core.tests_pass) {
                status = "FAIL";
            } else if (!r->core.gates_pass) {
                status = "DRIFT";
            } else {
                status = "OK";
            }

            std::printf("%-20s %6s %9.2fms %9.1fms %8u %8u %10.4f %7.1f%%",
                        r->variant.c_str(),
                        status,
                        r->core.ms_per_frame,
                        r->core.total_ms,
                        r->domain.bonds,
                        r->domain.fragment_count,
                        r->domain.constraint_rms,
                        r->domain.fragment_count_delta_pct);

            // Only show speedup for passing PRODUCTION variants
            bool rankable = !r->experimental && r->core.tests_pass && r->core.gates_pass;
            if (rankable && r->variant != "baseline" && baseline_ms > 0.0f) {
                float speedup = baseline_ms / r->core.ms_per_frame;
                std::printf("  (%.2fx)", speedup);
            }
            std::printf("\n");
        }
    }
    std::printf("\n");
}

// ── JSON output ──

static void write_json_string(FILE* f, const std::string& s) {
    std::fputc('"', f);
    for (char c : s) {
        if (c == '"') std::fputs("\\\"", f);
        else if (c == '\\') std::fputs("\\\\", f);
        else if (c == '\n') std::fputs("\\n", f);
        else if (c == '\r') std::fputs("\\r", f);
        else if (c == '\t') std::fputs("\\t", f);
        else std::fputc(c, f);
    }
    std::fputc('"', f);
}

bool write_run_record_json(const RunRecord& r, const char* path) {
    FILE* f = std::fopen(path, "w");
    if (!f) return false;

    std::fprintf(f, "{\n");
    std::fprintf(f, "  \"schema_version\": %d,\n", r.schema_version);
    std::fprintf(f, "  \"meta\": {\n");
    std::fprintf(f, "    \"experiment\": "); write_json_string(f, r.experiment); std::fprintf(f, ",\n");
    std::fprintf(f, "    \"variant\": "); write_json_string(f, r.variant); std::fprintf(f, ",\n");
    std::fprintf(f, "    \"scenario\": "); write_json_string(f, r.scenario); std::fprintf(f, ",\n");
    std::fprintf(f, "    \"seed\": %u,\n", r.seed);
    std::fprintf(f, "    \"git_hash\": "); write_json_string(f, r.git_hash); std::fprintf(f, ",\n");
    std::fprintf(f, "    \"build_type\": "); write_json_string(f, r.build_type); std::fprintf(f, ",\n");
    std::fprintf(f, "    \"timestamp\": "); write_json_string(f, r.timestamp); std::fprintf(f, ",\n");
    std::fprintf(f, "    \"experimental\": %s\n", r.experimental ? "true" : "false");
    std::fprintf(f, "  },\n");

    // Config overrides
    std::fprintf(f, "  \"config_overrides\": [");
    for (size_t i = 0; i < r.config_overrides.size(); i++) {
        const auto& o = r.config_overrides[i];
        if (i > 0) std::fprintf(f, ",");
        std::fprintf(f, "\n    {\"key\": \"%s\", ", o.key);
        switch (o.value.type) {
            case ConfigValue::INT:   std::fprintf(f, "\"type\": \"int\", \"value\": %d}", o.value.as_int); break;
            case ConfigValue::FLOAT: std::fprintf(f, "\"type\": \"float\", \"value\": %.4f}", o.value.as_float); break;
            case ConfigValue::BOOL:  std::fprintf(f, "\"type\": \"bool\", \"value\": %s}", o.value.as_bool ? "true" : "false"); break;
        }
    }
    std::fprintf(f, "%s],\n", r.config_overrides.empty() ? "" : "\n  ");
    std::fprintf(f, "  \"machine_metrics\": {\n");
    std::fprintf(f, "    \"core\": {\n");
    std::fprintf(f, "      \"total_ms\": %.2f,\n", r.core.total_ms);
    std::fprintf(f, "      \"ms_per_frame\": %.4f,\n", r.core.ms_per_frame);
    std::fprintf(f, "      \"tests_pass\": %s,\n", r.core.tests_pass ? "true" : "false");
    std::fprintf(f, "      \"gates_pass\": %s\n", r.core.gates_pass ? "true" : "false");
    std::fprintf(f, "    },\n");
    std::fprintf(f, "    \"domain\": {\n");
    std::fprintf(f, "      \"bonds\": %u,\n", r.domain.bonds);
    std::fprintf(f, "      \"fragment_count\": %u,\n", r.domain.fragment_count);
    std::fprintf(f, "      \"fragment_count_delta_pct\": %.2f,\n", r.domain.fragment_count_delta_pct);
    std::fprintf(f, "      \"constraint_rms\": %.6f,\n", r.domain.constraint_rms);
    std::fprintf(f, "      \"substep_us\": %.2f\n", r.domain.substep_us);
    std::fprintf(f, "    },\n");
    std::fprintf(f, "    \"profiler\": {\n");
    std::fprintf(f, "      \"predict_cycles\": %llu,\n", (unsigned long long)r.profiler.predict_cycles);
    std::fprintf(f, "      \"bond_solve_cycles\": %llu,\n", (unsigned long long)r.profiler.bond_solve_cycles);
    std::fprintf(f, "      \"velocity_update_cycles\": %llu\n", (unsigned long long)r.profiler.velocity_update_cycles);
    std::fprintf(f, "    }\n");
    std::fprintf(f, "  },\n");
    std::fprintf(f, "  \"human_eval\": {\n");
    std::fprintf(f, "    \"verdict\": \"%s\",\n",
                 r.human.verdict == HumanEval::GOOD ? "good" :
                 r.human.verdict == HumanEval::WRONG ? "wrong" :
                 r.human.verdict == HumanEval::SKIP ? "skip" : "unreviewed");
    std::fprintf(f, "    \"notes\": "); write_json_string(f, r.human.notes); std::fprintf(f, ",\n");
    std::fprintf(f, "    \"blind_position\": %d\n", r.human.blind_position);
    std::fprintf(f, "  },\n");
    std::fprintf(f, "  \"capture_path\": "); write_json_string(f, r.capture_path); std::fprintf(f, "\n");
    std::fprintf(f, "}\n");

    std::fclose(f);
    return true;
}
