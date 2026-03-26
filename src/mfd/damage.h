#pragma once
#include "mfd/materials.h"
#include "mfd/voxel_grid.h"

// damage=0 -> full yield, damage=255 -> zero yield
inline float damage_factor(uint8_t damage) {
    return 1.0f - (static_cast<float>(damage) / 255.0f);
}

inline float damage_factor_f(float damage) {
    return 1.0f - (damage / 255.0f);
}

// Effective yield force accounting for cell damage
float effective_bond_yield(const VoxelCell& cell, const MaterialDef& mat, float cell_size);

// Effective yield force using float damage (for sub-integer precision accumulation)
float effective_bond_yield_f(float damage, const MaterialDef& mat, float cell_size);

// dt-aware damage accumulation using float precision (preferred)
// Maintains sub-integer accumulation between calls. Write back to cell with damage_to_uint8().
// bond_force: |lambda|/dt^2 [N], bond_yield: yield force [N], dt: substep [s]
float accumulate_damage_f(float current, float bond_force, float bond_yield, float dt);

// Convert float damage to uint8_t for cell storage
inline uint8_t damage_to_uint8(float damage) {
    if (damage < 0.0f) return 0;
    if (damage > 255.0f) return 255;
    return static_cast<uint8_t>(damage);
}

// Convenience wrapper: accumulate with uint8_t I/O (loses sub-integer precision between calls)
uint8_t accumulate_damage(uint8_t current, float bond_force, float bond_yield, float dt);
