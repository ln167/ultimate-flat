#pragma once
// Shared rendering primitives for MFD simulation visualization.
// Used by both the main game and the eval runner.
// Header-only for simplicity — functions are inline.

#include "game_math.h"
#include "mfd/mesh_extract.h"
#include "mfd/voxel_grid.h"
#include "mfd/materials.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <vector>

// ============================================================================
// Orbit camera
// ============================================================================

struct OrbitCamera {
    float yaw   = 0.8f;
    float pitch  = 0.5f;
    float dist   = 5.0f;
    Vec3  target = {0, 0, 0};
    float fov_deg = 60.0f;

    void rotate(float dyaw, float dpitch) {
        yaw   += dyaw;
        pitch += dpitch;
        if (pitch >  1.4f) pitch =  1.4f;
        if (pitch < -0.2f) pitch = -0.2f;
    }

    void zoom(float delta) {
        dist += delta;
        if (dist < 1.0f) dist = 1.0f;
        if (dist > 20.0f) dist = 20.0f;
    }

    Vec3 eye() const {
        float cp = std::cos(pitch);
        return {
            target.x + dist * cp * std::sin(yaw),
            target.y + dist * std::sin(pitch),
            target.z + dist * cp * std::cos(yaw)
        };
    }

    Vec3 world_to_view(Vec3 p) const {
        Vec3 cam = eye();
        Vec3 fwd = norm(target - cam);
        Vec3 right = norm(cross(fwd, Vec3{0, 1, 0}));
        Vec3 up = cross(right, fwd);
        Vec3 d = p - cam;
        return {dot(d, right), dot(d, up), dot(d, fwd)};
    }
};

// ============================================================================
// Screen projection
// ============================================================================

struct ScreenPoint {
    float x, y;
    bool visible;
};

inline ScreenPoint project(Vec3 view_pos, float fov_deg, float aspect, int w, int h) {
    if (view_pos.z <= 0.05f) return {0, 0, false};
    float fov_rad = fov_deg * 3.14159265f / 180.0f;
    float f = 1.0f / std::tan(fov_rad * 0.5f);
    float px = (f / aspect) * (view_pos.x / view_pos.z);
    float py = f * (view_pos.y / view_pos.z);
    float sx = ( px * 0.5f + 0.5f) * static_cast<float>(w);
    float sy = (-py * 0.5f + 0.5f) * static_cast<float>(h);
    return {sx, sy, true};
}

// ============================================================================
// Wireframe box
// ============================================================================

inline constexpr int BOX_EDGES[12][2] = {
    {0,1},{1,2},{2,3},{3,0},
    {4,5},{5,6},{6,7},{7,4},
    {0,4},{1,5},{2,6},{3,7},
};

inline void draw_wireframe_box(SDL_Renderer* renderer, const OrbitCamera& cam,
                                Vec3 bmin, Vec3 bmax,
                                uint8_t r, uint8_t g, uint8_t b,
                                float fov, float aspect, int w, int h) {
    Vec3 verts[8] = {
        {bmin.x, bmin.y, bmin.z}, {bmax.x, bmin.y, bmin.z},
        {bmax.x, bmax.y, bmin.z}, {bmin.x, bmax.y, bmin.z},
        {bmin.x, bmin.y, bmax.z}, {bmax.x, bmin.y, bmax.z},
        {bmax.x, bmax.y, bmax.z}, {bmin.x, bmax.y, bmax.z},
    };
    ScreenPoint proj[8];
    for (int i = 0; i < 8; i++)
        proj[i] = project(cam.world_to_view(verts[i]), fov, aspect, w, h);

    SDL_SetRenderDrawColor(renderer, r, g, b, 255);
    for (int i = 0; i < 12; i++) {
        const auto& a = proj[BOX_EDGES[i][0]];
        const auto& bl = proj[BOX_EDGES[i][1]];
        if (a.visible && bl.visible)
            SDL_RenderLine(renderer, a.x, a.y, bl.x, bl.y);
    }
}

