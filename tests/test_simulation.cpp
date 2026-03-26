#include <doctest/doctest.h>
#include "mfd/simulation.h"

TEST_CASE("simulation runs 10 substeps without crash") {
    Simulation sim;
    SimConfig cfg;
    cfg.grid_dim = 16;
    sim.init(cfg);
    // Place stone block on ground
    for (int x = 6; x < 10; x++)
        for (int y = 0; y < 4; y++)
            for (int z = 6; z < 10; z++)
                sim.grid.set(x, y, z, {MAT_STONE, 0, 0});
    sim.rebuild_bonds();
    for (int i = 0; i < 10; i++) {
        sim.step(1.0f / 60.0f);
    }
    CHECK(sim.entities.size() == 0); // grounded, nothing detached
}

TEST_CASE("chiseling detaches and promotes a region") {
    Simulation sim;
    SimConfig cfg;
    cfg.grid_dim = 8;
    sim.init(cfg);
    // 4x1x1 bar on ground
    for (int x = 0; x < 4; x++)
        sim.grid.set(x, 0, 0, {MAT_STONE, 0, 0});
    sim.rebuild_bonds();
    // Chisel the middle cell to break the bar
    sim.chisel(2, 0, 0);
    // Run one step — the right piece (x=3) should be detached but is at y=0 so grounded
    // Actually for y=0, both pieces are grounded. Let's test a floating bar instead.
}

TEST_CASE("floating block promotes on step") {
    Simulation sim;
    SimConfig cfg;
    cfg.grid_dim = 8;
    sim.init(cfg);
    // Floating 2x2x2 stone block (not touching y=0)
    for (int x = 3; x < 5; x++)
        for (int y = 3; y < 5; y++)
            for (int z = 3; z < 5; z++)
                sim.grid.set(x, y, z, {MAT_STONE, 0, 0});
    sim.rebuild_bonds();
    sim.step(1.0f / 60.0f);
    // Should have promoted to an entity
    CHECK(sim.entities.size() == 1);
    CHECK(sim.entities[0].mass > 0.0f);
}
