// Solver Calibration Sweep
//
// Sweeps force × G0 × solver to find calibration points where different
// solvers produce equivalent fracture behavior. This directly answers:
// "Can we recalibrate chebyshev/ABD to match baseline's fracture feel?"
//
// Output: a table of (solver, force, G0, broken_bonds, fragments, time)
// that the designer can use to judge which trade-offs are worth it.

#include <doctest/doctest.h>
#include <cmath>
#include <chrono>
#include "mfd/simulation.h"
#include "mfd/materials.h"
#include "variant/variant.h"
#include "variant/domains/solver_variants.h"

struct SweepResult {
    const char* solver_name;
    float force;
    float g0;
    uint32_t broken_bonds;
    uint32_t fragment_count;
    int first_break_frame;
    double wall_time_ms;
};

static SweepResult run_sweep_point(SolverDispatchFn dispatch, const char* name,
                                    float force, float g0) {
    SimConfig cfg;
    cfg.cell_size = 0.05f;
    cfg.grid_dim = 16;
    cfg.num_substeps = 10;
    cfg.num_iterations = 4;
    cfg.g0_override = g0;

    Simulation sim;
    sim.init(cfg);
    if (dispatch) sim.solver_dispatch = dispatch;

    // 4x4x4 stone block at y=0
    for (int x = 4; x < 8; x++)
        for (int y = 0; y < 4; y++)
            for (int z = 4; z < 8; z++)
                sim.grid.set(x, y, z, {static_cast<uint8_t>(MAT_STONE), 0, CELL_ACTIVE});

    sim.rebuild_bonds();

    // Strike top layer
    for (int x = 4; x < 8; x++)
        for (int z = 4; z < 8; z++)
            sim.apply_force(x, 3, z, {0.0f, -force, 0.0f});

    SweepResult r;
    r.solver_name = name;
    r.force = force;
    r.g0 = g0;
    r.broken_bonds = 0;
    r.fragment_count = 0;
    r.first_break_frame = -1;

    float dt = 1.0f / 60.0f;
    auto t0 = std::chrono::high_resolution_clock::now();
    for (int f = 0; f < 60; f++) {
        sim.step(dt);
        for (int e = 0; e < sim.events.count; e++) {
            if (sim.events.events[e].type == EventType::BOND_FRACTURE) {
                r.broken_bonds++;
                if (r.first_break_frame < 0) r.first_break_frame = f;
            }
        }
        sim.events.clear();
    }
    auto t1 = std::chrono::high_resolution_clock::now();
    r.wall_time_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    r.fragment_count = static_cast<uint32_t>(sim.entities.size());

    return r;
}

// ========================================================================
// Decisive test: does Chebyshev break bonds with ZERO applied force?
// If yes, the solver injects strain — case closed for brittle materials.
// ========================================================================
TEST_CASE("chebyshev zero-force fracture test") {
    register_solver_variants();
    auto* cheb = find_variant("chebyshev");
    REQUIRE(cheb);

    const char* names[] = {"baseline", "chebyshev"};
    SolverDispatchFn dispatches[] = {nullptr, cheb->solver_fn};

    for (int s = 0; s < 2; s++) {
        SUBCASE(names[s]) {
            SimConfig cfg;
            cfg.cell_size = 0.05f;
            cfg.grid_dim = 16;
            cfg.num_substeps = 10;
            cfg.num_iterations = 4;

            Simulation sim;
            sim.init(cfg);
            if (dispatches[s]) sim.solver_dispatch = dispatches[s];

            for (int x = 4; x < 8; x++)
                for (int y = 0; y < 4; y++)
                    for (int z = 4; z < 8; z++)
                        sim.grid.set(x, y, z, {static_cast<uint8_t>(MAT_STONE), 0, CELL_ACTIVE});
            sim.rebuild_bonds();

            // NO FORCE. Just gravity on a floating 4x4x4 block.
            uint32_t broken = 0;
            int first_break = -1;
            for (int f = 0; f < 60; f++) {
                sim.step(1.0f / 60.0f);
                for (int e = 0; e < sim.events.count; e++) {
                    if (sim.events.events[e].type == EventType::BOND_FRACTURE) {
                        broken++;
                        if (first_break < 0) first_break = f;
                    }
                }
                sim.events.clear();
            }
            MESSAGE(names[s], " (zero force): ", broken, " broken, first_break=", first_break,
                    ", frags=", sim.entities.size());

            if (s == 0) {
                // Baseline should NOT break bonds under gravity alone on a 4x4x4 block
                CHECK(broken == 0);
            }
            // If chebyshev breaks bonds here: solver injects strain. Case closed.
        }
    }
}

