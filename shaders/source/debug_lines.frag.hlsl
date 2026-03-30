// Debug line fragment shader — pass through vertex color.

struct PSInput {
    float4 Position : SV_Position;
    float4 Color    : TEXCOORD0;
};

float4 main(PSInput i) : SV_Target {
    return i.Color;
}
