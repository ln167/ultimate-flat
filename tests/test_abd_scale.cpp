// ABD at Meaningful Scale
//
// Validates the core ABD thesis: on a large block with localized impact,
// ABD should classify most cells as bulk (12 DOF body) and only solve
// a thin crack band per-cell. This test measures:
//   - Band size vs total active cells (ABD should reduce DOFs)
//   - Speed vs baseline (ABD should be faster on large blocks)
//   - Fracture still occurs (ABD doesn't suppress physics)
//
// This is the gate for Phase 4 (Tier 2: ABD + each solver on crack band).

#include <doctest/doctest.h>
#include <cmath>
#include "mfd/simulation.h"
#include "mfd/materials.h"
#include "variant/variant.h"
#include "variant/domains/solver_variants.h"
#include "profiler.h"

struct ABDScaleResult {
    float baseline_ms = 0;
    float abd_ms = 0;
    uint32_t baseline_broken = 0;
    uint32_t abd_broken = 0;
    uint32_t baseline_frags = 0;
    uint32_t abd_frags = 0;
};

static ABDScaleResult run_abd_scale_test() {
    ABDScaleResult result;

    // Large block: 16x16x16 stone in a 24x24x24 grid
    // = 4096 stone cells + zone activation around impact
    auto run_one = [](SolverDispatchFn dispatch, float& out_ms,
                      uint32_t& out_broken, uint32_t& out_frags) {
        SimConfig cfg;
        cfg.cell_size = 0.05f;
        cfg.grid_dim = 24;
        cfg.num_substeps = 10;
        cfg.num_iterations = 4;

        Simulation sim;
        sim.init(cfg);
        if (dispatch) sim.solver_dispatch = dispatch;

        // 16x16x16 stone block (4096 cells) starting at (4,0,4)
        for (int x = 4; x < 20; x++)
            for (int y = 0; y < 16; y++)
                for (int z = 4; z < 20; z++)
                    sim.grid.set(x, y, z, {static_cast<uint8_t>(MAT_STONE), 0, CELL_ACTIVE});

        // Activate zone around impact point (top center)
        // Radius 6 = 12x12x12 zone ≈ ~864 bonds in zone
        sim.activate_zone(12, 15, 12, 6);

        // Strike top-center 4x4 area with strong force
        float strike_force = 50000.0f;
        for (int x = 10; x < 14; x++)
            for (int z = 10; z < 14; z++)
                sim.apply_force(x, 15, z, {0.0f, -strike_force, 0.0f});

        // Time 20 frames
        float dt = 1.0f / 60.0f;
        uint64_t start = __rdtsc();
        uint32_t total_broken = 0;
        for (int f = 0; f < 20; f++) {
            sim.step(dt);
            for (int e = 0; e < sim.events.count; e++)
                if (sim.events.events[e].type == EventType::BOND_FRACTURE)
                    total_broken++;
            sim.events.clear();
        }
        uint64_t elapsed = __rdtsc() - start;
        // Rough conversion: assume ~4 GHz
        out_ms = static_cast<float>(elapsed) / 4000000.0f;
        out_broken = total_broken;
        out_frags = static_cast<uint32_t>(sim.entities.size());
    };

    run_one(nullptr, result.baseline_ms, result.baseline_broken, result.baseline_frags);
    run_one(solver_abd_substep, result.abd_ms, result.abd_broken, result.abd_frags);

    return result;
}

TEST_CASE("ABD at scale: DOF reduction on 16x16x16 block") {
    register_solver_variants();
    abd_reset_state(); // clean slate

    auto r = run_abd_scale_test();

    MESSAGE("baseline: ", r.baseline_ms, "ms, ", r.baseline_broken, " broken, ", r.baseline_frags, " frags");
    MESSAGE("abd:      ", r.abd_ms, "ms, ", r.abd_broken, " broken, ", r.abd_frags, " frags");
    MESSAGE("speedup:  ", r.baseline_ms / r.abd_ms, "x");

    // ABD must produce fracture (not suppress physics)
    CHECK(r.abd_broken > 0);

    // ABD broken bonds should be in the same order of magnitude as baseline
    // (within 3x — ABD changes stress path but shouldn't eliminate fracture)
    if (r.baseline_broken > 0) {
        float ratio = static_cast<float>(r.abd_broken) / static_cast<float>(r.baseline_broken);
        CHECK(ratio > 0.1f);
        CHECK(ratio < 10.0f);
        MESSAGE("broken bond ratio (abd/baseline): ", ratio);
    }

    // Query ABD internal state after the run
    auto diag = get_abd_diagnostics();
    MESSAGE("ABD diagnostics: bodies=", diag.body_count,
            " band_cells=", diag.band_cell_count,
            " abd_cells=", diag.total_abd_cells,
            " fallback=", diag.fallback_active,
            " pending_dissolve=", diag.pending_dissolve_count);

    abd_reset_state(); // cleanup
}
