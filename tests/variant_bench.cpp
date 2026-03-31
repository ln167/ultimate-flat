// Variant benchmark suite -- Google Benchmark wrapper for all solver variants.
// Runs each registered variant through real game loop scenarios.
// See: docs/variant-framework-spec.md, Step 5 (Build Order)
//
// BM_VariantRun:  Normal run (with fracture). Measures real-game behavior.
//
// Usage:
//   variant_bench                                Run all benchmarks
//   variant_bench --benchmark_format=json        JSON output

#include <benchmark/benchmark.h>
#include "variant/variant.h"
#include "variant/variant_runner.h"
#include "variant/domains/solver_variants.h"
#include "eval/scenario.h"
#include "eval/scenarios/register.h"
#include "mfd/simulation.h"

static bool s_init = false;
static void ensure_init() {
    if (!s_init) {
        register_all_scenarios();
        register_solver_variants();
        s_init = true;
    }
}

// ── Normal benchmark (with fracture) ──
static void BM_VariantRun(benchmark::State& bm_state, const char* variant_name) {
    ensure_init();

    const ScenarioDef* sledge = find_scenario("sledge_strike");
    if (!sledge) { bm_state.SkipWithError("sledge_strike not found"); return; }

    const VariantDef* variant = find_variant(variant_name);
    if (!variant) {
        bm_state.SkipWithError("variant not found — check name matches registration");
        return;
    }
    VariantDef local_def = *variant;

    VariantScenario vs;
    vs.name = "sledge_strike";
    vs.source = sledge;
    vs.seed = 42;
    vs.frames = 20;

    VariantRunConfig run_cfg;
    run_cfg.dt = 1.0f / 60.0f;

    for (auto _ : bm_state) {
        RunRecord rec = run_variant(local_def, vs, run_cfg);
        bm_state.counters["bonds"] = static_cast<double>(rec.domain.bonds);
        bm_state.counters["frags"] = static_cast<double>(rec.domain.fragment_count);
        bm_state.counters["ms_per_frame"] = rec.core.ms_per_frame;
        bm_state.counters["rms"] = rec.domain.constraint_rms;
    }
}

// ── Normal benchmarks (with fracture) ──
BENCHMARK_CAPTURE(BM_VariantRun, baseline, "baseline")->Unit(benchmark::kMillisecond);
BENCHMARK_CAPTURE(BM_VariantRun, warmstart, "warmstart")->Unit(benchmark::kMillisecond);
BENCHMARK_CAPTURE(BM_VariantRun, tgs_20x2, "tgs_20x2")->Unit(benchmark::kMillisecond);
BENCHMARK_CAPTURE(BM_VariantRun, tgs_40x1, "tgs_40x1")->Unit(benchmark::kMillisecond);
BENCHMARK_CAPTURE(BM_VariantRun, packed_brick, "packed_brick")->Unit(benchmark::kMillisecond);
BENCHMARK_CAPTURE(BM_VariantRun, baseline_avx2, "baseline_avx2")->Unit(benchmark::kMillisecond);
BENCHMARK_CAPTURE(BM_VariantRun, multigrid, "multigrid")->Unit(benchmark::kMillisecond);
BENCHMARK_CAPTURE(BM_VariantRun, hybrid_rigid, "hybrid_rigid")->Unit(benchmark::kMillisecond);
BENCHMARK_CAPTURE(BM_VariantRun, abd, "abd")->Unit(benchmark::kMillisecond);
BENCHMARK_CAPTURE(BM_VariantRun, chebyshev, "chebyshev")->Unit(benchmark::kMillisecond);
BENCHMARK_CAPTURE(BM_VariantRun, warmstart_chebyshev, "warmstart_chebyshev")->Unit(benchmark::kMillisecond);
BENCHMARK_CAPTURE(BM_VariantRun, pcg_geomg, "pcg_geomg")->Unit(benchmark::kMillisecond);
BENCHMARK_CAPTURE(BM_VariantRun, mgpbd, "mgpbd")->Unit(benchmark::kMillisecond);

BENCHMARK_MAIN();
