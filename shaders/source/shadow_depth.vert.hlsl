// Shadow depth pass — vertex shader.
// Renders the scene from the sun's perspective to produce a shadow map.
// Outputs NDC depth to a color target for shadow comparison.

cbuffer ShadowUniforms : register(b0, space1) {
    float4x4 LightViewProjection;
    float4x4 Model;
};

struct VSInput {
    float3 Position : TEXCOORD0;
    float3 Normal   : TEXCOORD1;
    float3 Color    : TEXCOORD2;
    float  AO       : TEXCOORD3;
    float  MatID    : TEXCOORD4;
};

struct VSOutput {
    float4 ClipPos : SV_Position;
    float  Depth   : TEXCOORD0;
};

VSOutput main(VSInput i) {
    VSOutput o;
    float4 worldPos = mul(Model, float4(i.Position, 1.0));
    o.ClipPos = mul(LightViewProjection, worldPos);
    // Pass NDC depth to fragment shader (after perspective divide)
    o.Depth = o.ClipPos.z / o.ClipPos.w;
    return o;
}
