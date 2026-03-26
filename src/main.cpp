// Ultimate Flat — MFD Interactive Prototype
// Scene 1: Interactive voxel world with chisel/strike/carry tools.
// Renders grid surface + entity AABBs using SDL3 2D renderer with manual perspective projection.

#include "engine_assert.h"
#include "game_math.h"
#include "log.h"
#include "profiler.h"
#include "test_report.h"

#include "mfd/simulation.h"
#include "mfd/mesh_extract.h"
#include "scene/scene_setup.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

// ============================================================================
// Orbit camera
// ============================================================================

struct OrbitCamera {
    float yaw   = 0.8f;    // radians around Y
    float pitch  = 0.5f;   // radians above horizon
    float dist   = 5.0f;   // distance from target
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

    // View-space transform: world -> camera-local (camera at origin, looking down -Z)
    // Returns the position in camera space.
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
// Screen projection (view-space Z forward -> screen)
// ============================================================================

struct ScreenPoint {
    float x, y;
    bool visible;
};

static ScreenPoint project(Vec3 view_pos, float fov_deg, float aspect, int w, int h) {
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
// Simple wireframe box renderer
// ============================================================================

static constexpr int BOX_EDGES[12][2] = {
    {0,1},{1,2},{2,3},{3,0},
    {4,5},{5,6},{6,7},{7,4},
    {0,4},{1,5},{2,6},{3,7},
};

static void draw_wireframe_box(SDL_Renderer* renderer, const OrbitCamera& cam,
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
    for (int i = 0; i < 8; i++) {
        proj[i] = project(cam.world_to_view(verts[i]), fov, aspect, w, h);
    }

    SDL_SetRenderDrawColor(renderer, r, g, b, 255);
    for (int i = 0; i < 12; i++) {
        const auto& a = proj[BOX_EDGES[i][0]];
        const auto& bl = proj[BOX_EDGES[i][1]];
        if (a.visible && bl.visible) {
            SDL_RenderLine(renderer, a.x, a.y, bl.x, bl.y);
        }
    }
}

// ============================================================================
// Flat-shaded triangle renderer (sorted back-to-front by centroid depth)
// ============================================================================

struct RenderTri {
    Vec3 v0, v1, v2;       // view-space
    uint8_t r, g, b;
    float depth;            // average Z in view-space (for sorting)
};

static void draw_filled_triangles(SDL_Renderer* renderer,
                                   const SimpleMesh& mesh,
                                   const OrbitCamera& cam,
                                   Vec3 offset,   // world offset for entity meshes
                                   float fov, float aspect, int w, int h) {
    if (mesh.index_count == 0) return;

    // Collect triangles with view-space depth
    std::vector<RenderTri> tris;
    tris.reserve(mesh.index_count / 3);

    for (uint32_t i = 0; i + 2 < mesh.index_count; i += 3) {
        uint32_t i0 = mesh.indices[i];
        uint32_t i1 = mesh.indices[i + 1];
        uint32_t i2 = mesh.indices[i + 2];

        Vec3 p0 = {mesh.positions[i0*3] + offset.x, mesh.positions[i0*3+1] + offset.y, mesh.positions[i0*3+2] + offset.z};
        Vec3 p1 = {mesh.positions[i1*3] + offset.x, mesh.positions[i1*3+1] + offset.y, mesh.positions[i1*3+2] + offset.z};
        Vec3 p2 = {mesh.positions[i2*3] + offset.x, mesh.positions[i2*3+1] + offset.y, mesh.positions[i2*3+2] + offset.z};

        Vec3 v0 = cam.world_to_view(p0);
        Vec3 v1 = cam.world_to_view(p1);
        Vec3 v2 = cam.world_to_view(p2);

        float avg_z = (v0.z + v1.z + v2.z) / 3.0f;
        if (avg_z <= 0.05f) continue;

        // Back-face cull in view space
        Vec3 e1 = v1 - v0;
        Vec3 e2 = v2 - v0;
        Vec3 n = cross(e1, e2);
        if (n.z >= 0.0f) continue; // facing away from camera

        // Color from mesh (use first vertex color)
        uint8_t cr = mesh.colors[i0*3];
        uint8_t cg = mesh.colors[i0*3+1];
        uint8_t cb = mesh.colors[i0*3+2];

        // Simple directional lighting: darken based on normal direction
        Vec3 wn = {mesh.normals[i0*3], mesh.normals[i0*3+1], mesh.normals[i0*3+2]};
        Vec3 light_dir = norm(Vec3{0.3f, 1.0f, 0.5f});
        float ndl = dot(wn, light_dir);
        float shade = 0.3f + 0.7f * std::max(0.0f, ndl);

        cr = static_cast<uint8_t>(std::min(255.0f, cr * shade));
        cg = static_cast<uint8_t>(std::min(255.0f, cg * shade));
        cb = static_cast<uint8_t>(std::min(255.0f, cb * shade));

        tris.push_back({v0, v1, v2, cr, cg, cb, avg_z});
    }

    // Sort back-to-front (painter's algorithm)
    std::sort(tris.begin(), tris.end(), [](const RenderTri& a, const RenderTri& b) {
        return a.depth > b.depth;
    });

    // Rasterize each triangle as a filled SDL polygon (using 3 vertices)
    for (const auto& tri : tris) {
        ScreenPoint s0 = project(tri.v0, fov, aspect, w, h);
        ScreenPoint s1 = project(tri.v1, fov, aspect, w, h);
        ScreenPoint s2 = project(tri.v2, fov, aspect, w, h);
        if (!s0.visible || !s1.visible || !s2.visible) continue;

        // SDL3 RenderGeometry with vertex colors
        SDL_Vertex verts[3];
        verts[0].position = {s0.x, s0.y};
        verts[0].color = {tri.r / 255.0f, tri.g / 255.0f, tri.b / 255.0f, 1.0f};
        verts[0].tex_coord = {0, 0};

        verts[1].position = {s1.x, s1.y};
        verts[1].color = {tri.r / 255.0f, tri.g / 255.0f, tri.b / 255.0f, 1.0f};
        verts[1].tex_coord = {0, 0};

        verts[2].position = {s2.x, s2.y};
        verts[2].color = {tri.r / 255.0f, tri.g / 255.0f, tri.b / 255.0f, 1.0f};
        verts[2].tex_coord = {0, 0};

        SDL_RenderGeometry(renderer, nullptr, verts, 3, nullptr, 0);
    }
}

// ============================================================================
// Grid-based ray march (DDA) to find the first solid cell under the cursor
// ============================================================================

struct HitResult {
    bool hit;
    int x, y, z;
};

static HitResult raycast_grid(const OrbitCamera& cam, float mouse_x, float mouse_y,
                               int win_w, int win_h, const VoxelGrid& grid) {
    // Unproject mouse position to a ray in world space
    float fov_rad = cam.fov_deg * 3.14159265f / 180.0f;
    float f = 1.0f / std::tan(fov_rad * 0.5f);
    float aspect = static_cast<float>(win_w) / static_cast<float>(win_h);

    // Screen -> NDC
    float ndc_x = (mouse_x / static_cast<float>(win_w)) * 2.0f - 1.0f;
    float ndc_y = -((mouse_y / static_cast<float>(win_h)) * 2.0f - 1.0f);

    // NDC -> view-space direction
    float vx = ndc_x * aspect / f;
    float vy = ndc_y / f;
    float vz = 1.0f;

    // View-space direction -> world-space direction
    Vec3 cam_pos = cam.eye();
    Vec3 fwd = norm(cam.target - cam_pos);
    Vec3 right = norm(cross(fwd, Vec3{0, 1, 0}));
    Vec3 up = cross(right, fwd);

    Vec3 ray_dir = norm(right * vx + up * vy + fwd * vz);

    // DDA through the grid
    float cs = grid.cell_size;
    float grid_extent = cs * grid.dim;

    // Find entry point into the grid AABB [0, grid_extent]^3
    float tmin = 0.0f;
    float tmax = 200.0f;

    for (int a = 0; a < 3; a++) {
        float o = (a == 0) ? cam_pos.x : (a == 1) ? cam_pos.y : cam_pos.z;
        float d = (a == 0) ? ray_dir.x : (a == 1) ? ray_dir.y : ray_dir.z;
        float lo = 0.0f;
        float hi = grid_extent;

        if (std::abs(d) < 1e-8f) {
            if (o < lo || o > hi) return {false, 0, 0, 0};
        } else {
            float t1 = (lo - o) / d;
            float t2 = (hi - o) / d;
            if (t1 > t2) std::swap(t1, t2);
            tmin = std::max(tmin, t1);
            tmax = std::min(tmax, t2);
            if (tmin > tmax) return {false, 0, 0, 0};
        }
    }

    // Step along the ray in small increments (simple but effective for 64^3)
    float step = cs * 0.4f;
    for (float t = tmin; t < tmax; t += step) {
        Vec3 p = cam_pos + ray_dir * t;
        int gx = static_cast<int>(std::floor(p.x / cs));
        int gy = static_cast<int>(std::floor(p.y / cs));
        int gz = static_cast<int>(std::floor(p.z / cs));

        if (grid.in_bounds(gx, gy, gz)) {
            VoxelCell cell = grid.get(gx, gy, gz);
            if (is_solid(static_cast<MaterialId>(cell.material_id))) {
                return {true, gx, gy, gz};
            }
        }
    }

    return {false, 0, 0, 0};
}

// ============================================================================
// Find nearest entity to a world-space point
// ============================================================================

static int find_nearest_entity(const std::vector<PromotedEntity>& entities, Vec3 point) {
    int best = -1;
    float best_dist = 1e9f;
    for (size_t i = 0; i < entities.size(); i++) {
        float d = len(entities[i].position - point);
        if (d < best_dist) {
            best_dist = d;
            best = static_cast<int>(i);
        }
    }
    return (best_dist < 2.0f) ? best : -1;
}

// ============================================================================
// Main
// ============================================================================

int main(int argc, char* argv[]) {
    // Parse args
    const char* log_file = nullptr;
    const char* output_dir = nullptr;
    int max_frames = 0;
    int scene_num = 1;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--log-file") == 0 && i + 1 < argc)
            log_file = argv[++i];
        else if (std::strcmp(argv[i], "--test-output") == 0 && i + 1 < argc)
            output_dir = argv[++i];
        else if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc)
            max_frames = std::atoi(argv[++i]);
        else if (std::strcmp(argv[i], "--scene") == 0 && i + 1 < argc)
            scene_num = std::atoi(argv[++i]);
    }

