# SDL3 GPU API — Concrete Code Patterns

Extracted from TheSpydog/SDL_gpu_examples and our SDL 3.2.0 header. These are REAL patterns to copy.

## Confirmed in Our SDL 3.2.0

- `SDL_GPU_VERTEXINPUTRATE_INSTANCE` with `instance_step_rate`
- `SDL_DrawGPUIndexedPrimitives(pass, num_indices, num_instances, ...)`
- `SDL_DrawGPUIndexedPrimitivesIndirect(pass, buffer, offset, draw_count)`
- `SDL_BeginGPUComputePass` / `SDL_DispatchGPUCompute`
- Depth formats: D16_UNORM, D24_UNORM, D32_FLOAT, D24_UNORM_S8_UINT, D32_FLOAT_S8_UINT
- `SDL_PushGPUVertexUniformData` / `SDL_PushGPUFragmentUniformData` (push-based uniforms)

## We Have DXC on This Machine

`C:\Program Files (x86)\Windows Kits\10\bin\10.0.22621.0\x64\dxc.exe` — can compile HLSL to SPIR-V directly:
```
dxc -spirv -T vs_6_0 -E main shader.vert.hlsl -Fo shader.vert.spv
dxc -spirv -T ps_6_0 -E main shader.frag.hlsl -Fo shader.frag.spv
```

## Init Pattern

```c
// Device — pass shader formats you'll provide, SDL picks best backend
SDL_GPUDevice* device = SDL_CreateGPUDevice(
    SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL,
    true,   // debug mode
    NULL    // auto-select backend
);
SDL_ClaimWindowForGPUDevice(device, window);
```

## Buffer Upload Pattern (universal)

```c
// 1. Create GPU buffer
SDL_GPUBuffer* buf = SDL_CreateGPUBuffer(device, &(SDL_GPUBufferCreateInfo){
    .usage = SDL_GPU_BUFFERUSAGE_VERTEX,  // or INDEX, INDIRECT, COMPUTE_STORAGE_READ
    .size = totalBytes
});

// 2. Create transfer buffer (CPU-visible staging)
SDL_GPUTransferBuffer* xfer = SDL_CreateGPUTransferBuffer(device, &(SDL_GPUTransferBufferCreateInfo){
    .usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
    .size = totalBytes
});

// 3. Map, write, unmap
void* ptr = SDL_MapGPUTransferBuffer(device, xfer, false);
memcpy(ptr, data, totalBytes);
SDL_UnmapGPUTransferBuffer(device, xfer);

// 4. Copy pass: transfer → GPU
SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device);
SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
SDL_UploadToGPUBuffer(copy,
    &(SDL_GPUTransferBufferLocation){ .transfer_buffer = xfer, .offset = 0 },
    &(SDL_GPUBufferRegion){ .buffer = buf, .offset = 0, .size = totalBytes },
    false  // cycle: false for init, true for per-frame updates
);
SDL_EndGPUCopyPass(copy);
SDL_SubmitGPUCommandBuffer(cmd);
SDL_ReleaseGPUTransferBuffer(device, xfer);
```

## Per-Frame Instance Data Update (cycle=true)

```c
// Map with cycle=true: GPU reads old data while CPU writes new
void* ptr = SDL_MapGPUTransferBuffer(device, persistent_xfer, true);
memcpy(ptr, instance_data, count * sizeof(InstanceData));
SDL_UnmapGPUTransferBuffer(device, persistent_xfer);

// Upload with cycle=true on destination
SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
SDL_UploadToGPUBuffer(copy,
    &(SDL_GPUTransferBufferLocation){ .transfer_buffer = persistent_xfer },
    &(SDL_GPUBufferRegion){ .buffer = instance_gpu_buf, .size = count * sizeof(InstanceData) },
    true  // cycle destination buffer
);
SDL_EndGPUCopyPass(copy);
```

## Shader Loading

```c
size_t code_size;
void* code = SDL_LoadFile("shaders/basic.vert.spv", &code_size);

SDL_GPUShader* shader = SDL_CreateGPUShader(device, &(SDL_GPUShaderCreateInfo){
    .code = code,
    .code_size = code_size,
    .entrypoint = "main",
    .format = SDL_GPU_SHADERFORMAT_SPIRV,
    .stage = SDL_GPU_SHADERSTAGE_VERTEX,
    .num_samplers = 0,
    .num_uniform_buffers = 1,   // must match shader
    .num_storage_buffers = 0,
    .num_storage_textures = 0,
});
SDL_free(code);
```

## Graphics Pipeline with Depth + Instancing

