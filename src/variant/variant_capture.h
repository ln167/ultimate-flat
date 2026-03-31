#pragma once
// Variant Capture -- frame state snapshot for replay grid.
// Captures the full scene state per frame: grid cells + entity states.
// Replay reconstructs meshes via extract_surface_mesh / extract_entity_mesh
// and renders with the real GPU renderer (same quality as the game).

#include "game_math.h"
#include "mfd/materials.h"
#include <cstdint>
#include <vector>
#include <string>

// Per-entity state captured each frame (position, orientation, shape)
struct CapturedEntity {
    Vec3 position;
    Quat orientation;
    Vec3 velocity;
    Vec3 half_extents;
    MaterialId material;
    // Cell offsets relative to entity center (the fragment shape)
    std::vector<Vec3> cell_offsets;
    std::vector<uint8_t> cell_materials;
};

// One frame of captured state.
struct CapturedFrame {
    int frame_number = 0;

    // Grid state: one byte per cell (material_id, 0 = air).
    // Size = grid_dim^3. Indexed as x + y*dim + z*dim*dim.
    std::vector<uint8_t> grid_materials;

    // Entity states (fragments in flight or landed)
    std::vector<CapturedEntity> entities;
};

// Sequence of frames for one run.
struct CaptureSequence {
    std::string variant_name;
    std::string scenario_name;
    uint32_t seed = 0;
    float cell_size = 0.05f;
    int grid_dim = 48;
    std::vector<CapturedFrame> frames;
};

// Capture current simulation state into a frame.
struct Simulation;
CapturedFrame capture_frame(const Simulation& sim, int frame_number);

// Save/load capture sequence to/from binary file.
bool save_capture(const CaptureSequence& seq, const char* path);
bool load_capture(CaptureSequence& seq, const char* path);
