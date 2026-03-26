#pragma once
#include "game_math.h"
#include <cstdint>

enum MaterialId : uint8_t {
    MAT_AIR       = 0,
    MAT_STONE     = 1,  // generic isotropic stone (granite-like)
    MAT_WOOD      = 2,  // fibrous, splits along Z grain
    MAT_SOIL      = 3,  // soft, isotropic
    MAT_WATER     = 4,
    MAT_SHALE     = 5,  // layered horizontally, breaks along layers
    MAT_SANDSTONE = 6,  // weakly layered, crumbly
    MAT_COUNT     = 7
};

struct MaterialDef {
    float density;         // kg/m^3
    float stiffness;       // Pa (Young's modulus E)
    float yield_strength;  // Pa (kept for reference / non-bond uses like rigid body yield)
    float fracture_energy; // J/m^2 (G0) — resolution-invariant fracture toughness
    float friction;        // 0-1
    float damping;         // viscosity
    Vec3  grain_direction; // {0,0,0} = isotropic. {0,1,0} = horizontal layers (shale). {0,0,1} = Z-axis grain (wood).
    float anisotropy_ratio;// 1.0 = isotropic. 0.3 = cross-grain bonds are 30% as strong.
};

// G0 = yield_strength^2 * 0.05 / (2 * stiffness) for each solid material.
// At cell_size=0.05m, derive_yield produces IDENTICAL values to the old formula.
// grain_direction: {0,0,0} = isotropic. anisotropy_ratio: 1.0 = isotropic.
inline constexpr MaterialDef MATERIAL_TABLE[MAT_COUNT] = {
    // density  stiffness  yield_str  G0        fric  damp  grain_dir        aniso
    {  0.0f,    0.0f,      0.0f,      0.0f,     0.0f, 0.0f, {0,0,0},        1.0f},  // AIR
    {2500.0f,   5e7f,      1e7f,      50000.f,  0.7f, 0.1f, {0,0,0},        1.0f},  // STONE (isotropic granite)
    { 600.0f,   1.2e7f,    5e6f,      52083.f,  0.5f, 0.2f, {0,0,1},        0.15f}, // WOOD (grain along Z, splits along grain)
    {1500.0f,   5e4f,      1e5f,      5000.0f,  0.6f, 0.5f, {0,0,0},        1.0f},  // SOIL (isotropic, soft)
    {1000.0f,   0.0f,      0.0f,      0.0f,     0.0f, 1.0f, {0,0,0},        1.0f},  // WATER
    {2400.0f,   3e7f,      5e6f,      20000.f,  0.5f, 0.3f, {0,1,0},        0.25f}, // SHALE (horizontal layers, breaks along them)
    {2200.0f,   2e7f,      3e6f,      15000.f,  0.6f, 0.4f, {0,1,0},        0.6f},  // SANDSTONE (weakly layered)
};

inline const MaterialDef& get_material(MaterialId id) {
    return MATERIAL_TABLE[id];
}

inline bool is_solid(MaterialId id) {
    return id != MAT_AIR && id != MAT_WATER;
}
