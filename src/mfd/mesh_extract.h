#pragma once
#include "game_math.h"
#include <cstdint>
#include <vector>

class VoxelGrid;
struct PromotedEntity;

struct SimpleMesh {
    std::vector<float>    positions;  // xyz interleaved, 3 floats per vertex
    std::vector<float>    normals;    // xyz interleaved, 3 floats per vertex
    std::vector<uint8_t>  colors;     // rgb, 3 bytes per vertex
    std::vector<float>    ao;         // per-vertex ambient occlusion (0-1), 1 float per vertex
    std::vector<uint32_t> indices;    // triangle indices
    uint32_t vertex_count = 0;
    uint32_t index_count = 0;

    void clear();
};

// Extract visible surface faces from grid (where solid cell has air neighbor)
void extract_surface_mesh(SimpleMesh& mesh, const VoxelGrid& grid);

// Extract mesh from a promoted entity's voxel snapshot
void extract_entity_mesh(SimpleMesh& mesh, const PromotedEntity& entity);
