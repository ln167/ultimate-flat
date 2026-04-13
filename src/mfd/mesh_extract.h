#pragma once
#include "game_math.h"
#include <cstdint>
#include <vector>

class VoxelGrid;
struct PromotedEntity;

struct SimpleMesh {
    std::vector<float>    positions;    // xyz interleaved, 3 floats per vertex
    std::vector<float>    normals;      // xyz interleaved, 3 floats per vertex
    std::vector<uint8_t>  colors;       // rgb, 3 bytes per vertex
    std::vector<float>    ao;           // per-vertex ambient occlusion (0-1), 1 float per vertex
    std::vector<float>    material_ids; // per-vertex material ID (float), 1 per vertex
    std::vector<uint32_t> indices;      // triangle indices
    uint32_t vertex_count = 0;
    uint32_t index_count = 0;

    void clear();
};

// Extract visible surface faces from grid (where solid cell has air neighbor)
void extract_surface_mesh(SimpleMesh& mesh, const VoxelGrid& grid);

// Extract smooth surface using Surface Nets algorithm (isosurface extraction).
// Produces rounded, non-blocky meshes — much better visual quality than face-based.
// Per-vertex: position, smooth normal, color with noise, AO, material_id.
void extract_surface_nets(SimpleMesh& mesh, const VoxelGrid& grid);

// Extract face-based surface mesh with Laplacian smoothing applied.
// Starts from the watertight face mesh, then relaxes vertex positions toward
// neighbor averages for a smoother, more organic appearance.
// smooth_iterations: number of smoothing passes (3-5 is good).
// smooth_factor: blend factor per iteration (0.3-0.7, higher = smoother).
// Populates material_ids for deferred renderer compatibility.
void extract_smoothed_surface(SimpleMesh& mesh, const VoxelGrid& grid,
                              int smooth_iterations = 4, float smooth_factor = 0.5f);

// Extract mesh from a promoted entity's voxel snapshot
void extract_entity_mesh(SimpleMesh& mesh, const PromotedEntity& entity);
