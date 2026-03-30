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
    {160, 160, 170},   // STONE  — light gray
    {140, 100,  60},   // WOOD   — brown
    {100,  80,  50},   // SOIL   — dark brown
    { 60, 120, 200},   // WATER  — blue
    {120, 115, 100},   // SHALE  — layered gray-brown
    {190, 170, 130},   // SANDSTONE — sandy beige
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
    float noise = (static_cast<float>(ph & 0xFF) / 255.0f - 0.5f) * 0.15f;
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
                        float ao_vals[4] = {1.0f, 1.0f, 1.0f, 1.0f}; // no AO for entities (TODO)
                        emit_face(mesh, cx, cy, cz_pos, cell_size, face, mat, ao_vals);
                    }
                }
            }
        }
    }
}
