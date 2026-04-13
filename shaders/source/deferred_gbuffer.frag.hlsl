// Deferred G-buffer fragment shader.
// Outputs to 3 render targets:
//   RT0 (RGBA8):  albedo.rgb, material_id / 255
//   RT1 (RGBA16F): normal.xyz (world space), packed roughness+metallic
//   RT2 (RGBA16F): worldPos.xyz, ao
//
// Rock materials (matID 1, 5, 6) use PBR rock textures with triplanar projection.
// Metal materials (matID 7) use PBR metal textures with triplanar projection.
// Normal map blending uses the Whiteout method (Ben Golus).
// Metallic is packed into RT1.a alongside roughness: upper half = metallic, lower half = roughness.

#include "noise/fbm.hlsl"

// PBR texture bindings (triplanar sampling)
// SDL3 GPU convention: fragment samplers use space2
// Slots 0-3: rock textures
Texture2D    albedoTex    : register(t0, space2);
SamplerState albedoSamp   : register(s0, space2);
Texture2D    normalTex    : register(t1, space2);
SamplerState normalSamp   : register(s1, space2);
Texture2D    roughnessTex : register(t2, space2);
SamplerState roughSamp    : register(s2, space2);
Texture2D    aoTex        : register(t3, space2);
SamplerState aoSamp       : register(s3, space2);
// Slots 4-8: metal textures
Texture2D    metalAlbedoTex    : register(t4, space2);
SamplerState metalAlbedoSamp   : register(s4, space2);
Texture2D    metalNormalTex    : register(t5, space2);
SamplerState metalNormalSamp   : register(s5, space2);
Texture2D    metalRoughnessTex : register(t6, space2);
SamplerState metalRoughSamp    : register(s6, space2);
Texture2D    metalAoTex        : register(t7, space2);
SamplerState metalAoSamp       : register(s7, space2);
Texture2D    metalMetallicTex  : register(t8, space2);
SamplerState metalMetallicSamp : register(s8, space2);

struct PSInput {
    float4 ClipPos   : SV_Position;
    float3 WorldPos  : TEXCOORD0;
    float3 Normal    : TEXCOORD1;
    float3 Albedo    : TEXCOORD2;
    float  AO        : TEXCOORD3;
    float  MatID     : TEXCOORD4;
};

struct PSOutput {
    float4 Albedo   : SV_Target0;  // rgb + material_id
    float4 Normal   : SV_Target1;  // xyz + packed(roughness, metallic)
    float4 Position : SV_Target2;  // xyz + ao
};

// Pack roughness [0,1] and metallic [0,1] into a single float.
// Uses half-range encoding: lower [0, 0.5) = dielectric, upper [0.5, 1.0] = metallic.
// Roughness is scaled to fit in half the range.
float pack_rough_metal(float roughness, float metallic) {
    return roughness * 0.5 + ((metallic > 0.5) ? 0.5 : 0.0);
}

// ── Triplanar blend weights ──
float3 triplanar_weights(float3 n) {
    float3 blend = pow(abs(n), 4.0);
    blend /= (blend.x + blend.y + blend.z + 0.0001);
    return blend;
}

// ── Triplanar UV computation (Golus canonical) ──
// X-projection: worldPos.zy (tangent U=Z, V=Y)
// Y-projection: worldPos.xz (tangent U=X, V=Z)
// Z-projection: worldPos.xy (tangent U=X, V=Y)
// UV flipping for back-face correction via axisSign.
struct TriplanarUVs {
    float2 uvX, uvY, uvZ;
    float3 axisSign;
};

TriplanarUVs compute_triplanar_uvs(float3 worldPos, float3 worldNormal, float scale) {
    TriplanarUVs result;
    // Golus step 3: axis sign (avoids sign() returning 0)
    result.axisSign = select(worldNormal < 0, float3(-1,-1,-1), float3(1,1,1));
    // Base UVs matching Golus convention
    result.uvX = worldPos.zy * scale;
    result.uvY = worldPos.xz * scale;
    result.uvZ = worldPos.xy * scale;
    // Golus step 4: flip UVs for back-face projection correction
    result.uvX.x *= result.axisSign.x;
    result.uvY.x *= result.axisSign.y;
    result.uvZ.x *= -result.axisSign.z;  // Z axis gets negated sign
    return result;
}

