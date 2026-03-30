// ImGui fragment shader — sample font texture, multiply by vertex color.

Texture2D    FontTexture : register(t0, space2);
SamplerState FontSampler : register(s0, space2);

struct PSInput {
    float4 Position : SV_Position;
    float2 TexCoord : TEXCOORD0;
    float4 Color    : TEXCOORD1;
};

float4 main(PSInput i) : SV_Target {
    float4 texColor = FontTexture.Sample(FontSampler, i.TexCoord);
    return i.Color * texColor;
}
