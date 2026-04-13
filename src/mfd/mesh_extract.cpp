#include "mfd/mesh_extract.h"
#include <cstring>
#include "mfd/voxel_grid.h"
#include "mfd/rigid_body.h"
#include "mfd/materials.h"

// ============================================================================
// SimpleMesh
// ============================================================================

void SimpleMesh::clear() {
    positions.clear();
    normals.clear();
    colors.clear();
    ao.clear();
    material_ids.clear();
    indices.clear();
    vertex_count = 0;
    index_count = 0;
}

// ============================================================================
// Material colors (R, G, B)
// ============================================================================

struct MaterialColor { uint8_t r, g, b; };

static constexpr MaterialColor MATERIAL_COLORS[MAT_COUNT] = {
    {  0,   0,   0},   // AIR   (never used)
    {130, 128, 125},   // STONE  — medium gray granite
    {120,  85,  50},   // WOOD   — brown
    { 90,  70,  45},   // SOIL   — dark brown
    { 60, 120, 200},   // WATER  — blue
    {110, 105,  90},   // SHALE  — layered gray-brown
    {170, 155, 120},   // SANDSTONE — sandy beige
};

// ============================================================================
// Face geometry tables
// ============================================================================

// 6 face directions: -X, +X, -Y, +Y, -Z, +Z
static constexpr int FACE_DIR[6][3] = {
    {-1, 0, 0}, { 1, 0, 0},
    { 0,-1, 0}, { 0, 1, 0},
    { 0, 0,-1}, { 0, 0, 1},
};

// Face normals (same as directions, as floats)
static constexpr float FACE_NORMAL[6][3] = {
    {-1, 0, 0}, { 1, 0, 0},
    { 0,-1, 0}, { 0, 1, 0},
    { 0, 0,-1}, { 0, 0, 1},
};

// For each face, 4 corner offsets from cell min corner (in units of cell_size).
// Winding order: counter-clockwise when viewed from outside the cube.
static constexpr float FACE_VERTS[6][4][3] = {
    // -X face (x = 0 plane)
    {{0,0,0}, {0,0,1}, {0,1,1}, {0,1,0}},
    // +X face (x = 1 plane)
    {{1,0,1}, {1,0,0}, {1,1,0}, {1,1,1}},
    // -Y face (y = 0 plane)
    {{0,0,0}, {1,0,0}, {1,0,1}, {0,0,1}},
    // +Y face (y = 1 plane)
    {{0,1,1}, {1,1,1}, {1,1,0}, {0,1,0}},
    // -Z face (z = 0 plane)
    {{1,0,0}, {0,0,0}, {0,1,0}, {1,1,0}},
    // +Z face (z = 1 plane)
    {{0,0,1}, {1,0,1}, {1,1,1}, {0,1,1}},
};

// ============================================================================
// Per-Vertex Ambient Occlusion
// ============================================================================

// From 0fps.net: vertexAO(side1, side2, corner)
// Returns 0 (fully occluded) to 3 (fully lit)
static int vertex_ao(int side1, int side2, int corner) {
    if (side1 && side2) return 0;
    return 3 - (side1 + side2 + corner);
}

// AO curve: integer 0-3 → float light multiplier
static constexpr float AO_CURVE[4] = { 0.20f, 0.60f, 0.80f, 1.00f };

// Tangent axes for each face direction (used for AO neighbor lookup)
// Face 0=-X, 1=+X, 2=-Y, 3=+Y, 4=-Z, 5=+Z
static constexpr int TANGENT_U[6][3] = {
    {0,1,0}, {0,1,0}, {1,0,0}, {1,0,0}, {1,0,0}, {1,0,0}
};
static constexpr int TANGENT_V[6][3] = {
    {0,0,1}, {0,0,1}, {0,0,1}, {0,0,1}, {0,1,0}, {0,1,0}
};

// Check if a cell is solid (for AO neighbor lookup, works with any grid-like thing)
typedef bool (*IsOpaqueFunc)(int x, int y, int z, const void* ctx);

static bool grid_is_opaque(int x, int y, int z, const void* ctx) {
    const VoxelGrid* grid = static_cast<const VoxelGrid*>(ctx);
    if (!grid->in_bounds(x, y, z)) return false;
    return grid->get(x, y, z).material_id != MAT_AIR;
}