// ── Triplanar texture sampling (float3 color) ──
float3 sample_triplanar_rgb(Texture2D tex, SamplerState samp,
                            TriplanarUVs uvs, float3 blend) {
    float3 colX = tex.Sample(samp, uvs.uvX).rgb;
    float3 colY = tex.Sample(samp, uvs.uvY).rgb;
    float3 colZ = tex.Sample(samp, uvs.uvZ).rgb;
    return colX * blend.x + colY * blend.y + colZ * blend.z;
}

// ── Triplanar texture sampling (single channel) ──
float sample_triplanar_r(Texture2D tex, SamplerState samp,
                         TriplanarUVs uvs, float3 blend) {
    float rX = tex.Sample(samp, uvs.uvX).r;
    float rY = tex.Sample(samp, uvs.uvY).r;
    float rZ = tex.Sample(samp, uvs.uvZ).r;
    return rX * blend.x + rY * blend.y + rZ * blend.z;
}

// ── Whiteout triplanar normal blending (Ben Golus canonical method) ──
// Reference: github.com/bgolus/Normal-Mapping-for-a-Triplanar-Shader
//            bgolus.medium.com/normal-mapping-for-a-triplanar-shader-10bf39dca05a
//
// Exact Golus formulation (steps 3-7 from TriplanarWhiteout.shader):
//   3. Compute axisSign from worldNormal
//   4. Flip UVs for back-face projection (done in compute_triplanar_uvs)
//   5. Flip normal map .x to match UV flip
//   6. Whiteout blend: ADD worldNormal swizzle to tangent XY, MULTIPLY tangent Z by axis component
//   7. Re-swizzle .zyx / .xzy / .xyz back to world space
float3 sample_triplanar_normal_whiteout(Texture2D tex, SamplerState samp,
                                         TriplanarUVs uvs, float3 worldNormal,
                                         float3 blend, float strength) {
    // Sample tangent-space normals using flipped UVs (unpack from [0,1] to [-1,1])
    float3 tnX = tex.Sample(samp, uvs.uvX).xyz * 2.0 - 1.0;
    float3 tnY = tex.Sample(samp, uvs.uvY).xyz * 2.0 - 1.0;
    float3 tnZ = tex.Sample(samp, uvs.uvZ).xyz * 2.0 - 1.0;

    // Golus step 5: flip normal map .x to match the UV flip from step 4.
    // Without this, back-facing surfaces get inverted bump direction.
    tnX.x *= uvs.axisSign.x;
    tnY.x *= uvs.axisSign.y;
    tnZ.x *= -uvs.axisSign.z;  // Z axis gets negated sign (matches UV flip)

    // Normal strength: scale tangent XY before Whiteout, adjust Z to maintain direction.
    tnX.xy *= strength;
    tnX.z = lerp(1.0, tnX.z, saturate(strength));
    tnY.xy *= strength;
    tnY.z = lerp(1.0, tnY.z, saturate(strength));
    tnZ.xy *= strength;
    tnZ.z = lerp(1.0, tnZ.z, saturate(strength));

    // Golus step 6: Whiteout triplanar blend.
    // For each axis, combine tangent-space normal with world normal:
    //   tangent XY ADDED to world normal components (swizzled to match UV order)
    //   tangent Z MULTIPLIED by world normal's projection-axis component
    //
    // X projection: UV=(z,y), so tangent XY maps to world (Z,Y)
    float3 wnX = float3(tnX.xy + worldNormal.zy, tnX.z * worldNormal.x);
    // Y projection: UV=(x,z), so tangent XY maps to world (X,Z)
    float3 wnY = float3(tnY.xy + worldNormal.xz, tnY.z * worldNormal.y);
    // Z projection: UV=(x,y), so tangent XY maps to world (X,Y)
    float3 wnZ = float3(tnZ.xy + worldNormal.xy, tnZ.z * worldNormal.z);

    // Golus step 7: re-swizzle from tangent-aligned back to world space.
    // X result is in (Z,Y,X) order -> .zyx gets (X,Y,Z)
    // Y result is in (X,Z,Y) order -> .xzy gets (X,Y,Z)
    // Z result is in (X,Y,Z) order -> .xyz (identity)
    float3 finalNormal = normalize(
        wnX.zyx * blend.x +
        wnY.xzy * blend.y +
        wnZ.xyz * blend.z
    );

    return finalNormal;
}

