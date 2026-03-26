#include "mfd/promotion.h"
#include "mfd/voxel_grid.h"
#include "mfd/materials.h"
#include <algorithm>
#include <cmath>
#include <queue>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

PromotedEntity promote_region(VoxelGrid& grid, const Region& region, uint32_t entity_id) {
    PromotedEntity ent{};
    ent.entity_id = entity_id;
    ent.primary_material = region.primary_material;

    float cell_vol = grid.cell_size * grid.cell_size * grid.cell_size;

    // -----------------------------------------------------------------------
    // 1. Compute total mass and center of mass (density-weighted)
    // -----------------------------------------------------------------------
    float total_mass = 0.0f;
    Vec3 com = {0.0f, 0.0f, 0.0f};

    for (auto& [cx, cy, cz] : region.cells) {
        VoxelCell cell = grid.get(cx, cy, cz);
        const MaterialDef& mat = get_material(static_cast<MaterialId>(cell.material_id));
        float m = mat.density * cell_vol;
        Vec3 pos = grid.cell_center(cx, cy, cz);
        com += pos * m;
        total_mass += m;
    }

    if (total_mass > 0.0f) {
        com = com * (1.0f / total_mass);
    }

    ent.mass = total_mass;
    ent.position = com;

    // -----------------------------------------------------------------------
    // 2. Compute AABB half_extents relative to CoM (+ half cell_size padding)
    // -----------------------------------------------------------------------
    float half_cs = grid.cell_size * 0.5f;
    Vec3 bb_min = {1e30f, 1e30f, 1e30f};
    Vec3 bb_max = {-1e30f, -1e30f, -1e30f};

    for (auto& [cx, cy, cz] : region.cells) {
        Vec3 pos = grid.cell_center(cx, cy, cz);
        Vec3 rel = pos - com;
        bb_min.x = std::min(bb_min.x, rel.x);
        bb_min.y = std::min(bb_min.y, rel.y);
        bb_min.z = std::min(bb_min.z, rel.z);
        bb_max.x = std::max(bb_max.x, rel.x);
        bb_max.y = std::max(bb_max.y, rel.y);
        bb_max.z = std::max(bb_max.z, rel.z);
    }

    ent.half_extents = {
        (bb_max.x - bb_min.x) * 0.5f + half_cs,
        (bb_max.y - bb_min.y) * 0.5f + half_cs,
        (bb_max.z - bb_min.z) * 0.5f + half_cs,
    };

    // -----------------------------------------------------------------------
    // 3. Compute diagonal inertia tensor (sum m_i * (ry^2+rz^2), etc.)
    // -----------------------------------------------------------------------
    float Ixx = 0.0f, Iyy = 0.0f, Izz = 0.0f;

    for (auto& [cx, cy, cz] : region.cells) {
        VoxelCell cell = grid.get(cx, cy, cz);
        const MaterialDef& mat = get_material(static_cast<MaterialId>(cell.material_id));
        float m = mat.density * cell_vol;
        Vec3 pos = grid.cell_center(cx, cy, cz);
        Vec3 r = pos - com;
        Ixx += m * (r.y * r.y + r.z * r.z);
        Iyy += m * (r.x * r.x + r.z * r.z);
        Izz += m * (r.x * r.x + r.y * r.y);
    }

    // Clamp to avoid zero inertia (single-cell case)
    float min_inertia = total_mass * grid.cell_size * grid.cell_size * (1.0f / 6.0f);
    Ixx = std::max(Ixx, min_inertia);
    Iyy = std::max(Iyy, min_inertia);
    Izz = std::max(Izz, min_inertia);

    ent.inv_inertia = {1.0f / Ixx, 1.0f / Iyy, 1.0f / Izz};

    // -----------------------------------------------------------------------
    // 4. Build VoxelSnapshot: save cell data and local positions
    // -----------------------------------------------------------------------
    ent.snapshot.cells.reserve(region.cells.size());
    ent.snapshot.local_positions.reserve(region.cells.size());

    // Compute bounding dims for the snapshot
    int min_x = grid.dim, min_y = grid.dim, min_z = grid.dim;
    int max_x = 0, max_y = 0, max_z = 0;
    for (auto& [cx, cy, cz] : region.cells) {
        min_x = std::min(min_x, cx);
        min_y = std::min(min_y, cy);
        min_z = std::min(min_z, cz);
        max_x = std::max(max_x, cx);
        max_y = std::max(max_y, cy);
        max_z = std::max(max_z, cz);
    }
    ent.snapshot.dim_x = max_x - min_x + 1;
    ent.snapshot.dim_y = max_y - min_y + 1;
    ent.snapshot.dim_z = max_z - min_z + 1;

    for (auto& [cx, cy, cz] : region.cells) {
        VoxelCell cell = grid.get(cx, cy, cz);
        ent.snapshot.cells.push_back(cell);
        Vec3 pos = grid.cell_center(cx, cy, cz);
        ent.snapshot.local_positions.push_back(pos - com);
    }

    // -----------------------------------------------------------------------
    // 5. Set remaining fields
    // -----------------------------------------------------------------------
    ent.orientation = quat_identity();
    ent.velocity = {0.0f, 0.0f, 0.0f};
    ent.angular_velocity = {0.0f, 0.0f, 0.0f};

    const MaterialDef& primary = get_material(region.primary_material);
    ent.friction = primary.friction;
    ent.yield_threshold = primary.yield_strength;

    // -----------------------------------------------------------------------
    // 6. Clear promoted cells in grid to air
    // -----------------------------------------------------------------------
    for (auto& [cx, cy, cz] : region.cells) {
        grid.set(cx, cy, cz, {MAT_AIR, 0, 0});
    }

    return ent;
}

