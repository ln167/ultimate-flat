#pragma once
#include "game_math.h"
#include <cstddef>
#include <cstdint>

// Maximum contact points per manifold (box corners)
static constexpr int MAX_CONTACT_POINTS = 4;
// Maximum manifolds tracked across all entity pairs
static constexpr int MAX_MANIFOLDS = 256;

struct ContactPoint {
    Vec3  position;          // world-space contact position
    Vec3  normal;            // contact normal (points from B toward A, or up for ground)
    float penetration;       // positive = overlapping
    float normal_impulse;    // accumulated normal impulse (warm starting)
    float tangent_impulse_1; // accumulated friction impulse axis 1
    float tangent_impulse_2; // accumulated friction impulse axis 2
};

struct ContactManifold {
    size_t entity_a;           // index into entities array
    size_t entity_b;           // index into entities array, SIZE_MAX = ground plane
    ContactPoint points[MAX_CONTACT_POINTS];
    int    point_count;
    float  friction;
    float  restitution;
};

struct ContactCache {
    ContactManifold manifolds[MAX_MANIFOLDS];
    int count = 0;

    // Find existing manifold for a pair, return index or -1
    int find(size_t a, size_t b) const {
        for (int i = 0; i < count; i++) {
            if (manifolds[i].entity_a == a && manifolds[i].entity_b == b)
                return i;
        }
        return -1;
    }

    // Add a new manifold, return index. Returns -1 if full.
    int add() {
        if (count >= MAX_MANIFOLDS) return -1;
        int idx = count++;
        manifolds[idx] = {};
        return idx;
    }

    void clear() { count = 0; }
};

