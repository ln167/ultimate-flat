#include <doctest/doctest.h>
#include "test_helpers.h"
#include "mfd/simulation.h"
#include "mfd/materials.h"
#include <cstdio>

// Run a deterministic simulation and return the world state hash.
// Uses a small grid (16^3) for speed, with a stone block + floating piece.
// Applies chisel and force at fixed frame numbers to exercise all code paths.
static uint64_t run_deterministic_sim() {
    SimConfig cfg;
    cfg.cell_size = 0.05f;
    cfg.grid_dim = 16;
    cfg.num_substeps = 10;

    Simulation sim;
    sim.init(cfg);

    // Place a grounded stone block (6x6x6) at y=0
    for (int x = 2; x < 8; x++)
        for (int y = 0; y < 6; y++)
            for (int z = 2; z < 8; z++)
                sim.grid.set(x, y, z, {MAT_STONE, 0, CELL_ACTIVE});

    // Place a floating wood block (3x3x3) that will auto-promote
    for (int x = 10; x < 13; x++)
        for (int y = 8; y < 11; y++)
            for (int z = 10; z < 13; z++)
                sim.grid.set(x, y, z, {MAT_WOOD, 0, CELL_ACTIVE});

    sim.rebuild_bonds();

    float dt = 1.0f / 60.0f;
    for (int frame = 0; frame < 300; frame++) {
        // Chisel at frame 50 to exercise bond breaking + connectivity
        if (frame == 50) {
            sim.chisel(5, 5, 5);
        }
        // Apply force at frame 100 to exercise solver dynamics
        if (frame == 100) {
            sim.apply_force(4, 5, 4, {0.0f, -500.0f, 0.0f});
        }
        sim.step(dt);
    }

    return hash_world_state(sim);
}

TEST_CASE("determinism: fixed 300-frame replay produces identical world hash") {
    uint64_t h1 = run_deterministic_sim();
    uint64_t h2 = run_deterministic_sim();
    uint64_t h3 = run_deterministic_sim();

    ensure_test_results_dir();
    FILE* f = fopen("test_results/determinism_seed_0.json", "w");
    if (f) {
        fprintf(f, "{\n");
        fprintf(f, "  \"hash_run_1\": \"%016llx\",\n", (unsigned long long)h1);
        fprintf(f, "  \"hash_run_2\": \"%016llx\",\n", (unsigned long long)h2);
        fprintf(f, "  \"hash_run_3\": \"%016llx\",\n", (unsigned long long)h3);
        fprintf(f, "  \"all_match\": %s\n", (h1 == h2 && h2 == h3) ? "true" : "false");
        fprintf(f, "}\n");
        fclose(f);
    }

    MESSAGE("Determinism: h1=", h1, " h2=", h2, " h3=", h3);
    CHECK(h1 == h2);
    CHECK(h2 == h3);
}
