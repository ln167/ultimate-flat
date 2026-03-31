// Replay Grid Viewer — mesh-based playback.
// Reconstructs surface meshes from captured grid state each frame.
// Entities render as instanced cubes (flying debris).
#include "variant/viewer/replay_grid.h"
#include "mfd/voxel_grid.h"
#include "mfd/mesh_extract.h"
#include "mfd/materials.h"
#include "render/gpu_renderer.h"
#include "log.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <random>

namespace fs = std::filesystem;

// ── Load captures ──

bool ReplayGrid::load_from_directory(const char* dir) {
    std::vector<std::string> paths;
    if (!fs::exists(dir)) {
        LOG_ERROR("replay grid: directory '{}' not found", dir);
        return false;
    }
    for (const auto& entry : fs::directory_iterator(dir)) {
        if (entry.path().extension() == ".cap") {
            paths.push_back(entry.path().string());
        }
    }
    if (paths.empty()) {
        LOG_ERROR("replay grid: no .cap files found in '{}'", dir);
        return false;
    }
    std::sort(paths.begin(), paths.end());
    return load_captures(paths);
}

bool ReplayGrid::load_captures(const std::vector<std::string>& paths) {
    panels.clear();
    max_frames = 0;

    for (size_t i = 0; i < paths.size(); i++) {
        ReplayPanel panel;
        if (!load_capture(panel.capture, paths[i].c_str())) {
            LOG_WARN("replay grid: failed to load '{}'", paths[i]);
            continue;
        }
        panel.display_order = static_cast<int>(panels.size());
        int frame_count = static_cast<int>(panel.capture.frames.size());
        if (frame_count > max_frames) max_frames = frame_count;
        LOG_INFO("replay grid: loaded '{}' ({} frames, variant='{}')",
                 paths[i], frame_count, panel.capture.variant_name);
        panels.push_back(std::move(panel));
    }

    current_frame = 0;
    return !panels.empty();
}

// ── Blind mode ──

void ReplayGrid::enable_blind_mode() {
    blind_mode = true;
    revealed = false;
    std::vector<int> order(panels.size());
    for (size_t i = 0; i < panels.size(); i++) order[i] = static_cast<int>(i);
    std::random_device rd;
    std::mt19937 rng(rd());
    std::shuffle(order.begin(), order.end(), rng);
    for (size_t i = 0; i < panels.size(); i++) {
        panels[i].display_order = order[i];
        panels[i].name_hidden = true;
    }
}

void ReplayGrid::reveal() {
    revealed = true;
    for (auto& p : panels) p.name_hidden = false;
}

// ── Playback ──

void ReplayGrid::advance(float dt) {
    if (!playing) return;
    static float accumulator = 0.0f;
    accumulator += dt * playback_speed;
    float frame_time = 1.0f / 60.0f;
    while (accumulator >= frame_time && current_frame < max_frames - 1) {
        current_frame++;
        accumulator -= frame_time;
    }
    if (current_frame >= max_frames - 1) playing = false;
}

void ReplayGrid::set_frame(int frame) {
    current_frame = std::clamp(frame, 0, max_frames > 0 ? max_frames - 1 : 0);
}

// ── Build surface mesh from captured grid state ──

void build_frame_mesh(const CapturedFrame& frame, int grid_dim, float cell_size,
                      SimpleMesh& out_mesh) {
    // Reconstruct a temporary VoxelGrid from the captured material bytes
    VoxelGrid grid;
    grid.init(grid_dim, cell_size);

    uint32_t total = static_cast<uint32_t>(grid_dim * grid_dim * grid_dim);
    for (uint32_t i = 0; i < total && i < frame.grid_materials.size(); i++) {
        int x = i % grid_dim;
        int y = (i / grid_dim) % grid_dim;
        int z = i / (grid_dim * grid_dim);
        if (frame.grid_materials[i] != 0) {
            grid.set(x, y, z, {frame.grid_materials[i], 0, 0});
        }
    }

    // Extract surface mesh (greedy meshing with AO)
    extract_surface_mesh(out_mesh, grid);
}

// ── Build entity instances from captured entity states ──
// Each entity's cells are rotated by the entity's orientation and placed at its position.

static uint32_t material_to_color(MaterialId mat) {
    switch (mat) {
        case MAT_STONE: return pack_rgba(155, 150, 160);
        case MAT_WOOD:  return pack_rgba(139, 90, 43);
        case MAT_SOIL:  return pack_rgba(90, 70, 45);
        default:        return pack_rgba(180, 180, 180);
    }
}

void build_entity_instances(const CapturedFrame& frame, float cell_size,
                            std::vector<VoxelInstance>& out_instances) {
    out_instances.clear();

    for (const auto& ent : frame.entities) {
        for (size_t c = 0; c < ent.cell_offsets.size(); c++) {
            Vec3 local = ent.cell_offsets[c];
            // Rotate local offset by entity orientation (quaternion rotation: q * v * q^-1)
            Vec3 rotated = quat_rotate(ent.orientation, local);
            Vec3 world = ent.position + rotated;

            VoxelInstance inst;
            inst.px = world.x;
            inst.py = world.y;
            inst.pz = world.z;
            inst.scale = cell_size;
            uint8_t mat = c < ent.cell_materials.size() ? ent.cell_materials[c]
                                                        : static_cast<uint8_t>(ent.material);
            // Add per-cell color variation
            uint32_t hash = static_cast<uint32_t>(c) * 2654435761u;
            int var = static_cast<int>((hash & 0xFF) % 15) - 7;
            uint32_t base = material_to_color(static_cast<MaterialId>(mat));
            uint8_t r = static_cast<uint8_t>(std::clamp(static_cast<int>(base & 0xFF) + var, 0, 255));
            uint8_t g = static_cast<uint8_t>(std::clamp(static_cast<int>((base >> 8) & 0xFF) + var, 0, 255));
            uint8_t b = static_cast<uint8_t>(std::clamp(static_cast<int>((base >> 16) & 0xFF) + var, 0, 255));
            inst.color = pack_rgba(r, g, b);
            inst._pad = 0;
            out_instances.push_back(inst);
        }
    }
}