static void compute_face_ao(int cx, int cy, int cz, int face,
                             IsOpaqueFunc is_opaque, const void* ctx,
                             float ao_out[4]) {
    int nx = FACE_DIR[face][0], ny = FACE_DIR[face][1], nz = FACE_DIR[face][2];
    int ux = TANGENT_U[face][0], uy = TANGENT_U[face][1], uz = TANGENT_U[face][2];
    int vx = TANGENT_V[face][0], vy = TANGENT_V[face][1], vz = TANGENT_V[face][2];

    // Sample point is in the plane one step along normal
    int px = cx + nx, py = cy + ny, pz = cz + nz;

    // 4 vertex corners: du,dv in {0,1} → su,sv in {-1,+1}
    static const int du[4] = {0, 1, 1, 0};
    static const int dv[4] = {0, 0, 1, 1};

    for (int i = 0; i < 4; i++) {
        int su = 2 * du[i] - 1;
        int sv = 2 * dv[i] - 1;
        int side1  = is_opaque(px + su*ux, py + su*uy, pz + su*uz, ctx) ? 1 : 0;
        int side2  = is_opaque(px + sv*vx, py + sv*vy, pz + sv*vz, ctx) ? 1 : 0;
        int corner = is_opaque(px + su*ux + sv*vx, py + su*uy + sv*vy, pz + su*uz + sv*vz, ctx) ? 1 : 0;
        ao_out[i] = AO_CURVE[vertex_ao(side1, side2, corner)];
    }
}

// ============================================================================
// Helpers
// ============================================================================

static void emit_face(SimpleMesh& mesh, float cx, float cy, float cz,
                       float cell_size, int face, MaterialId mat,
                       const float ao_values[4]) {
    const MaterialColor& col = MATERIAL_COLORS[mat];
    uint32_t base = mesh.vertex_count;

    // Per-voxel color noise: hash cell position for variation
    uint32_t ix, iy, iz;
    std::memcpy(&ix, &cx, 4); std::memcpy(&iy, &cy, 4); std::memcpy(&iz, &cz, 4);
    uint32_t ph = ix * 73856093u ^ iy * 19349663u ^ iz * 83492791u;
    ph ^= ph >> 16; ph *= 0x45d9f3bu; ph ^= ph >> 16;
    float noise = (static_cast<float>(ph & 0xFF) / 255.0f - 0.5f) * 0.20f;
    auto clamp_u8 = [](float v) -> uint8_t {
        return static_cast<uint8_t>(std::max(0.0f, std::min(255.0f, v)));
    };

    for (int v = 0; v < 4; v++) {
        mesh.positions.push_back(cx + FACE_VERTS[face][v][0] * cell_size);
        mesh.positions.push_back(cy + FACE_VERTS[face][v][1] * cell_size);
        mesh.positions.push_back(cz + FACE_VERTS[face][v][2] * cell_size);

        mesh.normals.push_back(FACE_NORMAL[face][0]);
        mesh.normals.push_back(FACE_NORMAL[face][1]);
        mesh.normals.push_back(FACE_NORMAL[face][2]);

        mesh.colors.push_back(clamp_u8(col.r + col.r * noise));
        mesh.colors.push_back(clamp_u8(col.g + col.g * noise));
        mesh.colors.push_back(clamp_u8(col.b + col.b * noise));

        mesh.ao.push_back(ao_values[v]);
    }

    // Quad flip fix: choose diagonal that minimizes AO interpolation error
    // Compare ao[0]+ao[2] vs ao[1]+ao[3]
    if (ao_values[0] + ao_values[2] > ao_values[1] + ao_values[3]) {
        // Default diagonal: triangles (0,1,2) and (0,2,3)
        mesh.indices.push_back(base + 0);
        mesh.indices.push_back(base + 1);
        mesh.indices.push_back(base + 2);
        mesh.indices.push_back(base + 0);
        mesh.indices.push_back(base + 2);
        mesh.indices.push_back(base + 3);
    } else {
        // Flipped diagonal: triangles (1,2,3) and (1,3,0)
        mesh.indices.push_back(base + 1);
        mesh.indices.push_back(base + 2);
        mesh.indices.push_back(base + 3);
        mesh.indices.push_back(base + 1);
        mesh.indices.push_back(base + 3);
        mesh.indices.push_back(base + 0);
    }

    mesh.vertex_count += 4;
    mesh.index_count += 6;
}

// ============================================================================
// extract_surface_mesh
// ============================================================================

