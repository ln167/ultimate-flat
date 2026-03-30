// ImGui vertex shader — 2D orthographic projection.

cbuffer OrthoUniforms : register(b0, space1) {
    float4x4 OrthoProjection;
};

struct VSInput {
    float2 Position : TEXCOORD0;
    float2 TexCoord : TEXCOORD1;
    float4 Color    : TEXCOORD2;  // UBYTE4_NORM auto-converted
};

struct VSOutput {
    float4 Position : SV_Position;
    float2 TexCoord : TEXCOORD0;
    float4 Color    : TEXCOORD1;
};

VSOutput main(VSInput i) {
    VSOutput o;
    o.Position = mul(OrthoProjection, float4(i.Position, 0.0, 1.0));
    o.TexCoord = i.TexCoord;
    o.Color = i.Color;
    return o;
}
