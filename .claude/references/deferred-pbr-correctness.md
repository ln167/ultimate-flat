# Deferred PBR Rendering Correctness Specification

**Purpose:** Reference specification for auditing the deferred PBR pipeline. Every section documents what CORRECT looks like with reference code. If the engine deviates from any of these, the render will look wrong (typically flat, washed out, or missing detail).

**Pipeline:** Shadow depth pass -> G-buffer pass -> SSAO pass -> Lighting pass (with IBL)  
**Backend:** SDL3 GPU API (Vulkan/D3D12/Metal), HLSL compiled to SPIR-V via DXC

---

## 1. G-Buffer Formats and Precision

### Required Formats

| Target | Format | Why |
|--------|--------|-----|
| **Albedo** | `R8G8B8A8_UNORM_SRGB` | Linear albedo in plain RGBA8 loses precision in darks. sRGB encoding preserves perceptual uniformity. Hardware automatically decodes to linear when sampled in the lighting pass. |
| **Normal** | `RGBA16F` | RGBA8 gives only 256 levels per component for normals. This causes visible banding on smooth surfaces and destroys subtle normal map detail. RGBA16F gives smooth gradients with no banding. |
| **Position** | `RGBA16F` or `RGBA32F` | World-space positions need range and precision beyond [0,1]. 16F is sufficient for most scenes; use 32F if world extents exceed ~1000 units. |
| **Roughness/Metallic/AO** | `RGBA8_UNORM` | These are [0,1] scalar values. 256 levels is adequate -- no perceptual nonlinearity, no negative values. |

### Common Bug: Albedo as plain UNORM

Using `R8G8B8A8_UNORM` (not `_SRGB`) for the albedo G-buffer means dark albedo values (0.0-0.2 linear) get quantized to fewer than 50 distinct levels. Shadows in dark stone become posterized. Always use the `_SRGB` variant.

### Common Bug: Normals in RGBA8

Normals encoded to RGBA8 via `n * 0.5 + 0.5` only have 256 steps. A normal varying by 1 degree changes by ~0.017 in each component -- roughly 4 quantization steps. At glancing angles, this quantization creates staircase artifacts in specular highlights. RGBA16F eliminates this entirely.

### Normal Encoding/Decoding Convention

```hlsl
// G-buffer write (geometry/triplanar pass)
float3 encodeNormal(float3 n) {
    return n * 0.5 + 0.5;  // [-1,1] -> [0,1]
}

// Lighting pass read
float3 decodeNormal(float3 encoded) {
    float3 n = encoded * 2.0 - 1.0;  // [0,1] -> [-1,1]
    return normalize(n);              // MUST renormalize after decode
}
```

The `normalize()` after decode is mandatory. Interpolation and quantization can produce non-unit vectors, which cause incorrect NdotL/NdotH and dim or blown-out lighting.

---

## 2. Triplanar Normal Mapping (Whiteout Blend)

This is the most error-prone part of the pipeline. The correct implementation follows Ben Golus's article: https://bgolus.medium.com/normal-mapping-for-a-triplanar-shader-10bf39dca05a

### Correct Whiteout Triplanar Implementation (HLSL) — Golus Canonical

This is the exact formulation from Ben Golus's reference implementation:
https://github.com/bgolus/Normal-Mapping-for-a-Triplanar-Shader

The key insight: in tangent-aligned space, ADD world normal components to tangent XY, MULTIPLY tangent Z by the world normal axis component. Then RE-SWIZZLE back to world space in the final blend. This accounts for the geometry normal in all tangent components, producing stronger, more correct normal perturbation.