void extract_surface_mesh(SimpleMesh& mesh, const VoxelGrid& grid) {
    mesh.clear();

    for (int z = 0; z < grid.dim; z++) {
        for (int y = 0; y < grid.dim; y++) {
            for (int x = 0; x < grid.dim; x++) {
                VoxelCell cell = grid.get(x, y, z);
                MaterialId mat = static_cast<MaterialId>(cell.material_id);
                if (mat == MAT_AIR) continue;

                float cx = x * grid.cell_size;
                float cy = y * grid.cell_size;
                float cz = z * grid.cell_size;

                for (int face = 0; face < 6; face++) {
                    int nx = x + FACE_DIR[face][0];
                    int ny = y + FACE_DIR[face][1];
                    int nz = z + FACE_DIR[face][2];

                    VoxelCell neighbor = grid.get(nx, ny, nz);
                    if (neighbor.material_id == MAT_AIR) {
                        float ao_vals[4];
                        compute_face_ao(x, y, z, face, grid_is_opaque, &grid, ao_vals);
                        emit_face(mesh, cx, cy, cz, grid.cell_size, face, mat, ao_vals);
                    }
                }
            }
        }
    }
}

// ============================================================================
// extract_entity_mesh
// ============================================================================

void extract_entity_mesh(SimpleMesh& mesh, const PromotedEntity& entity) {
    mesh.clear();

    const VoxelSnapshot& snap = entity.snapshot;
    int count = static_cast<int>(snap.cells.size());

    // Build a lookup: for each cell, we need to know if neighbors exist.
    // Use a simple brute search for small snapshots, or build a spatial hash.
    // For now, use a 3D grid based on snapshot dims if available.

    // Determine cell_size from half_extents and snapshot dims
    // cell_size = (2 * half_extent) / dim for each axis
    float cell_size = 0.0f;
    if (snap.dim_x > 0)
        cell_size = (entity.half_extents.x * 2.0f) / static_cast<float>(snap.dim_x);
    else if (count > 0)
        cell_size = 0.05f; // fallback

    float half_cs = cell_size * 0.5f;

    // For neighbor checking: build a 3D occupancy grid from the snapshot
    // Map local_positions to grid indices
    // We'll use the snapshot dims to allocate a flat grid
    std::vector<bool> occupied(snap.dim_x * snap.dim_y * snap.dim_z, false);
    std::vector<int> cell_index_map(snap.dim_x * snap.dim_y * snap.dim_z, -1);

    // Compute grid origin from the local positions
    // The local positions are relative to CoM, so we need to find the min corner
    Vec3 grid_min = {0, 0, 0};
    if (count > 0) {
        grid_min = snap.local_positions[0];
        for (int i = 1; i < count; i++) {
            const Vec3& p = snap.local_positions[i];
            if (p.x < grid_min.x) grid_min.x = p.x;
            if (p.y < grid_min.y) grid_min.y = p.y;
            if (p.z < grid_min.z) grid_min.z = p.z;
        }
        // Adjust to cell corner (local_positions are cell centers)
        grid_min.x -= half_cs;
        grid_min.y -= half_cs;
        grid_min.z -= half_cs;
    }

    // Map each cell to a grid index
    for (int i = 0; i < count; i++) {
        const Vec3& p = snap.local_positions[i];
        int gx = static_cast<int>((p.x - grid_min.x - half_cs) / cell_size + 0.5f);
        int gy = static_cast<int>((p.y - grid_min.y - half_cs) / cell_size + 0.5f);
        int gz = static_cast<int>((p.z - grid_min.z - half_cs) / cell_size + 0.5f);

        if (gx >= 0 && gx < snap.dim_x &&
            gy >= 0 && gy < snap.dim_y &&
            gz >= 0 && gz < snap.dim_z) {
            int idx = gx + gy * snap.dim_x + gz * snap.dim_x * snap.dim_y;
            occupied[idx] = true;
            cell_index_map[idx] = i;
        }
    }

    // AO helper: check if grid cell is occupied (for entity AO computation)
    struct EntityAOCtx {
        const std::vector<bool>* occupied;
        int dim_x, dim_y, dim_z;
    };
    auto entity_is_opaque = [](int x, int y, int z, const void* ctx) -> bool {
        const EntityAOCtx* c = static_cast<const EntityAOCtx*>(ctx);
        if (x < 0 || x >= c->dim_x || y < 0 || y >= c->dim_y || z < 0 || z >= c->dim_z)
            return false;
        int idx = x + y * c->dim_x + z * c->dim_x * c->dim_y;
        return (*c->occupied)[idx];
    };
    EntityAOCtx ao_ctx = { &occupied, snap.dim_x, snap.dim_y, snap.dim_z };

    // For each occupied cell, check 6 neighbors
    for (int gz = 0; gz < snap.dim_z; gz++) {
        for (int gy = 0; gy < snap.dim_y; gy++) {
            for (int gx = 0; gx < snap.dim_x; gx++) {
                int idx = gx + gy * snap.dim_x + gz * snap.dim_x * snap.dim_y;
                if (!occupied[idx]) continue;

                int ci = cell_index_map[idx];
                MaterialId mat = static_cast<MaterialId>(snap.cells[ci].material_id);
                if (mat == MAT_AIR) continue;

                // Cell corner in local space
                const Vec3& center = snap.local_positions[ci];
                float cx = center.x - half_cs;
                float cy = center.y - half_cs;
                float cz_pos = center.z - half_cs;

                for (int face = 0; face < 6; face++) {
                    int nx = gx + FACE_DIR[face][0];
                    int ny = gy + FACE_DIR[face][1];
                    int nz = gz + FACE_DIR[face][2];

                    bool neighbor_solid = false;
                    if (nx >= 0 && nx < snap.dim_x &&
                        ny >= 0 && ny < snap.dim_y &&
                        nz >= 0 && nz < snap.dim_z) {
                        int nidx = nx + ny * snap.dim_x + nz * snap.dim_x * snap.dim_y;
                        neighbor_solid = occupied[nidx];
                    }

                    if (!neighbor_solid) {
                        float ao_vals[4];
                        compute_face_ao(gx, gy, gz, face, entity_is_opaque, &ao_ctx, ao_vals);
                        emit_face(mesh, cx, cy, cz_pos, cell_size, face, mat, ao_vals);
                    }
                }
            }
        }
    }
}

