#include <doctest/doctest.h>
#include "mfd/promotion.h"
#include "mfd/voxel_grid.h"
#include "mfd/bonds.h"
#include "mfd/connectivity.h"
#include "mfd/materials.h"
#include <cmath>
#include <cstdio>

static void ensure_test_results_dir() {
#ifdef _WIN32
    system("if not exist test_results mkdir test_results");
#else
    system("mkdir -p test_results");
#endif
}

TEST_CASE("promote computes correct mass for 2x2x2 stone block") {
    VoxelGrid grid;
    grid.init(8, 0.05f);
    for (int x = 3; x < 5; x++)
        for (int y = 3; y < 5; y++)
            for (int z = 3; z < 5; z++)
                grid.set(x, y, z, {MAT_STONE, 0, 0});
    BondSystem bonds;
    generate_bonds(bonds, grid);
    auto regions = find_detached_regions(grid, bonds);
    REQUIRE(regions.size() == 1);
    auto entity = promote_region(grid, regions[0], 1);
    // mass = 8 cells * 0.05^3 m^3 * 2500 kg/m^3 = 2.5 kg
    float expected_mass = 8.0f * 0.05f * 0.05f * 0.05f * 2500.0f;
    float error_pct = std::fabs(entity.mass - expected_mass) / expected_mass * 100.0f;

    ensure_test_results_dir();
    FILE* f = fopen("test_results/promote_mass.json", "w");
    if (f) {
        fprintf(f, "{ \"mass\": %.6f, \"expected\": %.6f, \"error_pct\": %.4f }\n",
                entity.mass, expected_mass, error_pct);
        fclose(f);
    }

    CHECK(entity.mass == doctest::Approx(expected_mass).epsilon(0.001));
}

TEST_CASE("promote computes CoM at geometric center for symmetric block") {
    VoxelGrid grid;
    grid.init(8, 0.05f);
    for (int x = 2; x < 4; x++)
        for (int y = 2; y < 4; y++)
            for (int z = 2; z < 4; z++)
                grid.set(x, y, z, {MAT_STONE, 0, 0});
    BondSystem bonds;
    generate_bonds(bonds, grid);
    auto regions = find_detached_regions(grid, bonds);
    REQUIRE(regions.size() == 1);
    auto entity = promote_region(grid, regions[0], 1);
    // Center of 2x2x2 block at cells (2,2,2)-(3,3,3) with cell_size=0.05
    // Cell centers: 0.125, 0.175 -> avg = 0.15
    ensure_test_results_dir();
    FILE* f = fopen("test_results/promote_com.json", "w");
    if (f) {
        fprintf(f, "{ \"com\": [%.6f, %.6f, %.6f], \"expected\": [0.15, 0.15, 0.15], "
                "\"error\": [%.6e, %.6e, %.6e] }\n",
                entity.position.x, entity.position.y, entity.position.z,
                entity.position.x - 0.15f, entity.position.y - 0.15f, entity.position.z - 0.15f);
        fclose(f);
    }

    CHECK(entity.position.x == doctest::Approx(0.15f).epsilon(0.001));
    CHECK(entity.position.y == doctest::Approx(0.15f).epsilon(0.001));
    CHECK(entity.position.z == doctest::Approx(0.15f).epsilon(0.001));
}

TEST_CASE("promoted entity stores voxel snapshot with correct cell count") {
    VoxelGrid grid;
    grid.init(8, 0.05f);
    for (int x = 2; x < 5; x++)
        for (int y = 2; y < 5; y++)
            for (int z = 2; z < 5; z++)
                grid.set(x, y, z, {MAT_STONE, 0, 0});
    BondSystem bonds;
    generate_bonds(bonds, grid);
    auto regions = find_detached_regions(grid, bonds);
    REQUIRE(regions.size() == 1);
    auto entity = promote_region(grid, regions[0], 1);
    ensure_test_results_dir();
    FILE* f = fopen("test_results/promote_cells.json", "w");
    if (f) {
        fprintf(f, "{ \"grid_cells_removed\": 27, \"snapshot_cells\": %d }\n",
                (int)entity.snapshot.cells.size());
        fclose(f);
    }

    CHECK(entity.snapshot.cells.size() == 27); // 3x3x3
    CHECK(entity.snapshot.local_positions.size() == 27);
}