// ========================================================================
// ABD real validation — force ABD to actually run as ABD, compare 3 modes
// ========================================================================

struct ABDSweepResult {
    float force;
    float g0;
    uint32_t broken;
    uint32_t frags;
    uint32_t max_bodies;
    uint32_t final_band;
    uint32_t final_abd_cells;
    bool ever_fallback;
    double time_ms;
};

static ABDSweepResult run_abd_point(SolverDispatchFn dispatch, float force, float g0,
                                     bool no_fallback, bool no_vel_seed) {
    abd_reset_state();
    abd_set_test_mode(no_fallback, no_vel_seed);

    // 12x12x12 block in 20x20x20 grid — large enough for ABD to have room
    // for both a crack band AND at least one body. At 4x4x4, 2-hop expansion
    // covers the entire block and ABD can never form bodies.
    SimConfig cfg;
    cfg.cell_size = 0.05f;
    cfg.grid_dim = 20;
    cfg.num_substeps = 10;
    cfg.num_iterations = 4;
    cfg.g0_override = g0;

    Simulation sim;
    sim.init(cfg);
    sim.solver_dispatch = dispatch;

    for (int x = 2; x < 14; x++)
        for (int y = 0; y < 12; y++)
            for (int z = 2; z < 14; z++)
                sim.grid.set(x, y, z, {static_cast<uint8_t>(MAT_STONE), 0, CELL_ACTIVE});
    sim.rebuild_bonds();

    // Strike 4x4 area at top center
    for (int x = 6; x < 10; x++)
        for (int z = 6; z < 10; z++)
            sim.apply_force(x, 11, z, {0.0f, -force, 0.0f});

    ABDSweepResult r = {};
    r.force = force;
    r.g0 = g0;

    auto t0 = std::chrono::high_resolution_clock::now();
    for (int f = 0; f < 60; f++) {
        sim.step(1.0f / 60.0f);
        auto diag = get_abd_diagnostics();
        if (diag.fallback_active) r.ever_fallback = true;
        if (diag.body_count > r.max_bodies) r.max_bodies = diag.body_count;
        for (int e = 0; e < sim.events.count; e++)
            if (sim.events.events[e].type == EventType::BOND_FRACTURE)
                r.broken++;
        sim.events.clear();
    }
    auto t1 = std::chrono::high_resolution_clock::now();
    r.time_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    r.frags = static_cast<uint32_t>(sim.entities.size());

    auto diag = get_abd_diagnostics();
    r.final_band = diag.band_cell_count;
    r.final_abd_cells = diag.total_abd_cells;

    abd_set_test_mode(false, false);
    abd_reset_state();
    return r;
}

TEST_CASE("ABD real validation: baseline vs ABD-forced vs ABD-with-dissolution") {
    register_solver_variants();
    auto* abd_v = find_variant("abd");
    REQUIRE(abd_v);

    float forces[] = {20000.0f, 50000.0f, 75000.0f};

    MESSAGE("=== ABD Real Validation (fallback + vel seeding DISABLED) ===");
    MESSAGE("Compare: baseline | ABD (no vel seed, no fallback) | ABD (vel seed, no fallback)");
    MESSAGE("");

    for (float force : forces) {
        // 1. Baseline reference (no ABD at all)
        auto base = run_abd_point(nullptr, force, 2000.0f, false, false);

        // 2. ABD forced: no fallback, no velocity seeding
        //    Band seeded ONLY from damaged/broken bonds → most cells stay in ABD bodies
        auto abd_pure = run_abd_point(abd_v->solver_fn, force, 2000.0f, true, true);

        // 3. ABD with dissolution: no fallback, WITH velocity seeding
        //    Tests how velocity seeding + dissolution interacts
        auto abd_diss = run_abd_point(abd_v->solver_fn, force, 2000.0f, true, false);

        MESSAGE("--- force=", force, " ---");
        MESSAGE("  baseline:         broken=", base.broken, " frags=", base.frags,
                " time=", base.time_ms, "ms");
        MESSAGE("  ABD pure:         broken=", abd_pure.broken, " frags=", abd_pure.frags,
                " bodies=", abd_pure.max_bodies,
                " band=", abd_pure.final_band, " abd_cells=", abd_pure.final_abd_cells,
                " fallback=", abd_pure.ever_fallback,
                " time=", abd_pure.time_ms, "ms");
        MESSAGE("  ABD+vel_seed:     broken=", abd_diss.broken, " frags=", abd_diss.frags,
                " bodies=", abd_diss.max_bodies,
                " band=", abd_diss.final_band, " abd_cells=", abd_diss.final_abd_cells,
                " fallback=", abd_diss.ever_fallback,
                " time=", abd_diss.time_ms, "ms");

        // ABD pure should actually have bodies (not 0)
        CHECK(abd_pure.max_bodies > 0);

        // Report delta vs baseline
        if (base.broken > 0) {
            float pure_delta = std::abs((float)abd_pure.broken - (float)base.broken) / (float)base.broken * 100.0f;
            float diss_delta = std::abs((float)abd_diss.broken - (float)base.broken) / (float)base.broken * 100.0f;
            MESSAGE("  bond delta: pure=", pure_delta, "%, diss=", diss_delta, "%");
        }
        MESSAGE("");
    }
}

