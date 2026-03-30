# SDL3 GPU API Reference

SDL3 includes a modern GPU abstraction (`SDL_gpu.h`) that provides Vulkan/D3D12/Metal rendering without writing raw API code. This is NOT `SDL_Renderer` (the 2D API). This is a proper GPU pipeline.

## Backends

| Backend | Platform | Requirements |
|---------|----------|-------------|
| Vulkan | Windows, Linux, Android | Vulkan 1.0 |
| D3D12 | Windows 10+, Xbox | Feature Level 11_0+ |
| Metal | macOS 10.14+, iOS 13+ | - |

No OpenGL. No D3D11. Modern-only. Pass `NULL` for device name and SDL picks the optimal backend.

## Core Workflow

```
1. SDL_CreateGPUDevice()           -- create GPU context
2. SDL_ClaimWindowForGPUDevice()   -- bind window for presentation
3. SDL_CreateGPUGraphicsPipeline() -- vertex+fragment shaders, depth, blend
4. SDL_CreateGPUBuffer()           -- vertex/index/instance buffers
5. Per frame:
   a. SDL_AcquireGPUCommandBuffer()
   b. SDL_BeginGPURenderPass()     -- up to 4 color + 1 depth target
   c. SDL_BindGPUGraphicsPipeline()
   d. SDL_BindGPUVertexBuffers()
   e. SDL_DrawGPUIndexedPrimitives() or SDL_DrawGPUPrimitives()
   f. SDL_EndGPURenderPass()
   g. SDL_SubmitGPUCommandBuffer()
```

## Key Features

- **Render passes** with color + depth attachments (real 3D rendering)
- **Compute shaders** via `SDL_BeginGPUComputePass()` / `SDL_DispatchGPUCompute()`
- **Storage buffers** for instance data, physics data, etc.
- **Command buffers** exposed directly for multi-threaded rendering
- **Automatic resource cycling** prevents data hazards (internal double/triple buffering)
- **GPU-to-CPU readback** via `SDL_DownloadFromGPUBuffer()` / `SDL_DownloadFromGPUTexture()`

## Shader Workflow

**Author in HLSL**, cross-compile to each backend format:

| Target | Format | Tool |
|--------|--------|------|
| Vulkan | SPIR-V | `shadercross` or `glslc` |
| D3D12 | DXBC/DXIL | `shadercross` or DXC |
| Metal | MSL/metallib | `shadercross` via SPIRV-Cross |

**SDL_shadercross** is the official cross-compiler:
- Offline: `shadercross myshader.vert.hlsl -o myshader.vert.spv` (build-time)
- Runtime: `SDL_ShaderCross_CompileGraphicsShaderFromHLSL()` (dev iteration)
- Hybrid: offline HLSL→SPIR-V, runtime SPIR-V→MSL/DXIL

## Pipeline Creation

```c
SDL_GPUGraphicsPipelineCreateInfo info = {
    .vertex_shader = vert_shader,
    .fragment_shader = frag_shader,
    .vertex_input_state = {
        .num_vertex_buffers = 1,
        .vertex_buffer_descriptions = &vb_desc,
        .num_vertex_attributes = N,
        .vertex_attributes = attribs,
    },
    .primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST,
    .rasterizer_state = {
        .fill_mode = SDL_GPU_FILLMODE_FILL,
        .cull_mode = SDL_GPU_CULLMODE_BACK,
        .front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE,
    },
    .depth_stencil_state = {
        .enable_depth_test = true,
        .enable_depth_write = true,
        .compare_op = SDL_GPU_COMPAREOP_LESS,
    },
    .target_info = {
        .num_color_targets = 1,
        .color_target_descriptions = &color_desc,
        .has_depth_stencil_target = true,
        .depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT,
    },
};
SDL_GPUGraphicsPipeline* pipeline = SDL_CreateGPUGraphicsPipeline(device, &info);
```

## Instanced Rendering

Critical for voxels. SDL3 GPU supports:
- Multiple vertex buffer bindings (one for geometry, one for instance data)
- `SDL_DrawGPUIndexedPrimitives(num_indices, num_instances, ...)` — draw N instances in one call
- Storage buffers as alternative to vertex instance buffers (more flexible, accessed in shader)

## Compute Shaders

Available for GPU-side physics:
```c
SDL_GPUComputePipeline* compute = SDL_CreateGPUComputePipeline(device, &compute_info);
// In frame:
SDL_GPUComputePass* pass = SDL_BeginGPUComputePass(cmd, storage_textures, n_tex, storage_buffers, n_buf);
SDL_BindGPUComputePipeline(pass, compute);
SDL_DispatchGPUCompute(pass, group_x, group_y, group_z);
SDL_EndGPUComputePass(pass);
```

## What It Does NOT Have

- No mesh shaders
- No ray tracing
- No bindless resources (explicit binding model)
- No WebGPU backend
- No OpenGL fallback

## Maturity

- Shipped with SDL 3.2.0 (stable, Feb 2025)
- FNA has shipped games on console using SDL3 GPU
- API designer: Evan Hemsley (Moonside Games) — deep console graphics experience
- Community: growing, still early. Good for indie/small teams.

## Resources

- [Official API Reference](https://wiki.libsdl.org/SDL3/CategoryGPU)
- [SDL_shadercross](https://github.com/libsdl-org/SDL_shadercross)
- [SDL_gpu_examples](https://github.com/TheSpydog/SDL_gpu_examples)
- [Practical Tutorial](https://www.jonathanfischer.net/gpu-by-example/)
- [Shader Cross Intro](https://moonside.games/posts/introducing-sdl-shadercross/)

## For Our Project

We already link SDL3 for window/input. Switching from `SDL_Renderer` (2D) to `SDL_GPU*` (3D) gives us:
- Real depth buffer (no more painter's algorithm sorting)
- Vertex/fragment shaders (proper lighting, PBR possible)
- Instanced rendering (thousands of voxel cubes in one draw call)
- Compute shaders (GPU physics, mesh generation)
- Same library, same build system, no new dependencies