// ============================================================================
// Surface Nets — smooth isosurface extraction from voxel grid
// ============================================================================
// Produces a smooth, rounded mesh instead of blocky cube faces.
// Each edge-crossing cell gets one vertex at the average of edge crossings.
// Quads connect adjacent cells that share an edge crossing.

// Scalar field: 1.0 for solid, 0.0 for air. The isosurface is at 0.5.
static float scalar_at(const VoxelGrid& grid, int x, int y, int z) {
    if (!grid.in_bounds(x, y, z)) return 0.0f;
    return (grid.get(x, y, z).material_id != MAT_AIR) ? 1.0f : 0.0f;
}

// Get the dominant material at a grid cell (for coloring)
static MaterialId material_at(const VoxelGrid& grid, int x, int y, int z) {
    if (!grid.in_bounds(x, y, z)) return MAT_AIR;
    return static_cast<MaterialId>(grid.get(x, y, z).material_id);
}

// Compute AO for a surface nets vertex by sampling the 26-neighborhood
static float compute_surfnets_ao(const VoxelGrid& grid, int x, int y, int z) {
    int occluded = 0;
    int total = 0;
    for (int dz = -1; dz <= 1; dz++) {
        for (int dy = -1; dy <= 1; dy++) {
            for (int dx = -1; dx <= 1; dx++) {
                if (dx == 0 && dy == 0 && dz == 0) continue;
                total++;
                int nx = x + dx, ny = y + dy, nz = z + dz;
                if (grid.in_bounds(nx, ny, nz) && grid.get(nx, ny, nz).material_id != MAT_AIR) {
                    occluded++;
                }
            }
        }
    }
    // Map: 0 neighbors = fully lit (1.0), 26 neighbors = fully dark
    // Use a smooth curve similar to AO_CURVE
    float ratio = static_cast<float>(occluded) / static_cast<float>(total);
    return 1.0f - ratio * 0.7f; // darken up to 70% for fully embedded
}

