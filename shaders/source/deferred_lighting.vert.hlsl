// Deferred lighting pass — fullscreen triangle vertex shader.
// Draws a single fullscreen triangle (3 vertices, no vertex buffer needed).
// Uses SV_VertexID to generate positions and UVs.

struct VSOutput {
    float4 Position : SV_Position;
    float2 UV       : TEXCOORD0;
};

VSOutput main(uint vertexID : SV_VertexID) {
    VSOutput o;
    // Fullscreen triangle covering [-1,1] in NDC:
    // Vertex 0: (-1, -1) UV (0, 1)
    // Vertex 1: ( 3, -1) UV (2, 1)
    // Vertex 2: (-1,  3) UV (0, -1)
    float2 uv = float2((vertexID << 1) & 2, vertexID & 2);
    o.Position = float4(uv * 2.0 - 1.0, 0.0, 1.0);
    // Flip Y for texture sampling (top-left origin)
    o.UV = float2(uv.x, 1.0 - uv.y);
    return o;
}
