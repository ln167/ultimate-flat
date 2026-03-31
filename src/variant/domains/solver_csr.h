#pragma once
// Algorithm 8: Flat CSR Connectivity
// Reference: docs/solver-algorithms.md, Algorithm 8
//
// Replaces vector<vector<uint32_t>> adjacency in connectivity.cpp with
// Compressed Sparse Row (CSR) format: two flat arrays, two allocations total.
//
// This is not a solver dispatch variant -- it optimizes find_regions().
// Used by the variant runner to measure connectivity scan improvement.

#include "mfd/bonds.h"
#include <cstdint>
#include <vector>

struct CSRAdjacency {
    std::vector<uint32_t> neighbors;  // all neighbor indices, concatenated
    std::vector<uint32_t> offsets;    // offsets[i] = start of cell i's neighbors
    // cell i's neighbors: neighbors[offsets[i] .. offsets[i+1])
};

// Build CSR adjacency from intact bonds. Two passes: count, prefix sum, fill.
void build_csr_adjacency(CSRAdjacency& csr, const BondSystem& bonds, uint32_t total_cells);

// BFS using CSR adjacency. Returns connected components as vectors of cell indices.
// Uses a flat queue (vector with index) instead of std::queue.
// Uses int counts[256] instead of unordered_map for material counting.
struct VoxelGrid;
struct InteractionZone;
struct Region;

std::vector<Region> find_regions_csr(const VoxelGrid& grid, const BondSystem& bonds,
                                     const InteractionZone* zone = nullptr);
