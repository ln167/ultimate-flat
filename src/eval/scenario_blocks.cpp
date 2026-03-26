#include "eval/scenario_blocks.h"
#include "mfd/voxel_grid.h"
#include "mfd/materials.h"
#include "mfd/tool.h"
#include "log.h"
#include <cmath>

namespace blocks {

// ── World Setup ──

void spawn_ground(ScenarioContext& ctx, MaterialId mat) {
    VoxelGrid& grid = ctx.sim->grid;
    for (int z = 0; z < grid.dim; z++) {
        for (int x = 0; x < grid.dim; x++) {
            if (grid.in_bounds(x, 0, z)) {
                VoxelCell cell;
                cell.material_id = mat;
                cell.damage = 0;
                cell.flags = CELL_ACTIVE | CELL_GROUND;
                grid.set(x, 0, z, cell);
            }
        }
    }
    ctx.topology_dirty = true;
}

uint32_t spawn_block(ScenarioContext& ctx, MaterialId mat,
                     int sx, int sy, int sz,
                     int x0, int y0, int z0) {
    VoxelGrid& grid = ctx.sim->grid;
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
    uint32_t id = ctx.next_block_id++;
    ctx.tracked_blocks[id] = {x0, y0, z0, sx, sy, sz};
    ctx.topology_dirty = true;
    return id;
}

void rebuild(ScenarioContext& ctx) {
    ctx.sim->rebuild_bonds();
    ctx.topology_dirty = false;
    // Run one step to detect and promote detached regions
    ctx.sim->step(1.0f / 60.0f);
}

// ── Tool Actions ──

void strike_center(ScenarioContext& ctx, const ToolDef& tool,
                   uint32_t block_id, Vec3 dir) {
    auto it = ctx.tracked_blocks.find(block_id);
    if (it == ctx.tracked_blocks.end()) {
        LOG_WARN("strike_center: unknown block_id {}", block_id);
        return;
    }
    const auto& b = it->second;
    float cs = ctx.sim->config.cell_size;

    // Center of the block in world space
    float cx = (b.x0 + b.sx * 0.5f) * cs;
    float cy = (b.y0 + b.sy * 0.5f) * cs;
    float cz = (b.z0 + b.sz * 0.5f) * cs;
    Vec3 world_pos = {cx, cy, cz};

    apply_tool(*ctx.sim, tool, world_pos, norm(dir));
}

// ── Measurement ──

uint32_t track_region(ScenarioContext& ctx, uint32_t block_id) {
    auto it = ctx.tracked_blocks.find(block_id);
    if (it == ctx.tracked_blocks.end()) {
        LOG_WARN("track_region: unknown block_id {}", block_id);
        return 0;
    }
    const auto& b = it->second;
    float cs = ctx.sim->config.cell_size;

    TrackedRegion region;
    region.region_id = ctx.next_region_id++;
    region.center = {
        (b.x0 + b.sx * 0.5f) * cs,
        (b.y0 + b.sy * 0.5f) * cs,
        (b.z0 + b.sz * 0.5f) * cs
    };
    region.half_extents = {
        b.sx * 0.5f * cs,
        b.sy * 0.5f * cs,
        b.sz * 0.5f * cs
    };

    ctx.tracked_regions.push_back(region);
    return region.region_id;
}

int count_fragments_from(ScenarioContext& ctx, uint32_t region_id) {
    // Find the tracked region
    const TrackedRegion* region = nullptr;
    for (const auto& r : ctx.tracked_regions) {
        if (r.region_id == region_id) {
            region = &r;
            break;
        }
    }
    if (!region) {
        LOG_WARN("count_fragments_from: unknown region_id {}", region_id);
        return 0;
    }

    // Assign each entity to its NEAREST tracked region (by center distance).
    // This handles fragments that fly far from their source block.
    int count = 0;
    for (const auto& ent : ctx.sim->entities) {
        float best_dist = 1e30f;
        uint32_t best_region = 0;
        for (const auto& r : ctx.tracked_regions) {
            float d = len(ent.position - r.center);
            if (d < best_dist) {
                best_dist = d;
                best_region = r.region_id;
            }
        }
        if (best_region == region_id) count++;
    }
    return count;
}

bool any_nan(ScenarioContext& ctx) {
    const auto& s = ctx.sim->solver_state;
    for (uint32_t i = 0; i < s.count; i++) {
        if (std::isnan(s.px[i]) || std::isnan(s.py[i]) || std::isnan(s.pz[i])) return true;
        if (std::isnan(s.vx[i]) || std::isnan(s.vy[i]) || std::isnan(s.vz[i])) return true;
    }
    for (const auto& ent : ctx.sim->entities) {
        Vec3 p = ent.position;
        if (std::isnan(p.x) || std::isnan(p.y) || std::isnan(p.z)) return true;
    }
    return false;
}

// ── Flow Control ──

void step_frames(ScenarioContext& ctx, int n) {
    for (int i = 0; i < n; i++) {
        if (ctx.status != RunnerStatus::COMPLETED) break;

        ctx.sim->step(1.0f / 60.0f);
        ctx.current_frame++;

        if (any_nan(ctx)) {
            ctx.abort(RunnerStatus::ABORTED_NAN,
                      "NaN detected at frame " + std::to_string(ctx.current_frame));
            break;
        }

        // Check for entity blowup (more than 500 entities = something went wrong)
        if (ctx.sim->entities.size() > 500) {
            ctx.abort(RunnerStatus::ABORTED_BLOWUP,
                      "Entity count blowup: " + std::to_string(ctx.sim->entities.size()) +
                      " at frame " + std::to_string(ctx.current_frame));
            break;
        }

        ctx.sim->events.clear();
    }
}

} // namespace blocks
