#pragma once
#include "game_math.h"
#include <cstdint>
#include <vector>

struct InteractionZone;

// SoA bond storage — one bond per neighbor pair, stored once (+x, +y, +z direction)
// Each interior cell participates in 6 bonds but only 3 are stored with it as cell_a
struct BondSystem {
    std::vector<float>    compliance;     // alpha = 1/k_bond [s^2/kg] (from material)
    std::vector<float>    force;          // |lambda|/dt^2 [N] — recovered constraint force
    std::vector<float>    lambda;         // accumulated Lagrange multiplier [kg*m]
    std::vector<float>    rest_distance;  // equilibrium distance [m] (= cell_size for axis neighbors)
    std::vector<float>    yield_force;    // fracture threshold [N]
    std::vector<uint8_t>  broken;         // 0 = intact, 1 = broken
    std::vector<uint32_t> cell_a;         // linear index of first cell
    std::vector<uint32_t> cell_b;         // linear index of second cell
    uint32_t color_offsets[7] = {};       // Boundaries for 6 color groups. color_offsets[i]..color_offsets[i+1] is color i.
    uint32_t count = 0;

    // Topology version: incremented on any structural change (rebuild, fracture, zone change).
    // Warmstart checks this to invalidate cached lambdas when topology changes.
    uint32_t topology_version = 0;

    void clear();
    void reserve(uint32_t n);

    // Invalidate all lambdas (zero them) and bump topology version.
    // Called by rebuild_bonds, activate_zone, expand_zone, and damage propagation.
    void invalidate_lambdas();
};

// Forward declarations
class VoxelGrid;

// Generate bonds from grid: for each solid cell, create bonds to +x, +y, +z solid neighbors.
// If zone is non-null, only bonds where at least one endpoint is inside the zone are created.
// This keeps the bond count proportional to the zone volume, not the full grid.
void generate_bonds(BondSystem& bonds, const VoxelGrid& grid,
                    const InteractionZone* zone = nullptr);

// Derive bond compliance from two materials and cell size
// k_bond = min(stiffness_a, stiffness_b) * cell_size [N/m]
// compliance = 1 / k_bond [s^2/kg]
float derive_compliance(uint8_t mat_a, uint8_t mat_b, float cell_size);

// Derive bond yield force from two materials, cell size, and bond axis direction.
// F_yield = sqrt(2 * G0 * E * cell_size^3) * anisotropy_scale [N]
// bond_axis: unit vector along the bond (e.g., {1,0,0} for x-axis bond)
// Anisotropic materials have weaker bonds perpendicular to grain direction.
float derive_yield(uint8_t mat_a, uint8_t mat_b, float cell_size, Vec3 bond_axis = {0,0,0});