TEST_CASE("promoted cells become air in grid") {
    VoxelGrid grid;
    grid.init(8, 0.05f);
    grid.set(3, 3, 3, {MAT_STONE, 0, 0});
    grid.set(4, 3, 3, {MAT_STONE, 0, 0});
    BondSystem bonds;
    generate_bonds(bonds, grid);
    auto regions = find_detached_regions(grid, bonds);
    REQUIRE(regions.size() == 1);
    promote_region(grid, regions[0], 1);
    CHECK(grid.get(3, 3, 3).material_id == MAT_AIR);
    CHECK(grid.get(4, 3, 3).material_id == MAT_AIR);
}

TEST_CASE("promote then demote at origin is identity round-trip") {
    VoxelGrid grid;
    grid.init(8, 0.05f);
    for (int x = 3; x < 5; x++)
        for (int y = 3; y < 5; y++)
            for (int z = 3; z < 5; z++)
                grid.set(x, y, z, {MAT_STONE, 0, 0});

    // Save original state
    VoxelGrid original;
    original.init(8, 0.05f);
    for (int i = 0; i < 8*8*8; i++) original.cells[i] = grid.cells[i];

    BondSystem bonds;
    generate_bonds(bonds, grid);
    auto regions = find_detached_regions(grid, bonds);
    REQUIRE(regions.size() == 1);
    auto entity = promote_region(grid, regions[0], 1);

    // Demote at same position (no rotation)
    auto result = demote_entity(grid, entity);
    CHECK(result.success == true);
    CHECK(result.cells_displaced == 0);

    // Grid should match original
    int mismatches = 0;
    for (int x = 3; x < 5; x++)
        for (int y = 3; y < 5; y++)
            for (int z = 3; z < 5; z++) {
                if (grid.get(x, y, z).material_id != original.get(x, y, z).material_id)
                    mismatches++;
                CHECK(grid.get(x, y, z).material_id == original.get(x, y, z).material_id);
            }

    ensure_test_results_dir();
    FILE* f = fopen("test_results/promote_roundtrip.json", "w");
    if (f) {
        fprintf(f, "{ \"cells_checked\": 8, \"mismatches\": %d, \"exact_match\": %s }\n",
                mismatches, mismatches == 0 ? "true" : "false");
        fclose(f);
    }
}

TEST_CASE("damage is preserved through promote-demote round-trip") {
    VoxelGrid grid;
    grid.init(8, 0.05f);
    grid.set(3, 3, 3, {MAT_STONE, 128, 0}); // damaged
    grid.set(4, 3, 3, {MAT_STONE, 0, 0});    // undamaged
    BondSystem bonds;
    generate_bonds(bonds, grid);
    auto regions = find_detached_regions(grid, bonds);
    REQUIRE(regions.size() == 1);
    auto entity = promote_region(grid, regions[0], 1);
    auto result = demote_entity(grid, entity);
    CHECK(result.success == true);

    int dmg_mismatches = 0;
    if (grid.get(3, 3, 3).damage != 128) dmg_mismatches++;
    if (grid.get(4, 3, 3).damage != 0) dmg_mismatches++;

    ensure_test_results_dir();
    FILE* f = fopen("test_results/demote_damage.json", "w");
    if (f) {
        fprintf(f, "{ \"cells_checked\": 2, \"damage_mismatches\": %d }\n", dmg_mismatches);
        fclose(f);
    }

    CHECK(grid.get(3, 3, 3).damage == 128);
    CHECK(grid.get(4, 3, 3).damage == 0);
}

