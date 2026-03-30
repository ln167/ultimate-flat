# SDL3 GPU Renderer — Design Spec

**Date:** 2026-03-26
**Status:** Locked
**Replaces:** SDL_Renderer (2D) based rendering in sim_render.h, main.cpp, eval_main.cpp

## Purpose

Replace the SDL_Renderer (2D API) with SDL3 GPU API (`SDL_gpu.h`) for all 3D rendering.
The current renderer uses CPU-side painter's algorithm sorting with no depth buffer, no shaders,
and no GPU pipeline. This produces 1990s-quality visuals and terrible performance.

## Scope

**In scope (this spec):**
- SDL3 GPU device/pipeline setup
- HLSL shaders for instanced voxel cubes with directional lighting
- Depth buffer (eliminates painter's algorithm)
- Per-vertex AO in mesh extraction
- Per-voxel color noise (already partially done, formalize)
- Instance buffer for active fragments
- Static mesh rendering for intact grid surface
- ImGui integration with SDL3 GPU
- Eval runner visual mode rework
- Main game rendering rework

**Out of scope (future work — genuinely optional enhancements, not deferred fundamentals):**
- Greedy meshing optimization (current naive meshing is fine for fragment count)
- Shadow maps (second render pass, adds complexity)
- Compute shader culling (optimization for >50K fragments)
- GPU physics (CPU solver is sufficient at our scale per research)

## Architecture

### Rendering Pipeline (New)

```
Per Frame:
  1. CPU: Update instance data (fragment positions from physics)
  2. CPU: Upload instance buffer to GPU (cycle=true, no stall)
  3. GPU: Render pass (single command buffer):
     a. Clear color + depth
     b. Bind 3D pipeline (depth test ON, backface cull ON)
     c. Draw static grid mesh (indexed primitives)
     d. Draw active fragment instances (indexed instanced primitives)
     e. Draw entity wireframe AABBs (line primitives or thin quads)
     f. Bind 2D pipeline (depth test OFF) for ImGui
     g. Draw ImGui
  4. GPU: Submit command buffer → present
```

### GPU Resources (created once at init)

| Resource | Type | Size | Usage |
|----------|------|------|-------|
| Cube vertex buffer | Vertex | 24 verts × 24B = 576B | Shared unit cube geometry (float3 pos + float3 normal) |
| Cube index buffer | Index | 36 indices × 2B = 72B | Shared cube indices |
| Instance buffer | Vertex (per-instance) | 100K × 24B = 2.4MB | Per-fragment position+scale+color |
| Instance transfer buffer | Transfer | 2.4MB | CPU→GPU staging (persistent, cycle=true) |
| Grid mesh vertex buffer | Vertex | dynamic | Intact voxel surface mesh |
| Grid mesh index buffer | Index | dynamic | Intact voxel surface indices |
| Depth texture | Depth-stencil | win_w × win_h × 4B | D32_FLOAT depth buffer |
| 3D graphics pipeline | Pipeline | — | Vertex+fragment shaders, depth, cull |
| ImGui pipeline | Pipeline | — | 2D orthographic, no depth, alpha blend |

### Shader Programs

**1. Instanced Voxel Shader (`voxel_instanced.vert.hlsl` / `.frag.hlsl`)**

Vertex shader:
- Input slot 0 (per-vertex): position (float3), normal (float3) — unit cube
- Input slot 1 (per-instance): world_pos (float3), scale (float), color_packed (uint)
- Uniform buffer 0: ViewProjection (float4x4), LightDir (float3)
- Output: SV_Position, world normal, vertex color

Fragment shader:
- Directional light + ambient (0.35 ambient + 0.50 directional)
- Fill light from opposite direction (0.15 contribution)
- Total max = 1.0 (properly normalized)
- Color from vertex interpolation

**2. Static Mesh Shader (`voxel_static.vert.hlsl` / `.frag.hlsl`)**

Vertex shader:
- Input slot 0 (per-vertex): position (float3), normal (float3), color (float3), ao (float)
- Uniform buffer 0: ViewProjection (float4x4)
- Output: SV_Position, world normal, vertex color * AO

Fragment shader:
- Same lighting as instanced shader

**3. ImGui Shader (`imgui.vert.hlsl` / `.frag.hlsl`)**

Vertex shader:
- Input: position (float2), texcoord (float2), color (uint)
- Uniform buffer 0: Ortho projection matrix
- Output: SV_Position, texcoord, color

Fragment shader:
- Sample font texture, multiply by vertex color
- Alpha blending enabled in pipeline state

### Per-Instance Data Layout

```cpp
struct VoxelInstance {
    float px, py, pz;   // 12 bytes: world position
    float scale;         //  4 bytes: cell_size (uniform for now)
    uint32_t color;      //  4 bytes: RGBA8 packed (material color + noise)
    uint32_t _pad;       //  4 bytes: alignment
};                       // 24 bytes total
```

### Static Mesh Vertex Layout

```cpp
struct StaticVoxelVertex {
    float px, py, pz;   // 12 bytes: world position
    float nx, ny, nz;   // 12 bytes: face normal
    float r, g, b;       // 12 bytes: color (with noise baked in)
    float ao;            //  4 bytes: ambient occlusion (0-1)
};                       // 40 bytes total
```

### Per-Vertex AO Integration

Added to mesh extraction (`mesh_extract.cpp`). For each face vertex:
1. Look up 3 neighbors (2 side + 1 corner) in the plane along the face normal
2. `ao = vertexAO(side1, side2, corner)` → integer 0-3
3. Map to float: `ao_curve[4] = {0.2, 0.6, 0.8, 1.0}`
4. Bake into vertex as `color.rgb *= ao_value`

Quad flip: when `ao[0]+ao[2] > ao[1]+ao[3]`, flip the triangle diagonal.

### ImGui Integration Strategy

SDL3 GPU has no official ImGui backend. Two options:

**Option A (chosen): Write minimal ImGui GPU backend**
- ~200 lines. ImGui provides vertex/index data (ImDrawVert, ImDrawIdx).
- Create a pipeline with: 2D positions, UV, color, alpha blend, no depth test.
- Each frame: upload ImGui vertex/index data to GPU buffers, bind font texture, draw indexed.
- ImGui_ImplSDL3 (input backend) stays unchanged.

**Option B (rejected): Keep SDL_Renderer just for ImGui**
- Would require maintaining two rendering backends. Adds complexity and the SDL_Renderer
  would still need to be created alongside SDL_GPUDevice.

### Camera and Projection

The `OrbitCamera` struct stays on CPU. It computes:
- `eye()` position
- `ViewProjection` matrix (computed per frame, pushed to GPU as uniform)

New: add `view_projection_matrix()` method to OrbitCamera that returns a float4x4.
This replaces the per-vertex CPU-side `project()` function.

```cpp
// In OrbitCamera:
Mat4 view_projection(float aspect, float near_z, float far_z) const {
    Mat4 view = look_at(eye(), target, {0,1,0});
    Mat4 proj = perspective(fov_deg * DEG2RAD, aspect, near_z, far_z);
    return proj * view;
}
```

Need `Mat4` type — either add to game_math.h or inline in renderer.

### File Structure

```
src/render/
  gpu_renderer.h        — GPU context, pipeline, resource handles
  gpu_renderer.cpp      — Init, per-frame rendering, cleanup
  imgui_gpu_backend.h   — Minimal ImGui backend for SDL3 GPU
  imgui_gpu_backend.cpp — ImGui font texture, vertex upload, draw

shaders/source/
  voxel_instanced.vert.hlsl
  voxel_instanced.frag.hlsl
  voxel_static.vert.hlsl
  voxel_static.frag.hlsl
  imgui.vert.hlsl
  imgui.frag.hlsl

shaders/compiled/          — .gitignore, built by CMake custom commands
  *.spv
```

### Integration Points

**eval_main.cpp changes:**
- Replace `SDL_CreateRenderer` → `SDL_CreateGPUDevice` + `SDL_ClaimWindowForGPUDevice`
- Replace `ImGui_ImplSDLRenderer3_*` → custom `ImGuiGPU_*` backend
- Replace `render_sim_frame()` → `gpu_render_frame()`
- Replace `SDL_RenderPresent` → `SDL_SubmitGPUCommandBuffer`
- Headless mode: no GPU device created (unchanged)
- `capture_screenshot`: use `SDL_DownloadFromGPUTexture` instead of `SDL_RenderReadPixels`

**main.cpp changes:**
- Same pattern as eval_main.cpp
- HUD bars: render via ImGui instead of SDL_RenderFillRect (add ImGui to main game too)

**mesh_extract.cpp changes:**
- Add AO computation per vertex
- Output AO as float per vertex in SimpleMesh (add `std::vector<float> ao` field)
- Apply quad flip fix based on AO values

**CMakeLists.txt changes:**
- Add shader compilation custom commands (DXC → SPIR-V)
- Remove `imgui_impl_sdlrenderer3.cpp` from imgui target
- Add `imgui_gpu_backend.cpp` to imgui/render target
- Ensure compiled shaders are copied to output directory

### Performance Characteristics

| Operation | Old (SDL_Renderer) | New (SDL3 GPU) |
|-----------|-------------------|----------------|
| Depth sorting | O(n log n) CPU sort per frame | Zero (GPU depth buffer) |
| Draw calls per mesh | 1 per triangle batch | 1 total |
| Draw calls per N instances | N | 1 (instanced) |
| Projection | Per-vertex on CPU | Per-vertex on GPU (parallel) |
| Lighting | Per-vertex on CPU | Per-fragment on GPU |
| Max fragments @ 60fps | ~200 (CPU bottleneck) | 500K+ (GPU instanced) |

### Testing Strategy

1. **Existing tests pass** — 82 MFD tests must still pass (physics unchanged)
2. **Headless eval works** — `mfd_eval --headless` produces correct session.json
3. **Visual eval works** — `mfd_eval` opens window, renders scenarios, ImGui functional
4. **Screenshot capture** — BMP capture still works (via GPU readback)
5. **Main game works** — `game` executable renders and is interactive

### Migration Order

1. Create GPU renderer module (gpu_renderer.h/.cpp)
2. Write and compile shaders
3. Implement ImGui GPU backend
4. Port eval_main.cpp to use GPU renderer
5. Verify eval runner works
6. Port main.cpp
7. Remove old SDL_Renderer code from sim_render.h
8. Update mesh_extract.cpp with AO