void extract_surface_nets(SimpleMesh& mesh, const VoxelGrid& grid) {
    mesh.clear();

    int dim = grid.dim;
    float cs = grid.cell_size;

    // Phase 1: For each cell, determine if it straddles the isosurface.
    // If so, compute a vertex position as the average of edge-crossing points.
    // vertex_index[z][y][x] = index into mesh vertices, or -1
    int total = (dim + 1) * (dim + 1) * (dim + 1);
    std::vector<int32_t> vertex_index(total, -1);

    auto idx3 = [&](int x, int y, int z) -> int {
        return x + y * (dim + 1) + z * (dim + 1) * (dim + 1);
    };

    // The scalar field is sampled at grid corners (dim+1 per axis).
    // A cell (x,y,z) has 8 corners at (x..x+1, y..y+1, z..z+1) in grid units.
    // We iterate over all cells defined by corners [0..dim] in each axis.

    // Corner offsets for a unit cube
    static constexpr int CORNER[8][3] = {
        {0,0,0}, {1,0,0}, {0,1,0}, {1,1,0},
        {0,0,1}, {1,0,1}, {0,1,1}, {1,1,1},
    };

    // 12 edges of a cube: pairs of corner indices
    static constexpr int EDGE[12][2] = {
        {0,1}, {2,3}, {4,5}, {6,7},  // X-axis edges
        {0,2}, {1,3}, {4,6}, {5,7},  // Y-axis edges
        {0,4}, {1,5}, {2,6}, {3,7},  // Z-axis edges
    };

    for (int z = 0; z < dim; z++) {
        for (int y = 0; y < dim; y++) {
            for (int x = 0; x < dim; x++) {
                // Sample 8 corners of this cell
                float corners[8];
                for (int c = 0; c < 8; c++) {
                    corners[c] = scalar_at(grid, x + CORNER[c][0], y + CORNER[c][1], z + CORNER[c][2]);
                }

                // Check if cell straddles isosurface (some corners in, some out)
                int inside_mask = 0;
                for (int c = 0; c < 8; c++) {
                    if (corners[c] > 0.5f) inside_mask |= (1 << c);
                }
                if (inside_mask == 0 || inside_mask == 0xFF) continue; // all in or all out

                // Compute vertex as average of edge-crossing points
                float px = 0, py = 0, pz = 0;
                int edge_count = 0;

                for (int e = 0; e < 12; e++) {
                    int c0 = EDGE[e][0], c1 = EDGE[e][1];
                    float v0 = corners[c0], v1 = corners[c1];
                    // Edge crosses isosurface if one corner is in and one is out
                    if ((v0 > 0.5f) != (v1 > 0.5f)) {
                        // Interpolate crossing point
                        float t = (0.5f - v0) / (v1 - v0);
                        float ex = static_cast<float>(CORNER[c0][0]) + t * static_cast<float>(CORNER[c1][0] - CORNER[c0][0]);
                        float ey = static_cast<float>(CORNER[c0][1]) + t * static_cast<float>(CORNER[c1][1] - CORNER[c0][1]);
                        float ez = static_cast<float>(CORNER[c0][2]) + t * static_cast<float>(CORNER[c1][2] - CORNER[c0][2]);
                        px += ex; py += ey; pz += ez;
                        edge_count++;
                    }
                }

                if (edge_count == 0) continue;
                float inv = 1.0f / static_cast<float>(edge_count);
                px *= inv; py *= inv; pz *= inv;

                // Convert to world space
                float wx = (static_cast<float>(x) + px) * cs;
                float wy = (static_cast<float>(y) + py) * cs;
                float wz = (static_cast<float>(z) + pz) * cs;

                // Determine dominant material from the solid corners
                MaterialId dominant_mat = MAT_STONE;
                for (int c = 0; c < 8; c++) {
                    if (corners[c] > 0.5f) {
                        MaterialId m = material_at(grid, x + CORNER[c][0], y + CORNER[c][1], z + CORNER[c][2]);
                        if (m != MAT_AIR) { dominant_mat = m; break; }
                    }
                }

                // Per-vertex color with noise variation
                const MaterialColor& col = MATERIAL_COLORS[dominant_mat];
                uint32_t hash = static_cast<uint32_t>(x) * 73856093u ^
                                static_cast<uint32_t>(y) * 19349663u ^
                                static_cast<uint32_t>(z) * 83492791u;
                hash ^= hash >> 16; hash *= 0x45d9f3bu; hash ^= hash >> 16;
                float noise = (static_cast<float>(hash & 0xFF) / 255.0f - 0.5f) * 0.15f;
                auto clamp_u8 = [](float v) -> uint8_t {
                    return static_cast<uint8_t>(std::max(0.0f, std::min(255.0f, v)));
                };

                // Store vertex
                uint32_t vi = mesh.vertex_count;
                vertex_index[idx3(x, y, z)] = static_cast<int32_t>(vi);

                mesh.positions.push_back(wx);
                mesh.positions.push_back(wy);
                mesh.positions.push_back(wz);
                // Normals computed later (gradient)
                mesh.normals.push_back(0.0f);
                mesh.normals.push_back(0.0f);
                mesh.normals.push_back(0.0f);

                mesh.colors.push_back(clamp_u8(col.r + col.r * noise));
                mesh.colors.push_back(clamp_u8(col.g + col.g * noise));
                mesh.colors.push_back(clamp_u8(col.b + col.b * noise));

                float ao_val = compute_surfnets_ao(grid, x, y, z);
                mesh.ao.push_back(ao_val);

                mesh.material_ids.push_back(static_cast<float>(dominant_mat));

                mesh.vertex_count++;
            }
        }
    }

    // Phase 2: Connect vertices with quads.
    // For each grid edge that crosses the isosurface, the 4 cells sharing
    // that edge form a quad ring. The cells must be ordered as a proper cycle.
    //
    // For X-edge from (x,y,z) to (x+1,y,z): ring in YZ plane
    //   cells: (x, y, z) → (x, y, z-1) → (x, y-1, z-1) → (x, y-1, z)
    // For Y-edge from (x,y,z) to (x,y+1,z): ring in XZ plane
    //   cells: (x, y, z) → (x-1, y, z) → (x-1, y, z-1) → (x, y, z-1)
    // For Z-edge from (x,y,z) to (x,y,z+1): ring in XY plane
    //   cells: (x, y, z) → (x, y-1, z) → (x-1, y-1, z) → (x-1, y, z)

    static constexpr int QUAD_RING[3][4][3] = {
        // X-axis edge: ring ordered CCW when viewed from +X
        {{0,0,0}, {0,0,-1}, {0,-1,-1}, {0,-1,0}},
        // Y-axis edge: ring ordered CCW when viewed from +Y
        {{0,0,0}, {-1,0,0}, {-1,0,-1}, {0,0,-1}},
        // Z-axis edge: ring ordered CCW when viewed from +Z
        {{0,0,0}, {0,-1,0}, {-1,-1,0}, {-1,0,0}},
    };
    static constexpr int AXIS_DIR[3][3] = {{1,0,0}, {0,1,0}, {0,0,1}};

    for (int z = 0; z < dim; z++) {
        for (int y = 0; y < dim; y++) {
            for (int x = 0; x < dim; x++) {
                for (int axis = 0; axis < 3; axis++) {
                    int nx = x + AXIS_DIR[axis][0];
                    int ny = y + AXIS_DIR[axis][1];
                    int nz = z + AXIS_DIR[axis][2];

                    float v0 = scalar_at(grid, x, y, z);
                    float v1 = scalar_at(grid, nx, ny, nz);
                    if ((v0 > 0.5f) == (v1 > 0.5f)) continue;

                    // Gather the 4 cell vertices forming a ring around this edge
                    int32_t quad[4] = {-1, -1, -1, -1};
                    bool valid = true;
                    for (int q = 0; q < 4; q++) {
                        int cx = x + QUAD_RING[axis][q][0];
                        int cy = y + QUAD_RING[axis][q][1];
                        int cz = z + QUAD_RING[axis][q][2];
                        if (cx < 0 || cx >= dim || cy < 0 || cy >= dim || cz < 0 || cz >= dim) {
                            valid = false;
                            break;
                        }
                        quad[q] = vertex_index[idx3(cx, cy, cz)];
                        if (quad[q] < 0) { valid = false; break; }
                    }
                    if (!valid) continue;

                    // Emit quad as two triangles.
                    // The ring is ordered CCW when viewed from the positive axis direction.
                    // If v0 is solid (inside), the face normal should point from v0 to v1
                    // (along +axis), so the CCW winding is correct for front-facing.
                    // If v1 is solid, reverse the winding.
                    if (v0 > 0.5f) {
                        mesh.indices.push_back(static_cast<uint32_t>(quad[0]));
                        mesh.indices.push_back(static_cast<uint32_t>(quad[1]));
                        mesh.indices.push_back(static_cast<uint32_t>(quad[2]));
                        mesh.indices.push_back(static_cast<uint32_t>(quad[0]));
                        mesh.indices.push_back(static_cast<uint32_t>(quad[2]));
                        mesh.indices.push_back(static_cast<uint32_t>(quad[3]));
                    } else {
                        mesh.indices.push_back(static_cast<uint32_t>(quad[2]));
                        mesh.indices.push_back(static_cast<uint32_t>(quad[1]));
                        mesh.indices.push_back(static_cast<uint32_t>(quad[0]));
                        mesh.indices.push_back(static_cast<uint32_t>(quad[3]));
                        mesh.indices.push_back(static_cast<uint32_t>(quad[2]));
                        mesh.indices.push_back(static_cast<uint32_t>(quad[0]));
                    }
                    mesh.index_count += 6;
                }
            }
        }
    }

    // Phase 3: Compute smooth normals via central-difference gradient of scalar field.
    for (uint32_t i = 0; i < mesh.vertex_count; i++) {
        float wx = mesh.positions[i * 3 + 0];
        float wy = mesh.positions[i * 3 + 1];
        float wz = mesh.positions[i * 3 + 2];

        // Convert back to grid-space for gradient sampling
        float gx = wx / cs;
        float gy = wy / cs;
        float gz = wz / cs;

        // Sample scalar field at +/- epsilon in each axis (use 1.0 grid units)
        float eps = 1.0f;
        auto sample = [&](float sx, float sy, float sz) -> float {
            int ix = static_cast<int>(sx);
            int iy = static_cast<int>(sy);
            int iz = static_cast<int>(sz);
            return scalar_at(grid, ix, iy, iz);
        };

        float dfdx = sample(gx + eps, gy, gz) - sample(gx - eps, gy, gz);
        float dfdy = sample(gx, gy + eps, gz) - sample(gx, gy - eps, gz);
        float dfdz = sample(gx, gy, gz + eps) - sample(gx, gy, gz - eps);

        // Gradient points from low to high (air to solid), negate for outward normal
        Vec3 grad = {-dfdx, -dfdy, -dfdz};
        Vec3 n = norm(grad);
        if (len_sq(n) < 0.001f) n = {0, 1, 0}; // fallback

        mesh.normals[i * 3 + 0] = n.x;
        mesh.normals[i * 3 + 1] = n.y;
        mesh.normals[i * 3 + 2] = n.z;
    }
}

