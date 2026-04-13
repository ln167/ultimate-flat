// Boulder Demo — Deferred voxel renderer test
//
// Creates a rectangular slab-like stone boulder (broken rock chunk),
// renders it with the deferred pipeline from an isometric camera angle,
// and saves a screenshot to test_results/rock_render.bmp.
//
// Usage: boulder_demo [--interactive]
//   Default: render one frame, save screenshot, exit.
//   --interactive: open window for orbiting the camera.

#include "render/deferred_renderer.h"
#include "mfd/voxel_grid.h"
#include "mfd/mesh_extract.h"
#include "mfd/materials.h"
#include "mfd/simulation.h"
#include "game_math.h"
#include "log.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <cmath>
#include <cstring>

static const float PI = 3.14159265358979323846f;

// ── Boulder generation ──
// Rectangular slab with rounded edges and selective noise on "broken" faces.
// Real rocks are rough slabs, NOT spheres. Think of a chunk broken off a cliff:
//   - Some faces nearly flat (bedding planes, original surfaces)
//   - Other faces jagged (fracture faces)
//   - Overall shape: roughly 2:1:1 proportions (wider than tall)

static bool s_use_sphere = false;    // set true for texture comparison mode
static bool s_use_rock = false;     // set true for Pride Rock low-poly mode
static bool s_use_tile = false;     // set true for flat tile-only mode
static bool s_albedo_only = false;   // set true for albedo-only diagnostic mode
static bool s_use_fracture = false;  // set true for XPBD fracture visualization mode

// ── UV sphere mesh generation ──
// Generates a proper geometric sphere directly as a SimpleMesh (bypasses voxel grid).
// This gives a perfectly smooth sphere for texture comparison -- no voxel artifacts.
// slices = longitudinal divisions, stacks = latitudinal divisions.

static void generate_uv_sphere(SimpleMesh& mesh, float radius, Vec3 center,
                                int slices, int stacks, uint8_t mat_id) {
    mesh.clear();

    uint32_t vert_count = static_cast<uint32_t>((stacks + 1) * (slices + 1));
    uint32_t tri_count = static_cast<uint32_t>(stacks * slices * 2);
    uint32_t idx_count = tri_count * 3;

    mesh.positions.resize(vert_count * 3);
    mesh.normals.resize(vert_count * 3);
    mesh.colors.resize(vert_count * 3);
    mesh.ao.resize(vert_count);
    mesh.material_ids.resize(vert_count);
    mesh.indices.resize(idx_count);
    mesh.vertex_count = vert_count;
    mesh.index_count = idx_count;

    // Generate vertices: iterate latitudes (stacks) and longitudes (slices)
    uint32_t vi = 0;
    for (int lat = 0; lat <= stacks; lat++) {
        float theta = static_cast<float>(lat) * PI / static_cast<float>(stacks);
        float sin_theta = std::sin(theta);
        float cos_theta = std::cos(theta);

        for (int lon = 0; lon <= slices; lon++) {
            float phi = static_cast<float>(lon) * 2.0f * PI / static_cast<float>(slices);
            float sin_phi = std::sin(phi);
            float cos_phi = std::cos(phi);

            // Normal = unit sphere direction
            float nx = sin_theta * cos_phi;
            float ny = cos_theta;
            float nz = sin_theta * sin_phi;

            // Position = center + radius * normal
            mesh.positions[vi * 3 + 0] = center.x + radius * nx;
            mesh.positions[vi * 3 + 1] = center.y + radius * ny;
            mesh.positions[vi * 3 + 2] = center.z + radius * nz;

            mesh.normals[vi * 3 + 0] = nx;
            mesh.normals[vi * 3 + 1] = ny;
            mesh.normals[vi * 3 + 2] = nz;

            // Vertex color: neutral gray (texture will override via triplanar)
            mesh.colors[vi * 3 + 0] = 128;
            mesh.colors[vi * 3 + 1] = 128;
            mesh.colors[vi * 3 + 2] = 128;

            mesh.ao[vi] = 1.0f;  // no vertex AO on a clean sphere
            mesh.material_ids[vi] = static_cast<float>(mat_id);

            vi++;
        }
    }

    // Generate indices (two triangles per quad, CCW winding)
    uint32_t ii = 0;
    for (int lat = 0; lat < stacks; lat++) {
        for (int lon = 0; lon < slices; lon++) {
            uint32_t cur = static_cast<uint32_t>(lat * (slices + 1) + lon);
            uint32_t next = cur + static_cast<uint32_t>(slices + 1);

            // Triangle 1 (CCW when viewed from outside)
            mesh.indices[ii++] = cur;
            mesh.indices[ii++] = next;
            mesh.indices[ii++] = cur + 1;

            // Triangle 2
            mesh.indices[ii++] = cur + 1;
            mesh.indices[ii++] = next;
            mesh.indices[ii++] = next + 1;
        }
    }
}

