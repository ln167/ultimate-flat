// Deferred lighting pass — fragment shader.
// Reads G-buffer textures and computes PBR lighting with IBL.
// Direct: sun + fill (shadow-mapped).
// Indirect (IBL): HDRI equirectangular environment map (with analytical fallback)
//                 + Karis BRDF approximation for split-sum specular.
// Pipeline: shadow map + SSAO modulate indirect only.

// SDL3 GPU uses combined texture+sampler pairs — each texture needs its own sampler slot.
// Slot 0: albedo, Slot 1: normal, Slot 2: position, Slot 3: shadow map, Slot 4: SSAO, Slot 5: HDRI
Texture2D<float4> GBufAlbedo   : register(t0, space2);
SamplerState      SamplerAlbedo : register(s0, space2);
Texture2D<float4> GBufNormal   : register(t1, space2);
SamplerState      SamplerNormal : register(s1, space2);
Texture2D<float4> GBufPosition : register(t2, space2);
SamplerState      SamplerPos    : register(s2, space2);
Texture2D<float4> ShadowMap    : register(t3, space2);
SamplerState      SamplerShadow : register(s3, space2);
Texture2D<float4> SSAOTex      : register(t4, space2);
SamplerState      SamplerSSAO   : register(s4, space2);
Texture2D<float4> HDRITex      : register(t5, space2);
SamplerState      SamplerHDRI   : register(s5, space2);

static const float PI = 3.14159265358979323846;

cbuffer LightUniforms : register(b0, space3) {
    float3 CameraPos;
    float  _pad0;
    float3 SunDir;       // normalized direction TO the sun (from surface)
    float  SunIntensity;
    float3 SunColor;
    float  _pad1;
    float3 FillDir;      // secondary fill light direction
    float  FillIntensity;
    float3 FillColor;
    float  _pad2;
    float3 AmbientColor;
    float  AmbientIntensity;
    float3 SkyColor;     // for hemisphere ambient: sky = up, ground = ambient
    float  AlbedoOnly;   // 1.0 = output raw albedo (no lighting, no tonemapping)
    float4x4 LightViewProjection;  // sun's VP matrix for shadow mapping
    float  ShadowBias;
    float  HasShadowMap;  // 1.0 if shadow map is bound, 0.0 otherwise
    float  HasSSAO;       // 1.0 if SSAO texture is bound, 0.0 otherwise
    float  SwapchainSRGB; // 1.0 if swapchain does sRGB encode (skip manual gamma)
    float  HasHDRI;       // 1.0 if HDRI environment map is bound
    float  HDRIMipCount;  // number of mip levels in HDRI texture (for roughness LOD)
    float  _pad3[2];
};

struct PSInput {
    float4 Position : SV_Position;
    float2 UV       : TEXCOORD0;
};

// ════════════════════════════════════════════════════════════════
// IBL: HDRI equirectangular environment map + analytical fallback
// ════════════════════════════════════════════════════════════════
//
// Primary: Real HDRI equirectangular texture sampled via spherical coords.
//   Mip 0 = sharp reflections (low roughness)
//   Higher mips = blurred reflections (high roughness, approximates pre-filtered env)
//
// Fallback (when HDRI not loaded): procedural sky/ground gradient.

static const float3 IBL_SKY_COLOR    = float3(0.4, 0.6, 0.9);
static const float3 IBL_HORIZON_COLOR = float3(0.9, 0.85, 0.7);
static const float3 IBL_GROUND_COLOR = float3(0.15, 0.12, 0.08);

// Convert a 3D direction to equirectangular UV coordinates.
float2 dir_to_equirect_uv(float3 dir) {
    float phi = atan2(dir.z, dir.x);                     // [-PI, PI]
    float theta = acos(clamp(dir.y, -1.0, 1.0));         // [0, PI]
    return float2(phi / (2.0 * PI) + 0.5, theta / PI);
}

// Sample the procedural environment in a given direction (fallback).
float3 sample_environment_analytical(float3 dir) {
    float y = dir.y;
    float sky_t = smoothstep(0.0, 0.6, y);
    float ground_t = smoothstep(0.0, -0.4, y);
    float3 color = IBL_HORIZON_COLOR;
    color = lerp(color, IBL_SKY_COLOR, sky_t);
    color = lerp(color, IBL_GROUND_COLOR, ground_t);
    return color;
}

