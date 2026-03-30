# Shader Workflow Reference

## We Have DXC Installed

Path: `C:\Program Files (x86)\Windows Kits\10\bin\10.0.22621.0\x64\dxc.exe`

Compile HLSL to SPIR-V directly (no SDL_shadercross needed for dev):
```bash
dxc -spirv -T vs_6_0 -E main shader.vert.hlsl -Fo shader.vert.spv
dxc -spirv -T ps_6_0 -E main shader.frag.hlsl -Fo shader.frag.spv
dxc -spirv -T cs_6_0 -E main shader.comp.hlsl -Fo shader.comp.spv
```

## File Structure

```
shaders/
  source/
    voxel_instanced.vert.hlsl   # Instanced cube vertex shader
    voxel_instanced.frag.hlsl   # Fragment shader with lighting + AO
    voxel_static.vert.hlsl      # Greedy-meshed static chunks
    voxel_static.frag.hlsl      # Static chunk fragment shader
    shadow_depth.vert.hlsl      # Shadow map depth pass
  compiled/                     # .gitignore this
    *.spv
```

## CMake Build Integration

```cmake
# Find DXC
find_program(DXC_EXECUTABLE dxc
    HINTS "C:/Program Files (x86)/Windows Kits/10/bin/10.0.22621.0/x64"
)

set(SHADER_SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/shaders/source)
set(SHADER_OUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/shaders)
file(MAKE_DIRECTORY ${SHADER_OUT_DIR})

function(compile_shader SOURCE PROFILE)
    get_filename_component(NAME ${SOURCE} NAME)
    string(REGEX REPLACE "\\.hlsl$" ".spv" SPV_NAME ${NAME})
    add_custom_command(
        OUTPUT ${SHADER_OUT_DIR}/${SPV_NAME}
        COMMAND ${DXC_EXECUTABLE} -spirv -T ${PROFILE} -E main
                ${SOURCE} -Fo ${SHADER_OUT_DIR}/${SPV_NAME}
        DEPENDS ${SOURCE}
        COMMENT "Compiling ${NAME} -> ${SPV_NAME}"
    )
    set(COMPILED_SHADERS ${COMPILED_SHADERS} ${SHADER_OUT_DIR}/${SPV_NAME} PARENT_SCOPE)
endfunction()

compile_shader(${SHADER_SRC_DIR}/voxel_instanced.vert.hlsl vs_6_0)
compile_shader(${SHADER_SRC_DIR}/voxel_instanced.frag.hlsl ps_6_0)

add_custom_target(compile_shaders ALL DEPENDS ${COMPILED_SHADERS})
add_dependencies(mfd_eval compile_shaders)
```

## HLSL Binding Conventions for SDL3 GPU

SDL3 GPU maps HLSL register spaces to shader stages:

| Stage | Uniform Buffers | Textures/Storage | Samplers |
|-------|----------------|-----------------|----------|
| Vertex | `register(b#, space1)` | `register(t#, space0)` | `register(s#, space0)` |
| Fragment | `register(b#, space3)` | `register(t#, space2)` | `register(s#, space2)` |
| Compute | `register(b#, space1)` | read: `register(t#, space0)` rw: `register(u#, space0)` | - |

**All non-system semantics must use TEXCOORD#**, not custom names.

## Instanced Voxel Cube Vertex Shader

```hlsl
// voxel_instanced.vert.hlsl
cbuffer SceneUniforms : register(b0, space1) {
    float4x4 ViewProjection;
    float3   LightDir;
    float    _pad;
};

struct VSInput {
    float3 LocalPos    : TEXCOORD0;  // cube vertex (-0.5 to 0.5)
    float3 LocalNormal : TEXCOORD1;  // cube face normal

    // Per-instance (buffer slot 1)
    float3 WorldPos    : TEXCOORD2;  // fragment center
    float  Scale       : TEXCOORD3;  // cell_size
    float4 Color       : TEXCOORD4;  // RGBA with per-voxel noise baked in
};

struct VSOutput {
    float4 Position : SV_Position;
    float3 Normal   : TEXCOORD0;
    float4 Color    : TEXCOORD1;
};

VSOutput main(VSInput i) {
    VSOutput o;
    float3 worldPos = i.LocalPos * i.Scale + i.WorldPos;
    o.Position = mul(ViewProjection, float4(worldPos, 1.0));
    o.Normal = i.LocalNormal;  // axis-aligned cubes, no rotation transform needed
    o.Color = i.Color;
    return o;
}
```

## Fragment Shader with Directional Light

```hlsl
// voxel_instanced.frag.hlsl
cbuffer LightUniforms : register(b0, space3) {
    float3 LightDir;
    float  AmbientStrength;
    float3 LightColor;
    float  _pad;
};

struct PSInput {
    float4 Position : SV_Position;
    float3 Normal   : TEXCOORD0;
    float4 Color    : TEXCOORD1;
};

float4 main(PSInput i) : SV_Target {
    float3 n = normalize(i.Normal);
    float ndotl = max(dot(n, -LightDir), 0.0);
    float3 lit = i.Color.rgb * (AmbientStrength + (1.0 - AmbientStrength) * ndotl) * LightColor;
    return float4(lit, i.Color.a);
}
```

## Per-Instance Data Layout (C++ side)

```cpp
struct VoxelInstance {
    float px, py, pz;   // 12 bytes: world position
    float scale;         //  4 bytes: cell_size
    uint32_t color;      //  4 bytes: RGBA8 packed
    uint32_t _pad;       //  4 bytes: alignment
};                       // 24 bytes total per instance
```

For 100K instances: 2.4 MB. Trivial.

## Loading at Runtime

```cpp
// Helper: load SPIR-V and create shader
SDL_GPUShader* load_shader(SDL_GPUDevice* dev, const char* path,
                           SDL_GPUShaderStage stage, int num_ubos) {
    size_t size;
    void* code = SDL_LoadFile(path, &size);
    SDL_GPUShader* s = SDL_CreateGPUShader(dev, &(SDL_GPUShaderCreateInfo){
        .code = (const Uint8*)code, .code_size = size,
        .entrypoint = "main", .format = SDL_GPU_SHADERFORMAT_SPIRV,
        .stage = stage, .num_uniform_buffers = num_ubos,
    });
    SDL_free(code);
    return s;
}
```