    log_init(log_file);
    LOG_INFO("ultimate-flat MFD prototype starting (scene {})", scene_num);

    // ---- SDL3 init ----
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        LOG_ERROR("SDL_Init failed: {}", SDL_GetError());
        return 1;
    }

    constexpr int WIN_W = 1024;
    constexpr int WIN_H = 768;

    SDL_Window* window = SDL_CreateWindow("Ultimate Flat — MFD Prototype", WIN_W, WIN_H, 0);
    if (!window) {
        LOG_ERROR("SDL_CreateWindow failed: {}", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    SDL_Renderer* renderer = SDL_CreateRenderer(window, nullptr);
    if (!renderer) {
        LOG_ERROR("SDL_CreateRenderer failed: {}", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    LOG_INFO("window {}x{} created", WIN_W, WIN_H);

    // ---- Initialize simulation ----
    Simulation sim;
    SimConfig cfg;
    cfg.grid_dim = 64;
    cfg.cell_size = 0.05f;
    cfg.num_substeps = 4; // fewer substeps for interactive frame rate
    sim.init(cfg);

    if (scene_num == 2)
        build_scene_2(sim);
    else
        build_scene_1(sim);

    // ---- Extract initial surface mesh ----
    SimpleMesh grid_mesh;
    extract_surface_mesh(grid_mesh, sim.grid);
    bool grid_dirty = false;

    LOG_INFO("initial mesh: {} verts, {} tris",
             grid_mesh.vertex_count, grid_mesh.index_count / 3);

    // ---- Camera ----
    OrbitCamera cam;
    float grid_center = cfg.cell_size * cfg.grid_dim * 0.5f;
    cam.target = {grid_center, grid_center * 0.3f, grid_center};
    cam.dist = cfg.cell_size * cfg.grid_dim * 1.8f;
    cam.yaw = 0.8f;
    cam.pitch = 0.5f;

    const float ASPECT = static_cast<float>(WIN_W) / static_cast<float>(WIN_H);

    // ---- State ----
    TestReport report;
    report.reset();

    bool running = true;
    int frame = 0;
    int carried_entity = -1; // index of entity being carried, -1 = none
    float mouse_x = 0, mouse_y = 0;

    // ---- Scene 2 benchmark tracking ----
    struct Scene2Data {
        std::vector<Vec3> initial_positions; // entity positions at frame 0
        float settling_max_drift = 0.0f;
        float settling_max_penetration = 0.0f;
        int entities_before_impact = 0;
        int entities_after_impact = 0;
        int impact_frame = 60; // boulder starts moving from frame 0; "impact" = when first contact
        int demoted_count = 0;
        int final_entity_count = 0;
        bool captured_initial = false;
    } s2;

    LOG_INFO("entering main loop — ESC=quit, LMB=chisel, RMB=strike, MMB=carry/drop");
    LOG_INFO("arrow keys=rotate camera, scroll=zoom");

    while (running) {
        PROFILE_SCOPE("frame");
        auto frame_start = std::chrono::high_resolution_clock::now();

        // ---- Events ----
        {
            PROFILE_SCOPE("events");
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {
                if (ev.type == SDL_EVENT_QUIT) running = false;

                if (ev.type == SDL_EVENT_KEY_DOWN) {
                    if (ev.key.key == SDLK_ESCAPE) running = false;

                    float rot_speed = 0.08f;
                    if (ev.key.key == SDLK_LEFT)  cam.rotate(-rot_speed, 0);
                    if (ev.key.key == SDLK_RIGHT) cam.rotate( rot_speed, 0);
                    if (ev.key.key == SDLK_UP)    cam.rotate(0,  rot_speed);
                    if (ev.key.key == SDLK_DOWN)  cam.rotate(0, -rot_speed);
                }

                if (ev.type == SDL_EVENT_MOUSE_MOTION) {
                    mouse_x = ev.motion.x;
                    mouse_y = ev.motion.y;
                }

                if (ev.type == SDL_EVENT_MOUSE_WHEEL) {
                    cam.zoom(-ev.wheel.y * 0.3f);
                }

                if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                    if (ev.button.button == SDL_BUTTON_LEFT) {
                        // Chisel: remove cell at cursor
                        HitResult hit = raycast_grid(cam, mouse_x, mouse_y, WIN_W, WIN_H, sim.grid);
                        if (hit.hit) {
                            sim.chisel(hit.x, hit.y, hit.z);
                            grid_dirty = true;
                            LOG_DEBUG("chisel ({},{},{})", hit.x, hit.y, hit.z);
                        }
                    }

                    if (ev.button.button == SDL_BUTTON_RIGHT) {
                        // Strike: apply downward+forward force at cursor
                        HitResult hit = raycast_grid(cam, mouse_x, mouse_y, WIN_W, WIN_H, sim.grid);
                        if (hit.hit) {
                            Vec3 cam_pos = cam.eye();
                            Vec3 strike_dir = norm(sim.grid.cell_center(hit.x, hit.y, hit.z) - cam_pos);
                            Vec3 force = strike_dir * 5000.0f;
                            sim.apply_force(hit.x, hit.y, hit.z, force);
                            LOG_DEBUG("strike ({},{},{}) force=({:.0f},{:.0f},{:.0f})",
                                      hit.x, hit.y, hit.z, force.x, force.y, force.z);
                        }
                    }

                    if (ev.button.button == SDL_BUTTON_MIDDLE) {
                        // Carry/drop nearest entity
                        if (carried_entity >= 0) {
                            // Drop
                            LOG_DEBUG("dropped entity {}", sim.entities[carried_entity].entity_id);
                            carried_entity = -1;
                        } else {
                            // Pick up nearest entity to cursor hit point
                            HitResult hit = raycast_grid(cam, mouse_x, mouse_y, WIN_W, WIN_H, sim.grid);
                            Vec3 target = hit.hit
                                ? sim.grid.cell_center(hit.x, hit.y, hit.z)
                                : cam.target;
                            carried_entity = find_nearest_entity(sim.entities, target);
                            if (carried_entity >= 0) {
                                LOG_DEBUG("carrying entity {}", sim.entities[carried_entity].entity_id);
                            }
                        }
                    }
                }
            }
        }

        // ---- Update carried entity position ----
        if (carried_entity >= 0 && carried_entity < static_cast<int>(sim.entities.size())) {
            // Move entity toward a point in front of the camera
            Vec3 cam_pos = cam.eye();
            Vec3 fwd = norm(cam.target - cam_pos);
            Vec3 hold_pos = cam_pos + fwd * cam.dist * 0.5f;
            hold_pos.y += 0.5f; // lift slightly

            PromotedEntity& ent = sim.entities[carried_entity];
            Vec3 diff = hold_pos - ent.position;
            ent.velocity = diff * 5.0f; // spring-like carry
        } else {
            carried_entity = -1; // entity was removed
        }

        // ---- Simulation step ----
        float dt;
        {
            PROFILE_SCOPE("sim_step");
            dt = 1.0f / 60.0f;
            sim.step(dt);
        }

        // Check if any promotions/demotions happened (events indicate topology changes)
        for (int i = 0; i < sim.events.count; i++) {
            if (sim.events.events[i].type == EventType::BOND_FRACTURE ||
                sim.events.events[i].type == EventType::CELL_CARVED) {
                grid_dirty = true;
                break;
            }
        }

        // ---- Scene 2 benchmark data collection ----
        if (scene_num == 2) {
            PROFILE_SCOPE("scene2_tracking");

            // Capture initial positions on first frame
            if (!s2.captured_initial && !sim.entities.empty()) {
                s2.initial_positions.resize(sim.entities.size());
                for (size_t i = 0; i < sim.entities.size(); i++) {
                    s2.initial_positions[i] = sim.entities[i].position;
                }
                s2.entities_before_impact = static_cast<int>(sim.entities.size());
                s2.captured_initial = true;
            }

            // Track settling drift (frames 0-60): max position change from initial
            if (frame < 60 && s2.captured_initial) {
                for (size_t i = 0; i < sim.entities.size() && i < s2.initial_positions.size(); i++) {
                    float drift = len(sim.entities[i].position - s2.initial_positions[i]);
                    if (drift > s2.settling_max_drift)
                        s2.settling_max_drift = drift;
                }
                // Track max penetration (how far below ground any entity bottom goes)
                for (size_t i = 0; i < sim.entities.size(); i++) {
                    float bottom = sim.entities[i].position.y - sim.entities[i].half_extents.y;
                    float pen = -bottom; // positive = below ground
                    if (pen > s2.settling_max_penetration)
                        s2.settling_max_penetration = pen;
                }
                // Also track inter-entity penetration
                for (size_t i = 0; i < sim.entities.size(); i++) {
                    for (size_t j = i + 1; j < sim.entities.size(); j++) {
                        Vec3 d = sim.entities[i].position - sim.entities[j].position;
                        Vec3 overlap = {
                            (sim.entities[i].half_extents.x + sim.entities[j].half_extents.x) - std::fabs(d.x),
                            (sim.entities[i].half_extents.y + sim.entities[j].half_extents.y) - std::fabs(d.y),
                            (sim.entities[i].half_extents.z + sim.entities[j].half_extents.z) - std::fabs(d.z)
                        };
                        if (overlap.x > 0 && overlap.y > 0 && overlap.z > 0) {
                            float pen = std::min({overlap.x, overlap.y, overlap.z});
                            if (pen > s2.settling_max_penetration)
                                s2.settling_max_penetration = pen;
                        }
                    }
                }
            }

            // After settling period: snapshot entity count as "after impact" periodically
            if (frame >= 60) {
                s2.entities_after_impact = static_cast<int>(sim.entities.size());
            }

            // Count demotions from events
            for (int i = 0; i < sim.events.count; i++) {
                if (sim.events.events[i].type == EventType::ENTITY_GROUND_HIT) {
                    s2.demoted_count++;
                }
            }

            s2.final_entity_count = static_cast<int>(sim.entities.size());
        }

        // ---- Re-extract mesh if grid changed ----
        if (grid_dirty) {
            PROFILE_SCOPE("mesh_extract");
            extract_surface_mesh(grid_mesh, sim.grid);
            grid_dirty = false;
        }

        // ---- Render ----
        {
            PROFILE_SCOPE("render");

            SDL_SetRenderDrawColor(renderer, 25, 25, 30, 255);
            SDL_RenderClear(renderer);

            // Draw grid ground plane outline
            float ge = cfg.cell_size * cfg.grid_dim;
            draw_wireframe_box(renderer, cam,
                               {0, 0, 0}, {ge, cfg.cell_size, ge},
                               50, 50, 60,
                               cam.fov_deg, ASPECT, WIN_W, WIN_H);

            // Draw grid surface mesh (filled triangles)
            draw_filled_triangles(renderer, grid_mesh, cam,
                                  {0, 0, 0},
                                  cam.fov_deg, ASPECT, WIN_W, WIN_H);

            // Draw entity AABBs as wireframe boxes + their meshes
            for (size_t i = 0; i < sim.entities.size(); i++) {
                const PromotedEntity& ent = sim.entities[i];
                Vec3 he = ent.half_extents;
                Vec3 bmin = ent.position - he;
                Vec3 bmax = ent.position + he;

                // Wireframe AABB (yellow for carried, cyan for others)
                bool is_carried = (static_cast<int>(i) == carried_entity);
                uint8_t er = is_carried ? 255 : 0;
                uint8_t eg = is_carried ? 255 : 200;
                uint8_t eb = is_carried ?   0 : 255;

                draw_wireframe_box(renderer, cam, bmin, bmax,
                                   er, eg, eb,
                                   cam.fov_deg, ASPECT, WIN_W, WIN_H);

                // Entity mesh (offset to entity world position)
                SimpleMesh ent_mesh;
                extract_entity_mesh(ent_mesh, ent);
                if (ent_mesh.index_count > 0) {
                    draw_filled_triangles(renderer, ent_mesh, cam,
                                          ent.position,
                                          cam.fov_deg, ASPECT, WIN_W, WIN_H);
                }
            }

            // ---- HUD bars ----
            // Frame time bar (green, proportional to frame time; full width = 33ms)
            auto frame_end_hud = std::chrono::high_resolution_clock::now();
            float current_ms = std::chrono::duration<float, std::milli>(frame_end_hud - frame_start).count();
            float time_bar = std::min(1.0f, current_ms / 33.0f) * 200.0f;
            SDL_FRect bar1 = {10, 10, time_bar, 6};
            SDL_SetRenderDrawColor(renderer, 0, 200, 100, 255);
            SDL_RenderFillRect(renderer, &bar1);

            // Bond count bar (blue, proportional; full = 100k bonds)
            float bond_bar = std::min(1.0f, static_cast<float>(sim.bonds.count) / 100000.0f) * 200.0f;
            SDL_FRect bar2 = {10, 20, bond_bar, 6};
            SDL_SetRenderDrawColor(renderer, 100, 150, 255, 255);
            SDL_RenderFillRect(renderer, &bar2);

            // Entity count bar (orange, 1 pixel per entity, max 200)
            float ent_bar = std::min(200.0f, static_cast<float>(sim.entities.size()) * 10.0f);
            SDL_FRect bar3 = {10, 30, ent_bar, 6};
            SDL_SetRenderDrawColor(renderer, 255, 180, 50, 255);
            SDL_RenderFillRect(renderer, &bar3);

            // Event count bar (red, 1 pixel per event, max 200)
            float evt_bar = std::min(200.0f, static_cast<float>(sim.events.count) * 2.0f);
            SDL_FRect bar4 = {10, 40, evt_bar, 6};
            SDL_SetRenderDrawColor(renderer, 255, 80, 80, 255);
            SDL_RenderFillRect(renderer, &bar4);

            // Legend dots
            SDL_FRect legend_bg = {4, 50, 130, 55};
            SDL_SetRenderDrawColor(renderer, 0, 0, 0, 150);
            SDL_RenderFillRect(renderer, &legend_bg);

            // Small colored squares as legend markers
            auto draw_legend = [&](float y, uint8_t r, uint8_t g, uint8_t b) {
                SDL_FRect sq = {8, y, 8, 8};
                SDL_SetRenderDrawColor(renderer, r, g, b, 255);
                SDL_RenderFillRect(renderer, &sq);
            };
            draw_legend(54, 0, 200, 100);   // frame time
            draw_legend(66, 100, 150, 255);  // bonds
            draw_legend(78, 255, 180, 50);   // entities
            draw_legend(90, 255, 80, 80);    // events

            SDL_RenderPresent(renderer);
        }

        // ---- Frame timing ----
        auto frame_end = std::chrono::high_resolution_clock::now();
        float frame_ms = std::chrono::duration<float, std::milli>(frame_end - frame_start).count();

        FrameSample sample;
        sample.frame_ms = frame_ms;
        sample.update_ms = 0;
        sample.render_ms = frame_ms;
        sample.custom_int[0] = frame;
        sample.custom_int[1] = static_cast<int>(sim.entities.size());
        sample.custom_int[2] = static_cast<int>(sim.bonds.count);
        sample.custom_int[3] = sim.events.count;
        report.record_frame(sample);

        // Log periodically
        if (frame > 0 && frame % 300 == 0) {
            LOG_INFO("frame {}: avg={:.2f}ms p99={:.2f}ms entities={} bonds={}",
                     frame, report.frame_stats.avg(), report.frame_stats.p99(),
                     sim.entities.size(), sim.bonds.count);
        }

        // Clear events each frame (they're per-step, already read for HUD)
        sim.events.clear();

        // Auto-quit
        if (max_frames > 0 && frame >= max_frames) {
            running = false;
        }

        frame++;
    }

    // ---- Report ----
    LOG_INFO("========================================");
    LOG_INFO("SESSION REPORT ({} frames)", report.frame_stats.total_frames);
    LOG_INFO("========================================");
    LOG_INFO("Avg:  {:.2f} ms ({:.1f} FPS)", report.frame_stats.avg(),
             1000.0f / std::max(0.001f, report.frame_stats.avg()));
    LOG_INFO("P99:  {:.2f} ms", report.frame_stats.p99());
    LOG_INFO("Min:  {:.2f} ms", report.frame_stats.min_frame_ms);
    LOG_INFO("Max:  {:.2f} ms", report.frame_stats.max_frame_ms);
    LOG_INFO("Final entities: {}, bonds: {}", sim.entities.size(), sim.bonds.count);

    if (output_dir) {
        std::string json_path = std::string(output_dir) + "/report.json";
        report.write_json(json_path.c_str(), "mfd_prototype");
        LOG_INFO("JSON report: {}", json_path);

        // Scene 2 specific report
        if (scene_num == 2) {
            std::string s2_path = std::string(output_dir) + "/scene2_report.json";
            FILE* f = std::fopen(s2_path.c_str(), "w");
            if (f) {
                std::fprintf(f, "{\n");
                std::fprintf(f, "  \"settling_max_drift\": %.6f,\n", s2.settling_max_drift);
                std::fprintf(f, "  \"settling_max_penetration\": %.6f,\n", s2.settling_max_penetration);
                std::fprintf(f, "  \"impact_frame\": %d,\n", s2.impact_frame);
                std::fprintf(f, "  \"entities_before_impact\": %d,\n", s2.entities_before_impact);
                std::fprintf(f, "  \"entities_after_impact\": %d,\n", s2.entities_after_impact);
                std::fprintf(f, "  \"demoted_count\": %d,\n", s2.demoted_count);
                std::fprintf(f, "  \"final_entity_count\": %d\n", s2.final_entity_count);
                std::fprintf(f, "}\n");
                std::fclose(f);
                LOG_INFO("scene 2 report: {}", s2_path);
            }
        }
    }

    // ---- Cleanup ----
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    LOG_INFO("clean shutdown");

    return 0;
}
