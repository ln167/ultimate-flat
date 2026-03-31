#include <doctest/doctest.h>
#include "mfd/damage.h"
#include "mfd/materials.h"
#include "mfd/simulation.h"
#include "mfd/events.h"
#include <cmath>
#include <cstdio>
#include <string>

TEST_CASE("undamaged cell has full yield") {
    VoxelCell cell = {MAT_STONE, 0, 0};
    auto mat = get_material(MAT_STONE);
    float effective = effective_bond_yield(cell, mat, 0.05f);
    float base = mat.yield_strength * 0.05f * 0.05f;
    CHECK(effective == doctest::Approx(base).epsilon(0.01f));
}

TEST_CASE("damage 128 halves the yield") {
    VoxelCell cell = {MAT_STONE, 128, 0};
    auto mat = get_material(MAT_STONE);
    float effective = effective_bond_yield(cell, mat, 0.05f);
    float base = mat.yield_strength * 0.05f * 0.05f;
    CHECK(effective < base);
    CHECK(effective > base * 0.3f);
}

TEST_CASE("stress below 50% yield does not accumulate damage") {
    float damage = accumulate_damage_f(0.0f, 4000.0f, 10000.0f, 1.0f/600.0f);
    CHECK(damage == 0.0f);
}

TEST_CASE("stress at yield accumulates damage over time") {
    float damage = 0.0f;
    for (int i = 0; i < 100; i++) {
        damage = accumulate_damage_f(damage, 10000.0f, 10000.0f, 1.0f/600.0f);
    }
    CHECK(damage > 0.0f);
    CHECK(damage < 255.0f);
    // Convert to uint8_t for cell storage
    uint8_t cell_damage = damage_to_uint8(damage);
    CHECK(cell_damage > 0);
    CHECK(cell_damage < 255);
}

TEST_CASE("damage is dt-aware: different substep counts produce similar result") {
    // 10 substeps at 1/600s
    float damage_10 = 0.0f;
    for (int i = 0; i < 10; i++)
        damage_10 = accumulate_damage_f(damage_10, 8000.0f, 10000.0f, 1.0f/600.0f);

    // 20 substeps at 1/1200s (same total time)
    float damage_20 = 0.0f;
    for (int i = 0; i < 20; i++)
        damage_20 = accumulate_damage_f(damage_20, 8000.0f, 10000.0f, 1.0f/1200.0f);

    // 5 substeps at 1/300s (same total time)
    float damage_5 = 0.0f;
    for (int i = 0; i < 5; i++)
        damage_5 = accumulate_damage_f(damage_5, 8000.0f, 10000.0f, 1.0f/300.0f);

    {
#ifdef _WIN32
        system("if not exist test_results mkdir test_results");
#else
        system("mkdir -p test_results");
#endif
        FILE* f = fopen("test_results/damage_timestep.csv", "w");
        if (f) {
            fprintf(f, "substeps,damage\n");
            fprintf(f, "5,%.4f\n", damage_5);
            fprintf(f, "10,%.4f\n", damage_10);
            fprintf(f, "20,%.4f\n", damage_20);
            fclose(f);
        }
    }

    // Should be similar (within ~2 damage units due to float rounding)
    CHECK(std::abs(damage_10 - damage_20) < 2.0f);
    CHECK(std::abs(damage_5 - damage_10) < 2.0f);
}

TEST_CASE("uint8_t convenience wrapper works") {
    // Below threshold: no damage
    uint8_t d = accumulate_damage(0, 4000.0f, 10000.0f, 1.0f/600.0f);
    CHECK(d == 0);

    // Large dt at full stress: produces measurable damage
    d = accumulate_damage(0, 10000.0f, 10000.0f, 1.0f);
    CHECK(d > 0);
}

// =============================================================================
// Q5 Kill-Switch: Does damage history materially change later fracture behavior?
// =============================================================================