DemoteResult demote_entity(VoxelGrid& grid, const PromotedEntity& entity) {
    int cell_count = static_cast<int>(entity.snapshot.cells.size());
    if (cell_count == 0) {
        return {true, 0, 0, "empty"};
    }

    // -----------------------------------------------------------------------
    // 1. Map each snapshot cell to grid coordinates
    // -----------------------------------------------------------------------
    struct PlacementInfo {
        int gx, gy, gz;       // target grid cell
        int snapshot_index;    // index into snapshot
    };
    std::vector<PlacementInfo> placements(cell_count);

    for (int i = 0; i < cell_count; i++) {
        Vec3 local = entity.snapshot.local_positions[i];
        Vec3 world = entity.position + quat_rotate(entity.orientation, local);

        // Convert world position to grid indices (round to nearest cell)
        int gx = static_cast<int>(std::round(world.x / grid.cell_size - 0.5f));
        int gy = static_cast<int>(std::round(world.y / grid.cell_size - 0.5f));
        int gz = static_cast<int>(std::round(world.z / grid.cell_size - 0.5f));

        placements[i] = {gx, gy, gz, i};
    }

    // -----------------------------------------------------------------------
    // 2. Check bounds — refuse if ANY cell is out of bounds
    // -----------------------------------------------------------------------
    for (auto& p : placements) {
        if (!grid.in_bounds(p.gx, p.gy, p.gz)) {
            return {false, 0, 0, "out of bounds"};
        }
    }

    // -----------------------------------------------------------------------
    // 2b. Resolve snapshot-internal collisions: when rotation causes multiple
    //     snapshot cells to map to the same grid cell, the first one keeps
    //     the target and duplicates are displaced via BFS to nearest empty
    //     neighbor. This prevents silent overwrites that lose matter.
    // -----------------------------------------------------------------------
    auto grid_key = [&](int x, int y, int z) -> int64_t {
        return static_cast<int64_t>(x)
             + static_cast<int64_t>(y) * 10000
             + static_cast<int64_t>(z) * 100000000LL;
    };

    // Track which grid cells are claimed by snapshot placements
    std::unordered_map<int64_t, int> claimed; // key -> first snapshot index
    std::vector<bool> needs_displace(cell_count, false);

    for (int i = 0; i < cell_count; i++) {
        int64_t key = grid_key(placements[i].gx, placements[i].gy, placements[i].gz);
        auto it = claimed.find(key);
        if (it == claimed.end()) {
            claimed[key] = i;
        } else {
            // Duplicate: this snapshot cell maps to an already-claimed grid cell
            needs_displace[i] = true;
        }
    }

    // For each cell that needs displacement, BFS outward from its target to
    // find the nearest unclaimed, unoccupied grid cell.
    // We also need to track all claimed positions (both original + displaced)
    // so that displaced cells don't land on each other.
    std::unordered_set<int64_t> all_claimed_keys;
    for (auto& [key, _idx] : claimed) {
        all_claimed_keys.insert(key);
    }

    int displaced_count = 0;
    static constexpr int dx[] = {-1,1,0,0,0,0};
    static constexpr int dy[] = {0,0,-1,1,0,0};
    static constexpr int dz[] = {0,0,0,0,-1,1};

    for (int i = 0; i < cell_count; i++) {
        if (!needs_displace[i]) continue;

        auto& p = placements[i];

        struct BfsNode { int x, y, z; };
        std::queue<BfsNode> frontier;
        frontier.push({p.gx, p.gy, p.gz});

        std::vector<std::tuple<int,int,int>> visited_list;
        visited_list.push_back({p.gx, p.gy, p.gz});

        bool found = false;
        while (!frontier.empty() && !found) {
            BfsNode cur = frontier.front();
            frontier.pop();

            for (int d = 0; d < 6; d++) {
                int nx = cur.x + dx[d];
                int ny = cur.y + dy[d];
                int nz = cur.z + dz[d];

                if (!grid.in_bounds(nx, ny, nz)) continue;

                bool already_visited = false;
                for (auto& [vx, vy, vz] : visited_list) {
                    if (vx == nx && vy == ny && vz == nz) {
                        already_visited = true;
                        break;
                    }
                }
                if (already_visited) continue;
                visited_list.push_back({nx, ny, nz});

                int64_t nkey = grid_key(nx, ny, nz);

                // Must not be claimed by another snapshot cell
                if (all_claimed_keys.count(nkey)) {
                    frontier.push({nx, ny, nz});
                    continue;
                }

                // Must not be already occupied in the grid
                VoxelCell existing = grid.get(nx, ny, nz);
                if (is_solid(static_cast<MaterialId>(existing.material_id))) {
                    frontier.push({nx, ny, nz});
                    continue;
                }

                // Found a free cell — reassign this placement
                placements[i] = {nx, ny, nz, i};
                all_claimed_keys.insert(nkey);
                displaced_count++;
                found = true;
                break;
            }
        }

        // If BFS exhausted (shouldn't happen in a reasonably sized grid),
        // leave placement at original position — it will overwrite, but
        // this is a last resort.
    }

    // -----------------------------------------------------------------------
    // 3. Count collisions (target cells already occupied by solid material
    //    that doesn't belong to this snapshot)
    // -----------------------------------------------------------------------
    int collisions = 0;
    std::vector<bool> is_collision(cell_count, false);

    for (int i = 0; i < cell_count; i++) {
        auto& p = placements[i];
        VoxelCell existing = grid.get(p.gx, p.gy, p.gz);
        if (is_solid(static_cast<MaterialId>(existing.material_id))) {
            collisions++;
            is_collision[i] = true;
        }
    }

    // -----------------------------------------------------------------------
    // 4. Refuse if collision ratio > 5%
    // -----------------------------------------------------------------------
    float collision_ratio = static_cast<float>(collisions) / static_cast<float>(cell_count);
    if (collision_ratio > 0.05f) {
        return {false, 0, collisions, "too many collisions"};
    }

    // -----------------------------------------------------------------------
    // 5. Place non-colliding cells directly
    // -----------------------------------------------------------------------
    int total_placed = 0;

    for (int i = 0; i < cell_count; i++) {
        if (is_collision[i]) continue;
        auto& p = placements[i];
        VoxelCell cell = entity.snapshot.cells[i];
        cell.flags = CELL_ACTIVE | CELL_DIRTY;
        grid.set(p.gx, p.gy, p.gz, cell);
        total_placed++;
    }

    // -----------------------------------------------------------------------
    // 6. For colliding cells (<=5%), BFS outward to find nearest empty cell
    // -----------------------------------------------------------------------
    for (int i = 0; i < cell_count; i++) {
        if (!is_collision[i]) continue;
        auto& p = placements[i];

        // BFS from the target position to find nearest unoccupied cell
        struct BfsNode {
            int x, y, z;
        };
        std::queue<BfsNode> frontier;
        frontier.push({p.gx, p.gy, p.gz});

        std::vector<std::tuple<int,int,int>> visited_list;
        visited_list.push_back({p.gx, p.gy, p.gz});

        bool placed = false;

        while (!frontier.empty() && !placed) {
            BfsNode cur = frontier.front();
            frontier.pop();

            for (int d = 0; d < 6; d++) {
                int nx = cur.x + dx[d];
                int ny = cur.y + dy[d];
                int nz = cur.z + dz[d];

                if (!grid.in_bounds(nx, ny, nz)) continue;

                // Check visited
                bool already_visited = false;
                for (auto& [vx, vy, vz] : visited_list) {
                    if (vx == nx && vy == ny && vz == nz) {
                        already_visited = true;
                        break;
                    }
                }
                if (already_visited) continue;
                visited_list.push_back({nx, ny, nz});

                VoxelCell existing = grid.get(nx, ny, nz);
                if (!is_solid(static_cast<MaterialId>(existing.material_id))) {
                    // Found an empty cell — place here
                    VoxelCell cell = entity.snapshot.cells[i];
                    cell.flags = CELL_ACTIVE | CELL_DIRTY;
                    grid.set(nx, ny, nz, cell);
                    total_placed++;
                    displaced_count++;
                    placed = true;
                    break;
                }

                frontier.push({nx, ny, nz});
            }
        }

        // If BFS exhausted without finding a spot, skip this cell
        if (!placed) {
            displaced_count++;
        }
    }

    return {true, total_placed, displaced_count, "ok"};
}
