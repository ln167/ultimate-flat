#include "mfd/tool.h"
#include "mfd/simulation.h"
#include <cmath>
#include <vector>

// Helper: find all grid cells within a tool's contact shape at world_pos.
// Returns list of (x, y, z) grid coordinates.
struct CellHit { int x, y, z; float weight; }; // weight: 1.0 at center, falls off with distance

static std::vector<CellHit> find_contact_cells(
    const VoxelGrid& grid, const ToolDef& tool,
    Vec3 world_pos, Vec3 strike_dir)
{
    std::vector<CellHit> hits;
    float cs = grid.cell_size;

    // Convert world pos to grid coordinates
    // Grid cells are at positions: cell_center(x,y,z) = (x+0.5)*cs, (y+0.5)*cs, (z+0.5)*cs
    int cx = static_cast<int>(std::floor(world_pos.x / cs));
    int cy = static_cast<int>(std::floor(world_pos.y / cs));
    int cz = static_cast<int>(std::floor(world_pos.z / cs));

    if (tool.contact_shape == ToolDef::POINT) {
        // Single cell at impact point
        if (grid.in_bounds(cx, cy, cz) && is_solid(static_cast<MaterialId>(grid.get(cx, cy, cz).material_id))) {
            hits.push_back({cx, cy, cz, 1.0f});
        }
        return hits;
    }

    // Compute search radius in cells
    float max_radius = tool.contact_radius;
    if (tool.contact_shape == ToolDef::RECT)
        max_radius = std::sqrt(tool.contact_radius * tool.contact_radius +
                               tool.contact_width * tool.contact_width);
    int search = static_cast<int>(std::ceil(max_radius / cs)) + 1;

    // Build a local coordinate frame from strike direction:
    // strike_dir = into surface. We need two tangent vectors for the contact plane.
    Vec3 up = {0, 1, 0};
    if (std::abs(dot(strike_dir, up)) > 0.9f) up = {1, 0, 0};
    Vec3 tangent_u = norm(cross(strike_dir, up));
    Vec3 tangent_v = cross(tangent_u, strike_dir);

    for (int dz = -search; dz <= search; dz++) {
        for (int dy = -search; dy <= search; dy++) {
            for (int dx = -search; dx <= search; dx++) {
                int gx = cx + dx, gy = cy + dy, gz = cz + dz;
                if (!grid.in_bounds(gx, gy, gz)) continue;
                if (!is_solid(static_cast<MaterialId>(grid.get(gx, gy, gz).material_id))) continue;

                Vec3 cell_pos = grid.cell_center(gx, gy, gz);
                Vec3 delta = cell_pos - world_pos;

                // Project onto contact plane
                float u = dot(delta, tangent_u);
                float v = dot(delta, tangent_v);

                bool in_contact = false;
                float dist = 0.0f;

                switch (tool.contact_shape) {
                    case ToolDef::DISC: {
                        dist = std::sqrt(u * u + v * v);
                        in_contact = (dist <= tool.contact_radius + cs * 0.5f);
                        break;
                    }
                    case ToolDef::LINE: {
                        // Line along tangent_u, width along tangent_v
                        float half_len = tool.contact_radius;
                        float half_wid = std::max(tool.contact_width, cs) * 0.5f;
                        in_contact = (std::abs(u) <= half_len + cs * 0.5f &&
                                     std::abs(v) <= half_wid + cs * 0.5f);
                        dist = std::abs(v); // distance from line center
                        break;
                    }
                    case ToolDef::RECT: {
                        float half_len = tool.contact_radius;
                        float half_wid = tool.contact_width * 0.5f;
                        in_contact = (std::abs(u) <= half_len + cs * 0.5f &&
                                     std::abs(v) <= half_wid + cs * 0.5f);
                        dist = std::max(std::abs(u), std::abs(v));
                        break;
                    }
                    case ToolDef::POINT:
                        break; // handled above
                }

                if (in_contact) {
                    // Weight falls off linearly from center
                    float max_dist = tool.contact_radius + cs;
                    float w = (max_dist > 0) ? std::max(0.0f, 1.0f - dist / max_dist) : 1.0f;
                    hits.push_back({gx, gy, gz, w});
                }
            }
        }
    }
    return hits;
}

void apply_tool(Simulation& sim, const ToolDef& tool,
                Vec3 world_pos, Vec3 strike_dir)
{
    auto contact = find_contact_cells(sim.grid, tool, world_pos, strike_dir);
    if (contact.empty()) return;

    // Compute total weight for force distribution
    float total_weight = 0.0f;
    for (auto& c : contact) total_weight += c.weight;
    if (total_weight <= 0.0f) return;

    // Compute force direction in world space
    // tool.force_direction is relative to strike: (0,-1,0) = into surface = along strike_dir
    // We need to transform tool.force_direction from strike-local to world space
    Vec3 up = {0, 1, 0};
    if (std::abs(dot(strike_dir, up)) > 0.9f) up = {1, 0, 0};
    Vec3 tangent_u = norm(cross(strike_dir, up));
    Vec3 tangent_v = cross(tangent_u, strike_dir);

    // tool.force_direction: x = tangent_u, y = -strike_dir (into surface), z = tangent_v
    Vec3 world_force_dir = tangent_u * tool.force_direction.x
                         + strike_dir * (-tool.force_direction.y)  // y=-1 means "into surface" = along strike_dir
                         + tangent_v * tool.force_direction.z;
    // Normalize in case of floating point drift
    float fd_len = len(world_force_dir);
    if (fd_len > 1e-6f) world_force_dir = world_force_dir * (1.0f / fd_len);

    switch (tool.mode) {
        case ToolDef::IMPULSE: {
            for (auto& c : contact) {
                float cell_force = tool.force_magnitude * (c.weight / total_weight);
                Vec3 f = world_force_dir * cell_force;
                sim.apply_force(c.x, c.y, c.z, f);
            }
            break;
        }

        case ToolDef::SUSTAINED: {
            for (auto& c : contact) {
                float cell_force = tool.force_magnitude * (c.weight / total_weight);
                Vec3 f = world_force_dir * cell_force;
                uint32_t idx = static_cast<uint32_t>(sim.grid.index(c.x, c.y, c.z));
                sim.add_force(idx, f, tool.sustained_ticks);
            }
            break;
        }

        case ToolDef::REMOVAL: {
            // Remove cells along the strike direction from impact point
            float cs = sim.config.cell_size;
            float depth = tool.removal_depth_per_sec * (1.0f / 60.0f); // assume called once per frame
            int cells_deep = std::max(1, static_cast<int>(std::ceil(depth / cs)));

            for (auto& c : contact) {
                // Remove cells along strike direction
                for (int d = 0; d < cells_deep; d++) {
                    Vec3 pos = sim.grid.cell_center(c.x, c.y, c.z);
                    pos = pos + strike_dir * (cs * static_cast<float>(d));
                    int rx = static_cast<int>(std::floor(pos.x / cs));
                    int ry = static_cast<int>(std::floor(pos.y / cs));
                    int rz = static_cast<int>(std::floor(pos.z / cs));
                    if (sim.grid.in_bounds(rx, ry, rz)) {
                        sim.chisel(rx, ry, rz);
                    }
                }
            }
            // Also apply force (drill pushes as it cuts)
            for (auto& c : contact) {
                float cell_force = tool.force_magnitude * (c.weight / total_weight);
                Vec3 f = world_force_dir * cell_force;
                sim.apply_force(c.x, c.y, c.z, f);
            }
            break;
        }
    }
}