static void generate_boulder(VoxelGrid& grid) {
    int dim = grid.dim;
    float cs = grid.cell_size;
    float half = dim * cs * 0.5f;

    // Center of the boulder
    float cx = half, cy = half, cz = half;

    // Simple sphere mode for texture comparison (matches Poly Haven preview)
    if (s_use_sphere) {
        float radius = half * 0.75f;
        for (int z = 0; z < dim; z++)
            for (int y = 0; y < dim; y++)
                for (int x = 0; x < dim; x++) {
                    Vec3 pos = grid.cell_center(x, y, z);
                    float dx = pos.x - cx, dy = pos.y - cy, dz = pos.z - cz;
                    float dist = std::sqrt(dx*dx + dy*dy + dz*dz);
                    if (dist < radius) {
                        grid.set(x, y, z, {static_cast<uint8_t>(MAT_STONE), 0, CELL_ACTIVE});
                    }
                }
        return;
    }

    // Rectangular slab dimensions: ~1.2m x 0.6m x 0.8m
    // In grid coords, fill roughly 60% x 30% x 40% of grid
    float hx = half * 0.60f;  // half-extent X (wide)
    float hy = half * 0.30f;  // half-extent Y (short — slab)
    float hz = half * 0.42f;  // half-extent Z (medium)

    // Edge rounding radius — knock off sharp 90-degree corners
    float round_r = half * 0.06f;

    // Deterministic pseudo-random via simple LCG
    auto rng = [](uint32_t& seed) -> float {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<float>(seed & 0xFFFF) / 65535.0f;
    };

    // 3D noise function for displacement (simple hash-based)
    auto noise3 = [](float x, float y, float z) -> float {
        // Simple 3D noise using hash
        int ix = static_cast<int>(std::floor(x));
        int iy = static_cast<int>(std::floor(y));
        int iz = static_cast<int>(std::floor(z));
        float fx = x - std::floor(x);
        float fy = y - std::floor(y);
        float fz = z - std::floor(z);
        // Smooth interpolation
        fx = fx * fx * (3.0f - 2.0f * fx);
        fy = fy * fy * (3.0f - 2.0f * fy);
        fz = fz * fz * (3.0f - 2.0f * fz);

        auto hash = [](int x, int y, int z) -> float {
            uint32_t h = static_cast<uint32_t>(x * 374761393 + y * 668265263 + z * 1274126177);
            h = (h ^ (h >> 13)) * 1274126177u;
            h ^= h >> 16;
            return static_cast<float>(h & 0xFFFF) / 65535.0f;
        };

        float v000 = hash(ix, iy, iz);
        float v100 = hash(ix+1, iy, iz);
        float v010 = hash(ix, iy+1, iz);
        float v110 = hash(ix+1, iy+1, iz);
        float v001 = hash(ix, iy, iz+1);
        float v101 = hash(ix+1, iy, iz+1);
        float v011 = hash(ix, iy+1, iz+1);
        float v111 = hash(ix+1, iy+1, iz+1);

        float v00 = v000 + (v100 - v000) * fx;
        float v10 = v010 + (v110 - v010) * fx;
        float v01 = v001 + (v101 - v001) * fx;
        float v11 = v011 + (v111 - v011) * fx;

        float v0 = v00 + (v10 - v00) * fy;
        float v1 = v01 + (v11 - v01) * fy;

        return v0 + (v1 - v0) * fz;
    };

    // FBM (3 octaves)
    auto fbm3 = [&noise3](float x, float y, float z) -> float {
        float val = 0.0f;
        float amp = 1.0f;
        float freq = 1.0f;
        for (int i = 0; i < 3; i++) {
            val += noise3(x * freq, y * freq, z * freq) * amp;
            amp *= 0.5f;
            freq *= 2.0f;
        }
        return val / 1.75f; // normalize to ~[0,1]
    };

    // Determine which faces are "broken" vs "flat" (bedding planes).
    // Flat faces: top (+Y), bottom (-Y), back (-Z) — original bedding / cliff face
    // Broken faces: front (+Z), left (-X), right (+X) — fracture faces
    // This is the key insight: noise is NOT uniform.

    for (int z = 0; z < dim; z++) {
        for (int y = 0; y < dim; y++) {
            for (int x = 0; x < dim; x++) {
                Vec3 pos = grid.cell_center(x, y, z);
                float dx = pos.x - cx;
                float dy = pos.y - cy;
                float dz = pos.z - cz;

                // Rounded box SDF: box with rounded edges
                // SDF of a box is max(|d|-h, 0) for each axis, then combine
                float qx = std::abs(dx) - hx;
                float qy = std::abs(dy) - hy;
                float qz = std::abs(dz) - hz;

                // Rounded box distance (negative = inside)
                float outside_dist = std::sqrt(
                    std::max(qx, 0.0f) * std::max(qx, 0.0f) +
                    std::max(qy, 0.0f) * std::max(qy, 0.0f) +
                    std::max(qz, 0.0f) * std::max(qz, 0.0f)
                );
                float inside_dist = std::min(std::max(qx, std::max(qy, qz)), 0.0f);
                float box_sdf = outside_dist + inside_dist - round_r;

                if (box_sdf > cs * 2.0f) continue; // well outside — skip

                // Determine noise displacement based on which face we're near
                float displacement = 0.0f;

                // Only apply noise near the "broken" faces
                // Broken faces: +X, -X, +Z (front and sides)
                // Use proximity-to-face to mask noise — only near the surface
                float surface_prox = std::max(0.0f, 1.0f - std::abs(box_sdf) / (cs * 5.0f));

                if (surface_prox > 0.0f) {
                    // Broken face mask: strong noise on +X, -X, +Z faces
                    float broken_mask = 0.0f;

                    // Near +X face (right side — broken)
                    if (dx > hx * 0.5f) {
                        float face_nearness = std::max(0.0f, (dx - hx * 0.5f) / (hx * 0.5f));
                        broken_mask = std::max(broken_mask, face_nearness);
                    }
                    // Near -X face (left side — broken)
                    if (dx < -hx * 0.5f) {
                        float face_nearness = std::max(0.0f, (-dx - hx * 0.5f) / (hx * 0.5f));
                        broken_mask = std::max(broken_mask, face_nearness);
                    }
                    // Near +Z face (front — broken)
                    if (dz > hz * 0.3f) {
                        float face_nearness = std::max(0.0f, (dz - hz * 0.3f) / (hz * 0.7f));
                        broken_mask = std::max(broken_mask, face_nearness);
                    }

                    // Jagged noise on broken faces (larger displacement)
                    float noise_scale = 8.0f; // noise frequency
                    float n1 = fbm3(pos.x * noise_scale, pos.y * noise_scale, pos.z * noise_scale);
                    float n2 = noise3(pos.x * noise_scale * 2.3f + 7.1f,
                                      pos.y * noise_scale * 2.3f + 3.2f,
                                      pos.z * noise_scale * 2.3f + 5.8f);

                    // Large displacement on broken faces, nearly zero on flat faces
                    displacement = (n1 * 0.6f + n2 * 0.4f - 0.5f) * cs * 4.5f * broken_mask;

                    // Very subtle noise on flat faces (top, bottom, back)
                    // Just enough to not look perfectly CNC-machined
                    float flat_noise = noise3(pos.x * 15.0f, pos.y * 15.0f, pos.z * 15.0f);
                    float flat_mask = std::max(0.0f, 1.0f - broken_mask);
                    displacement += (flat_noise - 0.5f) * cs * 0.3f * flat_mask;
                }

                // Apply displacement to SDF
                float final_sdf = box_sdf - displacement;

                if (final_sdf > 0.0f) continue; // outside the rock

                VoxelCell cell;
                cell.material_id = MAT_STONE;
                cell.damage = 0;
                cell.flags = CELL_ACTIVE;

                // Mix in some material variation: shale veins, sandstone patches
                uint32_t mhash = static_cast<uint32_t>(x + y * 7 + z * 13) * 2654435761u;
                mhash ^= mhash >> 16;
                float mval = static_cast<float>(mhash & 0xFFFF) / 65535.0f;

                // Horizontal shale layers (more prominent in a slab)
                int mid_y = dim / 2;
                if (y >= mid_y - 2 && y <= mid_y + 1 && mval > 0.25f) {
                    cell.material_id = MAT_SHALE;
                }
                // Scattered sandstone
                else if (mval > 0.92f) {
                    cell.material_id = MAT_SANDSTONE;
                }

                grid.set(x, y, z, cell);
            }
        }
    }
}

