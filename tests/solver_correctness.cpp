// Converged Correctness Gate
// All solvers at 64 iterations must produce identical fragment counts AND
// constraint violation RMS below threshold (proving actual convergence).
// This is a PASS/FAIL test, not a speed test.
//
// LIMITATION: With G0=2000 and 64 iterations, baseline produces 1 fragment
// (no fracture). This test only proves solvers agree in the no-fracture
// regime. For fracture correctness, see solver_fracture_correctness.cpp
// which tests at production settings (4 iters) with rich multi-observable
// comparison (broken bonds, fragment count, mass distribution, energy).
//
// See: docs/superpowers/specs/2026-03-30-solver-comparison-framework-design.md

#include <doctest/doctest.h>
#include <cmath>
#include "variant/variant.h"
#include "variant/variant_runner.h"
#include "variant/domains/solver_variants.h"
#include "variant/domains/solver_metrics.h"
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

static RunRecord run_converged(const char* solver_name) {
    ensure_init();

    const ScenarioDef* sledge = find_scenario("sledge_strike");
    REQUIRE(sledge != nullptr);

    const VariantDef* variant = find_variant(solver_name);
    REQUIRE(variant != nullptr);

    VariantDef local = *variant;
    static ConfigOverride hi_iter[] = {
        {"num_iterations", ConfigValue::make_int(64)},
    };
    local.overrides = hi_iter;
    local.override_count = 1;

    VariantScenario vs;
    vs.name = "sledge_strike";
    vs.source = sledge;
    vs.seed = 42;
    vs.frames = 300;

    return run_variant(local, vs);
}

TEST_CASE("converged correctness: all solvers agree on physics") {
    auto base = run_converged("baseline");
    REQUIRE(base.core.tests_pass);

    // Verify baseline actually converged (not just ran 64 iterations)
    // At 64 iterations on a 16-cell chain, GS should fully converge.
    // Constraint violation RMS < 1e-4 m (0.1mm) confirms convergence.
    CHECK(base.domain.constraint_rms < 1e-4f);
    MESSAGE("baseline converged: frags=", base.domain.fragment_count,
            ", rms=", base.domain.constraint_rms);

    // Test each solver against baseline
    const char* solvers[] = {"warmstart", "baseline_avx2", "chebyshev", "multigrid",
                              "hybrid_rigid", "abd", "pcg_jacobi", "pcg_geomg", "pcg_amg", "mgpbd"};
    for (const char* name : solvers) {
        if (!find_variant(name)) continue; // skip if not built yet

        SUBCASE(name) {
            auto rec = run_converged(name);
            REQUIRE(rec.core.tests_pass);
            // Must also be converged
            CHECK(rec.domain.constraint_rms < 1e-4f);
            CHECK(rec.domain.fragment_count == base.domain.fragment_count);
            MESSAGE(name, ": ", rec.domain.fragment_count, " frags vs baseline ",
                    base.domain.fragment_count, ", rms=", rec.domain.constraint_rms);
        }
    }
}
