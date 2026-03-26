#include "scene/scene_setup.h"
#include "mfd/materials.h"
#include "log.h"
#include <algorithm>
#include <vector>

// Helper: fill a rectangular block of cells with a given material
static void fill_block(VoxelGrid& grid, int x0, int y0, int z0,
                       int sx, int sy, int sz, MaterialId mat) {
    for (int z = z0; z < z0 + sz && z < grid.dim; z++) {
        for (int y = y0; y < y0 + sy && y < grid.dim; y++) {
            for (int x = x0; x < x0 + sx && x < grid.dim; x++) {
                if (grid.in_bounds(x, y, z)) {
                    VoxelCell cell;
                    cell.material_id = mat;
                    cell.damage = 0;
                    cell.flags = CELL_ACTIVE;
                    if (y == 0) cell.flags |= CELL_GROUND;
                    grid.set(x, y, z, cell);
                }
            }
        }
    }
}

void build_scene_1(Simulation& sim) {
    LOG_INFO("building scene 1: ground + outcrop + wood + soil + boulder");

    // Ground floor: stone at y=0, full grid width
    fill_block(sim.grid, 0, 0, 0, sim.config.grid_dim, 1, sim.config.grid_dim, MAT_STONE);

    // Stone outcrop: 20x10x15 block from (10,0,10) attached to ground
    fill_block(sim.grid, 10, 0, 10, 20, 10, 15, MAT_STONE);

    // Wood mass: 6x10x6 block at (35,0,20)
    fill_block(sim.grid, 35, 0, 20, 6, 10, 6, MAT_WOOD);

    // Soil patch: 10x2x10 thin layer at (20,0,30)
    fill_block(sim.grid, 20, 0, 30, 10, 2, 10, MAT_SOIL);

    // Pre-promoted boulder: create a 5x5x5 stone block at (40,10,10)
    fill_block(sim.grid, 40, 10, 10, 5, 5, 5, MAT_STONE);

    // Build bonds so connectivity scan works
    sim.rebuild_bonds();

    // Run one sim step to detect and promote the floating boulder
    sim.step(1.0f / 60.0f);

    LOG_INFO("scene 1 built: {} entities promoted", sim.entities.size());
}

void build_scene_2(Simulation& sim) {
    LOG_INFO("building scene 2: stacking benchmark — 4 blocks + boulder");

    int dim = sim.config.grid_dim;
    float cs = sim.config.cell_size;

    // Ground floor: stone at y=0, full grid width
    fill_block(sim.grid, 0, 0, 0, dim, 1, dim, MAT_STONE);

    // Center of the grid in cell coords
    int cx = dim / 2;
    int cz = dim / 2;

    // 4 floating stone blocks (each 6x6x6), with 1-cell air gaps between them
    // so connectivity scan promotes each as a separate entity.
    // Block 0: y=2..8, Block 1: y=9..15, Block 2: y=16..22, Block 3: y=23..29
    int block_size = 6;
    int block_x = cx - block_size / 2;
    int block_z = cz - block_size / 2;
    int base_y = 2; // start above ground so they're not connected
    int block_stride = block_size + 1; // 1-cell gap ensures separate regions
    for (int i = 0; i < 4; i++) {
        int by = base_y + i * block_stride;
        fill_block(sim.grid, block_x, by, block_z, block_size, block_size, block_size, MAT_STONE);
    }

    // Boulder: 5x5x5 stone block, off to the side in +x direction
    int boulder_x = cx + 12;
    int boulder_y = 8; // roughly mid-stack height
    int boulder_z = cz - 2;
    fill_block(sim.grid, boulder_x, boulder_y, boulder_z, 5, 5, 5, MAT_STONE);

    // Build bonds so connectivity scan works
    sim.rebuild_bonds();

    // Run one sim step to detect and promote the floating objects
    sim.step(1.0f / 60.0f);

    LOG_INFO("scene 2: {} entities promoted after initial step", sim.entities.size());

    // Now manually reposition the entities for a clean stacked arrangement.
    // The blocks were promoted as separate entities because they were all floating
    // (not connected to y=0 ground). We identify them by size:
    //   - 4 stack blocks: 6x6x6 cells each => half_extents ~= 3*cs per axis
    //   - 1 boulder: 5x5x5 cells => half_extents ~= 2.5*cs per axis

    float stack_x = (block_x + block_size * 0.5f) * cs;
    float stack_z = (block_z + block_size * 0.5f) * cs;
    float block_he_y = block_size * 0.5f * cs; // half-extent in y

    // Separate stack blocks from boulder by half_extent size
    std::vector<int> stack_indices;
    int boulder_idx = -1;
    float boulder_he_threshold = 2.6f * cs; // boulder is 5 cells => he ~= 2.5*cs

    for (int i = 0; i < static_cast<int>(sim.entities.size()); i++) {
        float he_y = sim.entities[i].half_extents.y;
        if (he_y > boulder_he_threshold) {
            stack_indices.push_back(i);
        } else {
            boulder_idx = i;
        }
    }

    // Sort stack blocks by original y position (ascending) to stack bottom-to-top
    std::sort(stack_indices.begin(), stack_indices.end(), [&](int a, int b) {
        return sim.entities[a].position.y < sim.entities[b].position.y;
    });

    // Position stack blocks: block 0 sits on ground, each subsequent block on top
    for (int i = 0; i < static_cast<int>(stack_indices.size()); i++) {
        PromotedEntity& ent = sim.entities[stack_indices[i]];
        ent.position.x = stack_x;
        ent.position.z = stack_z;
        ent.position.y = block_he_y + i * (block_he_y * 2.0f); // he, he+2*he, ...
        ent.velocity = {0, 0, 0};
        ent.angular_velocity = {0, 0, 0};
    }

    // Position and launch the boulder toward the stack
    if (boulder_idx >= 0) {
        PromotedEntity& boulder = sim.entities[boulder_idx];
        float boulder_world_x = (boulder_x + 2.5f) * cs;
        float boulder_world_z = (boulder_z + 2.5f) * cs;
        float target_y = block_he_y * 3.0f; // aim at block 1-2 junction (mid-stack)
        boulder.position = {boulder_world_x, target_y, boulder_world_z};
        boulder.velocity = {0, 0, 0};
        boulder.angular_velocity = {0, 0, 0};

        // Aim at the stack center, give it a strong horizontal velocity
        Vec3 aim_target = {stack_x, target_y, stack_z};
        Vec3 dir = norm(aim_target - boulder.position);
        float launch_speed = 25.0f; // m/s — must exceed stone yield threshold for demotion
        boulder.velocity = dir * launch_speed;

        LOG_INFO("scene 2: boulder entity {} launched at {:.1f} m/s toward stack",
                 boulder.entity_id, launch_speed);
    }

    LOG_INFO("scene 2 built: {} stack blocks, {} boulder, {} total entities",
             stack_indices.size(), (boulder_idx >= 0 ? 1 : 0), sim.entities.size());
}
