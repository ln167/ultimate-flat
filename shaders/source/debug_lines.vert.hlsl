// Debug line rendering — wireframe boxes, grid lines.

cbuffer SceneUniforms : register(b0, space1) {
    float4x4 ViewProjection;
};

struct VSInput {
    float3 Position : TEXCOORD0;
    float4 Color    : TEXCOORD1;  // UBYTE4_NORM
};

struct VSOutput {
    float4 Position : SV_Position;
    float4 Color    : TEXCOORD0;
};

VSOutput main(VSInput i) {
    VSOutput o;
    o.Position = mul(ViewProjection, float4(i.Position, 1.0));
    o.Color = i.Color;
    return o;
}
