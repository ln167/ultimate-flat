#pragma once
#include "game_math.h"
#include <cstdint>

// A tool is a description of how force meets surface.
// The material's response emerges from bond physics — no tool-specific fracture code.
struct ToolDef {
    // Contact geometry — where force is applied relative to strike point
    enum Shape : uint8_t { POINT, DISC, LINE, RECT };
    Shape contact_shape = POINT;
    float contact_radius = 0.0f;   // meters (DISC radius, LINE half-length)
    float contact_width  = 0.0f;   // meters (RECT/LINE width, 0 = single cell thin)

    // Force characteristics
    float force_magnitude = 0.0f;  // Newtons total (distributed across contact area)
    Vec3  force_direction = {0, -1, 0}; // relative to strike direction (0,-1,0 = into surface)

    // Interaction mode
    enum Mode : uint8_t {
        IMPULSE,    // one-frame velocity change (hammer, pickaxe)
        SUSTAINED,  // continuous force every frame until removed (wedge, clamp, weight)
        REMOVAL,    // removes material along force direction (drill, boring tool)
    };
    Mode mode = IMPULSE;

    // REMOVAL mode: meters of material removed per second along force direction
    float removal_depth_per_sec = 0.0f;

    // Sustained mode: how many ticks to apply force (-1 = until explicitly removed)
    int sustained_ticks = -1;

    // Fragment scale hint for future grid refinement.
    // 0 = use current cell_size, >0 = desired cell_size near impact.
    // Currently stored but not acted on (grid refinement not yet implemented).
    float fragment_scale = 0.0f;
};

// Predefined tools — define new tools by creating new ToolDef instances.
// Never write tool-specific fracture logic.
namespace tools {

inline constexpr ToolDef PICKAXE = {
    .contact_shape = ToolDef::POINT,
    .contact_radius = 0.0f,
    .contact_width = 0.0f,
    .force_magnitude = 15000.0f,
    .force_direction = {0, -1, 0},
    .mode = ToolDef::IMPULSE,
    .removal_depth_per_sec = 0.0f,
    .sustained_ticks = 0,
    .fragment_scale = 0.025f,
};

inline constexpr ToolDef SLEDGEHAMMER = {
    .contact_shape = ToolDef::DISC,
    .contact_radius = 0.08f,
    .contact_width = 0.0f,
    .force_magnitude = 50000.0f,
    .force_direction = {0, -1, 0},
    .mode = ToolDef::IMPULSE,
    .removal_depth_per_sec = 0.0f,
    .sustained_ticks = 0,
    .fragment_scale = 0.0f,
};

inline constexpr ToolDef WEDGE = {
    .contact_shape = ToolDef::LINE,
    .contact_radius = 0.10f,
    .contact_width = 0.005f,
    .force_magnitude = 8000.0f,
    .force_direction = {1, 0, 0},  // pushes outward perpendicular to line
    .mode = ToolDef::SUSTAINED,
    .removal_depth_per_sec = 0.0f,
    .sustained_ticks = -1,         // stays until removed
    .fragment_scale = 0.0f,
};

inline constexpr ToolDef DRILL = {
    .contact_shape = ToolDef::POINT,
    .contact_radius = 0.01f,
    .contact_width = 0.0f,
    .force_magnitude = 2000.0f,
    .force_direction = {0, -1, 0},
    .mode = ToolDef::REMOVAL,
    .removal_depth_per_sec = 0.02f,
    .sustained_ticks = 0,
    .fragment_scale = 0.0f,
};

inline constexpr ToolDef CHISEL = {
    .contact_shape = ToolDef::LINE,
    .contact_radius = 0.03f,
    .contact_width = 0.002f,
    .force_magnitude = 10000.0f,
    .force_direction = {0, -1, 0},
    .mode = ToolDef::IMPULSE,
    .removal_depth_per_sec = 0.0f,
    .sustained_ticks = 0,
    .fragment_scale = 0.025f,
};

} // namespace tools

// Forward declarations
struct Simulation;

// Apply a tool strike at a world position with a given strike direction.
// Computes contact cells from tool shape, applies force/removal per mode.
// strike_dir should be normalized.
void apply_tool(Simulation& sim, const ToolDef& tool,
                Vec3 world_pos, Vec3 strike_dir);