// ============================================================================
// Smoothed surface extraction — face mesh + vertex welding + Laplacian relaxation
// ============================================================================

#include <unordered_map>

void extract_smoothed_surface(SimpleMesh& mesh, const VoxelGrid& grid,
                              int smooth_iterations, float smooth_factor) {
    // Step 1: Extract the normal face-based surface mesh (4 verts per face, unshared)
    SimpleMesh raw;
    extract_surface_mesh(raw, grid);
    if (raw.vertex_count == 0) return;

    // Step 2: Weld coincident vertices (merge vertices at identical positions)
    // Use spatial hashing on quantized positions.
    float cs = grid.cell_size;
    float quant = cs * 0.01f; // quantization epsilon

    auto hash_pos = [quant](float x, float y, float z) -> uint64_t {
        int64_t ix = static_cast<int64_t>(x / quant + 0.5f);
        int64_t iy = static_cast<int64_t>(y / quant + 0.5f);
        int64_t iz = static_cast<int64_t>(z / quant + 0.5f);
        // Combine into 64-bit hash
        uint64_t h = static_cast<uint64_t>(ix + 100000) * 73856093ULL ^
                     static_cast<uint64_t>(iy + 100000) * 19349663ULL ^
                     static_cast<uint64_t>(iz + 100000) * 83492791ULL;
        return h;
    };

    std::unordered_map<uint64_t, uint32_t> pos_to_welded;
    std::vector<uint32_t> old_to_new(raw.vertex_count);
    uint32_t welded_count = 0;

    mesh.clear();

    for (uint32_t i = 0; i < raw.vertex_count; i++) {
        float px = raw.positions[i*3+0];
        float py = raw.positions[i*3+1];
        float pz = raw.positions[i*3+2];
        uint64_t h = hash_pos(px, py, pz);

        auto it = pos_to_welded.find(h);
        if (it != pos_to_welded.end()) {
            old_to_new[i] = it->second;
        } else {
            uint32_t wi = welded_count++;
            pos_to_welded[h] = wi;
            old_to_new[i] = wi;

            mesh.positions.push_back(px);
            mesh.positions.push_back(py);
            mesh.positions.push_back(pz);
            mesh.normals.push_back(0); mesh.normals.push_back(0); mesh.normals.push_back(0);
            mesh.colors.push_back(raw.colors[i*3+0]);
            mesh.colors.push_back(raw.colors[i*3+1]);
            mesh.colors.push_back(raw.colors[i*3+2]);
            float ao_val = (i < raw.ao.size()) ? raw.ao[i] : 1.0f;
            mesh.ao.push_back(ao_val);

            // Material ID from grid position
            // Offset by half-cell inward: face vertices sit on cell boundaries,
            // so a raw position lookup can land in the AIR neighbor.
            // Use floor((pos - half_cs) / cs + 0.5) to snap to nearest solid cell.
            float hcs = cs * 0.5f;
            int gx = static_cast<int>((px + hcs) / cs);
            int gy = static_cast<int>((py + hcs) / cs);
            int gz = static_cast<int>((pz + hcs) / cs);
            // Clamp to grid bounds
            gx = std::max(0, std::min(gx, grid.dim - 1));
            gy = std::max(0, std::min(gy, grid.dim - 1));
            gz = std::max(0, std::min(gz, grid.dim - 1));
            float mat = static_cast<float>(MAT_STONE);
            if (grid.in_bounds(gx, gy, gz)) {
                uint8_t mid = grid.get(gx, gy, gz).material_id;
                // Only use grid material if it's not AIR; fall back to STONE
                if (mid != MAT_AIR) {
                    mat = static_cast<float>(mid);
                }
            }
            mesh.material_ids.push_back(mat);
        }
    }
    mesh.vertex_count = welded_count;

    // Remap indices
    for (uint32_t i = 0; i < raw.index_count; i++) {
        mesh.indices.push_back(old_to_new[raw.indices[i]]);
    }
    mesh.index_count = raw.index_count;

    // Step 3: Build adjacency from welded mesh (proper cross-face connectivity)
    std::vector<std::vector<uint32_t>> adj(welded_count);
    for (uint32_t i = 0; i + 2 < mesh.index_count; i += 3) {
        uint32_t i0 = mesh.indices[i], i1 = mesh.indices[i+1], i2 = mesh.indices[i+2];
        adj[i0].push_back(i1); adj[i0].push_back(i2);
        adj[i1].push_back(i0); adj[i1].push_back(i2);
        adj[i2].push_back(i0); adj[i2].push_back(i1);
    }

    // Step 4: Laplacian smoothing with Taubin shrink-back
    // Standard Laplacian shrinks the mesh. Use Taubin method:
    // alternate positive smoothing (lambda) with negative smoothing (mu) to prevent shrinking.
    float lambda = smooth_factor;
    float mu = -(smooth_factor + 0.05f); // slightly more than -lambda for stability

    std::vector<float> new_pos(welded_count * 3);
    for (int iter = 0; iter < smooth_iterations; iter++) {
        float factor = (iter % 2 == 0) ? lambda : mu;
        for (uint32_t v = 0; v < welded_count; v++) {
            if (adj[v].empty()) {
                new_pos[v*3+0] = mesh.positions[v*3+0];
                new_pos[v*3+1] = mesh.positions[v*3+1];
                new_pos[v*3+2] = mesh.positions[v*3+2];
                continue;
            }
            float ax = 0, ay = 0, az = 0;
            for (uint32_t n : adj[v]) {
                ax += mesh.positions[n*3+0];
                ay += mesh.positions[n*3+1];
                az += mesh.positions[n*3+2];
            }
            float inv = 1.0f / static_cast<float>(adj[v].size());
            ax *= inv; ay *= inv; az *= inv;
            new_pos[v*3+0] = mesh.positions[v*3+0] + factor * (ax - mesh.positions[v*3+0]);
            new_pos[v*3+1] = mesh.positions[v*3+1] + factor * (ay - mesh.positions[v*3+1]);
            new_pos[v*3+2] = mesh.positions[v*3+2] + factor * (az - mesh.positions[v*3+2]);
        }
        std::memcpy(mesh.positions.data(), new_pos.data(), welded_count * 3 * sizeof(float));
    }

    // Step 5: Recompute normals from smoothed geometry (area-weighted)
    std::memset(mesh.normals.data(), 0, welded_count * 3 * sizeof(float));
    for (uint32_t i = 0; i + 2 < mesh.index_count; i += 3) {
        uint32_t i0 = mesh.indices[i], i1 = mesh.indices[i+1], i2 = mesh.indices[i+2];
        Vec3 p0 = {mesh.positions[i0*3], mesh.positions[i0*3+1], mesh.positions[i0*3+2]};
        Vec3 p1 = {mesh.positions[i1*3], mesh.positions[i1*3+1], mesh.positions[i1*3+2]};
        Vec3 p2 = {mesh.positions[i2*3], mesh.positions[i2*3+1], mesh.positions[i2*3+2]};
        Vec3 e1 = p1 - p0, e2 = p2 - p0;
        Vec3 fn = cross(e1, e2);
        for (uint32_t vi : {i0, i1, i2}) {
            mesh.normals[vi*3+0] += fn.x;
            mesh.normals[vi*3+1] += fn.y;
            mesh.normals[vi*3+2] += fn.z;
        }
    }
    for (uint32_t v = 0; v < welded_count; v++) {
        Vec3 n = {mesh.normals[v*3], mesh.normals[v*3+1], mesh.normals[v*3+2]};
        n = norm(n);
        if (len_sq(n) < 0.001f) n = {0, 1, 0};
        mesh.normals[v*3+0] = n.x;
        mesh.normals[v*3+1] = n.y;
        mesh.normals[v*3+2] = n.z;
    }
}
