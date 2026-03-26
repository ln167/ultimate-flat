#include "mfd/mesh_extract.h"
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
    {160, 160, 170},   // STONE
    {140, 100,  60},   // WOOD
    {100,  80,  50},   // SOIL
    { 60, 120, 200},   // WATER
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
// Helpers
// ============================================================================

static void emit_face(SimpleMesh& mesh, float cx, float cy, float cz,
                       float cell_size, int face, MaterialId mat) {
    const MaterialColor& col = MATERIAL_COLORS[mat];
    uint32_t base = mesh.vertex_count;

    for (int v = 0; v < 4; v++) {
        mesh.positions.push_back(cx + FACE_VERTS[face][v][0] * cell_size);
        mesh.positions.push_back(cy + FACE_VERTS[face][v][1] * cell_size);
        mesh.positions.push_back(cz + FACE_VERTS[face][v][2] * cell_size);

        mesh.normals.push_back(FACE_NORMAL[face][0]);
        mesh.normals.push_back(FACE_NORMAL[face][1]);
        mesh.normals.push_back(FACE_NORMAL[face][2]);

        mesh.colors.push_back(col.r);
        mesh.colors.push_back(col.g);
        mesh.colors.push_back(col.b);
    }

    // Two triangles: 0-1-2 and 0-2-3
    mesh.indices.push_back(base + 0);
    mesh.indices.push_back(base + 1);
    mesh.indices.push_back(base + 2);
    mesh.indices.push_back(base + 0);
    mesh.indices.push_back(base + 2);
    mesh.indices.push_back(base + 3);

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

                    // Emit face if neighbor is air or out of bounds
                    VoxelCell neighbor = grid.get(nx, ny, nz);
                    if (neighbor.material_id == MAT_AIR) {
                        emit_face(mesh, cx, cy, cz, grid.cell_size, face, mat);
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
                        emit_face(mesh, cx, cy, cz_pos, cell_size, face, mat);
                    }
                }
            }
        }
    }
}