// ============================================================================
// Flat-shaded triangle renderer (painter's algorithm)
// ============================================================================

struct RenderTri {
    Vec3 v0, v1, v2;
    uint8_t r, g, b;
    float depth;
};

inline void draw_filled_triangles(SDL_Renderer* renderer,
                                   const SimpleMesh& mesh,
                                   const OrbitCamera& cam,
                                   Vec3 offset,
                                   float fov, float aspect, int w, int h) {
    if (mesh.index_count == 0) return;

    std::vector<RenderTri> tris;
    tris.reserve(mesh.index_count / 3);

    for (uint32_t i = 0; i + 2 < mesh.index_count; i += 3) {
        uint32_t i0 = mesh.indices[i], i1 = mesh.indices[i+1], i2 = mesh.indices[i+2];

        Vec3 p0 = {mesh.positions[i0*3]+offset.x, mesh.positions[i0*3+1]+offset.y, mesh.positions[i0*3+2]+offset.z};
        Vec3 p1 = {mesh.positions[i1*3]+offset.x, mesh.positions[i1*3+1]+offset.y, mesh.positions[i1*3+2]+offset.z};
        Vec3 p2 = {mesh.positions[i2*3]+offset.x, mesh.positions[i2*3+1]+offset.y, mesh.positions[i2*3+2]+offset.z};

        Vec3 v0 = cam.world_to_view(p0);
        Vec3 v1 = cam.world_to_view(p1);
        Vec3 v2 = cam.world_to_view(p2);

        float avg_z = (v0.z + v1.z + v2.z) / 3.0f;
        if (avg_z <= 0.05f) continue;

        Vec3 e1 = v1 - v0, e2 = v2 - v0;
        Vec3 n = cross(e1, e2);
        if (n.z >= 0.0f) continue;

        uint8_t cr = mesh.colors[i0*3], cg = mesh.colors[i0*3+1], cb = mesh.colors[i0*3+2];
        Vec3 wn = {mesh.normals[i0*3], mesh.normals[i0*3+1], mesh.normals[i0*3+2]};
        // Two-light setup: main light from upper-right, fill light from lower-left
        Vec3 light1 = norm(Vec3{0.4f, 0.8f, 0.3f});
        Vec3 light2 = norm(Vec3{-0.3f, 0.2f, -0.5f});
        float ndl1 = std::max(0.0f, dot(wn, light1));
        float ndl2 = std::max(0.0f, dot(wn, light2));
        float shade = 0.35f + 0.50f * ndl1 + 0.15f * ndl2;

        cr = static_cast<uint8_t>(std::min(255.0f, cr * shade));
        cg = static_cast<uint8_t>(std::min(255.0f, cg * shade));
        cb = static_cast<uint8_t>(std::min(255.0f, cb * shade));
        tris.push_back({v0, v1, v2, cr, cg, cb, avg_z});
    }

    std::sort(tris.begin(), tris.end(), [](const RenderTri& a, const RenderTri& b) {
        return a.depth > b.depth;
    });

    for (const auto& tri : tris) {
        ScreenPoint s0 = project(tri.v0, fov, aspect, w, h);
        ScreenPoint s1 = project(tri.v1, fov, aspect, w, h);
        ScreenPoint s2 = project(tri.v2, fov, aspect, w, h);
        if (!s0.visible || !s1.visible || !s2.visible) continue;

        SDL_Vertex verts[3];
        verts[0].position = {s0.x, s0.y};
        verts[0].color = {tri.r/255.0f, tri.g/255.0f, tri.b/255.0f, 1.0f};
        verts[0].tex_coord = {0, 0};
        verts[1].position = {s1.x, s1.y};
        verts[1].color = {tri.r/255.0f, tri.g/255.0f, tri.b/255.0f, 1.0f};
        verts[1].tex_coord = {0, 0};
        verts[2].position = {s2.x, s2.y};
        verts[2].color = {tri.r/255.0f, tri.g/255.0f, tri.b/255.0f, 1.0f};
        verts[2].tex_coord = {0, 0};
        SDL_RenderGeometry(renderer, nullptr, verts, 3, nullptr, 0);
    }
}

