// Static voxel mesh vertex shader (for intact grid surface).
// Per-vertex: position, normal, color, AO.

cbuffer SceneUniforms : register(b0, space1) {
    float4x4 ViewProjection;
    float3   LightDir;
    float    _pad0;
};

struct VSInput {
    float3 Position : TEXCOORD0;
    float3 Normal   : TEXCOORD1;
    float3 Color    : TEXCOORD2;
    float  AO       : TEXCOORD3;
};

struct VSOutput {
    float4 Position : SV_Position;
    float3 Normal   : TEXCOORD0;
    float4 Color    : TEXCOORD1;
};

VSOutput main(VSInput i) {
    VSOutput o;
    o.Position = mul(ViewProjection, float4(i.Position, 1.0));
    o.Normal = i.Normal;
    // Bake AO into color
    o.Color = float4(i.Color * i.AO, 1.0);
    return o;
}