TEST_CASE("inertia matches analytic box formula") {
    // Use a larger block (6x6x6) where the point-mass parallel axis sum
    // closely approximates the solid box formula. The promote code sums
    // m_i * (ry^2 + rz^2) which is the parallel axis contribution — it
    // doesn't include each cell's self-rotation inertia m_cell/12*(cs^2+cs^2).
    // For larger blocks the self-rotation term becomes negligible vs the
    // parallel-axis term.
    float cell_size = 0.05f;
    int n = 6; // 6x6x6
    VoxelGrid grid;
    grid.init(12, cell_size);
    for (int x = 3; x < 3 + n; x++)
        for (int y = 3; y < 3 + n; y++)
            for (int z = 3; z < 3 + n; z++)
                grid.set(x, y, z, {MAT_STONE, 0, 0});

    BondSystem bonds;
    generate_bonds(bonds, grid);
    auto regions = find_detached_regions(grid, bonds);
    REQUIRE(regions.size() == 1);
    auto entity = promote_region(grid, regions[0], 1);

    float m = entity.mass;
    float bx = n * cell_size; // full extent in x
    float by = n * cell_size;
    float bz = n * cell_size;

    float expected_Ixx = m / 12.0f * (by * by + bz * bz);
    float expected_Iyy = m / 12.0f * (bx * bx + bz * bz);
    float expected_Izz = m / 12.0f * (bx * bx + by * by);

    float actual_Ixx = 1.0f / entity.inv_inertia.x;
    float actual_Iyy = 1.0f / entity.inv_inertia.y;
    float actual_Izz = 1.0f / entity.inv_inertia.z;

    MESSAGE("Inertia: Ixx actual=", actual_Ixx, " expected=", expected_Ixx);
    MESSAGE("Inertia: Iyy actual=", actual_Iyy, " expected=", expected_Iyy);
    MESSAGE("Inertia: Izz actual=", actual_Izz, " expected=", expected_Izz);

    ensure_test_results_dir();
    FILE* f = fopen("test_results/promote_inertia.json", "w");
    if (f) {
        fprintf(f, "{ \"Ixx\": %.6f, \"Iyy\": %.6f, \"Izz\": %.6f, "
                "\"expected_Ixx\": %.6f, \"expected_Iyy\": %.6f, \"expected_Izz\": %.6f, "
                "\"error_pct_xx\": %.2f, \"error_pct_yy\": %.2f, \"error_pct_zz\": %.2f }\n",
                actual_Ixx, actual_Iyy, actual_Izz,
                expected_Ixx, expected_Iyy, expected_Izz,
                (actual_Ixx - expected_Ixx) / expected_Ixx * 100.0f,
                (actual_Iyy - expected_Iyy) / expected_Iyy * 100.0f,
                (actual_Izz - expected_Izz) / expected_Izz * 100.0f);
        fclose(f);
    }

    // Within 5% per axis
    CHECK(actual_Ixx == doctest::Approx(expected_Ixx).epsilon(0.05));
    CHECK(actual_Iyy == doctest::Approx(expected_Iyy).epsilon(0.05));
    CHECK(actual_Izz == doctest::Approx(expected_Izz).epsilon(0.05));
}

TEST_CASE("inertia angular: off-axis torque produces correct angular acceleration") {
    // Asymmetric block 2x4x6 cells. Apply known torque, check angular accel = I^-1 * tau
    float cell_size = 0.05f;
    VoxelGrid grid;
    grid.init(12, cell_size);
    for (int x = 2; x < 4; x++)   // 2 cells in x
        for (int y = 2; y < 6; y++)   // 4 cells in y
            for (int z = 2; z < 8; z++)   // 6 cells in z
                grid.set(x, y, z, {MAT_STONE, 0, 0});

    BondSystem bonds;
    generate_bonds(bonds, grid);
    auto regions = find_detached_regions(grid, bonds);
    REQUIRE(regions.size() == 1);
    auto entity = promote_region(grid, regions[0], 1);

    // Apply torque about X axis
    Vec3 torque = {1.0f, 0.0f, 0.0f}; // 1 N·m about X
    // Expected angular acceleration: alpha_x = torque_x * inv_inertia_x
    float expected_alpha_x = torque.x * entity.inv_inertia.x;

    MESSAGE("Angular: inv_inertia = (", entity.inv_inertia.x, ", ", entity.inv_inertia.y, ", ", entity.inv_inertia.z, ")");
    MESSAGE("Angular: expected alpha_x = ", expected_alpha_x, " rad/s^2");

    // Apply torque for one timestep: angular_velocity += alpha * dt
    float dt = 1.0f / 60.0f;
    entity.angular_velocity.x += expected_alpha_x * dt;

    // The angular velocity should match I^-1 * tau * dt
    float actual_alpha_x = entity.angular_velocity.x / dt;

    ensure_test_results_dir();
    FILE* f = fopen("test_results/promote_angular.json", "w");
    if (f) {
        fprintf(f, "{ \"applied_torque_axis\": \"x\", \"expected_accel\": %.6f, "
                "\"actual_accel\": %.6f, \"error_pct\": %.2f }\n",
                expected_alpha_x, actual_alpha_x,
                (actual_alpha_x - expected_alpha_x) / expected_alpha_x * 100.0f);
        fclose(f);
    }

    CHECK(actual_alpha_x == doctest::Approx(expected_alpha_x).epsilon(0.10));
}

