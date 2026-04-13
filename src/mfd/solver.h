#pragma once
#include "game_math.h"
#include <cstdint>
#include <vector>

// Forward declarations
struct BondSystem;
struct InteractionZone;
class VoxelGrid;

// SoA solver state for active cells -- one entry per grid cell, indexed by linear grid index.
// SoA layout for cache-friendly iteration and SIMD.
struct SolverState {
    std::vector<float> px, py, pz;             // current positions
    std::vector<float> prev_px, prev_py, prev_pz; // positions before predict
    std::vector<float> vx, vy, vz;             // velocities
    std::vector<float> inv_mass;               // 1/(density * cell_volume), 0 for static
    uint32_t count = 0;

    // Active cell index: only cells with inv_mass > 0.
    // Predict and velocity loops iterate this instead of scanning all cells.
    std::vector<uint32_t> active_cells;
    uint32_t active_count = 0;

    void init(uint32_t n);

    // Convenience accessors for code that needs Vec3
    Vec3 get_pos(uint32_t i) const { return {px[i], py[i], pz[i]}; }
    void set_pos(uint32_t i, Vec3 v) { px[i] = v.x; py[i] = v.y; pz[i] = v.z; }
    Vec3 get_vel(uint32_t i) const { return {vx[i], vy[i], vz[i]}; }
    void set_vel(uint32_t i, Vec3 v) { vx[i] = v.x; vy[i] = v.y; vz[i] = v.z; }
};

// Initialize solver state from grid (one entry per cell, indexed by linear grid index).
// If zone is non-null, cells outside the zone get inv_mass=0 (static/immovable).
void init_solver_from_grid(SolverState& state, const VoxelGrid& grid,
                           const InteractionZone* zone = nullptr);

// One XPBD substep: predict -> solve (num_iterations x 6-color Gauss-Seidel) -> velocity update.
// More iterations = better stress propagation across long constraint chains.
// If workers is non-null with >1 thread, solves each color's bonds in parallel.
// If workers is null or has 1 thread, falls back to serial (same iteration order, bitwise identical).
// Reference: papers/01_xpbd_macklin_2016.md, papers/02_small_steps_macklin_2019.md
struct SolverWorkers; // forward declare
void solver_substep(SolverState& state, BondSystem& bonds, float dt,
                    int num_iterations = 4, SolverWorkers* workers = nullptr,
                    bool use_simd = false);

// Merge newly-demoted cells into existing solver state without destroying
// the converged positions/velocities of other cells. Only initializes cells
// that transition from static (inv_mass==0) to dynamic. Rebuilds active_cells.
void merge_new_cells_into_solver(SolverState& state, const VoxelGrid& grid,
                                  const InteractionZone* zone = nullptr);

// Derive bonds.force from the accumulated solver lambda (bonds.lambda).
// Does NOT overwrite bonds.lambda — reads it and computes force = |lambda| / dt^2.
// All solvers MUST call this after their position solve to populate bonds.force
// for fracture decisions. Solvers that persist lambda across substeps (warmstart)
// can rely on bonds.lambda being preserved through this call.
void recover_bond_forces(SolverState& state, BondSystem& bonds, float inv_dt2);