// Sample the environment in a given direction.
// Uses HDRI when available, falls back to analytical gradient.
float3 sample_environment(float3 dir) {
    if (HasHDRI > 0.5) {
        float2 uv = dir_to_equirect_uv(dir);
        return HDRITex.Sample(SamplerHDRI, uv).rgb;
    }
    return sample_environment_analytical(dir);
}

// Sample blurred environment for specular reflections.
// Uses HDRI mip levels based on roughness, or analytical fallback.
float3 sample_environment_lod(float3 dir, float roughness) {
    if (HasHDRI > 0.5) {
        float2 uv = dir_to_equirect_uv(dir);
        // Map roughness to mip level: roughness 0 = mip 0, roughness 1 = max mip
        float lod = roughness * (HDRIMipCount - 1.0);
        return HDRITex.SampleLevel(SamplerHDRI, uv, lod).rgb;
    }
    // Analytical fallback: blend toward average at high roughness
    float3 sharp = sample_environment_analytical(dir);
    float3 avg = (IBL_SKY_COLOR + IBL_HORIZON_COLOR * 2.0 + IBL_GROUND_COLOR) * 0.25;
    return lerp(sharp, avg, roughness * roughness);
}

// ════════════════════════════════════════════════════════════════
// IBL: Karis BRDF Approximation (Epic Games, UE4)
// ════════════════════════════════════════════════════════════════
//
// Replaces the BRDF integration LUT with an analytical approximation.
// Maps (roughness, NdotV) -> (scale, bias) for: F0 * scale + bias
// Reference: Brian Karis, "Real Shading in Unreal Engine 4", SIGGRAPH 2013
//
float2 env_brdf_approx(float roughness, float NdotV) {
    const float4 c0 = float4(-1.0, -0.0275, -0.572, 0.022);
    const float4 c1 = float4(1.0, 0.0425, 1.04, -0.04);
    float4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NdotV)) * r.x + r.y;
    return float2(-1.04 * a004 + r.z, a004 + r.w);
}

// Fresnel with roughness term for IBL (Sebastien Lagarde)
// At grazing angles on rough surfaces, Fresnel should be attenuated
float3 fresnel_schlick_roughness(float cosTheta, float3 F0, float roughness) {
    float3 max_reflect = max(float3(1.0 - roughness, 1.0 - roughness, 1.0 - roughness), F0);
    return F0 + (max_reflect - F0) * pow(saturate(1.0 - cosTheta), 5.0);
}

// ════════════════════════════════════════════════════════════════
// PBR: Cook-Torrance BRDF functions
// ════════════════════════════════════════════════════════════════

// Schlick Fresnel approximation
float3 fresnel_schlick(float cosTheta, float3 F0) {
    return F0 + (1.0 - F0) * pow(saturate(1.0 - cosTheta), 5.0);
}

// GGX/Trowbridge-Reitz normal distribution
float distribution_ggx(float3 N, float3 H, float roughness) {
    float a  = roughness * roughness;
    float a2 = a * a;
    float NdotH  = max(dot(N, H), 0.0);
    float NdotH2 = NdotH * NdotH;
    float denom = NdotH2 * (a2 - 1.0) + 1.0;
    return a2 / (PI * denom * denom + 1e-7);
}

// Smith's geometry function (Schlick-GGX) for direct lighting
float geometry_schlick_ggx(float NdotV, float roughness) {
    float r = roughness + 1.0;
    float k = (r * r) / 8.0;
    return NdotV / (NdotV * (1.0 - k) + k + 1e-7);
}

float geometry_smith(float3 N, float3 V, float3 L, float roughness) {
    float NdotV = max(dot(N, V), 0.0);
    float NdotL = max(dot(N, L), 0.0);
    return geometry_schlick_ggx(NdotV, roughness) * geometry_schlick_ggx(NdotL, roughness);
}

