// Shadow depth pass — fragment shader.
// Outputs linear depth as the R channel for shadow map sampling.

struct PSInput {
    float4 ClipPos  : SV_Position;
    float  Depth    : TEXCOORD0;
};

float4 main(PSInput i) : SV_Target {
    // Output the NDC depth (0..1 range) as the color for shadow comparison
    return float4(i.Depth, 0.0, 0.0, 1.0);
}