// ── Ground plane generation ──
// Simple flat ground plane as a voxel slab (1-2 cells thick)

static void generate_ground_plane(SimpleMesh& mesh, float extent, float y_pos) {
    // 2 triangles forming a large flat quad
    // Dark brown/gray ground surface
    float hw = extent; // half-width

    // Positions (2 triangles, 4 unique vertices)
    float positions[] = {
        -hw, y_pos, -hw,
         hw, y_pos, -hw,
         hw, y_pos,  hw,
        -hw, y_pos,  hw,
    };
    float normals[] = {
        0, 1, 0,
        0, 1, 0,
        0, 1, 0,
        0, 1, 0,
    };
    // Ground color: quite dark in linear space to not overpower the rock.
    // These go through /255 -> linear albedo. With sun_intensity=8 and
    // Reinhard tonemapping, even low values produce visible brightness.
    uint8_t colors[] = {
        12, 11, 9,
        12, 11, 9,
        12, 11, 9,
        12, 11, 9,
    };
    float ao_vals[] = { 1.0f, 1.0f, 1.0f, 1.0f };
    float mat_ids[] = { 3.0f, 3.0f, 3.0f, 3.0f }; // soil material (non-rock, uses vertex color)

    uint32_t indices[] = { 0, 2, 1, 0, 3, 2 }; // CCW winding from above

    mesh.vertex_count = 4;
    mesh.index_count = 6;

    mesh.positions.assign(positions, positions + 12);
    mesh.normals.assign(normals, normals + 12);
    mesh.colors.assign(colors, colors + 12);
    mesh.ao.assign(ao_vals, ao_vals + 4);
    mesh.material_ids.assign(mat_ids, mat_ids + 4);
    mesh.indices.assign(indices, indices + 6);
}

// ── Pride Rock mesh (~24 triangles) ──
// A dramatic angular rock formation — wide base, overhanging top, like Lion King's Pride Rock.
// Low poly on purpose: the PBR texture does all the visual work.

static void generate_pride_rock(SimpleMesh& mesh, float scale) {
    // Pride Rock: dramatic angular formation with overhang, ledges, stepped faces.
    // ~25 vertices, ~60-70 triangles. Low-poly but enough for a convincing silhouette.
    struct V { float x, y, z; };
    V verts[] = {
        // Base footprint (wide, irregular, ground level)
        {-1.5f, 0.0f, -1.0f},  // 0  back-left
        { 0.0f, 0.0f, -1.2f},  // 1  back-center
        { 1.6f, 0.0f, -0.9f},  // 2  back-right
        { 1.8f, 0.0f,  0.3f},  // 3  right
        { 1.3f, 0.0f,  0.8f},  // 4  front-right
        {-0.3f, 0.0f,  0.7f},  // 5  front-center
        {-1.3f, 0.0f,  0.4f},  // 6  front-left

        // Lower shelf (stepped ledge, slight inward)
        {-1.1f, 0.4f, -0.7f},  // 7  back-left
        { 0.1f, 0.35f,-0.9f},  // 8  back-center
        { 1.3f, 0.45f,-0.6f},  // 9  back-right
        { 1.5f, 0.4f,  0.2f},  // 10 right
        { 1.0f, 0.35f, 0.6f},  // 11 front-right
        {-0.2f, 0.3f,  0.5f},  // 12 front
        {-0.9f, 0.35f, 0.3f},  // 13 left

        // Upper body (narrower, leans right)
        {-0.5f, 0.9f, -0.4f},  // 14 back-left
        { 0.3f, 0.85f,-0.6f},  // 15 back-center
        { 1.1f, 1.0f, -0.3f},  // 16 back-right
        { 1.3f, 0.9f,  0.15f}, // 17 right
        { 0.8f, 0.8f,  0.4f},  // 18 front-right
        {-0.1f, 0.75f, 0.3f},  // 19 front
        {-0.4f, 0.8f, -0.1f},  // 20 left

        // Peak / overhang (dramatic, extends right)
        { 0.0f, 1.4f, -0.15f}, // 21 peak-left
        { 0.7f, 1.5f, -0.1f},  // 22 peak-center
        { 1.6f, 1.35f, 0.0f},  // 23 peak-right (overhang tip)
        { 0.9f, 1.3f,  0.25f}, // 24 peak-front
        { 0.3f, 1.45f, -0.3f}, // 25 peak-back
    };

    uint32_t tris[] = {
        // Bottom face
        0,1,5,  0,5,6,  1,2,3,  1,3,5,  3,4,5,
        // Front face — base to shelf
        6,5,12, 6,12,13,  5,4,11, 5,11,12,
        // Back face — base to shelf
        0,7,8,  0,8,1,  1,8,9,  1,9,2,
        // Right side — base to shelf
        2,9,10, 2,10,3,  3,10,11, 3,11,4,
        // Left side — base to shelf
        0,6,13, 0,13,7,
        // Front — shelf to upper
        13,12,19, 13,19,20,  12,11,18, 12,18,19,
        // Back — shelf to upper
        7,14,15, 7,15,8,  8,15,16, 8,16,9,
        // Right — shelf to upper
        9,16,17, 9,17,10,  10,17,18, 10,18,11,
        // Left — shelf to upper
        7,13,20, 7,20,14,
        // Front — upper to peak
        20,19,21, 19,24,21, 19,18,24,
        // Back — upper to peak
        14,21,25, 14,25,15, 15,25,22, 15,22,16,
        // Right — upper to peak
        16,22,23, 16,23,17, 17,23,24, 17,24,18,
        // Left — upper to peak
        20,21,14,
        // Peak cap
        21,24,22, 22,24,23, 21,22,25,
    };
    int num_tris = sizeof(tris) / sizeof(tris[0]) / 3;
    int num_indices = num_tris * 3;

    // Compute face normals, then average to vertex normals
    int num_verts = sizeof(verts) / sizeof(verts[0]);
    float vnx[26]={}, vny[26]={}, vnz[26]={};

    for (int t = 0; t < num_indices; t += 3) {
        uint32_t i0 = tris[t], i1 = tris[t+1], i2 = tris[t+2];
        float ax = verts[i1].x - verts[i0].x, ay = verts[i1].y - verts[i0].y, az = verts[i1].z - verts[i0].z;
        float bx = verts[i2].x - verts[i0].x, by = verts[i2].y - verts[i0].y, bz = verts[i2].z - verts[i0].z;
        float nx = ay*bz - az*by, ny = az*bx - ax*bz, nz = ax*by - ay*bx;
        vnx[i0]+=nx; vny[i0]+=ny; vnz[i0]+=nz;
        vnx[i1]+=nx; vny[i1]+=ny; vnz[i1]+=nz;
        vnx[i2]+=nx; vny[i2]+=ny; vnz[i2]+=nz;
    }
    // Normalize
    for (int i = 0; i < num_verts; i++) {
        float len = std::sqrt(vnx[i]*vnx[i] + vny[i]*vny[i] + vnz[i]*vnz[i]);
        if (len > 1e-6f) { vnx[i]/=len; vny[i]/=len; vnz[i]/=len; }
        else { vny[i] = 1.0f; }
    }

    // Fill SimpleMesh
    mesh.clear();
    mesh.vertex_count = num_verts;
    mesh.index_count = num_indices;

    mesh.positions.resize(num_verts * 3);
    mesh.normals.resize(num_verts * 3);
    mesh.colors.resize(num_verts * 3);
    mesh.ao.resize(num_verts);
    mesh.material_ids.resize(num_verts);

    for (int i = 0; i < num_verts; i++) {
        mesh.positions[i*3+0] = verts[i].x * scale;
        mesh.positions[i*3+1] = verts[i].y * scale;
        mesh.positions[i*3+2] = verts[i].z * scale;
        mesh.normals[i*3+0] = vnx[i];
        mesh.normals[i*3+1] = vny[i];
        mesh.normals[i*3+2] = vnz[i];
        mesh.colors[i*3+0] = 160;
        mesh.colors[i*3+1] = 155;
        mesh.colors[i*3+2] = 145;
        // AO: lower vertices slightly darker (ground contact)
        mesh.ao[i] = (verts[i].y < 0.1f) ? 0.6f : 1.0f;
        mesh.material_ids[i] = 1.0f; // STONE
    }

    mesh.indices.assign(tris, tris + num_indices);
    LOG_INFO("pride rock: {} vertices, {} indices ({} triangles)", num_verts, num_indices, num_tris);
}

