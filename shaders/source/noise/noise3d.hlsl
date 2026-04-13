// 3D Gradient Noise — Perlin-style, C1 continuous.
// Returns value in [-1, 1]. Also provides analytical gradient.
// Reference: Inigo Quilez, "value noise derivatives"

#ifndef NOISE3D_HLSL
#define NOISE3D_HLSL

// ── Hash functions ──

// Integer hash for gradient lookup (no texture needed)
static float3 hash3(float3 p) {
    p = float3(
        dot(p, float3(127.1, 311.7, 74.7)),
        dot(p, float3(269.5, 183.3, 246.1)),
        dot(p, float3(113.5, 271.9, 124.6))
    );
    return -1.0 + 2.0 * frac(sin(p) * 43758.5453123);
}

// Quintic interpolation: 6t^5 - 15t^4 + 10t^3
// C2 continuous, gives smooth second derivatives
static float3 quintic(float3 t) {
    return t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
}

// Derivative of quintic: 30t^4 - 60t^3 + 30t^2
static float3 quintic_deriv(float3 t) {
    return 30.0 * t * t * (t * (t - 2.0) + 1.0);
}

// ── 3D Gradient Noise ──
// Returns noise value in [-1, 1]
float noise3d(float3 p) {
    float3 i = floor(p);
    float3 f = frac(p);
    float3 u = quintic(f);

    // 8 corner gradients
    float3 ga = hash3(i + float3(0, 0, 0));
    float3 gb = hash3(i + float3(1, 0, 0));
    float3 gc = hash3(i + float3(0, 1, 0));
    float3 gd = hash3(i + float3(1, 1, 0));
    float3 ge = hash3(i + float3(0, 0, 1));
    float3 gf = hash3(i + float3(1, 0, 1));
    float3 gg = hash3(i + float3(0, 1, 1));
    float3 gh = hash3(i + float3(1, 1, 1));

    // Dot products with distance vectors
    float va = dot(ga, f - float3(0, 0, 0));
    float vb = dot(gb, f - float3(1, 0, 0));
    float vc = dot(gc, f - float3(0, 1, 0));
    float vd = dot(gd, f - float3(1, 1, 0));
    float ve = dot(ge, f - float3(0, 0, 1));
    float vf = dot(gf, f - float3(1, 0, 1));
    float vg = dot(gg, f - float3(0, 1, 1));
    float vh = dot(gh, f - float3(1, 1, 1));

    // Trilinear interpolation with quintic curve
    float result = lerp(
        lerp(lerp(va, vb, u.x), lerp(vc, vd, u.x), u.y),
        lerp(lerp(ve, vf, u.x), lerp(vg, vh, u.x), u.y),
        u.z
    );

    return result;
}

// ── 3D Gradient Noise with analytical derivatives ──
// Returns: x = noise value, yzw = gradient (dN/dx, dN/dy, dN/dz)
// Quilez technique: differentiate through the interpolation
float4 noise3d_deriv(float3 p) {
    float3 i = floor(p);
    float3 f = frac(p);
    float3 u = quintic(f);
    float3 du = quintic_deriv(f);

    // 8 corner gradients
    float3 ga = hash3(i + float3(0, 0, 0));
    float3 gb = hash3(i + float3(1, 0, 0));
    float3 gc = hash3(i + float3(0, 1, 0));
    float3 gd = hash3(i + float3(1, 1, 0));
    float3 ge = hash3(i + float3(0, 0, 1));
    float3 gf = hash3(i + float3(1, 0, 1));
    float3 gg = hash3(i + float3(0, 1, 1));
    float3 gh = hash3(i + float3(1, 1, 1));

    // Dot products
    float va = dot(ga, f - float3(0, 0, 0));
    float vb = dot(gb, f - float3(1, 0, 0));
    float vc = dot(gc, f - float3(0, 1, 0));
    float vd = dot(gd, f - float3(1, 1, 0));
    float ve = dot(ge, f - float3(0, 0, 1));
    float vf = dot(gf, f - float3(1, 0, 1));
    float vg = dot(gg, f - float3(0, 1, 1));
    float vh = dot(gh, f - float3(1, 1, 1));

    // Value (trilinear with quintic)
    float value = lerp(
        lerp(lerp(va, vb, u.x), lerp(vc, vd, u.x), u.y),
        lerp(lerp(ve, vf, u.x), lerp(vg, vh, u.x), u.y),
        u.z
    );

    // Analytical gradient
    // d/dx of trilinear interpolation, combining chain rule with quintic derivative
    float3 deriv = ga + u.x * (gb - ga) + u.y * (gc - ga) + u.z * (ge - ga)
                 + u.x * u.y * (ga - gb - gc + gd)
                 + u.y * u.z * (ga - gc - ge + gg)
                 + u.z * u.x * (ga - gb - ge + gf)
                 + u.x * u.y * u.z * (-ga + gb + gc - gd + ge - gf - gg + gh)
                 + du * float3(
                     lerp(lerp(vb - va, vd - vc, u.y), lerp(vf - ve, vh - vg, u.y), u.z),
                     lerp(lerp(vc - va, vd - vb, u.x), lerp(vg - ve, vh - vf, u.x), u.z),
                     lerp(lerp(ve - va, vf - vb, u.x), lerp(vg - vc, vh - vd, u.x), u.y)
                   );

    return float4(value, deriv);
}

#endif // NOISE3D_HLSL