// Compute lighting contribution from a single directional light
float3 compute_directional(float3 N, float3 V, float3 L, float3 lightColor, float intensity,
                            float3 albedo, float roughness, float metallic) {
    float NdotL = max(dot(N, L), 0.0);
    if (NdotL <= 0.0) return float3(0,0,0);

    float3 H = normalize(V + L);
    float3 F0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);

    float  D = distribution_ggx(N, H, roughness);
    float  G = geometry_smith(N, V, L, roughness);
    float3 F = fresnel_schlick(max(dot(H, V), 0.0), F0);

    float3 numerator  = D * G * F;
    float  denominator = 4.0 * max(dot(N, V), 0.0) * NdotL + 0.001;
    float3 specular = numerator / denominator;

    float3 kD = (float3(1,1,1) - F) * (1.0 - metallic);
    float3 diffuse = kD * albedo / PI;

    return (diffuse + specular) * lightColor * intensity * NdotL;
}

// ════════════════════════════════════════════════════════════════
// IBL: Compute indirect diffuse + specular
// ════════════════════════════════════════════════════════════════

float3 compute_ibl(float3 N, float3 V, float3 albedo, float roughness, float metallic) {
    float NdotV = max(dot(N, V), 0.001);
    float3 F0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);

    // Fresnel at this viewing angle (roughness-aware for IBL)
    float3 F = fresnel_schlick_roughness(NdotV, F0, roughness);
    float3 kS = F;
    float3 kD = (1.0 - kS) * (1.0 - metallic);

    // ── Diffuse IBL ──
    // Sample irradiance from procedural sky in normal direction.
    // This is equivalent to convolving the environment map over the hemisphere.
    float3 irradiance = sample_environment(N);
    float3 diffuseIBL = irradiance * albedo * kD;

    // ── Specular IBL (split-sum approximation) ──
    // Reflection vector determines where we sample the environment
    float3 R = reflect(-V, N);
    // Sample pre-filtered environment (rougher = more blurred)
    float3 prefilteredColor = sample_environment_lod(R, roughness);
    // BRDF integration via Karis approximation (replaces LUT)
    float2 brdf = env_brdf_approx(roughness, NdotV);
    float3 specularIBL = prefilteredColor * (F0 * brdf.x + brdf.y);

    return diffuseIBL + specularIBL;
}

// ════════════════════════════════════════════════════════════════
// Shadow mapping
// ════════════════════════════════════════════════════════════════

// Sample shadow map to determine if a world position is in shadow
float compute_shadow(float3 worldPos) {
    if (HasShadowMap < 0.5) return 1.0;  // no shadow map -> fully lit

    // Transform world position to light clip space
    float4 lightClip = mul(LightViewProjection, float4(worldPos, 1.0));
    float3 lightNDC = lightClip.xyz / lightClip.w;

    // Convert from NDC [-1,1] to UV [0,1]
    float2 shadowUV = lightNDC.xy * 0.5 + 0.5;
    shadowUV.y = 1.0 - shadowUV.y;  // flip Y

    // Out of shadow map bounds -> lit
    if (shadowUV.x < 0.0 || shadowUV.x > 1.0 || shadowUV.y < 0.0 || shadowUV.y > 1.0)
        return 1.0;

    // Sample shadow map depth (stored in R channel)
    float shadowDepth = ShadowMap.Sample(SamplerShadow, shadowUV).r;

    // Compare: if current depth is greater than stored depth + bias, we're in shadow
    float currentDepth = lightNDC.z;
    float shadow = (currentDepth - ShadowBias > shadowDepth) ? 0.0 : 1.0;

    // Simple 2x2 PCF for softer shadow edges
    float2 texelSize = 1.0 / float2(2048.0, 2048.0);
    float s1 = (currentDepth - ShadowBias > ShadowMap.Sample(SamplerShadow, shadowUV + float2(texelSize.x, 0)).r) ? 0.0 : 1.0;
    float s2 = (currentDepth - ShadowBias > ShadowMap.Sample(SamplerShadow, shadowUV + float2(0, texelSize.y)).r) ? 0.0 : 1.0;
    float s3 = (currentDepth - ShadowBias > ShadowMap.Sample(SamplerShadow, shadowUV + texelSize).r) ? 0.0 : 1.0;

    return (shadow + s1 + s2 + s3) * 0.25;
}

