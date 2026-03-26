#include <doctest/doctest.h>
#include "mfd/connectivity.h"
#include "mfd/bonds.h"
#include "mfd/voxel_grid.h"
#include "mfd/materials.h"
#include <cstdio>

static void ensure_test_results_dir() {
#ifdef _WIN32
    system("if not exist test_results mkdir test_results");
#else
    system("mkdir -p test_results");
#endif
}

TEST_CASE("fully connected block returns one region") {
    VoxelGrid grid;
    grid.init(8, 0.05f);
    for (int x = 2; x < 6; x++)
        for (int y = 0; y < 4; y++)
            for (int z = 2; z < 6; z++)
                grid.set(x, y, z, {MAT_STONE, 0, 0});
    BondSystem bonds;
    generate_bonds(bonds, grid);
    auto regions = find_regions(grid, bonds);
    CHECK(regions.size() == 1);
    CHECK(regions[0].is_grounded == true); // touches y=0
    CHECK(regions[0].cell_count == 64);    // 4*4*4
}

TEST_CASE("two blocks separated by air returns two regions") {
    VoxelGrid grid;
    grid.init(8, 0.05f);
    // Block A at y=0
    for (int x = 0; x < 2; x++)
        for (int y = 0; y < 2; y++)
            for (int z = 0; z < 2; z++)
                grid.set(x, y, z, {MAT_STONE, 0, 0});
    // Block B floating at y=4
    for (int x = 4; x < 6; x++)
        for (int y = 4; y < 6; y++)
            for (int z = 4; z < 6; z++)
                grid.set(x, y, z, {MAT_STONE, 0, 0});
    BondSystem bonds;
    generate_bonds(bonds, grid);
    auto regions = find_regions(grid, bonds);
    CHECK(regions.size() == 2);
}

TEST_CASE("breaking a bond can split one region into two") {
    VoxelGrid grid;
    grid.init(8, 0.05f);
    // 4x1x1 bar of stone along x-axis
    for (int x = 0; x < 4; x++)
        grid.set(x, 0, 0, {MAT_STONE, 0, 0});
    BondSystem bonds;
    generate_bonds(bonds, grid);
    // Should be 3 bonds: (0,1), (1,2), (2,3)
    REQUIRE(bonds.count == 3);

    // Before breaking: 1 region
    auto regions_before = find_regions(grid, bonds);
    CHECK(regions_before.size() == 1);

    // Break bond between cell 1 and cell 2
    bonds.broken[1] = 1;

    // After breaking: 2 regions
    auto regions_after = find_regions(grid, bonds);

    ensure_test_results_dir();
    FILE* f = fopen("test_results/connectivity_split.json", "w");
    if (f) {
        fprintf(f, "{\n");
        fprintf(f, "  \"regions_before\": %d,\n", (int)regions_before.size());
        fprintf(f, "  \"regions_after\": %d,\n", (int)regions_after.size());
        fprintf(f, "  \"bond_broken_index\": 1\n");
        fprintf(f, "}\n");
        fclose(f);
    }

    CHECK(regions_after.size() == 2);
}

TEST_CASE("grounded region touches y=0") {
    VoxelGrid grid;
    grid.init(8, 0.05f);
    // Block on ground
    grid.set(1, 0, 1, {MAT_STONE, 0, 0});
    grid.set(1, 1, 1, {MAT_STONE, 0, 0});
    BondSystem bonds;
    generate_bonds(bonds, grid);
    auto regions = find_regions(grid, bonds);
    REQUIRE(regions.size() == 1);
    CHECK(regions[0].is_grounded == true);
}

TEST_CASE("floating region is not grounded") {
    VoxelGrid grid;
    grid.init(8, 0.05f);
    grid.set(3, 3, 3, {MAT_STONE, 0, 0});
    grid.set(3, 4, 3, {MAT_STONE, 0, 0});
    BondSystem bonds;
    generate_bonds(bonds, grid);
    auto regions = find_regions(grid, bonds);
    REQUIRE(regions.size() == 1);
    CHECK(regions[0].is_grounded == false);
}

TEST_CASE("region tracks primary material") {
    VoxelGrid grid;
    grid.init(8, 0.05f);
    // 3 stone + 1 wood
    grid.set(0, 0, 0, {MAT_STONE, 0, 0});
    grid.set(1, 0, 0, {MAT_STONE, 0, 0});
    grid.set(2, 0, 0, {MAT_STONE, 0, 0});
    grid.set(3, 0, 0, {MAT_WOOD, 0, 0});
    BondSystem bonds;
    generate_bonds(bonds, grid);
    auto regions = find_regions(grid, bonds);
    REQUIRE(regions.size() == 1);
    CHECK(regions[0].primary_material == MAT_STONE);
}
