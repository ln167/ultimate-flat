#include "mfd/voxel_grid.h"

void VoxelGrid::init(int size, float cs) {
    dim = size;
    cell_size = cs;
    cells.resize(size * size * size, {MAT_AIR, 0, 0});
}

bool VoxelGrid::in_bounds(int x, int y, int z) const {
    return x >= 0 && x < dim && y >= 0 && y < dim && z >= 0 && z < dim;
}

VoxelCell VoxelGrid::get(int x, int y, int z) const {
    if (!in_bounds(x, y, z)) return air_cell;
    return cells[index(x, y, z)];
}

VoxelCell& VoxelGrid::get_mut(int x, int y, int z) {
    return cells[index(x, y, z)];
}

void VoxelGrid::set(int x, int y, int z, VoxelCell cell) {
    if (!in_bounds(x, y, z)) return;
    cells[index(x, y, z)] = cell;
}

Vec3 VoxelGrid::cell_center(int x, int y, int z) const {
    float half = cell_size * 0.5f;
    return {x * cell_size + half, y * cell_size + half, z * cell_size + half};
}
