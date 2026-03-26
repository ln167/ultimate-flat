#pragma once
#include "mfd/voxel_grid.h"
#include "mfd/bonds.h"
#include "mfd/solver.h"
#include "mfd/connectivity.h"
#include "mfd/promotion.h"
#include "mfd/rigid_body.h"
#include "mfd/contact.h"
#include "mfd/events.h"
#include "mfd/solver_parallel.h"
#include <memory>
#include <vector>

struct SimConfig {
    int num_substeps = 10;
    int num_iterations = 4;   // solver GS iterations per substep
    int num_solver_threads = 0; // 0 = auto (hardware_concurrency), >0 = explicit thread count
    bool use_simd = false;    // use SSE4 SIMD inner loop
    float cell_size = 0.05f;
    int grid_dim = 64;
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

    void init(const SimConfig& cfg);
    void rebuild_bonds();
    void step(float dt);

    // Tool interactions
    void chisel(int x, int y, int z); // remove a cell, break its bonds
    void apply_force(int x, int y, int z, Vec3 force); // strike
};
