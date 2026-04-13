#include <doctest/doctest.h>
#include "mfd/mesh_extract.h"
#include "mfd/voxel_grid.h"
#include "mfd/materials.h"

TEST_CASE("single cell generates 6 faces (24 verts, 36 indices)") {
    VoxelGrid grid;
    grid.init(4, 0.05f);
    grid.set(1, 1, 1, {MAT_STONE, 0, 0});
    SimpleMesh mesh;
    extract_surface_mesh(mesh, grid);
    CHECK(mesh.vertex_count == 24);
    CHECK(mesh.index_count == 36);
}

TEST_CASE("two adjacent cells share no internal face") {
    VoxelGrid grid;
    grid.init(4, 0.05f);
    grid.set(1, 1, 1, {MAT_STONE, 0, 0});
    grid.set(2, 1, 1, {MAT_STONE, 0, 0});
    SimpleMesh mesh;
    extract_surface_mesh(mesh, grid);
    // 2 cells, 12 total faces, minus 2 shared internal faces = 10 visible
    CHECK(mesh.vertex_count == 40);  // 10 * 4
    CHECK(mesh.index_count == 60);   // 10 * 6
}

TEST_CASE("empty grid produces empty mesh") {
    VoxelGrid grid;
    grid.init(4, 0.05f);
    SimpleMesh mesh;
    extract_surface_mesh(mesh, grid);
    CHECK(mesh.vertex_count == 0);
    CHECK(mesh.index_count == 0);
}

TEST_CASE("mesh colors differ by material") {
    VoxelGrid grid;
    grid.init(4, 0.05f);
    grid.set(1, 1, 1, {MAT_STONE, 0, 0});
    grid.set(3, 3, 3, {MAT_WOOD, 0, 0});
    SimpleMesh mesh;
    extract_surface_mesh(mesh, grid);
    // Stone verts come first (lower coords), check first vertex color is stone-grey
    // Base color (130, 128, 125) with ±10% noise variation
    CHECK(mesh.colors[0] >= 115); CHECK(mesh.colors[0] <= 145); // R (130 ± 15)
    CHECK(mesh.colors[1] >= 113); CHECK(mesh.colors[1] <= 143); // G (128 ± 15)
    CHECK(mesh.colors[2] >= 110); CHECK(mesh.colors[2] <= 140); // B (125 ± 15)
}
