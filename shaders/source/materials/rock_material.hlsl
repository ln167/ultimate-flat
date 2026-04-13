// Procedural Rock Material — evaluates all rock-like materials.
// Uses triplanar projection, FBM for color, Voronoi for cracks,
// domain warping for organic feel, and analytical derivatives for bump.
//
// Material palette by matID:
//   1 = STONE     — dark weathered granite, warm brown/gray
//   5 = SHALE     — dark slate with horizontal banding
//   6 = SANDSTONE — warm tan/buff
//
// Designed to be called from the G-buffer fragment shader.

#ifndef ROCK_MATERIAL_HLSL
#define ROCK_MATERIAL_HLSL

#include "noise/domain_warp.hlsl"
#include "noise/voronoi.hlsl"

struct RockMaterial {
    float3 albedo;      // base color output
    float3 normal;      // perturbed normal (world space)
    float roughness;    // PBR roughness
    float ao;           // procedural ambient occlusion (multiply with vertex AO)
};

// ── Material color palettes ──

struct RockPalette {
    float3 base;        // dominant color
    float3 dark;        // shadow/crack color
    float3 light;       // highlight variation
    float3 accent;      // mineral flecks / veins
    float3 warm;        // warm brown patches (geological variation)
};

static RockPalette get_palette(uint matID) {
    RockPalette pal;

    if (matID == 5) {
        // SHALE — dark slate with blue-gray undertones
        pal.base   = float3(0.12, 0.11, 0.10);
        pal.dark   = float3(0.08, 0.07, 0.07);
        pal.light  = float3(0.16, 0.15, 0.14);
        pal.accent = float3(0.13, 0.11, 0.12);
        pal.warm   = float3(0.14, 0.11, 0.08);
    } else if (matID == 6) {
        // SANDSTONE — warm tan/buff (slightly darkened)
        pal.base   = float3(0.42, 0.34, 0.24);
        pal.dark   = float3(0.34, 0.27, 0.19);
        pal.light  = float3(0.50, 0.41, 0.30);
        pal.accent = float3(0.44, 0.32, 0.22);
        pal.warm   = float3(0.40, 0.30, 0.18);
    } else {
        // STONE (default) — dark weathered granite.
        // Real outdoor rock is DARK gray with warm brown variation.
        pal.base   = float3(0.15, 0.14, 0.13);
        pal.dark   = float3(0.10, 0.09, 0.09);
        pal.light  = float3(0.20, 0.19, 0.17);
        pal.accent = float3(0.17, 0.15, 0.12);
        pal.warm   = float3(0.18, 0.14, 0.10);  // warm brown patches
    }

    return pal;
}

// ── Triplanar projection helper ──
// Evaluates a noise function from 3 axis-aligned projections and blends by normal.
// This avoids stretching artifacts on steep surfaces.

struct TriplanarWeights {
    float3 weights; // per-axis blend weights (sum = 1)
};

static TriplanarWeights compute_triplanar_weights(float3 worldNormal) {
    TriplanarWeights tw;
    float3 blend = abs(worldNormal);
    // Sharpen the blend to reduce transition zone
    blend = pow(blend, 4.0);
    blend /= (blend.x + blend.y + blend.z + 0.0001);
    tw.weights = blend;
    return tw;
}

static float triplanar_noise(float3 worldPos, float3 weights, float scale) {
    // Project from each axis — extend float2 to float3 with offset z to avoid symmetry
    float nx = noise3d(float3(worldPos.yz * scale, 0.0));
    float ny = noise3d(float3(worldPos.xz * scale, 1.0));
    float nz = noise3d(float3(worldPos.xy * scale, 2.0));
    return nx * weights.x + ny * weights.y + nz * weights.z;
}

static float triplanar_fbm(float3 worldPos, float3 weights, float scale) {
    float fx = fbm(float3(worldPos.yz * scale, 0.0));
    float fy = fbm(float3(worldPos.xz * scale, 1.0));
    float fz = fbm(float3(worldPos.xy * scale, 2.0));
    return fx * weights.x + fy * weights.y + fz * weights.z;
}