// ── Material color tint per matID ──
// Slight hue shifts so stone, shale, sandstone look distinct even with same texture.
float3 material_tint(uint matID) {
    if (matID == 5) {
        // SHALE: cool blue-gray shift, slightly darker
        return float3(0.85, 0.88, 0.92);
    } else if (matID == 6) {
        // SANDSTONE: warm tan/buff shift, brighter
        return float3(1.15, 1.05, 0.85);
    }
    // STONE: neutral, slight warm brown
    return float3(1.0, 0.97, 0.93);
}

PSOutput main(PSInput i) {
    PSOutput o;

    float3 n = normalize(i.Normal);
    uint matIdx = (uint)(i.MatID + 0.5);

    // Rock materials: stone (1), shale (5), sandstone (6)
    bool isRock = (matIdx == 1 || matIdx == 5 || matIdx == 6);
    // Metal material: metal plate (7)
    bool isMetal = (matIdx == 7);

    if (isRock) {
        // ────────────────────────────────────────────
        // Triplanar PBR texturing (rock)
        // ────────────────────────────────────────────

        float texScale = 1.0;
        float3 blend = triplanar_weights(n);
        TriplanarUVs uvs = compute_triplanar_uvs(i.WorldPos, n, texScale);

        // ── Sample PBR textures via triplanar ──
        float3 albedo = sample_triplanar_rgb(albedoTex, albedoSamp, uvs, blend);
        float  rough   = sample_triplanar_r(roughnessTex, roughSamp, uvs, blend);
        float  texAO   = sample_triplanar_r(aoTex, aoSamp, uvs, blend);

        // Normal map: Whiteout triplanar blending (Golus canonical)
        float normalStrength = 2.5;
        float3 texNormal = sample_triplanar_normal_whiteout(normalTex, normalSamp,
                                                             uvs, n, blend,
                                                             normalStrength);

        // ── Combine AO: texture AO * vertex AO ──
        float combinedAO = texAO * i.AO;

        // ── Output (dielectric: metallic = 0) ──
        o.Albedo   = float4(saturate(albedo), i.MatID / 255.0);
        o.Normal   = float4(texNormal * 0.5 + 0.5, pack_rough_metal(rough, 0.0));
        o.Position = float4(i.WorldPos, combinedAO);
    } else if (isMetal) {
        // ────────────────────────────────────────────
        // Triplanar PBR texturing (metal)
        // ────────────────────────────────────────────

        float texScale = 1.0;
        float3 blend = triplanar_weights(n);
        TriplanarUVs uvs = compute_triplanar_uvs(i.WorldPos, n, texScale);

        // ── Sample metal PBR textures via triplanar ──
        float3 albedo   = sample_triplanar_rgb(metalAlbedoTex, metalAlbedoSamp, uvs, blend);
        float  rough     = sample_triplanar_r(metalRoughnessTex, metalRoughSamp, uvs, blend);
        float  texAO     = sample_triplanar_r(metalAoTex, metalAoSamp, uvs, blend);
        float  metallic  = sample_triplanar_r(metalMetallicTex, metalMetallicSamp, uvs, blend);

        // Normal map: Whiteout triplanar blending
        float normalStrength = 3.0;
        float3 texNormal = sample_triplanar_normal_whiteout(metalNormalTex, metalNormalSamp,
                                                             uvs, n, blend,
                                                             normalStrength);

        // ── Combine AO ──
        float combinedAO = texAO * i.AO;

        // ── Output (metallic packed with roughness) ──
        o.Albedo   = float4(saturate(albedo), i.MatID / 255.0);
        o.Normal   = float4(texNormal * 0.5 + 0.5, pack_rough_metal(rough, metallic));
        o.Position = float4(i.WorldPos, combinedAO);
    } else {
        // Fallback for non-textured materials: pass through vertex color
        static const float MAT_ROUGHNESS[8] = {0.0, 0.95, 0.65, 0.95, 0.05, 0.90, 0.95, 0.4};
        int mIdx = clamp((int)matIdx, 0, 7);
        float roughness = MAT_ROUGHNESS[mIdx];

        o.Albedo   = float4(i.Albedo, i.MatID / 255.0);
        o.Normal   = float4(n * 0.5 + 0.5, pack_rough_metal(roughness, 0.0));
        o.Position = float4(i.WorldPos, i.AO);
    }

    return o;
}
