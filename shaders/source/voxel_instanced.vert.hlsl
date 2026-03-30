// Instanced voxel cube vertex shader.
// Slot 0: per-vertex cube geometry (position + normal)
// Slot 1: per-instance fragment data (world pos, scale, color)

cbuffer SceneUniforms : register(b0, space1) {
    float4x4 ViewProjection;
    float3   LightDir;
    float    _pad0;
};

struct VSInput {
    float3 LocalPos    : TEXCOORD0;  // unit cube vertex (-0.5 to 0.5)
    float3 LocalNormal : TEXCOORD1;  // cube face normal

    // Per-instance (buffer slot 1, UBYTE4_NORM auto-converts uint8x4 → float4)
    float3 WorldPos    : TEXCOORD2;
    float  Scale       : TEXCOORD3;
    float4 Color       : TEXCOORD4;  // RGBA from UBYTE4_NORM conversion
};

struct VSOutput {
    float4 Position : SV_Position;
    float3 Normal   : TEXCOORD0;
    float4 Color    : TEXCOORD1;
};

VSOutput main(VSInput i) {
    VSOutput o;
    float3 worldPos = i.LocalPos * i.Scale + i.WorldPos;
    o.Position = mul(ViewProjection, float4(worldPos, 1.0));
    o.Normal = i.LocalNormal;
    o.Color = i.Color;
    return o;
}