```hlsl
// Blend weights (sharpened to reduce blending zone)
float3 blend = pow(abs(worldNormal), 4.0);
blend /= dot(blend, 1.0);

// Sample tangent-space normals (unpack from [0,1] to [-1,1])
float3 tnX = normalTex.Sample(samp, worldPos.yz * scale).xyz * 2.0 - 1.0;
float3 tnY = normalTex.Sample(samp, worldPos.xz * scale).xyz * 2.0 - 1.0;
float3 tnZ = normalTex.Sample(samp, worldPos.xy * scale).xyz * 2.0 - 1.0;

// Normal strength: scale tangent XY, adjust Z to maintain unit length
tnX.xy *= normalStrength;
tnX.z = lerp(1.0, tnX.z, saturate(normalStrength));
tnY.xy *= normalStrength;
tnY.z = lerp(1.0, tnY.z, saturate(normalStrength));
tnZ.xy *= normalStrength;
tnZ.z = lerp(1.0, tnZ.z, saturate(normalStrength));

// Golus canonical Whiteout blend:
// tangent XY ADDED to corresponding world normal components
// tangent Z MULTIPLIED by world normal axis component
// Then re-swizzle to world space in the final blend

// X projection: tangent plane is (Y,Z), axis is X
float3 wnX = float3(tnX.xy + worldNormal.zy, tnX.z * worldNormal.x);
// Y projection: tangent plane is (X,Z), axis is Y
float3 wnY = float3(tnY.xy + worldNormal.xz, tnY.z * worldNormal.y);
// Z projection: tangent plane is (X,Y), axis is Z
float3 wnZ = float3(tnZ.xy + worldNormal.xy, tnZ.z * worldNormal.z);

// Re-swizzle from tangent-aligned to world space during blend
float3 finalNormal = normalize(
    wnX.zyx * blend.x +   // X result: (Y,Z,X) -> world (X,Y,Z)
    wnY.xzy * blend.y +   // Y result: (X,Z,Y) -> world (X,Y,Z)
    wnZ.xyz * blend.z     // Z result: (X,Y,Z) -> already world
);
```

### Critical Rules

**Rule 1: NO negations on tangent XY or world normal components.**
The Golus method uses direct addition of world normal components to tangent XY and multiplication of tangent Z by the world normal axis component. Do not negate any of these. Spurious negations flip bump direction, causing cancellation during blending (flat normals).

**Rule 2: The re-swizzle (.zyx, .xzy, .xyz) is mandatory.**
After the Whiteout operation, results are in tangent-aligned space. The swizzle on the final blend line maps them back to world space. Getting these swizzles wrong produces seams and incorrect bump directions.

**Rule 3: Normal strength scales tangent XY BEFORE Whiteout, with Z adjustment.**
This is Unity's standard approach. The Z adjustment (`lerp(1.0, tn.z, saturate(strength))`) prevents the normal from collapsing when strength > 1.0:
```hlsl
// CORRECT: scale XY + adjust Z, then Whiteout
tnX.xy *= normalStrength;
tnX.z = lerp(1.0, tnX.z, saturate(normalStrength));
// Then proceed with Golus Whiteout blend

// WRONG: lerp after blend (limits strength to [0,1] range only)
finalNormal = normalize(lerp(worldNormal, finalNormal, normalStrength));
```

### How to Verify

Render `finalNormal * 0.5 + 0.5` as the output color. You should see:
- Smooth color variation matching the normal map detail
- NO flat uniform color (that means normals are not being perturbed)
- NO seams at axis transitions (that means the blend weights or swizzle are wrong)
- Bump direction should match a reference renderer (e.g., Blender, Poly Haven viewer)

---

## 3. PBR Cook-Torrance GGX Lighting

Reference: LearnOpenGL PBR chapters, Google Filament documentation, Real-Time Rendering 4th ed.

### Normal Distribution Function (GGX/Trowbridge-Reitz)

```hlsl
float D_GGX(float NdotH, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float denom = NdotH * NdotH * (a2 - 1.0) + 1.0;
    return a2 / (PI * denom * denom + 1e-7);  // epsilon INSIDE the product
}
```

