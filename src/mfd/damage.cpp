#include "mfd/damage.h"
#include <algorithm>
#include <cmath>

float effective_bond_yield(const VoxelCell& cell, const MaterialDef& mat, float cell_size) {
    float base_yield_force = std::sqrt(2.0f * mat.fracture_energy * mat.stiffness
                                       * cell_size * cell_size * cell_size);
    return base_yield_force * damage_factor(cell.damage);
}

float effective_bond_yield_f(float damage, const MaterialDef& mat, float cell_size) {
    float base_yield_force = std::sqrt(2.0f * mat.fracture_energy * mat.stiffness
                                       * cell_size * cell_size * cell_size);
    return base_yield_force * damage_factor_f(damage);
}

float accumulate_damage_f(float current, float bond_force, float bond_yield, float dt) {
    if (bond_yield <= 0.0f) return current;
    float stress_ratio = bond_force / bond_yield;
    if (stress_ratio < 0.5f) return current;
    float damage_rate = (stress_ratio - 0.5f) * 2.0f * 255.0f; // 0 at 50%, 255/s at 100%
    float increment = damage_rate * dt;
    float new_damage = current + increment;
    return std::min(new_damage, 255.0f);
}

uint8_t accumulate_damage(uint8_t current, float bond_force, float bond_yield, float dt) {
    float result = accumulate_damage_f(static_cast<float>(current), bond_force, bond_yield, dt);
    return damage_to_uint8(result);
}