```c
SDL_GPUGraphicsPipeline* pipeline = SDL_CreateGPUGraphicsPipeline(device,
    &(SDL_GPUGraphicsPipelineCreateInfo){
    .vertex_shader = vert_shader,
    .fragment_shader = frag_shader,
    .vertex_input_state = {
        .num_vertex_buffers = 2,
        .vertex_buffer_descriptions = (SDL_GPUVertexBufferDescription[]){
            { .slot = 0, .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
              .pitch = sizeof(CubeVertex) },
            { .slot = 1, .input_rate = SDL_GPU_VERTEXINPUTRATE_INSTANCE,
              .instance_step_rate = 1, .pitch = sizeof(InstanceData) },
        },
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
        .color_target_descriptions = (SDL_GPUColorTargetDescription[]){{
            .format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM
        }},
        .has_depth_stencil_target = true,
        .depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT,
    },
});
```

## Render Pass with Depth

```c
SDL_GPUColorTargetInfo color_info = {
    .texture = swapchain_texture,
    .load_op = SDL_GPU_LOADOP_CLEAR,
    .store_op = SDL_GPU_STOREOP_STORE,
    .clear_color = { 0.1f, 0.1f, 0.12f, 1.0f },
};
SDL_GPUDepthStencilTargetInfo depth_info = {
    .texture = depth_texture,
    .load_op = SDL_GPU_LOADOP_CLEAR,
    .store_op = SDL_GPU_STOREOP_DONT_CARE,
    .clear_depth = 1.0f,
    .cycle = true,
};

SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color_info, 1, &depth_info);
SDL_BindGPUGraphicsPipeline(pass, pipeline);
SDL_BindGPUVertexBuffers(pass, 0, bindings, 2);  // slot 0 = geometry, slot 1 = instances
SDL_BindGPUIndexBuffer(pass, &index_binding, SDL_GPU_INDEXELEMENTSIZE_16BIT);
SDL_PushGPUVertexUniformData(cmd, 0, &view_proj, sizeof(view_proj));
SDL_DrawGPUIndexedPrimitives(pass, 36, num_instances, 0, 0, 0);
SDL_EndGPURenderPass(pass);
```

## Compute → Graphics Pattern

```c
// Buffer usable by both compute (write) and graphics (vertex read)
SDL_GPUBuffer* vertex_buf = SDL_CreateGPUBuffer(device, &(SDL_GPUBufferCreateInfo){
    .usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE | SDL_GPU_BUFFERUSAGE_VERTEX,
    .size = max_vertices * sizeof(Vertex)
});

// In frame: compute writes vertices, then render reads them
// 1. Compute pass
SDL_GPUComputePass* comp = SDL_BeginGPUComputePass(cmd, NULL, 0,
    &(SDL_GPUStorageBufferReadWriteBinding){ .buffer = vertex_buf, .cycle = true }, 1);
SDL_BindGPUComputePipeline(comp, compute_pipeline);
SDL_BindGPUComputeStorageBuffers(comp, 0, &input_buf, 1);
SDL_DispatchGPUCompute(comp, (count + 63) / 64, 1, 1);
SDL_EndGPUComputePass(comp);

// 2. Render pass (same command buffer — SDL handles barriers)
SDL_GPURenderPass* rp = SDL_BeginGPURenderPass(cmd, &color_info, 1, &depth_info);
SDL_BindGPUVertexBuffers(rp, 0, &(SDL_GPUBufferBinding){ .buffer = vertex_buf }, 1);
SDL_DrawGPUIndexedPrimitives(rp, index_count, 1, 0, 0, 0);
SDL_EndGPURenderPass(rp);
```

## Draw Indirect

```c
// Indirect buffer contains SDL_GPUIndexedIndirectDrawCommand structs:
// { num_indices, num_instances, first_index, vertex_offset, first_instance }
SDL_GPUBuffer* indirect_buf = SDL_CreateGPUBuffer(device, &(SDL_GPUBufferCreateInfo){
    .usage = SDL_GPU_BUFFERUSAGE_INDIRECT,
    .size = sizeof(SDL_GPUIndexedIndirectDrawCommand) * max_draws
});

// A compute shader can fill this buffer, then:
SDL_DrawGPUIndexedPrimitivesIndirect(pass, indirect_buf, 0, num_draws);
```

## Key Rules

1. **cycle=true** for any per-frame updated resource (prevents GPU stalls)
2. **All passes on ONE command buffer** per frame (copy → compute → render)
3. **Push uniforms** for small data (<4KB): `SDL_PushGPUVertexUniformData`
4. **Storage buffers** for large data: instance arrays, voxel data
5. **Shader resource counts declared at shader creation**, not pipeline creation
6. **Shaders released after pipeline creation** (pipeline holds the reference)
