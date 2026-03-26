#include <doctest/doctest.h>
#include "mfd/bonds.h"
#include "mfd/voxel_grid.h"
#include "mfd/materials.h"
#include <cmath>

TEST_CASE("single solid cell has no bonds (no solid neighbors)") {
    VoxelGrid grid;
    grid.init(4, 0.05f);
    grid.set(2, 2, 2, {MAT_STONE, 0, 0});
    BondSystem bonds;
    generate_bonds(bonds, grid);
    CHECK(bonds.count == 0);
}

TEST_CASE("two adjacent solid cells produce 1 bond") {
    VoxelGrid grid;
    grid.init(4, 0.05f);
    grid.set(1, 1, 1, {MAT_STONE, 0, 0});
    grid.set(2, 1, 1, {MAT_STONE, 0, 0});
    BondSystem bonds;
    generate_bonds(bonds, grid);
    CHECK(bonds.count == 1);
}

TEST_CASE("2x2x2 block has 12 bonds (3 per interior direction)") {
    VoxelGrid grid;
    grid.init(4, 0.05f);
    for (int x = 1; x <= 2; x++)
        for (int y = 1; y <= 2; y++)
            for (int z = 1; z <= 2; z++)
                grid.set(x, y, z, {MAT_STONE, 0, 0});
    BondSystem bonds;
    generate_bonds(bonds, grid);
    CHECK(bonds.count == 12);
}

TEST_CASE("bond compliance has correct dimensional analysis") {
    // k_bond = stiffness * cell_size -> [Pa * m] = [N/m]
    // alpha = 1/k_bond -> [m/N] = [s^2/kg]
    float cell_size = 0.05f;
    auto stone = get_material(MAT_STONE);
    float k_bond = stone.stiffness * cell_size;
    float alpha = 1.0f / k_bond;
    CHECK(k_bond > 0.0f);
    CHECK(alpha > 0.0f);
    // k_bond for stone: 5e7 * 0.05 = 2.5e6 N/m
    CHECK(k_bond == doctest::Approx(2.5e6f).epsilon(0.01));
}

TEST_CASE("bond yield force has correct units [N]") {
    float cell_size = 0.05f;
    auto stone = get_material(MAT_STONE);
    float yield_force = stone.yield_strength * cell_size * cell_size;
    // 1e7 Pa * 0.05^2 m^2 = 1e7 * 0.0025 = 25000 N
    CHECK(yield_force == doctest::Approx(25000.0f).epsilon(0.01));
}

TEST_CASE("mixed-material bond uses min stiffness") {
    VoxelGrid grid;
    grid.init(4, 0.05f);
    grid.set(1, 1, 1, {MAT_STONE, 0, 0});
    grid.set(2, 1, 1, {MAT_WOOD, 0, 0});
    BondSystem bonds;
    generate_bonds(bonds, grid);
    REQUIRE(bonds.count == 1);
    // Wood stiffness (1.2e7) < stone stiffness (5e7), so bond uses wood
    float expected_compliance = 1.0f / (1.2e7f * 0.05f);
    CHECK(bonds.compliance[0] == doctest::Approx(expected_compliance).epsilon(0.01));
}
