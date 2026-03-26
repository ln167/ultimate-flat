#pragma once
#include "mfd/simulation.h"
#include <cstdint>
#include <cstring>
#include <cstdio>

// FNV-1a hash helpers
static inline uint64_t fnv1a_init() { return 14695981039346656037ULL; }
static inline uint64_t fnv1a_byte(uint64_t h, uint8_t b) {
    return (h ^ b) * 1099511628211ULL;
}
static inline uint64_t fnv1a_bytes(uint64_t h, const void* data, size_t len) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < len; i++) h = fnv1a_byte(h, p[i]);
    return h;
}

// Hash the complete world state of a simulation for determinism checking.
// Covers: all grid cells (material + damage), all entity positions/velocities,
// all bond broken flags.
static uint64_t hash_world_state(const Simulation& sim) {
    uint64_t h = fnv1a_init();

    // Hash all grid cells
    int total = sim.grid.dim * sim.grid.dim * sim.grid.dim;
    for (int i = 0; i < total; i++) {
        h = fnv1a_byte(h, sim.grid.cells[i].material_id);
        h = fnv1a_byte(h, sim.grid.cells[i].damage);
        h = fnv1a_bytes(h, &sim.grid.cells[i].flags, sizeof(sim.grid.cells[i].flags));
    }

    // Hash entity count and positions (bitcast floats to bytes)
    uint32_t entity_count = static_cast<uint32_t>(sim.entities.size());
    h = fnv1a_bytes(h, &entity_count, sizeof(entity_count));
    for (const auto& e : sim.entities) {
        h = fnv1a_bytes(h, &e.position, sizeof(Vec3));
        h = fnv1a_bytes(h, &e.velocity, sizeof(Vec3));
        h = fnv1a_bytes(h, &e.mass, sizeof(float));
    }

    // Hash bond states
    h = fnv1a_bytes(h, &sim.bonds.count, sizeof(sim.bonds.count));
    for (uint32_t b = 0; b < sim.bonds.count; b++) {
        h = fnv1a_byte(h, sim.bonds.broken[b]);
    }

    return h;
}

// Ensure test_results/ directory exists (cross-platform)
static void ensure_test_results_dir() {
#ifdef _WIN32
    system("if not exist test_results mkdir test_results");
#else
    system("mkdir -p test_results");
#endif
}
