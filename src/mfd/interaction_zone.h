#pragma once
#include <algorithm>

// Axis-aligned box in grid coordinates defining the physics-active region.
// Cells inside the zone get dynamic physics (inv_mass > 0, bonds, connectivity).
// Cells outside act as static anchors (inv_mass = 0).
struct InteractionZone {
    int min_x, min_y, min_z; // inclusive
    int max_x, max_y, max_z; // inclusive

    bool contains(int x, int y, int z) const {
        return x >= min_x && x <= max_x &&
               y >= min_y && y <= max_y &&
               z >= min_z && z <= max_z;
    }

    // Create a zone centered on (cx, cy, cz) with given radius, clamped to [0, grid_dim).
    static InteractionZone from_center(int cx, int cy, int cz, int radius, int grid_dim) {
        return {
            std::max(0, cx - radius),
            std::max(0, cy - radius),
            std::max(0, cz - radius),
            std::min(grid_dim - 1, cx + radius),
            std::min(grid_dim - 1, cy + radius),
            std::min(grid_dim - 1, cz + radius),
        };
    }
};
