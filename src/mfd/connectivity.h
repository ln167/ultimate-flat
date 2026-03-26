#pragma once
#include "mfd/materials.h"
#include <cstdint>
#include <vector>
#include <tuple>

// Forward declarations
class VoxelGrid;
struct BondSystem;

struct Region {
    std::vector<std::tuple<int,int,int>> cells; // (x,y,z) coords
    uint32_t cell_count = 0;
    bool is_grounded = false;  // any cell touches y=0
    MaterialId primary_material = MAT_AIR; // most common solid material
};

// Find all connected regions in the grid using bond connectivity (intact bonds only).
// Prototype shortcut: "grounded" = any cell in region has y==0.
// Future: grounded = connected to a designated terrain anchor region.
std::vector<Region> find_regions(const VoxelGrid& grid, const BondSystem& bonds);

// Find only detached (non-grounded) regions -- convenience wrapper
std::vector<Region> find_detached_regions(const VoxelGrid& grid, const BondSystem& bonds);