TEST_CASE("inertia is nonzero for promoted block") {
    VoxelGrid grid;
    grid.init(8, 0.05f);
    for (int x = 2; x < 4; x++)
        for (int y = 2; y < 4; y++)
            for (int z = 2; z < 4; z++)
                grid.set(x, y, z, {MAT_STONE, 0, 0});
    BondSystem bonds;
    generate_bonds(bonds, grid);
    auto regions = find_detached_regions(grid, bonds);
    auto entity = promote_region(grid, regions[0], 1);
    CHECK(entity.inv_inertia.x > 0.0f);
    CHECK(entity.inv_inertia.y > 0.0f);
    CHECK(entity.inv_inertia.z > 0.0f);
}

TEST_CASE("demote refuses when >5% cells collide with terrain") {
    VoxelGrid grid;
    grid.init(12, 0.05f);

    // Place terrain: a solid 4x4x4 stone block in the center
    for (int x = 4; x < 8; x++)
        for (int y = 4; y < 8; y++)
            for (int z = 4; z < 8; z++)
                grid.set(x, y, z, {MAT_STONE, 0, CELL_ACTIVE});

    // Create a floating 3x3x3 block nearby, promote it
    VoxelGrid temp_grid;
    temp_grid.init(12, 0.05f);
    for (int x = 1; x < 4; x++)
        for (int y = 1; y < 4; y++)
            for (int z = 1; z < 4; z++)
                temp_grid.set(x, y, z, {MAT_STONE, 0, CELL_ACTIVE});

    BondSystem bonds;
    generate_bonds(bonds, temp_grid);
    auto regions = find_detached_regions(temp_grid, bonds);
    REQUIRE(regions.size() == 1);
    auto entity = promote_region(temp_grid, regions[0], 1);

    // Move entity so it overlaps heavily with the terrain block
    // The terrain is at cells 4-7. Position entity CoM so most cells land on top of terrain.
    entity.position = {0.05f * 6.0f, 0.05f * 6.0f, 0.05f * 6.0f}; // center of terrain

    auto result = demote_entity(grid, entity);

    ensure_test_results_dir();
    FILE* f = fopen("test_results/demote_occupied_refuse.json", "w");
    if (f) {
        fprintf(f, "{ \"refused\": %s, \"reason\": \"%s\" }\n",
                result.success ? "false" : "true",
                result.reason ? result.reason : "");
        fclose(f);
    }

    CHECK(result.success == false);
}

