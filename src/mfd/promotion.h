#pragma once
#include "mfd/rigid_body.h"
#include "mfd/connectivity.h"

struct DemoteResult {
    bool success;
    int cells_placed;
    int cells_displaced;
    const char* reason;
};

// Promote a detached region into a rigid entity
// Computes: CoM, mass, inertia, half_extents, snapshot
// Clears promoted cells from grid to air
PromotedEntity promote_region(VoxelGrid& grid, const Region& region, uint32_t entity_id);

// Demote an entity back into the grid
// Three cases: clean (empty space), occupied (<=5% collision relocates), refused (>5% or OOB)
DemoteResult demote_entity(VoxelGrid& grid, const PromotedEntity& entity);