// ── Merge two SimpleMeshes ──

static void merge_meshes(SimpleMesh& dst, const SimpleMesh& a, const SimpleMesh& b) {
    dst.clear();

    dst.vertex_count = a.vertex_count + b.vertex_count;
    dst.index_count = a.index_count + b.index_count;

    // Positions
    dst.positions.reserve(dst.vertex_count * 3);
    dst.positions.insert(dst.positions.end(), a.positions.begin(), a.positions.end());
    dst.positions.insert(dst.positions.end(), b.positions.begin(), b.positions.end());

    // Normals
    dst.normals.reserve(dst.vertex_count * 3);
    dst.normals.insert(dst.normals.end(), a.normals.begin(), a.normals.end());
    dst.normals.insert(dst.normals.end(), b.normals.begin(), b.normals.end());

    // Colors
    dst.colors.reserve(dst.vertex_count * 3);
    dst.colors.insert(dst.colors.end(), a.colors.begin(), a.colors.end());
    dst.colors.insert(dst.colors.end(), b.colors.begin(), b.colors.end());

    // AO
    dst.ao.reserve(dst.vertex_count);
    dst.ao.insert(dst.ao.end(), a.ao.begin(), a.ao.end());
    dst.ao.insert(dst.ao.end(), b.ao.begin(), b.ao.end());

    // Material IDs
    dst.material_ids.reserve(dst.vertex_count);
    dst.material_ids.insert(dst.material_ids.end(), a.material_ids.begin(), a.material_ids.end());
    dst.material_ids.insert(dst.material_ids.end(), b.material_ids.begin(), b.material_ids.end());

    // Indices (offset b's indices by a's vertex count)
    dst.indices.reserve(dst.index_count);
    dst.indices.insert(dst.indices.end(), a.indices.begin(), a.indices.end());
    for (uint32_t idx : b.indices) {
        dst.indices.push_back(idx + a.vertex_count);
    }
}

// ── Offset a mesh's positions in world space ──

static void offset_mesh(SimpleMesh& mesh, Vec3 offset) {
    for (uint32_t i = 0; i < mesh.vertex_count; i++) {
        mesh.positions[i * 3 + 0] += offset.x;
        mesh.positions[i * 3 + 1] += offset.y;
        mesh.positions[i * 3 + 2] += offset.z;
    }
}

// ── Append mesh B into mesh A (in-place) ──

static void append_mesh(SimpleMesh& dst, const SimpleMesh& src) {
    if (src.vertex_count == 0) return;

    uint32_t base_vertex = dst.vertex_count;

    dst.positions.insert(dst.positions.end(), src.positions.begin(), src.positions.end());
    dst.normals.insert(dst.normals.end(), src.normals.begin(), src.normals.end());
    dst.colors.insert(dst.colors.end(), src.colors.begin(), src.colors.end());
    dst.ao.insert(dst.ao.end(), src.ao.begin(), src.ao.end());
    dst.material_ids.insert(dst.material_ids.end(), src.material_ids.begin(), src.material_ids.end());

    for (uint32_t idx : src.indices) {
        dst.indices.push_back(idx + base_vertex);
    }

    dst.vertex_count += src.vertex_count;
    dst.index_count += src.index_count;
}

// ── Simple cube mesh for small fragments (1-2 cells) ──
// 8 vertices, 12 triangles — avoids expensive surface extraction for tiny debris.