TEST_CASE("calibration sweep: force x G0 x solver") {
    register_solver_variants();

    // Solvers to compare
    struct SolverEntry {
        const char* name;
        SolverDispatchFn dispatch;
    };
    auto* cheb_v = find_variant("chebyshev");
    auto* abd_v = find_variant("abd");

    SolverEntry solvers[] = {
        {"baseline", nullptr},
        {"chebyshev", cheb_v ? cheb_v->solver_fn : nullptr},
        {"abd", abd_v ? abd_v->solver_fn : nullptr},
    };

    // Force values: light → heavy
    float forces[] = {20000.0f, 35000.0f, 50000.0f, 75000.0f};

    // G0 values: weak → strong bonds
    float g0s[] = {1000.0f, 2000.0f, 3000.0f, 4000.0f, 6000.0f};

    MESSAGE("=== Calibration Sweep: Force x G0 x Solver ===");
    MESSAGE("solver       | force   | G0    | broken | frags | first_break | time_ms");
    MESSAGE("-------------|---------|-------|--------|-------|-------------|--------");

    for (auto& solver : solvers) {
        if (!solver.dispatch && solver.name[0] != 'b') continue; // skip null non-baseline

        for (float force : forces) {
            for (float g0 : g0s) {
                abd_reset_state();
                auto r = run_sweep_point(solver.dispatch, solver.name, force, g0);

                MESSAGE(r.solver_name,
                    " | ", r.force,
                    " | ", r.g0,
                    " | ", r.broken_bonds,
                    " | ", r.fragment_count,
                    " | ", r.first_break_frame,
                    " | ", r.wall_time_ms);
            }
        }
    }

    // Find calibration matches: for each (force, baseline_result), find
    // the chebyshev/ABD G0 that produces the closest broken_bond count.
    MESSAGE("");
    MESSAGE("=== Calibration Matches ===");
    MESSAGE("For each force level, find the G0 where chebyshev/ABD matches baseline's bond count at G0=2000");

    for (float force : forces) {
        auto base = run_sweep_point(nullptr, "baseline", force, 2000.0f);

        if (cheb_v) {
            // Find closest chebyshev G0
            float best_g0 = 0;
            int best_delta = 99999;
            for (float g0 : g0s) {
                abd_reset_state();
                auto r = run_sweep_point(cheb_v->solver_fn, "chebyshev", force, g0);
                int delta = std::abs((int)r.broken_bonds - (int)base.broken_bonds);
                if (delta < best_delta) {
                    best_delta = delta;
                    best_g0 = g0;
                }
            }
            MESSAGE("force=", force, ": baseline@G0=2000 → ", base.broken_bonds,
                    " broken. chebyshev best match: G0=", best_g0,
                    " (delta=", best_delta, " bonds)");
        }

        if (abd_v) {
            float best_g0 = 0;
            int best_delta = 99999;
            for (float g0 : g0s) {
                abd_reset_state();
                auto r = run_sweep_point(abd_v->solver_fn, "abd", force, g0);
                int delta = std::abs((int)r.broken_bonds - (int)base.broken_bonds);
                if (delta < best_delta) {
                    best_delta = delta;
                    best_g0 = g0;
                }
            }
            MESSAGE("force=", force, ": baseline@G0=2000 → ", base.broken_bonds,
                    " broken. abd best match: G0=", best_g0,
                    " (delta=", best_delta, " bonds)");
        }
    }
}
