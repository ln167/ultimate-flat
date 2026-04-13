#pragma once
#include "game_math.h"
#include <cstdint>

// How a material responds when force exceeds yield.
// Determines post-solve bond behavior, NOT the solver itself.
enum class YieldMode : uint8_t {
    BRITTLE,      // rock, glass, ice: force > yield -> instant break, no damage ramp
    DIRECTIONAL,  // wood: damage accumulates, direction-dependent (grain)
    PLASTIC,      // clay, mud: rest distance changes, material flows (NOT IMPLEMENTED — skips fracture eval)
    DUCTILE,      // metal: elastic -> plastic -> fracture at ultimate strength
};

enum MaterialId : uint8_t {
    MAT_AIR       = 0,
    MAT_STONE     = 1,  // generic isotropic stone (granite-like)
    MAT_WOOD      = 2,  // fibrous, splits along Z grain
    MAT_SOIL      = 3,  // soft, isotropic
    MAT_WATER     = 4,
    MAT_SHALE     = 5,  // layered horizontally, breaks along layers
    MAT_SANDSTONE = 6,  // weakly layered, crumbly
    MAT_METAL     = 7,  // metal plate (PBR: metallic=1, no diffuse, specular only)
    MAT_COUNT     = 8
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
    YieldMode yield_mode;  // how this material responds when force exceeds yield
};

// G0 values: calibrated for converged-state energy-based fracture (post Phase 1).
// E_bond = 0.5 * k * C^2, break when E_bond > G0 * cell_size^2.
// These are gameplay-tuned, not physical constants. Real granite ~50 J/m².
// derive_yield() computes bond yield force from G0: F_yield = sqrt(2 * G0 * E * cs^3).
// grain_direction: {0,0,0} = isotropic. anisotropy_ratio: 1.0 = isotropic.
inline constexpr MaterialDef MATERIAL_TABLE[MAT_COUNT] = {
    // density  stiffness  yield_str  G0       fric  damp  grain_dir        aniso  yield_mode
    {  0.0f,    0.0f,      0.0f,      0.0f,    0.0f, 0.0f, {0,0,0},        1.0f,  YieldMode::BRITTLE},    // AIR (irrelevant)
    {2500.0f,   5e7f,      1e7f,      2000.f,  0.7f, 0.1f, {0,0,0},        1.0f,  YieldMode::BRITTLE},    // STONE — instant break, cascade
    { 600.0f,   1.2e7f,    5e6f,      2100.f,  0.5f, 0.2f, {0,0,1},        0.15f, YieldMode::DIRECTIONAL},// WOOD — damage along grain
    {1500.0f,   5e4f,      1e5f,      200.f,   0.6f, 0.5f, {0,0,0},        1.0f,  YieldMode::PLASTIC},    // SOIL — deforms, doesn't fracture
    {1000.0f,   0.0f,      0.0f,      0.0f,    0.0f, 1.0f, {0,0,0},        1.0f,  YieldMode::PLASTIC},    // WATER (future: MPM)
    {2400.0f,   3e7f,      5e6f,      800.f,   0.5f, 0.3f, {0,1,0},        0.25f, YieldMode::BRITTLE},    // SHALE — brittle along layers
    {2200.0f,   2e7f,      3e6f,      400.f,   0.6f, 0.4f, {0,1,0},        0.6f,  YieldMode::BRITTLE},    // SANDSTONE — brittle, crumbly
    {7800.0f,   2e11f,     2.5e8f,    50000.f, 0.4f, 0.05f,{0,0,0},        1.0f,  YieldMode::DUCTILE},    // METAL — ductile steel plate
};

inline const MaterialDef& get_material(MaterialId id) {
    return MATERIAL_TABLE[id];
}

inline bool is_solid(MaterialId id) {
    return id != MAT_AIR && id != MAT_WATER;
}