static void generate_cube_mesh(SimpleMesh& mesh, Vec3 center, float half_size, uint8_t mat_id) {
    mesh.clear();
    mesh.vertex_count = 24; // 4 per face, 6 faces — unique normals per face
    mesh.index_count = 36;

    mesh.positions.resize(24 * 3);
    mesh.normals.resize(24 * 3);
    mesh.colors.resize(24 * 3);
    mesh.ao.resize(24);
    mesh.material_ids.resize(24);
    mesh.indices.resize(36);

    float h = half_size;
    // Each face: 4 verts with face normal, 2 triangles
    struct Face { float nx, ny, nz; float v[4][3]; };
    Face faces[6] = {
        // +Y (top)
        {0,1,0, {{-h,h,-h},{h,h,-h},{h,h,h},{-h,h,h}}},
        // -Y (bottom)
        {0,-1,0, {{-h,-h,h},{h,-h,h},{h,-h,-h},{-h,-h,-h}}},
        // +X (right)
        {1,0,0, {{h,-h,-h},{h,h,-h},{h,h,h},{h,-h,h}}},
        // -X (left)
        {-1,0,0, {{-h,-h,h},{-h,h,h},{-h,h,-h},{-h,-h,-h}}},
        // +Z (front)
        {0,0,1, {{-h,-h,h},{-h,h,h},{h,h,h},{h,-h,h}}},
        // -Z (back)
        {0,0,-1, {{h,-h,-h},{h,h,-h},{-h,h,-h},{-h,-h,-h}}},
    };

    uint32_t vi = 0, ii = 0;
    for (int f = 0; f < 6; f++) {
        for (int v = 0; v < 4; v++) {
            mesh.positions[vi*3+0] = center.x + faces[f].v[v][0];
            mesh.positions[vi*3+1] = center.y + faces[f].v[v][1];
            mesh.positions[vi*3+2] = center.z + faces[f].v[v][2];
            mesh.normals[vi*3+0] = faces[f].nx;
            mesh.normals[vi*3+1] = faces[f].ny;
            mesh.normals[vi*3+2] = faces[f].nz;
            mesh.colors[vi*3+0] = 140;
            mesh.colors[vi*3+1] = 135;
            mesh.colors[vi*3+2] = 130;
            mesh.ao[vi] = 0.9f;
            mesh.material_ids[vi] = static_cast<float>(mat_id);
            vi++;
        }
        uint32_t base = static_cast<uint32_t>(f * 4);
        mesh.indices[ii++] = base + 0;
        mesh.indices[ii++] = base + 1;
        mesh.indices[ii++] = base + 2;
        mesh.indices[ii++] = base + 0;
        mesh.indices[ii++] = base + 2;
        mesh.indices[ii++] = base + 3;
    }
}

// ── Extract fracture scene meshes from simulation state ──
// Builds a combined mesh from the remaining grid + all promoted fragment entities.
// Uses topology_version caching to avoid re-extracting the grid mesh every frame.
// Small fragments (<=2 cells) get a simple cube mesh instead of full extraction.

static void extract_fracture_meshes(SimpleMesh& out_mesh,
                                     Simulation& sim,
                                     SimpleMesh& cached_grid_mesh,
                                     uint32_t& last_topo_version,
                                     float ground_y, float ground_extent) {
    out_mesh.clear();

    // 1. Grid mesh — only rebuild when topology changes (bonds broken, cells removed)
    uint32_t cur_topo = sim.bonds.topology_version;
    if (cur_topo != last_topo_version) {
        cached_grid_mesh.clear();
        extract_smoothed_surface(cached_grid_mesh, sim.grid, 2, 0.5f); // fewer iterations for speed
        last_topo_version = cur_topo;
    }
    if (cached_grid_mesh.vertex_count > 0) {
        append_mesh(out_mesh, cached_grid_mesh);
    }

    // 2. Fragment entities
    for (size_t i = 0; i < sim.entities.size(); i++) {
        const PromotedEntity& ent = sim.entities[i];
        SimpleMesh frag_mesh;

        int cell_count = static_cast<int>(ent.snapshot.cells.size());
        if (cell_count == 0) continue;

        if (cell_count <= 2) {
            // Small fragment: use a cube mesh (much cheaper than full extraction)
            float cell_size = sim.config.cell_size;
            float cube_half = cell_size * 0.5f * static_cast<float>(cell_count);
            generate_cube_mesh(frag_mesh, ent.position, cube_half,
                               static_cast<uint8_t>(ent.primary_material));
        } else {
            // Larger fragment: extract proper mesh from snapshot
            extract_entity_mesh(frag_mesh, ent);
            if (frag_mesh.vertex_count == 0) continue;
            offset_mesh(frag_mesh, ent.position);

            // Set material IDs for PBR rendering
            for (size_t j = 0; j < frag_mesh.material_ids.size(); j++)
                frag_mesh.material_ids[j] = static_cast<float>(ent.primary_material);
        }

        append_mesh(out_mesh, frag_mesh);
    }

    // 3. Ground plane
    SimpleMesh ground_mesh;
    generate_ground_plane(ground_mesh, ground_extent, ground_y);
    for (size_t j = 0; j < ground_mesh.material_ids.size(); j++)
        ground_mesh.material_ids[j] = 7.0f;
    append_mesh(out_mesh, ground_mesh);
}

// ── Main ──

