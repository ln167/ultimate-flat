// Voronoi / Worley Noise — cell-based distance functions.
// Returns F1 (nearest), F2 (second nearest), and cell ID.
// F2-F1 gives crack/edge patterns.

#ifndef VORONOI_HLSL
#define VORONOI_HLSL

// Hash for cell jitter — deterministic, no textures
static float3 voronoi_hash(float3 p) {
    p = float3(
        dot(p, float3(127.1, 311.7, 74.7)),
        dot(p, float3(269.5, 183.3, 246.1)),
        dot(p, float3(113.5, 271.9, 124.6))
    );
    return frac(sin(p) * 43758.5453);
}

struct VoronoiResult {
    float f1;       // distance to nearest cell center
    float f2;       // distance to second nearest
    float3 cell_id; // integer coordinates of nearest cell (for per-cell variation)
};

// 3D Voronoi with F1 and F2 distances
VoronoiResult voronoi3d(float3 p) {
    float3 i = floor(p);
    float3 f = frac(p);

    VoronoiResult result;
    result.f1 = 100.0;
    result.f2 = 100.0;
    result.cell_id = float3(0, 0, 0);

    // Search 3x3x3 neighborhood
    for (int z = -1; z <= 1; z++) {
        for (int y = -1; y <= 1; y++) {
            for (int x = -1; x <= 1; x++) {
                float3 neighbor = float3(x, y, z);
                float3 cell_pos = neighbor + voronoi_hash(i + neighbor) - f;
                float dist = dot(cell_pos, cell_pos); // squared distance (cheaper)

                if (dist < result.f1) {
                    result.f2 = result.f1;
                    result.f1 = dist;
                    result.cell_id = i + neighbor;
                } else if (dist < result.f2) {
                    result.f2 = dist;
                }
            }
        }
    }

    // Return actual distances (not squared)
    result.f1 = sqrt(result.f1);
    result.f2 = sqrt(result.f2);
    return result;
}

// Voronoi edge distance: F2 - F1
// Thin values near cell boundaries = crack patterns
float voronoi_edges(float3 p) {
    VoronoiResult v = voronoi3d(p);
    return v.f2 - v.f1;
}

// Voronoi with smooth minimum for rounded cells
// (Quilez smooth Voronoi)
float voronoi_smooth(float3 p, float smoothness) {
    float3 i = floor(p);
    float3 f = frac(p);

    float res = 0.0;
    for (int z = -1; z <= 1; z++) {
        for (int y = -1; y <= 1; y++) {
            for (int x = -1; x <= 1; x++) {
                float3 neighbor = float3(x, y, z);
                float3 cell_pos = neighbor + voronoi_hash(i + neighbor) - f;
                float dist = length(cell_pos);
                res += exp(-smoothness * dist);
            }
        }
    }

    return -(1.0 / smoothness) * log(res);
}

#endif // VORONOI_HLSL