// ════════════════════════════════════════════════════════════════
// Main
// ════════════════════════════════════════════════════════════════

float4 main(PSInput i) : SV_Target {
    float4 albedoSample = GBufAlbedo.Sample(SamplerAlbedo, i.UV);
    float4 normalSample = GBufNormal.Sample(SamplerNormal, i.UV);
    float4 posSample    = GBufPosition.Sample(SamplerPos, i.UV);

    float3 albedo    = albedoSample.rgb;
    float3 normal    = normalSample.rgb * 2.0 - 1.0;  // decode from [0,1] to [-1,1]
    float3 worldPos  = posSample.rgb;
    float  ao        = posSample.a;

    // Unpack roughness + metallic from RT1.a
    // Encoding: lower [0, 0.5) = dielectric, upper [0.5, 1.0] = metallic
    float packedRM  = normalSample.a;
    float metallic  = (packedRM >= 0.5) ? 1.0 : 0.0;
    float roughness = (packedRM - metallic * 0.5) * 2.0;

    // Skip pixels with no geometry (normal length ~0)
    float normalLen = length(normal);
    if (normalLen < 0.1) {
        // Background: dark gradient
        float t = i.UV.y;
        float3 bg = lerp(float3(0.06, 0.07, 0.09), float3(0.02, 0.02, 0.03), t);
        return float4(bg, 1.0);
    }
    normal = normal / normalLen;

    // Albedo-only diagnostic: output raw texture color, no lighting or tonemapping.
    // Gamma-correct for display so we can compare directly against source texture files.
    if (AlbedoOnly > 0.5) {
        float3 display = albedo;
        if (SwapchainSRGB < 0.5) {
            display = pow(display, 1.0 / 2.2);
        }
        return float4(display, 1.0);
    }

    float3 V = normalize(CameraPos - worldPos);

    // Shadow mapping — determine if pixel is in shadow from sun
    float shadow = compute_shadow(worldPos);

    // SSAO — sample screen-space occlusion
    float ssaoFactor = 1.0;
    if (HasSSAO > 0.5) {
        ssaoFactor = SSAOTex.Sample(SamplerSSAO, i.UV).r;
    }
    float combinedAO = ao * ssaoFactor;

    // ── Direct lighting ──
    // Sun light: attenuated by shadow map, NOT by AO (direct light has its own shadow)
    float3 directColor = compute_directional(normal, V, SunDir, SunColor, SunIntensity,
                                              albedo, roughness, metallic) * shadow;

    // Fill light: treated as direct (has clear direction), NOT attenuated by AO
    directColor += compute_directional(normal, V, FillDir, FillColor, FillIntensity,
                                        albedo, roughness, metallic) * shadow;

    // ── Indirect lighting (IBL) ──
    // Image-based lighting: analytical sky/ground environment with Karis BRDF approx.
    // Replaces the old flat hemisphere ambient entirely.
    // AO modulates ONLY indirect light (IBL is indirect by definition).
    float3 indirectColor = compute_ibl(normal, V, albedo, roughness, metallic);

    // Scale IBL by ambient intensity to allow artist control
    indirectColor *= AmbientIntensity;

    // Apply AO to indirect light only (spec Section 5)
    indirectColor *= combinedAO;

    float3 color = directColor + indirectColor;

    // ACES Filmic tonemapping (preserves highlight contrast better than Reinhard)
    {
        float a = 2.51;
        float b = 0.03;
        float c = 2.43;
        float d = 0.59;
        float e = 0.14;
        color = saturate((color * (a * color + b)) / (color * (c * color + d) + e));
    }

    // Gamma correction: only needed if swapchain is plain UNORM.
    // If swapchain is sRGB, hardware applies linear-to-sRGB on write —
    // manual pow(1/2.2) would cause double gamma (washed out image).
    if (SwapchainSRGB < 0.5) {
        color = pow(color, 1.0 / 2.2);
    }

    return float4(color, 1.0);
}