// ============================================================================
// Render a full simulation frame (grid + entities)
// ============================================================================

// Draw a visible ground reference grid (lines at y=0)
inline void draw_ground_grid(SDL_Renderer* renderer, const OrbitCamera& cam,
                              float extent, float spacing,
                              float fov, float aspect, int win_w, int win_h) {
    SDL_SetRenderDrawColor(renderer, 40, 45, 50, 255);
    int n = static_cast<int>(extent / spacing) + 1;
    for (int i = -n; i <= n; i++) {
        float p = i * spacing;
        // X-axis lines
        Vec3 a = {-extent, 0, p}, b = {extent, 0, p};
        ScreenPoint sa = project(cam.world_to_view(a), fov, aspect, win_w, win_h);
        ScreenPoint sb = project(cam.world_to_view(b), fov, aspect, win_w, win_h);
        if (sa.visible && sb.visible) SDL_RenderLine(renderer, sa.x, sa.y, sb.x, sb.y);
        // Z-axis lines
        Vec3 c = {p, 0, -extent}, d = {p, 0, extent};
        ScreenPoint sc = project(cam.world_to_view(c), fov, aspect, win_w, win_h);
        ScreenPoint sd = project(cam.world_to_view(d), fov, aspect, win_w, win_h);
        if (sc.visible && sd.visible) SDL_RenderLine(renderer, sc.x, sc.y, sd.x, sd.y);
    }
}

inline void render_sim_frame(SDL_Renderer* renderer, const OrbitCamera& cam,
                              Simulation& sim, SimpleMesh& grid_mesh,
                              int win_w, int win_h) {
    float aspect = static_cast<float>(win_w) / static_cast<float>(win_h);
    float ge = sim.config.cell_size * sim.config.grid_dim;

    // Clear to a slightly lighter background for contrast
    SDL_SetRenderDrawColor(renderer, 30, 32, 38, 255);
    SDL_RenderClear(renderer);

    // Ground reference grid (extends beyond the sim grid)
    draw_ground_grid(renderer, cam, ge * 2.0f, sim.config.cell_size * 4,
                     cam.fov_deg, aspect, win_w, win_h);

    // Grid bounding box outline
    draw_wireframe_box(renderer, cam,
                       {0, 0, 0}, {ge, ge, ge},
                       50, 55, 65, cam.fov_deg, aspect, win_w, win_h);

    // Grid surface mesh
    draw_filled_triangles(renderer, grid_mesh, cam, {0, 0, 0},
                          cam.fov_deg, aspect, win_w, win_h);

    // Entity AABBs + meshes
    for (size_t i = 0; i < sim.entities.size(); i++) {
        const auto& ent = sim.entities[i];
        Vec3 he = ent.half_extents;
        Vec3 bmin = ent.position - he;
        Vec3 bmax = ent.position + he;

        draw_wireframe_box(renderer, cam, bmin, bmax,
                           0, 200, 255, cam.fov_deg, aspect, win_w, win_h);

        SimpleMesh ent_mesh;
        extract_entity_mesh(ent_mesh, ent);
        if (ent_mesh.index_count > 0) {
            draw_filled_triangles(renderer, ent_mesh, cam, ent.position,
                                  cam.fov_deg, aspect, win_w, win_h);
        }
    }
}

// ============================================================================
// Screenshot capture (BMP via SDL3 native — no extra dependency)
// ============================================================================

inline bool capture_screenshot(SDL_Renderer* renderer, const char* path) {
    SDL_Surface* surface = SDL_RenderReadPixels(renderer, nullptr);
    if (!surface) return false;
    bool ok = SDL_SaveBMP(surface, path);
    SDL_DestroySurface(surface);
    return ok;
}
