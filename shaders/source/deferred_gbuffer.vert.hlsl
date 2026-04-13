// Deferred G-buffer vertex shader.
// Renders surface mesh into G-buffer targets:
//   RT0: albedo.rgb + material_id (RGBA8)
//   RT1: normal.xyz + roughness (RGBA16F)
//   RT2: position.xyz + ao (RGBA16F)

cbuffer SceneUniforms : register(b0, space1) {
    float4x4 ViewProjection;
    float4x4 Model;
    float3   CameraPos;
    float    _pad0;
};

struct VSInput {
    float3 Position : TEXCOORD0;
    float3 Normal   : TEXCOORD1;
    float3 Color    : TEXCOORD2;  // albedo RGB (0-1)
    float  AO       : TEXCOORD3;  // per-vertex ambient occlusion
    float  MatID    : TEXCOORD4;  // material ID (float for interpolation-safe pass-through)
};

struct VSOutput {
    float4 ClipPos   : SV_Position;
    float3 WorldPos  : TEXCOORD0;
    float3 Normal    : TEXCOORD1;
    float3 Albedo    : TEXCOORD2;
    float  AO        : TEXCOORD3;
    float  MatID     : TEXCOORD4;
};

VSOutput main(VSInput i) {
    VSOutput o;
    float4 worldPos = mul(Model, float4(i.Position, 1.0));
    o.ClipPos  = mul(ViewProjection, worldPos);
    o.WorldPos = worldPos.xyz;
    o.Normal   = normalize(mul((float3x3)Model, i.Normal));
    o.Albedo   = i.Color;
    o.AO       = i.AO;
    o.MatID    = i.MatID;
    return o;
}