// Helper: find break force for a block with optional pre-set damage on surface cells
static float find_break_force_damage(uint8_t surface_damage) {
    int cells_per_side = 4;
    float cell_size = 0.05f;
    int grid_dim = cells_per_side + 4;

    SimConfig cfg;
    cfg.cell_size = cell_size;
    cfg.grid_dim = grid_dim;
    cfg.num_substeps = 10;

    int ox = 1, oz = 1;

    struct CellCoord { int x, y, z; };
    std::vector<CellCoord> top_cells;
    int top_y = cells_per_side - 1;
    for (int x = ox; x < ox + cells_per_side; x++)
        for (int z = oz; z < oz + cells_per_side; z++)
            top_cells.push_back({x, top_y, z});

    float force_mag = 1.0f;
    float last_no_break = 0.0f;
    float first_break = -1.0f;

    for (int round = 0; round < 60; round++) {
        Simulation trial;
        trial.init(cfg);
        for (int x = ox; x < ox + cells_per_side; x++)
            for (int y = 0; y < cells_per_side; y++)
                for (int z = oz; z < oz + cells_per_side; z++) {
                    uint8_t dmg = 0;
                    // Apply damage to surface cells (faces exposed to outside)
                    if (surface_damage > 0 &&
                        (x == ox || x == ox + cells_per_side - 1 ||
                         y == 0 || y == cells_per_side - 1 ||
                         z == oz || z == oz + cells_per_side - 1)) {
                        dmg = surface_damage;
                    }
                    trial.grid.set(x, y, z, {MAT_WOOD, dmg, CELL_ACTIVE});
                    // Sync float damage array so simulation step uses pre-set damage
                    uint32_t idx = static_cast<uint32_t>(trial.grid.index(x, y, z));
                    if (idx < trial.cell_damage.size())
                        trial.cell_damage[idx] = static_cast<float>(dmg);
                }
        trial.rebuild_bonds();

        for (auto& c : top_cells)
            trial.apply_force(c.x, c.y, c.z, {0.0f, -force_mag, 0.0f});

        bool broke = false;
        for (int frame = 0; frame < 30; frame++) {
            trial.step(1.0f / 60.0f);
            for (uint32_t b = 0; b < trial.bonds.count; b++) {
                if (trial.bonds.broken[b]) { broke = true; break; }
            }
            for (int e = 0; e < trial.events.count; e++) {
                if (trial.events.events[e].type == EventType::BOND_FRACTURE) {
                    broke = true; break;
                }
            }
            if (broke) break;
            if (!trial.entities.empty()) { broke = true; break; }
        }

        if (broke) {
            first_break = force_mag;
            break;
        } else {
            last_no_break = force_mag;
            force_mag *= 2.0f;
        }
    }

    if (first_break < 0.0f) return -1.0f;
    if (last_no_break <= 0.0f) return first_break;

    float lo = last_no_break, hi = first_break;
    for (int refine = 0; refine < 15; refine++) {
        float mid = (lo + hi) * 0.5f;

        Simulation trial;
        trial.init(cfg);
        for (int x = ox; x < ox + cells_per_side; x++)
            for (int y = 0; y < cells_per_side; y++)
                for (int z = oz; z < oz + cells_per_side; z++) {
                    uint8_t dmg = 0;
                    if (surface_damage > 0 &&
                        (x == ox || x == ox + cells_per_side - 1 ||
                         y == 0 || y == cells_per_side - 1 ||
                         z == oz || z == oz + cells_per_side - 1)) {
                        dmg = surface_damage;
                    }
                    trial.grid.set(x, y, z, {MAT_WOOD, dmg, CELL_ACTIVE});
                    uint32_t idx = static_cast<uint32_t>(trial.grid.index(x, y, z));
                    if (idx < trial.cell_damage.size())
                        trial.cell_damage[idx] = static_cast<float>(dmg);
                }
        trial.rebuild_bonds();

        for (auto& c : top_cells)
            trial.apply_force(c.x, c.y, c.z, {0.0f, -mid, 0.0f});

        bool broke = false;
        for (int frame = 0; frame < 30; frame++) {
            trial.step(1.0f / 60.0f);
            for (uint32_t b = 0; b < trial.bonds.count; b++) {
                if (trial.bonds.broken[b]) { broke = true; break; }
            }
            for (int e = 0; e < trial.events.count; e++) {
                if (trial.events.events[e].type == EventType::BOND_FRACTURE) {
                    broke = true; break;
                }
            }
            if (broke) break;
            if (!trial.entities.empty()) { broke = true; break; }
        }

        if (broke) hi = mid;
        else lo = mid;
    }

    return (lo + hi) * 0.5f;
}

TEST_CASE("cracked block breaks easier than fresh block") {
    // Use WOOD for this test — wood has DIRECTIONAL yield mode with damage accumulation.
    // Stone is BRITTLE (binary break, no damage ramp), so pre-set damage doesn't
    // weaken stone bonds during simulation. This is physically correct:
    // rock doesn't have "weakened but not broken" states.
    float fresh_force = find_break_force_damage(0);     // no damage
    float damaged_force = find_break_force_damage(100);  // surface damage = 100/255 ~ 39%

    // Write artifact for proof ledger
    {
        std::string path = "test_results/damage_feedback.csv";
#ifdef _WIN32
        system("if not exist test_results mkdir test_results");
#else
        system("mkdir -p test_results");
#endif
        FILE* f = fopen(path.c_str(), "w");
        if (f) {
            fprintf(f, "damage_level,break_force\n");
            fprintf(f, "0,%.4f\n", fresh_force);
            fprintf(f, "100,%.4f\n", damaged_force);
            fclose(f);
        }
    }

    MESSAGE("Q5: fresh break force = ", fresh_force, " N/cell");
    MESSAGE("Q5: damaged break force = ", damaged_force, " N/cell");

    REQUIRE(fresh_force > 0.0f);
    REQUIRE(damaged_force > 0.0f);
    CHECK(damaged_force < fresh_force);
}
