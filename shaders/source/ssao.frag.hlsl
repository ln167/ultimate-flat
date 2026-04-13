// Screen-Space Ambient Occlusion (SSAO) — fragment shader.
// Samples the G-buffer position+normal at random hemisphere points around each pixel.
// Counts how many sample points are occluded (closer to camera than expected).
// Outputs a single-channel occlusion factor (1.0 = fully lit, 0.0 = fully occluded).

Texture2D<float4> GBufNormal   : register(t0, space2);
SamplerState      SamplerNorm  : register(s0, space2);
Texture2D<float4> GBufPosition : register(t1, space2);
SamplerState      SamplerPos   : register(s1, space2);

cbuffer SSAOUniforms : register(b0, space3) {
    float4x4 ViewProjection;
    float3   CameraPos;
    float    _pad0;
    float2   ScreenSize;     // width, height in pixels
    float    SSAORadius;     // world-space sampling radius
    float    SSAOBias;       // depth bias to avoid self-occlusion
};

struct PSInput {
    float4 Position : SV_Position;
    float2 UV       : TEXCOORD0;
};

// Pseudo-random hash for sample direction generation
static float3 hash_sample(float2 uv, int index) {
    float3 p = float3(uv * 1234.5 + float2(index * 7.13, index * 11.37), index * 3.71);
    p = float3(
        dot(p, float3(127.1, 311.7, 74.7)),
        dot(p, float3(269.5, 183.3, 246.1)),
        dot(p, float3(113.5, 271.9, 124.6))
    );
    return normalize(-1.0 + 2.0 * frac(sin(p) * 43758.5453));
}

float4 main(PSInput i) : SV_Target {
    float4 normalSample = GBufNormal.Sample(SamplerNorm, i.UV);
    float4 posSample    = GBufPosition.Sample(SamplerPos, i.UV);

    float3 normal   = normalSample.rgb * 2.0 - 1.0;
    float3 worldPos = posSample.rgb;

    // Skip background pixels (normal length near zero)
    float normalLen = length(normal);
    if (normalLen < 0.1) {
        return float4(1.0, 1.0, 1.0, 1.0);  // no occlusion for background
    }
    normal = normal / normalLen;

    // Build a tangent frame from the normal
    // Pick a non-parallel vector to cross with
    float3 up = abs(normal.y) < 0.99 ? float3(0, 1, 0) : float3(1, 0, 0);
    float3 tangent = normalize(cross(up, normal));
    float3 bitangent = cross(normal, tangent);

    // Sample 16 points in a hemisphere oriented along the normal
    float occlusion = 0.0;
    int sampleCount = 16;

    for (int s = 0; s < sampleCount; s++) {
        // Generate a random direction in tangent space hemisphere
        float3 randDir = hash_sample(i.UV, s);

        // Ensure it points in the hemisphere (same side as normal)
        if (dot(randDir, normal) < 0.0) randDir = -randDir;

        // Create sample position in world space
        float3 samplePos = worldPos + randDir * SSAORadius;

        // Project sample to screen space
        float4 clipPos = mul(ViewProjection, float4(samplePos, 1.0));
        float2 sampleUV = clipPos.xy / clipPos.w;
        sampleUV = sampleUV * 0.5 + 0.5;
        sampleUV.y = 1.0 - sampleUV.y;  // flip Y for texture sampling

        // Clamp to valid range
        sampleUV = saturate(sampleUV);

        // Read the actual world position at that screen location
        float3 actualPos = GBufPosition.Sample(SamplerPos, sampleUV).rgb;

        // Check if the actual surface is closer to camera than our sample point
        // (meaning it occludes the sample)
        float3 toSample = samplePos - worldPos;
        float3 toActual = actualPos - worldPos;
        float sampleDist = length(toSample);
        float actualDist = length(toActual);

        // Range check: only count occlusion within the radius
        float rangeCheck = smoothstep(0.0, 1.0, SSAORadius / (abs(sampleDist - actualDist) + 0.0001));

        // If actual geometry is between the surface and the sample point, it's occluded
        float3 toCam = normalize(CameraPos - worldPos);
        float sampleDepth = dot(toSample, toCam);
        float actualDepth = dot(toActual, toCam);

        if (actualDepth < sampleDepth - SSAOBias && actualDepth > 0.0) {
            occlusion += rangeCheck;
        }
    }

    occlusion = 1.0 - (occlusion / float(sampleCount));
    // Power curve to control falloff
    occlusion = pow(saturate(occlusion), 1.5);

    return float4(occlusion, occlusion, occlusion, 1.0);
}