Note: The `roughness * roughness` remapping (Disney's alpha remapping) is standard. The input `roughness` is the artist-authored perceptual roughness; `a = roughness^2` is the GGX alpha parameter.

The epsilon `1e-7` is added to `PI * denom * denom` (the full denominator), not to `denom` alone. This prevents division by zero at `roughness=0, NdotH=1` without distorting the distribution shape.

### Geometry Function (Smith GGX, Schlick approximation)

```hlsl
float G_SchlickGGX(float NdotV, float roughness) {
    float r = roughness + 1.0;
    float k = (r * r) / 8.0;
    return NdotV / (NdotV * (1.0 - k) + k);
}

float G_SmithGGX(float NdotV, float NdotL, float roughness) {
    return G_SchlickGGX(NdotV, roughness) * G_SchlickGGX(NdotL, roughness);
}
```

This is the Schlick-GGX approximation with the `k = (roughness+1)^2 / 8` remapping for direct lighting. For IBL, use `k = roughness^2 / 2` instead.

### Fresnel (Schlick Approximation)

```hlsl
float3 F_Schlick(float cosTheta, float3 F0) {
    return F0 + (1.0 - F0) * pow(saturate(1.0 - cosTheta), 5.0);
}
```

F0 values:
- Dielectrics (rock, stone, wood): `float3(0.04, 0.04, 0.04)`
- Metals: use the albedo as F0 (metallic workflow)

### Full Cook-Torrance Integration

```hlsl
float NdotL = max(dot(N, L), 0.0);
float NdotV = max(dot(N, V), 0.0);
float NdotH = max(dot(N, H), 0.0);
float HdotV = max(dot(H, V), 0.0);

float  D = D_GGX(NdotH, roughness);
float  G = G_SmithGGX(NdotV, NdotL, roughness);
float3 F = F_Schlick(HdotV, F0);

float3 numerator   = D * G * F;
float  denominator = 4.0 * NdotV * NdotL + 0.001;
float3 specular    = numerator / denominator;

float3 kS = F;
float3 kD = (1.0 - kS) * (1.0 - metallic);

float3 diffuse = albedo / PI;

float3 Lo = (kD * diffuse + specular) * radiance * NdotL;
```

### Common Bugs

- **Missing `/ PI` on diffuse:** Without the `1/PI` normalization, diffuse contribution is ~3x too bright, washing out specular detail.
- **Using `NdotL` instead of `HdotV` for Fresnel:** The Fresnel term uses the angle between the half-vector and the view direction, not the surface normal and light direction.
- **Missing `saturate` / `max(0)` on dot products:** Negative dot products cause dark artifacts and NaN propagation.

---

## 3b. Image-Based Lighting (IBL)

PBR without IBL looks flat/wrong. Direct lighting alone cannot create the subtle ambient variation that makes materials read as physically real. IBL provides:
- **Diffuse irradiance**: surfaces lit by the full environment (sky, ground, horizon) based on normal direction
- **Specular environment reflections**: surfaces reflect the environment based on roughness and view angle

### Implementation: Analytical Sky/Ground Environment

Instead of a real HDRI cubemap, we use a procedural gradient environment:
- Sky (up): `(0.4, 0.6, 0.9)` — blue sky
- Horizon: `(0.9, 0.85, 0.7)` — warm haze
- Ground (down): `(0.15, 0.12, 0.08)` — dark earth

Sampled per-direction with smoothstep transitions:
```hlsl
float3 sample_environment(float3 dir) {
    float y = dir.y;
    float sky_t = smoothstep(0.0, 0.6, y);
    float ground_t = smoothstep(0.0, -0.4, y);
    float3 color = HORIZON_COLOR;
    color = lerp(color, SKY_COLOR, sky_t);
    color = lerp(color, GROUND_COLOR, ground_t);
    return color;
}
```

For specular: blur the environment based on roughness by lerping toward the average:
```hlsl
float3 sample_environment_lod(float3 dir, float roughness) {
    float3 sharp = sample_environment(dir);
    float3 avg = (SKY + HORIZON * 2 + GROUND) * 0.25;
    return lerp(sharp, avg, roughness * roughness);
}
```

### Karis BRDF Approximation (Split-Sum without LUT)

Replaces the 2D BRDF integration lookup texture with an analytical function. Maps `(roughness, NdotV)` to `(scale, bias)` for `F0 * scale + bias`. Reference: Brian Karis, "Real Shading in Unreal Engine 4", SIGGRAPH 2013.

```hlsl
float2 env_brdf_approx(float roughness, float NdotV) {
    const float4 c0 = float4(-1.0, -0.0275, -0.572, 0.022);
    const float4 c1 = float4(1.0, 0.0425, 1.04, -0.04);
    float4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NdotV)) * r.x + r.y;
    return float2(-1.04 * a004 + r.z, a004 + r.w);
}
```

### Fresnel with Roughness (Lagarde)

For IBL, use roughness-aware Fresnel to prevent rough surfaces from looking too reflective at grazing angles:
```hlsl
float3 fresnel_schlick_roughness(float cosTheta, float3 F0, float roughness) {
    float3 max_reflect = max(float3(1.0 - roughness, ...), F0);
    return F0 + (max_reflect - F0) * pow(saturate(1.0 - cosTheta), 5.0);
}
```

### Full IBL Computation

```hlsl
float3 F = fresnel_schlick_roughness(NdotV, F0, roughness);
float3 kD = (1.0 - F) * (1.0 - metallic);

// Diffuse IBL: irradiance from environment in normal direction
float3 diffuseIBL = sample_environment(N) * albedo * kD;

// Specular IBL: pre-filtered environment in reflection direction + BRDF approx
float3 R = reflect(-V, N);
float3 prefilteredColor = sample_environment_lod(R, roughness);
float2 brdf = env_brdf_approx(roughness, NdotV);
float3 specularIBL = prefilteredColor * (F0 * brdf.x + brdf.y);

float3 indirect = (diffuseIBL + specularIBL) * ambientIntensity * combinedAO;
```

### AO Application with IBL

AO modulates the IBL term (indirect light). Direct sunlight is NOT affected by AO — it has its own shadow map. The fill light is treated as direct (has clear direction), also attenuated by shadow, not AO.

### HDRI Environment Map (Implemented)

Real HDRI equirectangular environment map replaces the analytical gradient for IBL:

**Loading:** `stbi_loadf()` loads Radiance .hdr files as float RGB. Converted to RGBA16F with CPU-generated mip chain (box filter downsample). Stored as `hdri_env_tex` in the renderer.

**Sampling (equirectangular):**
```hlsl
float2 dir_to_equirect_uv(float3 dir) {
    float phi = atan2(dir.z, dir.x);
    float theta = acos(clamp(dir.y, -1.0, 1.0));
    return float2(phi / (2.0 * PI) + 0.5, theta / PI);
}
```

**Diffuse IBL:** Sample HDRI at mip 0 using the surface normal direction (approximation — true irradiance would need spherical convolution, but direct HDRI sample is already far better than analytical gradient).

**Specular IBL:** Sample HDRI at `roughness * (mipCount - 1)` using the reflection vector. Higher mips are blurred by the box-filter downsample, approximating pre-filtered environment convolution. Not as accurate as proper split-sum pre-filter, but visually much better than analytical fallback.

**Sampler:** Trilinear (mip interpolation), repeat-U (phi wraps around), clamp-V (theta clamps at poles).

**Fallback:** If HDRI texture fails to load, the analytical sky/ground gradient is used (controlled by `HasHDRI` uniform flag).

**Current HDRI:** `assets/hdri/outdoor.hdr` — "kloofendal_48d_partly_cloudy_puresky" from Poly Haven, 1K equirectangular.

### Future Improvements

The current implementation can be improved with:
1. Pre-convolve HDRI for diffuse irradiance (32x32 per face equivalent) instead of raw mip 0 sample
2. Proper specular pre-filter (importance-sampled GGX convolution per mip) instead of box-filter blur
3. Optionally replace Karis approximation with a real BRDF LUT texture
4. Cubemap conversion for faster sampling (avoids equirectangular distortion at poles)

---

## 4. Tonemapping

### Problem with Reinhard

`color / (color + 1)` maps [0, inf) to [0, 1) but compresses highlights severely.

With sun intensity 10, a lit surface with irradiance values of 5-8 gets mapped to 0.83-0.89 -- a 6% output range. Normal map detail that creates 20% variation in irradiance becomes 2% variation in output. This is invisible to the eye. The render looks flat even though the lighting math is correct.

This is the most insidious bug because the lighting is technically correct -- it just gets destroyed by the tonemapper.

### Solution: ACES Filmic Tonemapping

```hlsl
float3 ACESFilm(float3 x) {
    float a = 2.51;
    float b = 0.03;
    float c = 2.43;
    float d = 0.59;
    float e = 0.14;
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}
```

ACES preserves more local contrast in the highlight range because its S-curve has a gentler shoulder than Reinhard. The toe (dark end) adds cinematic contrast similar to film stock. At the same sun intensity of 10, irradiance values 5-8 map to approximately 0.75-0.88 -- a 13% range, more than double what Reinhard gives.

### Alternative: Reduce Dynamic Range

If ACES is not desired, reduce sun intensity to 2-3 and use a simple `pow(1/2.2)` gamma curve with no tonemapping. This keeps the full contrast range but limits scene dynamic range to [0,3]. Acceptable for a stylized look.

### How to Diagnose

Render the pre-tonemapped HDR values as `log(1 + luminance)` to a debug view. If there is strong variation in the HDR values but the final image looks flat, the tonemapper is compressing too aggressively.

---

## 5. Ambient Occlusion Application

### Rule: AO Modulates Indirect Light Only

| Light source | Affected by AO? | Reason |
|-------------|-----------------|--------|
| Direct sunlight | NO | Sun has its own shadow map. AO is for ambient/indirect occlusion. |
| Fill light (sky bounce) | YES | This is indirect light that should be blocked in crevices. |
| Ambient hemisphere | YES | This is indirect light. |

### Correct Application

```hlsl
float combinedAO = ssao * textureAO;  // multiply SSAO and baked AO

// Direct lighting: sun only, shadowed by shadow map
float3 direct = sun_color * NdotL * shadow;

// Indirect lighting: all non-sun sources, modulated by AO
float3 indirect = (fill_color * fill_NdotL + ambient) * combinedAO;

// Combine
float3 color = (kD * diffuse + specular) * direct + albedo * indirect;
```

### Common Bug: AO on Everything

If AO modulates the direct sun term, sunlit surfaces in crevices become too dark while open surfaces are unaffected. This creates an unnatural look where shadow-map shadows and AO shadows double up.

### Common Bug: AO on Nothing

If AO is computed but never applied (or applied to a term that's always zero), crevices and corners have the same brightness as open surfaces. The geometry looks like a flat painting.

### How to Verify

Render `combinedAO` as grayscale. Crevices should be dark (0.2-0.5), open surfaces should be bright (0.8-1.0). If it's all white, SSAO is broken. If it's all dark, the radius or bias is wrong.

---

## 6. Texture Loading Rules

| Texture type | SDL GPU format | Load as sRGB? | Reason |
|-------------|---------------|---------------|--------|
| Albedo / color | `SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB` | YES | Color data authored in sRGB. Hardware decodes to linear on sample. |
| Normal map | `SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM` | NO | Normal data is linear. sRGB decode would distort directions. |
| Roughness | `SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM` | NO | Data channel, not perceptual color. |
| AO | `SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM` | NO | Data channel. |
| Displacement / height | `SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM` | NO | Data channel. |

### Critical: NEVER Load Normal Maps as sRGB

Loading a normal map as `_SRGB` applies a gamma-to-linear decode: values below 0.5 get pushed lower, values above 0.5 get pushed higher. Since the "rest" normal is `(0.5, 0.5, 1.0)` in the texture, the X and Y channels (which should decode to 0.0 in tangent space) get decoded to ~0.214 instead of 0.5, then unpacked via `* 2 - 1` to approximately -0.57 instead of 0.0. Every surface normal is biased, causing systematic lighting errors.

### Critical: ALWAYS Load Albedo as sRGB

If albedo is loaded as plain `UNORM`, the sRGB-encoded pixel values are used directly as linear values. Dark colors (sRGB 0.2 = linear 0.033) get interpreted as much brighter (linear 0.2). The render appears washed out with no contrast in dark tones.

---

## 7. Mipmaps

### Rule: All Textures With Triplanar Mapping MUST Have Mipmaps

Without mipmaps, when a surface is viewed at distance, each screen pixel covers many texels. The GPU samples a single high-resolution texel per pixel, causing:

- **Shimmer/noise**: Adjacent pixels sample unrelated texels, creating temporal instability.
- **Normal map shimmer -> flat specular**: Random normal directions at distance average out to the geometric normal. Specular highlights become a uniform bright sheen instead of localized glints. This is a well-documented cause of "distant surfaces look flat."
- **Moire patterns**: Regular texture features alias against the pixel grid.

### Mipmap Generation

```c
// Calculate mip levels
uint32_t num_levels = (uint32_t)floor(log2(fmax(width, height))) + 1;

// Create texture with mip levels
SDL_GPUTextureCreateInfo tex_info = {
    .type = SDL_GPU_TEXTURETYPE_2D,
    .format = format,
    .width = width,
    .height = height,
    .layer_count_or_depth = 1,
    .num_levels = num_levels,
    .usage = SDL_GPU_TEXTUREUSAGE_SAMPLER
};

// Upload base level, then generate mips
// Option A: SDL_GenerateMipmapsForGPUTexture() if available
// Option B: CPU-side box filter downsample and upload each level
```

### Sampler Configuration

```c
SDL_GPUSamplerCreateInfo sampler_info = {
    .min_filter = SDL_GPU_FILTER_LINEAR,
    .mag_filter = SDL_GPU_FILTER_LINEAR,
    .mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR,  // trilinear
    .address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_REPEAT,
    .address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_REPEAT,
    .address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT,
    .min_lod = 0.0f,
    .max_lod = (float)num_levels,
};
```

`SDL_GPU_SAMPLERMIPMAPMODE_LINEAR` enables trilinear filtering (interpolation between mip levels). Without this, there are visible "mip popping" transitions as the camera moves.

---

## 8. Gamma / Color Space Pipeline

The pipeline must apply exactly one sRGB encode across the entire path from texture to screen.

### Correct Pipeline

```
Albedo texture (sRGB on disk)
  -> Load as SRGB format
  -> Hardware decodes to linear on sample    [decode #1]
  -> All lighting math in LINEAR space
  -> Tonemapping in LINEAR space
  -> Output to swapchain                     [encode #1]
```

### The Encode Step (exactly one of these)

**Option A: sRGB swapchain format** (preferred)
```c
SDL_GPUTextureFormat swapchain_fmt = SDL_GetGPUSwapchainTextureFormat(device, window);
// If this returns *_SRGB (e.g., SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB):
//   -> Output linear values from fragment shader
//   -> Hardware applies linear-to-sRGB on write
//   -> DO NOT apply manual pow(1/2.2) -- that would be double gamma
```

**Option B: UNORM swapchain format**
```c
// If swapchain is plain UNORM (e.g., SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM):
//   -> Apply manual gamma correction in the fragment shader:
//        output.rgb = pow(output.rgb, 1.0 / 2.2);
```

### Common Bug: Double Gamma

Applying `pow(1/2.2)` in the shader AND writing to an `_SRGB` swapchain. The image appears extremely washed out, with almost no contrast. Highlights are blown to white and darks become medium gray.

### Common Bug: No Gamma

Outputting linear values to a `UNORM` (non-sRGB) swapchain without manual gamma correction. The image appears too dark and oversaturated, with crushed shadows.

### Runtime Check

```c
SDL_GPUTextureFormat fmt = SDL_GetGPUSwapchainTextureFormat(device, window);
bool swapchain_is_srgb = (fmt == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB ||
                           fmt == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB);
// Pass this to the shader via push constants to control manual gamma
```

---

## 9. Shadow Mapping

### Resolution

Minimum 2048x2048 for a single directional sun light. Lower resolutions cause visible shadow stairstepping at RTS zoom distances.

### Depth Bias

```hlsl
// Adaptive bias based on surface angle to light
float bias = max(0.005 * (1.0 - NdotL), 0.001);
float shadow = (currentDepth - bias > shadowMapDepth) ? 0.0 : 1.0;
```

Fixed bias of 0.002-0.005 is acceptable but produces either shadow acne on glancing surfaces or peter-panning on perpendicular surfaces. Adaptive bias handles both cases.

### PCF (Percentage Closer Filtering)

```hlsl
// Minimum: 2x2 PCF for soft edges
float shadow = 0.0;
float2 texelSize = 1.0 / float2(shadowMapSize, shadowMapSize);
for (int x = -1; x <= 1; ++x) {
    for (int y = -1; y <= 1; ++y) {
        float pcfDepth = shadowMap.Sample(shadowSampler,
            shadowUV + float2(x, y) * texelSize).r;
        shadow += (currentDepth - bias > pcfDepth) ? 0.0 : 1.0;
    }
}
shadow /= 9.0;  // 3x3 kernel
```

### Diagnostics

- **Shadow acne** (surface shadows itself in a stipple pattern): increase bias.
- **Peter-panning** (shadows detach from objects): decrease bias.
- **Shadow is all black or all white**: check light space matrix, NDC conventions, depth comparison direction.

---

## 10. Quick Diagnostic Checklist

If the render looks flat or washed out compared to the same texture viewed in Poly Haven's online viewer or Blender:

- [ ] **Normal map affecting lighting?** Render `finalNormal * 0.5 + 0.5` as output color. Should show color variation matching the normal map.
- [ ] **Triplanar normal swizzle correct?** Using Golus canonical method with re-swizzle (.zyx, .xzy, .xyz).
- [ ] **Normals stored in RGBA16F?** Check G-buffer format. RGBA8 causes banding that flattens specular.
- [ ] **IBL active?** Shadow side of objects should show sky/ground gradient ambient, not flat black.
- [ ] **Tonemapping preserving highlight contrast?** Switch from Reinhard to ACES. Compare detail retention in bright areas.
- [ ] **AO applied to indirect only?** AO modulates IBL, NOT direct sun. Direct sun uses shadow map.
- [ ] **AO darkening crevices?** Render `combinedAO` as grayscale. Crevices should be visibly darker.
- [ ] **Mipmaps enabled on all textures?** Check `num_levels > 1` on texture creation. Check sampler mipmap mode.
- [ ] **Gamma applied exactly once?** Check swapchain format. If `_SRGB`, no manual `pow(1/2.2)`. If `UNORM`, manual gamma required.
- [ ] **Albedo loaded as sRGB?** Format must be `*_SRGB`. Plain `UNORM` makes darks too bright.
- [ ] **Normal map loaded as LINEAR?** Format must be plain `UNORM`, NOT `*_SRGB`. sRGB on normals biases all directions.

---

## Appendix A: Debug Visualization Modes

Implement these as shader permutations or a debug uniform to quickly diagnose pipeline issues:

| Mode | Output | What to look for |
|------|--------|-----------------|
| Albedo only | `gbuffer_albedo.rgb` | Should match source texture colors. If washed out: sRGB loading is wrong. |
| World normals | `finalNormal * 0.5 + 0.5` | Should show smooth color variation. If flat blue: normals are not perturbed. |
| Roughness | `roughness.xxx` | Should show texture detail. If uniform gray: roughness not sampled or not loaded. |
| AO | `combinedAO.xxx` | Crevices dark, open surfaces bright. If all white: SSAO broken. |
| Shadow | `shadow.xxx` | Sharp/soft shadows from sun. If all white or all black: shadow map broken. |
| NdotL | `max(dot(N, L), 0).xxx` | Should show normal map influence. If identical to flat surface NdotL: normals not working. |
| Specular only | Specular term of Cook-Torrance | Should show localized highlights, not uniform sheen. |
| Diffuse only | `kD * diffuse * radiance * NdotL` | Should show shading variation from normals. |

## Appendix B: Reference Values for Sanity Checking

For a mid-gray rock surface (albedo ~0.5 linear, roughness ~0.7, metallic 0.0) lit by sun at 45 degrees with intensity 3.0:

| Quantity | Expected Range |
|----------|---------------|
| NdotL (flat surface) | ~0.707 |
| NdotL (with normal map, +/- 20 deg) | 0.5 - 0.87 |
| Diffuse irradiance | 0.34 - 0.59 (albedo/PI * radiance * NdotL) |
| Specular peak (NdotH ~1) | 0.1 - 0.5 (depends on roughness) |
| Pre-tonemap luminance | 0.4 - 1.0 |
| Post-ACES luminance | 0.25 - 0.55 |
| Post-Reinhard luminance | 0.29 - 0.50 (less contrast) |

If your output luminance variation is less than 10% across a surface with a detailed normal map, something is wrong.
