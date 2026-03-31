#pragma once
// Replay Grid Viewer — multi-panel synchronized capture playback.
// Renders with full mesh extraction (same quality as the game).
// See: docs/variant-framework-spec.md, Steps 10-11

#include "variant/variant_capture.h"
#include "variant/variant.h"
#include "mfd/mesh_extract.h"
#include "render/gpu_renderer.h"
#include <string>
#include <vector>

// Panel state for one variant in the grid
struct ReplayPanel {
    CaptureSequence capture;
    HumanEval::Verdict verdict = HumanEval::UNREVIEWED;
    std::string notes;
    int display_order = 0;
    bool name_hidden = false;
};

// Replay grid state
struct ReplayGrid {
    std::vector<ReplayPanel> panels;
    int current_frame = 0;
    int max_frames = 0;
    bool playing = false;
    bool blind_mode = false;
    bool revealed = false;
    float playback_speed = 1.0f;

    bool load_from_directory(const char* dir);
    bool load_captures(const std::vector<std::string>& paths);
    void enable_blind_mode();
    void reveal();
    void advance(float dt);
    void set_frame(int frame);
};

// Build a surface mesh from a captured frame's grid state.
// Reconstructs a temporary VoxelGrid from the material bytes,
// calls extract_surface_mesh, returns the result.
void build_frame_mesh(const CapturedFrame& frame, int grid_dim, float cell_size,
                      SimpleMesh& out_mesh);

// Build instance data for entity fragments from a captured frame.
// Each entity's cells are transformed by entity position + orientation.
void build_entity_instances(const CapturedFrame& frame, float cell_size,
                            std::vector<VoxelInstance>& out_instances);
