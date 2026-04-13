// Fractal Brownian Motion — layered noise with decreasing amplitude.
// 5 octaves, lacunarity 2.0, gain 0.5 (classic "1/f" noise).
// Uses noise3d.hlsl as the base noise function.

#ifndef FBM_HLSL
#define FBM_HLSL

#include "noise/noise3d.hlsl"

// Standard FBM: 5 octaves of gradient noise
// Returns value roughly in [-1, 1] (depends on octave count)
float fbm(float3 p) {
    float value = 0.0;
    float amplitude = 0.5;
    float frequency = 1.0;

    [unroll]
    for (int i = 0; i < 5; i++) {
        value += amplitude * noise3d(p * frequency);
        frequency *= 2.0;   // lacunarity
        amplitude *= 0.5;   // gain
    }

    return value;
}

// FBM with configurable octaves
float fbm_octaves(float3 p, int octaves, float lacunarity, float gain) {
    float value = 0.0;
    float amplitude = 0.5;
    float frequency = 1.0;

    for (int i = 0; i < octaves; i++) {
        value += amplitude * noise3d(p * frequency);
        frequency *= lacunarity;
        amplitude *= gain;
    }

    return value;
}

// FBM with analytical derivatives (for normal perturbation)
// Returns: x = fbm value, yzw = accumulated gradient
float4 fbm_deriv(float3 p) {
    float4 result = float4(0, 0, 0, 0);
    float amplitude = 0.5;
    float frequency = 1.0;

    [unroll]
    for (int i = 0; i < 5; i++) {
        float4 n = noise3d_deriv(p * frequency);
        result.x += amplitude * n.x;
        result.yzw += amplitude * frequency * n.yzw;
        frequency *= 2.0;
        amplitude *= 0.5;
    }

    return result;
}

// Turbulence: absolute-value FBM for sharper ridges
// Good for crack/vein patterns
float turbulence(float3 p) {
    float value = 0.0;
    float amplitude = 0.5;
    float frequency = 1.0;

    [unroll]
    for (int i = 0; i < 5; i++) {
        value += amplitude * abs(noise3d(p * frequency));
        frequency *= 2.0;
        amplitude *= 0.5;
    }

    return value;
}

// Ridged FBM: inverted absolute value for sharp ridges
// Returns values in [0, 1] range
float ridged_fbm(float3 p) {
    float value = 0.0;
    float amplitude = 0.5;
    float frequency = 1.0;
    float prev = 1.0;

    [unroll]
    for (int i = 0; i < 5; i++) {
        float n = abs(noise3d(p * frequency));
        n = 1.0 - n;       // invert: ridges become peaks
        n = n * n;          // sharpen
        value += n * amplitude * prev;
        prev = n;
        frequency *= 2.0;
        amplitude *= 0.5;
    }

    return value;
}

#endif // FBM_HLSL
