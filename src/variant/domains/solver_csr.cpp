// Algorithm 8: Flat CSR Connectivity
// Reference: docs/solver-algorithms.md, Algorithm 8

#include "variant/domains/solver_csr.h"
#include "mfd/connectivity.h"
#include "mfd/voxel_grid.h"
#include "mfd/interaction_zone.h"
#include "mfd/materials.h"

void build_csr_adjacency(CSRAdjacency& csr, const BondSystem& bonds, uint32_t total_cells) {
    // Pass 1: count neighbors per cell
    std::vector<uint32_t> counts(total_cells, 0);
    for (uint32_t b = 0; b < bonds.count; b++) {
        if (bonds.broken[b]) continue;
        counts[bonds.cell_a[b]]++;
        counts[bonds.cell_b[b]]++;
    }

    // Prefix sum for offsets
    csr.offsets.resize(total_cells + 1);
    csr.offsets[0] = 0;
    for (uint32_t i = 0; i < total_cells; i++) {
        csr.offsets[i + 1] = csr.offsets[i] + counts[i];
    }

    // Pass 2: fill neighbors
    csr.neighbors.resize(csr.offsets[total_cells]);
    std::vector<uint32_t> fill_pos(total_cells);
    for (uint32_t i = 0; i < total_cells; i++) {
        fill_pos[i] = csr.offsets[i];
    }

    for (uint32_t b = 0; b < bonds.count; b++) {
        if (bonds.broken[b]) continue;
        uint32_t a = bonds.cell_a[b];
        uint32_t b_cell = bonds.cell_b[b];
        csr.neighbors[fill_pos[a]++] = b_cell;
        csr.neighbors[fill_pos[b_cell]++] = a;
    }
}

std::vector<Region> find_regions_csr(const VoxelGrid& grid, const BondSystem& bonds,
                                     const InteractionZone* zone) {
    uint32_t total_cells = static_cast<uint32_t>(grid.dim * grid.dim * grid.dim);

    // Build CSR adjacency (2 allocations, no per-cell vectors)
    CSRAdjacency csr;
    build_csr_adjacency(csr, bonds, total_cells);

    // BFS with flat queue
    std::vector<bool> visited(total_cells, false);
    std::vector<Region> regions;
    std::vector<uint32_t> queue; // flat BFS queue
    queue.reserve(1024);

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

                // BFS
                Region region;
                queue.clear();
                queue.push_back(idx);
                visited[idx] = true;

                // Material counting with fixed array instead of unordered_map
                int mat_counts[256] = {};
                size_t front = 0;

                while (front < queue.size()) {
                    uint32_t curr = queue[front++];
                    int cx = curr % grid.dim;
                    int cy = (curr / grid.dim) % grid.dim;
                    int cz = curr / (grid.dim * grid.dim);
                    auto c = grid.get(cx, cy, cz);
                    region.cells.push_back({cx, cy, cz});
                    region.cell_count++;
                    if (cy == 0) region.is_grounded = true;
                    mat_counts[c.material_id]++;

                    // CSR neighbor iteration (no heap allocation)
                    uint32_t n_start = csr.offsets[curr];
                    uint32_t n_end = csr.offsets[curr + 1];
                    for (uint32_t n = n_start; n < n_end; n++) {
                        uint32_t neighbor = csr.neighbors[n];
                        if (!visited[neighbor]) {
                            visited[neighbor] = true;
                            queue.push_back(neighbor);
                        }
                    }
                }

                // Determine primary material
                int max_count = 0;
                for (int m = 0; m < 256; m++) {
                    if (mat_counts[m] > max_count) {
                        max_count = mat_counts[m];
                        region.primary_material = static_cast<MaterialId>(m);
                    }
                }

                regions.push_back(std::move(region));
            }
        }
    }

    return regions;
}
