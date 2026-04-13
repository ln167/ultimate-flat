// Domain Warping — f(p + f(p)) for organic distortion.
// One level of warping: warp the input coordinates with FBM before evaluating.
// Reference: Inigo Quilez, "domain warping"

#ifndef DOMAIN_WARP_HLSL
#define DOMAIN_WARP_HLSL

#include "noise/fbm.hlsl"

// Warp a position using FBM displacement.
// Returns the warped position. Feed this into your noise function.
// strength controls how much the domain is displaced (0.5-2.0 typical)
float3 domain_warp_pos(float3 p, float strength) {
    // Use offset seeds so each axis warps independently
    float wx = fbm(p + float3(0.0, 0.0, 0.0));
    float wy = fbm(p + float3(5.2, 1.3, 2.8));
    float wz = fbm(p + float3(1.7, 9.2, 6.1));
    return p + float3(wx, wy, wz) * strength;
}

// Evaluate FBM at a domain-warped position (one level)
// This is the classic f(p + f(p)) pattern
float warped_fbm(float3 p, float warp_strength) {
    float3 warped = domain_warp_pos(p, warp_strength);
    return fbm(warped);
}

// Two-level warp: f(p + f(p + f(p))) for very organic patterns
// More expensive (3x the noise evaluations) but gives beautiful results
float warped_fbm_2(float3 p, float warp1, float warp2) {
    // First level
    float3 q = domain_warp_pos(p, warp1);
    // Second level
    float3 r = domain_warp_pos(q, warp2);
    return fbm(r);
}

// Warped FBM with derivative (for normal perturbation)
// Returns: x = warped fbm value, yzw = approximate gradient
float4 warped_fbm_deriv(float3 p, float warp_strength) {
    float3 warped = domain_warp_pos(p, warp_strength);
    return fbm_deriv(warped);
}

#endif // DOMAIN_WARP_HLSL