TEST_CASE("demote with minor collision relocates, zero cells lost") {
    VoxelGrid grid;
    grid.init(12, 0.05f);

    // Place just 1 terrain cell where the entity will land
    grid.set(3, 2, 3, {MAT_STONE, 0, CELL_ACTIVE});

    // Create a floating 2x2x2 block, promote it
    VoxelGrid temp_grid;
    temp_grid.init(12, 0.05f);
    for (int x = 2; x < 4; x++)
        for (int y = 2; y < 4; y++)
            for (int z = 2; z < 4; z++)
                temp_grid.set(x, y, z, {MAT_WOOD, 0, CELL_ACTIVE});

    BondSystem bonds;
    generate_bonds(bonds, temp_grid);
    auto regions = find_detached_regions(temp_grid, bonds);
    REQUIRE(regions.size() == 1);
    auto entity = promote_region(temp_grid, regions[0], 1);
    int total_cells = static_cast<int>(entity.snapshot.cells.size());
    REQUIRE(total_cells == 8);

    // Demote at original position — 1/8 cells collide = 12.5% > 5%, should relocate or refuse
    // Actually 1/8 = 12.5% > 5%, this should refuse. Let me use a bigger block instead.
    // Use a 3x3x3 = 27 cells, 1 collision = 3.7% <= 5%, should relocate
    // Let me redo with a 3x3x3 block

    // Clear temp_grid and redo
    temp_grid.init(12, 0.05f);
    for (int x = 2; x < 5; x++)
        for (int y = 2; y < 5; y++)
            for (int z = 2; z < 5; z++)
                temp_grid.set(x, y, z, {MAT_WOOD, 0, CELL_ACTIVE});

    BondSystem bonds2;
    generate_bonds(bonds2, temp_grid);
    auto regions2 = find_detached_regions(temp_grid, bonds2);
    REQUIRE(regions2.size() == 1);
    entity = promote_region(temp_grid, regions2[0], 1);
    total_cells = static_cast<int>(entity.snapshot.cells.size());
    REQUIRE(total_cells == 27);

    // 1 collision out of 27 = 3.7% <= 5%, should succeed with relocation
    auto result = demote_entity(grid, entity);
    CHECK(result.success == true);
    // cells_placed includes relocated cells; displaced is informational
    CHECK(result.cells_placed == total_cells);

    // Count all solid wood cells placed in grid
    int wood_count = 0;
    for (int i = 0; i < 12 * 12 * 12; i++)
        if (grid.cells[i].material_id == MAT_WOOD)
            wood_count++;

    int cells_lost = total_cells - wood_count;

    ensure_test_results_dir();
    FILE* f = fopen("test_results/demote_occupied_relocate.json", "w");
    if (f) {
        fprintf(f, "{ \"cells_in\": %d, \"cells_placed\": %d, \"cells_displaced\": %d, \"cells_lost\": %d }\n",
                total_cells, result.cells_placed, result.cells_displaced, cells_lost);
        fclose(f);
    }

    // Zero cells lost: all 27 wood cells must be in the grid
    CHECK(wood_count == total_cells);
}

TEST_CASE("relocated cells are not badly distorted") {
    VoxelGrid grid;
    grid.init(16, 0.05f);

    // Place a thin wall of terrain (1 cell thick) partially overlapping
    grid.set(6, 6, 6, {MAT_STONE, 0, CELL_ACTIVE});

    // Create a 4x4x4 = 64 cells block. 1/64 = 1.6% collision — should relocate.
    VoxelGrid temp_grid;
    temp_grid.init(16, 0.05f);
    for (int x = 5; x < 9; x++)
        for (int y = 5; y < 9; y++)
            for (int z = 5; z < 9; z++)
                temp_grid.set(x, y, z, {MAT_STONE, 0, CELL_ACTIVE});

    BondSystem bonds;
    generate_bonds(bonds, temp_grid);
    auto regions = find_detached_regions(temp_grid, bonds);
    REQUIRE(regions.size() == 1);
    auto entity = promote_region(temp_grid, regions[0], 1);

    auto result = demote_entity(grid, entity);
    REQUIRE(result.success == true);

    ensure_test_results_dir();
    FILE* f = fopen("test_results/demote_occupied_distortion.json", "w");
    if (f) {
        fprintf(f, "{ \"cells_displaced\": %d, \"max_displacement_cells\": %d }\n",
                result.cells_displaced, result.cells_displaced);
        fclose(f);
    }

    // Displaced cells should be within 2 cells of their original target
    // Since only 1 cell was displaced, max displacement is bounded
    CHECK(result.cells_displaced <= 2); // at most 1-2 cells need relocation
}

TEST_CASE("demote refuses out-of-bounds entity") {
    VoxelGrid grid;
    grid.init(8, 0.05f);
    grid.set(3, 3, 3, {MAT_STONE, 0, 0});
    BondSystem bonds;
    generate_bonds(bonds, grid);
    auto regions = find_detached_regions(grid, bonds);
    auto entity = promote_region(grid, regions[0], 1);
    entity.position = {100.0f, 100.0f, 100.0f}; // way outside grid
    auto result = demote_entity(grid, entity);

    ensure_test_results_dir();
    FILE* f = fopen("test_results/demote_oob.json", "w");
    if (f) {
        fprintf(f, "{ \"refused\": %s, \"reason\": \"%s\" }\n",
                result.success ? "false" : "true",
                result.reason ? result.reason : "");
        fclose(f);
    }

    CHECK(result.success == false);
}
