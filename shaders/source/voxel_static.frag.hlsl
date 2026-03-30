// Static voxel mesh fragment shader.
// Same lighting as instanced shader — AO already baked into vertex color.

struct PSInput {
    float4 Position : SV_Position;
    float3 Normal   : TEXCOORD0;
    float4 Color    : TEXCOORD1;
};

static const float3 LIGHT_DIR  = normalize(float3(0.4, -0.8, 0.3));
static const float3 FILL_DIR   = normalize(float3(-0.3, -0.2, -0.5));
static const float  AMBIENT    = 0.35;
static const float  MAIN_POWER = 0.50;
static const float  FILL_POWER = 0.15;

float4 main(PSInput i) : SV_Target {
    float3 n = normalize(i.Normal);
    float ndl_main = max(dot(n, -LIGHT_DIR), 0.0);
    float ndl_fill = max(dot(n, -FILL_DIR), 0.0);
    float shade = AMBIENT + MAIN_POWER * ndl_main + FILL_POWER * ndl_fill;
    return float4(i.Color.rgb * shade, i.Color.a);
}
