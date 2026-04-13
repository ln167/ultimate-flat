#pragma once
#include "mfd/voxel_grid.h"
#include "mfd/bonds.h"
#include "mfd/solver.h"
#include "mfd/connectivity.h"
#include "mfd/promotion.h"
#include "mfd/rigid_body.h"
#include "mfd/contact.h"
#include "mfd/events.h"
#include "mfd/interaction_zone.h"
#include "mfd/solver_parallel.h"
#include <memory>
#include <vector>

// Dispatch point for solver substep.
// Type-safe: matches the exact signature of solver_substep() in solver.h.
// See: docs/variant-framework-spec.md Section 6 (Dispatch Points)
using SolverDispatchFn = void(*)(
    SolverState& state,
    BondSystem& bonds,
    float dt,
    int num_iterations,
    SolverWorkers* workers,
    bool use_simd
);

struct SimConfig {
    int num_substeps = 10;
    int num_iterations = 4;   // solver GS iterations per substep
    int num_solver_threads = 0; // 0 = auto (hardware_concurrency), >0 = explicit thread count
    bool use_simd = false;    // use SSE4 SIMD inner loop
    float cell_size = 0.05f;
    int grid_dim = 64;

    // G0 override for calibration sweeps. When > 0, replaces material fracture_energy
    // in the BRITTLE fracture check (simulation.cpp). 0 = use material table defaults.
    float g0_override = 0.0f;
};

struct Simulation {
    VoxelGrid grid;
    BondSystem bonds;
    SolverState solver_state;
    std::vector<PromotedEntity> entities;
    ContactCache contact_cache;
    SimConfig config;
    EventQueue events;
    uint32_t next_entity_id = 1;

    std::unique_ptr<SolverWorkers> solver_workers;

    // Sustained forces — applied every substep until removed or expired.
    // Wedges, stakes, clamps, weight — anything that persists across frames.
    struct ActiveForce {
        Vec3 force;              // force vector (Newtons, applied each substep as F=ma impulse)
        uint32_t cell_index;     // which cell receives the force
        uint32_t source_id;      // for removal by caller (tool id, entity id, etc.)
        int remaining_ticks;     // -1 = until explicitly removed, >0 = countdown
    };
    std::vector<ActiveForce> active_forces;
    uint32_t next_force_id = 1;

    uint32_t add_force(uint32_t cell_idx, Vec3 force, int duration_ticks = -1);
    void remove_force(uint32_t source_id);

    // Float-precision damage per cell (parallel to grid.cells)
    // Avoids sub-integer truncation when accumulating damage across substeps.
    // Written back to cell.damage (uint8_t) after topology changes.
    std::vector<float> cell_damage;

    // Active interaction zone — when set, physics only runs inside this region.
    // Cells outside the zone are static (inv_mass=0). Bonds, solver, and
    // connectivity are all scoped to the zone. nullptr = full grid (legacy).
    std::unique_ptr<InteractionZone> zone;

    // Set after rebuild_bonds() or any topology change that might create
    // disconnected regions. Consumed by the first substep in step().
    bool needs_connectivity_scan = false;

    // Solver dispatch point -- variant runner sets this before running.
    // nullptr = use default solver_substep() from solver.cpp.
    // Reset to nullptr in init() and after each variant run.
    // Game code NEVER sets this directly.
    SolverDispatchFn solver_dispatch = nullptr;

    void init(const SimConfig& cfg);
    void rebuild_bonds();
    void step(float dt);

    // Activate a local physics zone around (cx, cy, cz) with given radius.
    // Generates bonds only within the zone, sets solver inv_mass=0 outside.
    // Call INSTEAD of rebuild_bonds() for on-demand voxelization.
    void activate_zone(int cx, int cy, int cz, int radius);

    // Expand an existing zone to include a new center point.
    // Merges the new region with any existing zone.
    void expand_zone(int cx, int cy, int cz, int radius);

    // Tool interactions
    void chisel(int x, int y, int z); // remove a cell, break its bonds
    void apply_force(int x, int y, int z, Vec3 force); // strike
};
