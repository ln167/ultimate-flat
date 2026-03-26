#pragma once
#include "game_math.h"
#include "mfd/materials.h"
#include "mfd/voxel_grid.h"
#include "mfd/contact.h"
#include <vector>
#include <cstdint>

struct VoxelSnapshot {
    std::vector<VoxelCell> cells;
    std::vector<Vec3> local_positions; // position of each cell relative to CoM
    int dim_x, dim_y, dim_z;
};

struct PromotedEntity {
    uint32_t entity_id;
    Vec3 position;           // world-space center of mass
    Vec3 velocity;
    Quat orientation;
    Vec3 angular_velocity;
    float mass;
    Vec3 half_extents;       // OBB half-size
    Vec3 inv_inertia;        // inverse principal moments (1/Ixx, 1/Iyy, 1/Izz)
    float friction;
    float yield_threshold;   // material yield_strength [Pa] for pressure-based demotion
    MaterialId primary_material;
    VoxelSnapshot snapshot;
    bool should_demote = false;
};

// Step all rigid bodies: integrate, detect contacts, solve constraints, check demotion
void step_rigid_bodies(
    std::vector<PromotedEntity>& entities,
    ContactCache& cache,
    float dt,
    std::vector<uint32_t>& demote_list,
    float cell_size
);
