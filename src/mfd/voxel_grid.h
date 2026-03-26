#pragma once
#include "mfd/materials.h"
#include "game_math.h"
#include <vector>

enum CellFlags : uint16_t {
    CELL_ACTIVE  = 1 << 0,
    CELL_SURFACE = 1 << 1,
    CELL_GROUND  = 1 << 2,
    CELL_DIRTY   = 1 << 3,
};

struct VoxelCell {
    uint8_t  material_id = MAT_AIR;
    uint8_t  damage      = 0;
    uint16_t flags       = 0;
};
static_assert(sizeof(VoxelCell) == 4, "VoxelCell must be 4 bytes");

class VoxelGrid {
public:
    void init(int size, float cell_size);
    VoxelCell  get(int x, int y, int z) const;
    VoxelCell& get_mut(int x, int y, int z);
    void       set(int x, int y, int z, VoxelCell cell);
    Vec3 cell_center(int x, int y, int z) const;
    bool in_bounds(int x, int y, int z) const;

    template<typename F>
    void for_each_neighbor(int x, int y, int z, F&& fn) const {
        static constexpr int dx[] = {-1,1,0,0,0,0};
        static constexpr int dy[] = {0,0,-1,1,0,0};
        static constexpr int dz[] = {0,0,0,0,-1,1};
        for (int i = 0; i < 6; i++) {
            int nx = x+dx[i], ny = y+dy[i], nz = z+dz[i];
            if (in_bounds(nx, ny, nz))
                fn(nx, ny, nz, cells[nx + ny*dim + nz*dim*dim]);
        }
    }

    int index(int x, int y, int z) const { return x + y * dim + z * dim * dim; }

    int dim = 0;
    float cell_size = 0.05f;
    std::vector<VoxelCell> cells;
    VoxelCell air_cell = {MAT_AIR, 0, 0};
};
