#include "mfd/connectivity.h"
#include "mfd/interaction_zone.h"
#include "mfd/voxel_grid.h"
#include "mfd/bonds.h"
#include <queue>
#include <unordered_map>

std::vector<Region> find_regions(const VoxelGrid& grid, const BondSystem& bonds,
                                 const InteractionZone* zone) {
    // Build adjacency from intact bonds
    uint32_t total_cells = static_cast<uint32_t>(grid.dim * grid.dim * grid.dim);
    std::vector<std::vector<uint32_t>> adj(total_cells);
    for (uint32_t b = 0; b < bonds.count; b++) {
        if (bonds.broken[b]) continue;
        adj[bonds.cell_a[b]].push_back(bonds.cell_b[b]);
        adj[bonds.cell_b[b]].push_back(bonds.cell_a[b]);
    }

    // BFS to find connected components.
    // When zone is set, only seed from zone cells. BFS still follows bonds
    // outside the zone so we can detect grounded regions (y==0).
    std::vector<bool> visited(total_cells, false);
    std::vector<Region> regions;

    int x_lo = 0, x_hi = grid.dim - 1;
    int y_lo = 0, y_hi = grid.dim - 1;
    int z_lo = 0, z_hi = grid.dim - 1;
    if (zone) {
        x_lo = zone->min_x; x_hi = zone->max_x;
        y_lo = zone->min_y; y_hi = zone->max_y;
        z_lo = zone->min_z; z_hi = zone->max_z;
    }

    for (int z = z_lo; z <= z_hi; z++) {
        for (int y = y_lo; y <= y_hi; y++) {
            for (int x = x_lo; x <= x_hi; x++) {
                uint32_t idx = static_cast<uint32_t>(grid.index(x, y, z));
                auto cell = grid.get(x, y, z);
                if (!is_solid(static_cast<MaterialId>(cell.material_id))) continue;
                if (visited[idx]) continue;

                // BFS from this cell
                Region region;
                std::queue<uint32_t> frontier;
                frontier.push(idx);
                visited[idx] = true;
                std::unordered_map<uint8_t, int> mat_counts;

                while (!frontier.empty()) {
                    uint32_t curr = frontier.front();
                    frontier.pop();
                    // Convert linear index back to xyz
                    int cx = curr % grid.dim;
                    int cy = (curr / grid.dim) % grid.dim;
                    int cz = curr / (grid.dim * grid.dim);
                    auto c = grid.get(cx, cy, cz);
                    region.cells.push_back({cx, cy, cz});
                    region.cell_count++;
                    if (cy == 0) region.is_grounded = true;
                    mat_counts[c.material_id]++;

                    for (uint32_t neighbor : adj[curr]) {
                        if (!visited[neighbor]) {
                            visited[neighbor] = true;
                            frontier.push(neighbor);
                        }
                    }
                }

                // Determine primary material
                int max_count = 0;
                for (auto& [mat, cnt] : mat_counts) {
                    if (cnt > max_count) {
                        max_count = cnt;
                        region.primary_material = static_cast<MaterialId>(mat);
                    }
                }

                regions.push_back(std::move(region));
            }
        }
    }
    return regions;
}

std::vector<Region> find_detached_regions(const VoxelGrid& grid, const BondSystem& bonds,
                                          const InteractionZone* zone) {
    auto all = find_regions(grid, bonds, zone);
    std::vector<Region> detached;
    for (auto& r : all) {
        if (!r.is_grounded) detached.push_back(std::move(r));
    }
    return detached;
}
