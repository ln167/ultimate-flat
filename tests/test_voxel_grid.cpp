#include <doctest/doctest.h>
#include "mfd/voxel_grid.h"
#include "mfd/materials.h"

TEST_CASE("grid initializes to air") {
    VoxelGrid grid;
    grid.init(8, 0.05f);
    auto cell = grid.get(0, 0, 0);
    CHECK(cell.material_id == MAT_AIR);
    CHECK(cell.damage == 0);
}

TEST_CASE("set and get cell") {
    VoxelGrid grid;
    grid.init(8, 0.05f);
    grid.set(3, 4, 5, {MAT_STONE, 0, 0});
    auto cell = grid.get(3, 4, 5);
    CHECK(cell.material_id == MAT_STONE);
}

TEST_CASE("out of bounds returns air") {
    VoxelGrid grid;
    grid.init(8, 0.05f);
    auto cell = grid.get(100, 0, 0);
    CHECK(cell.material_id == MAT_AIR);
}

TEST_CASE("neighbor count for interior cell") {
    VoxelGrid grid;
    grid.init(8, 0.05f);
    for (int x = 2; x < 5; x++)
        for (int y = 2; y < 5; y++)
            for (int z = 2; z < 5; z++)
                grid.set(x, y, z, {MAT_STONE, 0, 0});
    int count = 0;
    grid.for_each_neighbor(3, 3, 3, [&](int, int, int, const VoxelCell& c) {
        if (is_solid(static_cast<MaterialId>(c.material_id))) count++;
    });
    CHECK(count == 6);
}

TEST_CASE("cell_center position is correct") {
    VoxelGrid grid;
    grid.init(8, 0.05f);
    auto pos = grid.cell_center(2, 3, 4);
    CHECK(pos.x == doctest::Approx(0.125f).epsilon(0.001f));
    CHECK(pos.y == doctest::Approx(0.175f).epsilon(0.001f));
    CHECK(pos.z == doctest::Approx(0.225f).epsilon(0.001f));
}

TEST_CASE("VoxelCell is exactly 4 bytes") {
    CHECK(sizeof(VoxelCell) == 4);
}