int main(int argc, char** argv) {
    bool interactive = false;
    for (int i = 1; i < argc; i++) {
        if (std::strcmp(argv[i], "--interactive") == 0) interactive = true;
        if (std::strcmp(argv[i], "--sphere") == 0) s_use_sphere = true;
        if (std::strcmp(argv[i], "--rock") == 0) s_use_rock = true;
        if (std::strcmp(argv[i], "--tile") == 0) s_use_tile = true;
        if (std::strcmp(argv[i], "--albedo-only") == 0) s_albedo_only = true;
        if (std::strcmp(argv[i], "--fracture") == 0) s_use_fracture = true;
    }

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        LOG_ERROR("SDL_Init failed: {}", SDL_GetError());
        return 1;
    }

    int win_w = 1280, win_h = 720;
    SDL_Window* window = SDL_CreateWindow("Boulder Demo - Deferred Renderer",
                                           win_w, win_h, 0);
    if (!window) {
        LOG_ERROR("SDL_CreateWindow failed: {}", SDL_GetError());
        return 1;
    }

    // Initialize deferred renderer
    DeferredRenderer renderer;
    if (!deferred_init(renderer, window)) {
        LOG_ERROR("Failed to initialize deferred renderer");
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    // ── Scene geometry ──

    int boulder_dim = 48;
    float cell_size = 0.02f;
    float grid_extent = static_cast<float>(boulder_dim) * cell_size;

    // Fracture simulation state — lives outside the if-block so the render loop can access it.
    // Only initialized when s_use_fracture is true.
    Simulation fracture_sim;
    float fracture_ground_y = 0.0f;
    float fracture_ground_extent = 0.0f;

    if (s_use_fracture) {
        // Fracture mode: set up XPBD simulation, render in real-time loop below.
        // Override grid_extent for the fracture sim (0.1m cells, 24-dim grid)
        grid_extent = 24 * 0.1f; // 2.4m

        SimConfig cfg;
        cfg.cell_size = 0.1f;
        cfg.grid_dim = 24;
        cfg.num_substeps = 10;
        cfg.num_iterations = 4;
        cfg.num_solver_threads = 0;

        fracture_sim.init(cfg);

        // Fill an 8x8x8 stone block centered in the grid (smaller for debug perf)
        const int block_min = 8;
        const int block_max = 16; // exclusive
        const int block_size = block_max - block_min;

        for (int x = block_min; x < block_max; x++)
            for (int y = block_min; y < block_max; y++)
                for (int z = block_min; z < block_max; z++)
                    fracture_sim.grid.set(x, y, z, {static_cast<uint8_t>(MAT_STONE), 0, CELL_ACTIVE});

        LOG_INFO("fracture: placed {}x{}x{} stone block ({} cells)",
                 block_size, block_size, block_size, block_size * block_size * block_size);

        fracture_sim.rebuild_bonds();
        LOG_INFO("fracture: {} bonds generated", fracture_sim.bonds.count);

        // Anchor the bottom 2 layers so gravity doesn't shatter everything
        int dim = cfg.grid_dim;
        for (int x = block_min; x < block_max; x++)
            for (int y = block_min; y < block_min + 2; y++)
                for (int z = block_min; z < block_max; z++) {
                    uint32_t idx = static_cast<uint32_t>(x + y * dim + z * dim * dim);
                    if (idx < fracture_sim.solver_state.count)
                        fracture_sim.solver_state.inv_mass[idx] = 0.0f;
                }

        // Rebuild active cell list after anchoring
        fracture_sim.solver_state.active_cells.clear();
        for (uint32_t i = 0; i < fracture_sim.solver_state.count; i++) {
            if (fracture_sim.solver_state.inv_mass[i] > 0.0f)
                fracture_sim.solver_state.active_cells.push_back(i);
        }
        fracture_sim.solver_state.active_count =
            static_cast<uint32_t>(fracture_sim.solver_state.active_cells.size());

        // Strike force applied on frame 0 inside the render loop.
        // Ground plane sits just below the block bottom.
        fracture_ground_y = static_cast<float>(block_min) * cfg.cell_size - 0.02f;
        fracture_ground_extent = grid_extent * 2.0f;

        // Extract initial mesh so the first frame has something to show
        SimpleMesh initial_mesh;
        uint32_t init_topo = 0;
        SimpleMesh init_grid_cache;
        extract_fracture_meshes(initial_mesh, fracture_sim, init_grid_cache, init_topo,
                                fracture_ground_y, fracture_ground_extent);
        deferred_upload_mesh(renderer, initial_mesh);

        // Force interactive mode for fracture
        interactive = true;
    } else if (s_use_tile) {
        // Tile-only: big flat ground filling the view
        SimpleMesh ground_mesh;
        generate_ground_plane(ground_mesh, 2.0f, 0.0f);
        for (size_t j = 0; j < ground_mesh.material_ids.size(); j++)
            ground_mesh.material_ids[j] = 7.0f; // uses sand_rocks texture
        deferred_upload_mesh(renderer, ground_mesh);
    } else if (s_use_rock) {
        // Pride Rock mode: low-poly angular rock formation
        SimpleMesh rock_mesh;
        generate_pride_rock(rock_mesh, 0.35f); // scale to ~0.7m

        // Center it in the grid space and lift off ground
        float ox = grid_extent * 0.5f;
        float oz = grid_extent * 0.5f;
        for (uint32_t i = 0; i < rock_mesh.vertex_count; i++) {
            rock_mesh.positions[i*3+0] += ox;
            rock_mesh.positions[i*3+1] += 0.02f; // slight lift off ground
            rock_mesh.positions[i*3+2] += oz;
        }

        float ground_y = 0.0f;
        SimpleMesh ground_mesh;
        generate_ground_plane(ground_mesh, grid_extent * 2.5f, ground_y);

        SimpleMesh combined;
        merge_meshes(combined, rock_mesh, ground_mesh);
        deferred_upload_mesh(renderer, combined);
    } else if (s_use_sphere) {
        // Sphere mode: generate a proper UV sphere mesh directly (no voxels).
        // This gives a perfectly smooth geometric sphere for texture comparison.
        float sphere_radius = grid_extent * 0.75f * 0.5f;
        Vec3 sphere_center = {grid_extent * 0.5f, grid_extent * 0.5f, grid_extent * 0.5f};

        SimpleMesh rock_mesh;
        generate_uv_sphere(rock_mesh, sphere_radius, sphere_center, 64, 32, MAT_STONE);
        LOG_INFO("uv sphere: {} vertices, {} indices ({} triangles)",
                 rock_mesh.vertex_count, rock_mesh.index_count, rock_mesh.index_count / 3);

        // Metal floor sits just below the sphere
        float ground_y = sphere_center.y - sphere_radius - cell_size * 0.5f;
        SimpleMesh ground_mesh;
        generate_ground_plane(ground_mesh, grid_extent * 2.0f, ground_y);
        for (size_t j = 0; j < ground_mesh.material_ids.size(); j++) {
            ground_mesh.material_ids[j] = 7.0f; // MAT_METAL
        }

        SimpleMesh combined;
        merge_meshes(combined, rock_mesh, ground_mesh);
        LOG_INFO("sphere+floor: {} vertices, {} indices ({} triangles)",
                 combined.vertex_count, combined.index_count, combined.index_count / 3);
        deferred_upload_mesh(renderer, combined);
    } else {
        // Boulder mode: voxel grid + surface extraction
        VoxelGrid grid;
        grid.init(boulder_dim, cell_size);
        generate_boulder(grid);

        SimpleMesh rock_mesh;
        extract_smoothed_surface(rock_mesh, grid, 3, 0.4f);
        LOG_INFO("boulder: {} vertices, {} indices ({} triangles)",
                 rock_mesh.vertex_count, rock_mesh.index_count, rock_mesh.index_count / 3);

        if (rock_mesh.index_count == 0) {
            LOG_ERROR("boulder: mesh extraction produced no geometry!");
            deferred_shutdown(renderer);
            SDL_DestroyWindow(window);
            SDL_Quit();
            return 1;
        }

        float ground_y = grid_extent * 0.5f - grid_extent * 0.30f * 0.5f - cell_size * 2.0f;
        SimpleMesh ground_mesh;
        generate_ground_plane(ground_mesh, grid_extent * 1.5f, ground_y);

        SimpleMesh combined;
        merge_meshes(combined, rock_mesh, ground_mesh);
        LOG_INFO("combined: {} vertices, {} indices ({} triangles)",
                 combined.vertex_count, combined.index_count, combined.index_count / 3);
        deferred_upload_mesh(renderer, combined);
    }

    // Camera setup
    Vec3 center = {grid_extent * 0.5f, grid_extent * 0.5f, grid_extent * 0.5f};

    float cam_yaw, cam_pitch, cam_dist;
    if (s_use_fracture) {
        // Fracture scene: block center is at (1.2, 1.2, 1.2) in world space.
        // Camera looks at the center of the block, pulled back to see fragments.
        center = {1.2f, 1.15f, 1.2f}; // block center, slightly lower to show ground
        cam_yaw = 0.7f;     // isometric angle
        cam_pitch = 0.55f;  // ~32 degrees above — shows top fracture + side fragments
        cam_dist = 2.8f;    // far enough to catch flying fragments
    } else if (s_use_tile) {
        center = {0.0f, 0.0f, 0.0f};
        cam_yaw = 0.3f;
        cam_pitch = 1.2f;  // nearly top-down
        cam_dist = 1.2f;
    } else if (s_use_rock) {
        // Pride Rock: isometric view, looking at the formation
        center.y = 0.25f; // rock peaks at ~0.56m (1.6 * 0.35 scale)
        cam_yaw = 0.5f;
        cam_pitch = 0.45f;   // ~26 degrees above
        cam_dist = 1.8f;
    } else if (s_use_sphere) {
        // Slightly above and to the side — shows sphere sitting on metal floor
        center.y = grid_extent * 0.42f;  // lower center to include floor in view
        cam_yaw = 0.35f;    // slight angle to see floor perspective
        cam_pitch = 0.40f;  // ~23 degrees above — enough to see the floor
        cam_dist = grid_extent * 1.65f;  // pull back to show both sphere and floor
    } else {
        // Original isometric angle for boulder view
        center.y = grid_extent * 0.40f;  // lower center to include ground
        cam_yaw = 0.65f;
        cam_pitch = 0.70f;
        cam_dist = grid_extent * 1.9f;
    }

    auto compute_eye = [&]() -> Vec3 {
        float cp = std::cos(cam_pitch);
        return {
            center.x + cam_dist * cp * std::sin(cam_yaw),
            center.y + cam_dist * std::sin(cam_pitch),
            center.z + cam_dist * cp * std::cos(cam_yaw)
        };
    };

    // Light setup
    LightUniforms lights = {};

    if (s_use_tile || s_use_rock || s_use_sphere) {
        // ── Neutral texture-preview lighting (Poly Haven / Quixel style) ──
        // Pure white lights, no color tint, moderate intensity so ACES
        // tonemapping doesn't distort colors.

        // Key light: from upper-right-front
        float sun_elev = 45.0f * 3.14159265f / 180.0f;
        float sun_azim = 0.6f;
        Vec3 sun = norm(Vec3{
            std::cos(sun_elev) * std::sin(sun_azim),
            std::sin(sun_elev),
            std::cos(sun_elev) * std::cos(sun_azim)
        });
        lights.sun_dir[0] = sun.x; lights.sun_dir[1] = sun.y; lights.sun_dir[2] = sun.z;
        lights.sun_intensity = 7.0f;
        lights.sun_color[0] = 1.0f; lights.sun_color[1] = 1.0f; lights.sun_color[2] = 1.0f;

        // Fill light: from opposite side, moderate (was 3.5 — way too bright,
        // washing out dark textures by flooding the shadow side with light)
        Vec3 fill = norm(Vec3{-0.5f, 0.3f, -0.4f});
        lights.fill_dir[0] = fill.x; lights.fill_dir[1] = fill.y; lights.fill_dir[2] = fill.z;
        lights.fill_intensity = 1.0f;
        lights.fill_color[0] = 1.0f; lights.fill_color[1] = 1.0f; lights.fill_color[2] = 1.0f;

        // Ambient: low to preserve dark albedo values (was 1.8 — too strong,
        // ACES toe lifting dark pixels into sandy/washed-out range)
        lights.ambient_color[0] = 1.0f; lights.ambient_color[1] = 1.0f; lights.ambient_color[2] = 1.0f;
        lights.ambient_intensity = 0.5f;

        // Sky color: same as ambient for neutral hemisphere
        lights.sky_color[0] = 1.0f; lights.sky_color[1] = 1.0f; lights.sky_color[2] = 1.0f;
    } else {
        // ── Original dramatic outdoor lighting ──
        float sun_elev = 35.0f * 3.14159265f / 180.0f;
        float sun_azim = 0.5f;
        Vec3 sun = norm(Vec3{
            std::cos(sun_elev) * std::cos(sun_azim),
            std::sin(sun_elev),
            std::cos(sun_elev) * std::sin(sun_azim)
        });
        lights.sun_dir[0] = sun.x; lights.sun_dir[1] = sun.y; lights.sun_dir[2] = sun.z;
        lights.sun_intensity = 10.0f;
        lights.sun_color[0] = 1.0f; lights.sun_color[1] = 0.88f; lights.sun_color[2] = 0.65f;

        Vec3 fill = norm(Vec3{-0.5f, 0.5f, -0.3f});
        lights.fill_dir[0] = fill.x; lights.fill_dir[1] = fill.y; lights.fill_dir[2] = fill.z;
        lights.fill_intensity = 0.35f;
        lights.fill_color[0] = 0.30f; lights.fill_color[1] = 0.45f; lights.fill_color[2] = 0.85f;

        lights.ambient_color[0] = 0.12f; lights.ambient_color[1] = 0.08f; lights.ambient_color[2] = 0.04f;
        lights.ambient_intensity = 0.25f;

        lights.sky_color[0] = 0.08f; lights.sky_color[1] = 0.12f; lights.sky_color[2] = 0.25f;
    }

    // Albedo-only diagnostic: shader outputs raw texture color (no lighting, no tonemapping)
    if (s_albedo_only) {
        lights.albedo_only = 1.0f;
        LOG_INFO("albedo-only mode: lighting disabled, raw texture output");
    }

    auto render_frame = [&]() {
        Vec3 eye = compute_eye();
        float aspect = static_cast<float>(win_w) / static_cast<float>(win_h);
        // Tighter FOV in sphere mode to fill the frame
        float fov_deg = s_use_sphere ? 40.0f : 50.0f;
        float fov_rad = fov_deg * 3.14159265f / 180.0f;
        Mat4 view = mat4_look_at(eye, center, {0, 1, 0});
        Mat4 proj = mat4_perspective(fov_rad, aspect, 0.01f, 100.0f);
        Mat4 vp = mat4_mul(proj, view);

        GBufferUniforms gbuf = {};
        gbuf.view_projection = vp;
        gbuf.model = mat4_identity();
        gbuf.camera_pos[0] = eye.x; gbuf.camera_pos[1] = eye.y; gbuf.camera_pos[2] = eye.z;

        lights.camera_pos[0] = eye.x; lights.camera_pos[1] = eye.y; lights.camera_pos[2] = eye.z;

        deferred_render_frame(renderer, gbuf, lights);
    };

    if (!interactive) {
        // Render a few frames to stabilize, then screenshot
        for (int i = 0; i < 3; i++) {
            render_frame();
        }

        // Capture screenshot (BMP always, PNG if SDL3 supports it)
        bool ok = deferred_capture_screenshot(renderer, "test_results/rock_render.bmp");
        LOG_INFO("screenshot (bmp): {}", ok ? "saved" : "FAILED");
    } else if (s_use_fracture) {
        // ── Fracture interactive mode: real-time physics + rendering ──
        // Steps the simulation each frame, re-extracts meshes when topology
        // changes, and renders the evolving fracture scene.

        bool running = true;
        bool mouse_down = false;
        int frame = 0;
        uint32_t last_topo = 0;
        SimpleMesh cached_grid_mesh;
        float dt = 1.0f / 60.0f;
        int total_broken = 0;

        // Block params for strike force (must match setup above)
        const int block_min = 8;
        const int block_max = 16;
        bool strike_applied = false;

        LOG_INFO("fracture: entering real-time render loop");

        while (running) {
            // -- SDL event handling --
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {
                if (ev.type == SDL_EVENT_QUIT) running = false;
                if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.key == SDLK_ESCAPE) running = false;
                if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.key == SDLK_F12) {
                    deferred_capture_screenshot(renderer, "test_results/rock_render.bmp");
                }
                if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.button == SDL_BUTTON_LEFT) {
                    mouse_down = true;
                }
                if (ev.type == SDL_EVENT_MOUSE_BUTTON_UP && ev.button.button == SDL_BUTTON_LEFT) {
                    mouse_down = false;
                }
                if (ev.type == SDL_EVENT_MOUSE_MOTION && mouse_down) {
                    cam_yaw += ev.motion.xrel * 0.005f;
                    cam_pitch += ev.motion.yrel * 0.005f;
                    if (cam_pitch > 1.4f) cam_pitch = 1.4f;
                    if (cam_pitch < -0.2f) cam_pitch = -0.2f;
                }
                if (ev.type == SDL_EVENT_MOUSE_WHEEL) {
                    cam_dist -= ev.wheel.y * grid_extent * 0.2f;
                    if (cam_dist < grid_extent * 1.0f) cam_dist = grid_extent * 1.0f;
                    if (cam_dist > grid_extent * 8.0f) cam_dist = grid_extent * 8.0f;
                }
                if (ev.type == SDL_EVENT_WINDOW_RESIZED) {
                    win_w = ev.window.data1;
                    win_h = ev.window.data2;
                }
            }

            // -- Apply strike force on frame 0 --
            if (!strike_applied) {
                int top_y = block_max - 1;
                int strike_min = block_min + 2;
                int strike_max_coord = block_min + 6;
                int strike_count = 0;
                for (int x = strike_min; x < strike_max_coord; x++)
                    for (int z = strike_min; z < strike_max_coord; z++) {
                        fracture_sim.apply_force(x, top_y, z, {0.0f, -50000.0f, 0.0f});
                        strike_count++;
                    }
                LOG_INFO("fracture: frame 0 — applied 50000N strike to {} cells", strike_count);
                strike_applied = true;
            }

            // -- Step physics --
            fracture_sim.step(dt);

            // Count fracture events
            for (int e = 0; e < fracture_sim.events.count; e++) {
                if (fracture_sim.events.events[e].type == EventType::BOND_FRACTURE)
                    total_broken++;
            }
            fracture_sim.events.clear();

            // -- Rebuild scene mesh --
            SimpleMesh scene;
            extract_fracture_meshes(scene, fracture_sim, cached_grid_mesh, last_topo,
                                    fracture_ground_y, fracture_ground_extent);
            deferred_upload_mesh(renderer, scene);

            // -- Render --
            render_frame();

            frame++;
            if (frame % 60 == 0) {
                LOG_INFO("fracture: frame {} — {} bonds broken, {} entities",
                         frame, total_broken, fracture_sim.entities.size());
            }

            // Auto-capture at frame 60 (after initial fracture settles)
            if (frame == 60) {
                deferred_capture_screenshot(renderer, "test_results/rock_render.bmp");
                LOG_INFO("fracture: auto-captured screenshot at frame 60");
            }

            // Update window title with frame counter
            char title[128];
            snprintf(title, sizeof(title), "Boulder Demo - Fracture [frame %d, %zu fragments]",
                     frame, fracture_sim.entities.size());
            SDL_SetWindowTitle(window, title);
        }

        LOG_INFO("fracture: finished after {} frames — {} total bonds broken, {} entities",
                 frame, total_broken, fracture_sim.entities.size());
    } else {
        // Interactive mode with orbit camera (non-fracture)
        bool running = true;
        bool mouse_down = false;
        while (running) {
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {
                if (ev.type == SDL_EVENT_QUIT) running = false;
                if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.key == SDLK_ESCAPE) running = false;
                if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.key == SDLK_F12) {
                    deferred_capture_screenshot(renderer, "test_results/rock_render.bmp");
                }
                if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.button == SDL_BUTTON_LEFT) {
                    mouse_down = true;
                }
                if (ev.type == SDL_EVENT_MOUSE_BUTTON_UP && ev.button.button == SDL_BUTTON_LEFT) {
                    mouse_down = false;
                }
                if (ev.type == SDL_EVENT_MOUSE_MOTION && mouse_down) {
                    cam_yaw += ev.motion.xrel * 0.005f;
                    cam_pitch += ev.motion.yrel * 0.005f;
                    if (cam_pitch > 1.4f) cam_pitch = 1.4f;
                    if (cam_pitch < -0.2f) cam_pitch = -0.2f;
                }
                if (ev.type == SDL_EVENT_MOUSE_WHEEL) {
                    cam_dist -= ev.wheel.y * grid_extent * 0.2f;
                    if (cam_dist < grid_extent * 1.0f) cam_dist = grid_extent * 1.0f;
                    if (cam_dist > grid_extent * 8.0f) cam_dist = grid_extent * 8.0f;
                }
                if (ev.type == SDL_EVENT_WINDOW_RESIZED) {
                    win_w = ev.window.data1;
                    win_h = ev.window.data2;
                }
            }
            render_frame();
        }
    }

    deferred_shutdown(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