static float triplanar_warped_fbm(float3 worldPos, float3 weights, float scale, float warp) {
    float wx = warped_fbm(float3(worldPos.yz * scale, 0.0), warp);
    float wy = warped_fbm(float3(worldPos.xz * scale, 1.0), warp);
    float wz = warped_fbm(float3(worldPos.xy * scale, 2.0), warp);
    return wx * weights.x + wy * weights.y + wz * weights.z;
}

// ── Normal perturbation from noise derivatives ──
// Compute perturbed normal using Quilez analytical gradient technique.
// The gradient of the noise tells us how the surface height changes.

static float3 perturb_normal(float3 worldNormal, float3 worldPos, float bump_scale, float bump_strength) {
    // Get FBM with derivatives in world space
    float4 nd = fbm_deriv(worldPos * bump_scale);
    float3 grad = nd.yzw;

    // Project gradient onto surface tangent plane
    // n_perturbed = normalize(n - bump_strength * (grad - n * dot(grad, n)))
    float3 n = normalize(worldNormal);
    float3 surfGrad = grad - n * dot(grad, n);  // project to tangent plane
    float3 perturbed = normalize(n - bump_strength * surfGrad);

    return perturbed;
}

// ── Main evaluation function ──

RockMaterial evaluate_rock_material(float3 worldPos, float3 worldNormal, uint matID) {
    RockMaterial result;

    // Scale factor: convert world-space positions to noise-space.
    // Boulder is ~0.96 units across (48 cells * 0.02), so scale up for visible detail.
    float baseScale = 8.0;

    float3 scaledPos = worldPos * baseScale;
    float3 n = normalize(worldNormal);

    // Triplanar weights
    TriplanarWeights tw = compute_triplanar_weights(n);
    float3 w = tw.weights;

    // Get material palette
    RockPalette pal = get_palette(matID);

    // ────────────────────────────────────────────
    // Face flatness detection
    // ────────────────────────────────────────────
    // Key insight: real rocks have flat faces (bedding planes) and rough faces (fractures).
    // We use the normal's alignment with cardinal axes as a proxy for "flat face":
    // - Normal closely aligned with Y axis = flat top/bottom (bedding plane)
    // - Normal closely aligned with Z axis (negative) = flat back face (cliff face)
    // - Other normals = broken/fractured faces
    // "flatness" is 0.0 on rough/broken faces, 1.0 on perfectly flat faces.
    float flatY = abs(n.y);          // how much normal faces up/down (bedding)
    float flatZ = saturate(-n.z);    // how much normal faces -Z (back face)
    float flatness = saturate(max(flatY * flatY, flatZ * flatZ * 0.8));
    // Rough faces get more texture detail intensity
    float roughFace = 1.0 - flatness;

    // ────────────────────────────────────────────
    // 1. Base color — subtle granite-like variation
    // ────────────────────────────────────────────
    // Gentle domain warping (0.3 instead of 0.9) — prevents hard camo-like patches
    float warpedNoise = triplanar_warped_fbm(worldPos, w, baseScale * 1.5, 0.3);
    // Narrow blend range centered on 0.5 — keeps color close to base
    float colorBlend = saturate(warpedNoise * 0.4 + 0.5);
    float3 baseColor = lerp(pal.dark, pal.light, colorBlend);

    // Warm brown patch blending — geological variety
    float warmNoise = triplanar_warped_fbm(worldPos, w, baseScale * 0.8, 0.4);
    float warmMask = saturate(warmNoise * 0.5 + 0.3);
    baseColor = lerp(baseColor, pal.warm, warmMask * 0.25);

    // Medium-frequency variation — more on flat faces (texture carries the detail),
    // less on rough faces (geometry already provides visual interest)
    float medNoise = triplanar_fbm(worldPos, w, baseScale * 4.0);
    float medNoise2 = triplanar_fbm(worldPos, w, baseScale * 7.0);
    // On flat faces: more visible fine color detail (the face is flat, so texture matters)
    // On rough faces: subtler color (geometry does the work)
    float colorDetailScale = lerp(0.10, 0.22, flatness);
    baseColor = lerp(baseColor, pal.accent, saturate(medNoise * colorDetailScale + 0.08));
    baseColor = lerp(baseColor, pal.dark, saturate(-medNoise2 * colorDetailScale) * 0.15);
    baseColor = lerp(baseColor, pal.light, saturate(medNoise2 * colorDetailScale) * 0.10);

    // ────────────────────────────────────────────
    // 2. Macro-scale geological banding (~5m wavelength)
    //    Subtle horizontal streaks of different gray/brown
    // ────────────────────────────────────────────
    {
        // Very slow sinusoidal with FBM perturbation for organic banding
        float bandFreq = 1.2;  // ~5m wavelength at current scale
        float bandWarp = fbm(worldPos * 2.0 + float3(7.3, 0.0, 3.1)) * 0.15;
        float band = sin(worldPos.y * bandFreq + bandWarp);
        float bandMask = saturate(band * 0.5 + 0.5);
        // Alternate between slightly warmer and slightly cooler bands
        float3 warmBand = pal.base * float3(1.06, 1.02, 0.94);  // slightly warm
        float3 coolBand = pal.base * float3(0.94, 0.96, 1.02);  // slightly cool
        float3 bandColor = lerp(coolBand, warmBand, bandMask);
        baseColor = lerp(baseColor, bandColor, 0.15);
    }

    // ────────────────────────────────────────────
    // 3. Fine-grain mineral speckle (very high frequency)
    //    MORE visible on flat faces (texture is the detail carrier)
    //    LESS visible on rough faces (geometry provides the interest)
    // ────────────────────────────────────────────
    {
        float speckleIntensity = lerp(0.5, 1.2, flatness); // flat faces get more speckle

        // Light speckle (feldspar/quartz grains)
        float speckle1 = triplanar_noise(worldPos, w, baseScale * 20.0);
        float lightDot = saturate(speckle1 - 0.4) * 2.5;
        baseColor += lightDot * 0.04 * speckleIntensity;

        // Dark speckle (biotite/hornblende grains)
        float speckle2 = triplanar_noise(worldPos, w, baseScale * 25.0 + 3.7);
        float darkDot = saturate(-speckle2 - 0.4) * 2.5;
        baseColor -= darkDot * 0.03 * speckleIntensity;

        // Medium speckle for continuous grain texture
        float speckle3 = triplanar_noise(worldPos, w, baseScale * 15.0);
        baseColor += speckle3 * 0.015 * speckleIntensity;
    }

    // ────────────────────────────────────────────
    // 4. Voronoi crack pattern — fine hairline cracks
    //    More visible on flat faces, subtle on rough ones
    // ────────────────────────────────────────────
    float crackScale = baseScale * 2.0;
    // Light domain warp (0.3 instead of 0.6) — cracks stay organic but not wild
    float3 crackPos = worldPos * crackScale;
    float cwx = fbm(crackPos + float3(3.1, 7.4, 1.2));
    float cwy = fbm(crackPos + float3(8.3, 2.1, 5.7));
    float cwz = fbm(crackPos + float3(4.7, 6.3, 9.1));
    crackPos += float3(cwx, cwy, cwz) * 0.3;

    VoronoiResult vor = voronoi3d(crackPos);
    float edgeDist = vor.f2 - vor.f1;

    // Hairline cracks: higher multiplier = thinner lines (12 vs 7)
    float crackMask = 1.0 - saturate(edgeDist * 12.0);
    crackMask = crackMask * crackMask * crackMask * crackMask; // very sharp falloff for thin lines
    // Secondary fine crack network — even thinner
    VoronoiResult vor2 = voronoi3d(crackPos * 2.5 + float3(5.0, 3.0, 7.0));
    float fineCrack = 1.0 - saturate((vor2.f2 - vor2.f1) * 14.0);
    fineCrack = fineCrack * fineCrack * fineCrack * fineCrack * 0.25;
    crackMask = max(crackMask, fineCrack);

    // Cracks more visible on flat faces (where geometry is smooth, texture carries detail)
    float crackVisibility = lerp(0.25, 0.5, flatness);
    baseColor = lerp(baseColor, baseColor * 0.75, crackMask * crackVisibility);

    // Per-cell color variation — extremely subtle
    float cellVar = frac(sin(dot(vor.cell_id, float3(12.9898, 78.233, 45.164))) * 43758.5453);
    baseColor *= (0.97 + cellVar * 0.06);

    // ────────────────────────────────────────────
    // 5. Weathering darkening — downward faces and concavities
    //    Water collects on undersides and in hollows
    // ────────────────────────────────────────────
    {
        float wetness = saturate(-n.y);  // 1.0 when facing straight down, 0 when up
        baseColor *= lerp(1.0, 0.85, wetness);  // darken by up to 15%
    }

    // ────────────────────────────────────────────
    // 6. Shale horizontal banding
    // ────────────────────────────────────────────
    if (matID == 5) {
        // Strong horizontal layers for shale
        float layerFreq = 40.0;
        float layer = sin(worldPos.y * layerFreq + fbm(worldPos * 15.0) * 1.5);
        float layerMask = saturate(layer * 0.5 + 0.5);
        baseColor = lerp(baseColor, pal.dark, layerMask * 0.35);
    }

    // ────────────────────────────────────────────
    // 7. Sandstone subtle banding
    // ────────────────────────────────────────────
    if (matID == 6) {
        // Gentle horizontal strata
        float strataFreq = 25.0;
        float strata = sin(worldPos.y * strataFreq + fbm(worldPos * 8.0) * 2.0);
        float strataMask = saturate(strata * 0.5 + 0.5);
        baseColor = lerp(baseColor, pal.accent, strataMask * 0.2);
    }

    // ────────────────────────────────────────────
    // 8. Roughness — varies with face character
    // ────────────────────────────────────────────
    float baseRoughness;
    if (matID == 5) baseRoughness = 0.88;
    else if (matID == 6) baseRoughness = 0.92;
    else baseRoughness = 0.90;

    // Flat faces slightly smoother (natural bedding surface), rough faces rougher
    baseRoughness = lerp(baseRoughness + 0.03, baseRoughness - 0.04, flatness);

    // Increase roughness in cracks, decrease slightly on smooth patches
    float roughnessNoise = triplanar_noise(worldPos, w, baseScale * 4.0);
    float roughness = baseRoughness + crackMask * 0.08 + roughnessNoise * 0.04;
    roughness = clamp(roughness, 0.78, 0.98);

    // ────────────────────────────────────────────
    // 9. Normal perturbation (bump mapping)
    //    Flat faces: MORE bump detail (texture carries the visual interest)
    //    Rough faces: LESS bump (geometry already provides interest)
    // ────────────────────────────────────────────
    // On flat faces, stronger bump to show fine cracks and mineral grain
    // On rough faces, weaker bump since the geometry silhouette does the work
    float bumpStrengthMed = lerp(0.015, 0.04, flatness);
    float bumpStrengthFine = lerp(0.008, 0.02, flatness);

    float3 perturbedNormal = perturb_normal(n, worldPos, baseScale * 2.0, bumpStrengthMed);
    perturbedNormal = perturb_normal(perturbedNormal, worldPos, baseScale * 5.0, bumpStrengthFine);

    // Add crack-edge normal perturbation (stronger on flat faces)
    if (crackMask > 0.01) {
        float eps = 0.002;
        float ex = voronoi_edges(crackPos + float3(eps, 0, 0)) - voronoi_edges(crackPos - float3(eps, 0, 0));
        float ey = voronoi_edges(crackPos + float3(0, eps, 0)) - voronoi_edges(crackPos - float3(0, eps, 0));
        float ez = voronoi_edges(crackPos + float3(0, 0, eps)) - voronoi_edges(crackPos - float3(0, 0, eps));
        float3 crackGrad = normalize(float3(ex, ey, ez) + 0.0001);

        float crackBumpStr = lerp(0.10, 0.20, flatness);
        float3 crackBump = crackGrad - perturbedNormal * dot(crackGrad, perturbedNormal);
        perturbedNormal = normalize(perturbedNormal + crackBump * crackMask * crackBumpStr);
    }

    // ────────────────────────────────────────────
    // 10. Procedural AO
    // ────────────────────────────────────────────
    // Cracks are occluded, broad concavities are darker
    float procAO = 1.0;
    procAO -= crackMask * 0.15;  // gentle darkening in cracks

    // Low-frequency cavity darkening
    float cavityNoise = triplanar_fbm(worldPos, w, baseScale * 0.5);
    procAO -= saturate(-cavityNoise) * 0.2;

    procAO = saturate(procAO);

    // ────────────────────────────────────────────
    // Output
    // ────────────────────────────────────────────
    result.albedo    = saturate(baseColor);
    result.normal    = perturbedNormal;
    result.roughness = roughness;
    result.ao        = procAO;

    return result;
}

#endif // ROCK_MATERIAL_HLSL
