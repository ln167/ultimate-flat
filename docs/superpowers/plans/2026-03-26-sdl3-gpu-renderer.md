# SDL3 GPU Renderer — Implementation Plan

**Spec:** `docs/superpowers/specs/2026-03-26-sdl3-gpu-renderer-design.md`
**References used:**
- `.claude/references/sdl3-gpu-api.md`
- `.claude/references/sdl3-gpu-patterns.md`
- `.claude/references/shader-workflow.md`
- `.claude/references/voxel-meshing-algorithms.md`
- `.claude/references/performance-framework.md`
- `.claude/skills/voxel-renderer/SKILL.md`

---

## Phase 1: GPU Foundation

### Task 1: Mat4 type + camera matrix

Add `Mat4` (4x4 matrix) to `engine/src/game_math.h`:
- `Mat4` struct (16 floats, column-major for GPU compatibility)
- `mat4_identity()`, `mat4_mul(Mat4, Mat4)`
- `mat4_look_at(Vec3 eye, Vec3 target, Vec3 up)` → view matrix
- `mat4_perspective(float fov_rad, float aspect, float near, float far)` → projection matrix
- Add `view_projection()` method to OrbitCamera in sim_render.h

**Verify:** Unit test that VP matrix transforms known points correctly.

**Files:** `engine/src/game_math.h`, `src/render/sim_render.h`

### Task 2: Write HLSL shaders

Create shader source files:

**`shaders/source/voxel_instanced.vert.hlsl`:**
- Slot 0 (per-vertex): Position float3, Normal float3
- Slot 1 (per-instance): WorldPos float3, Scale float, Color float4 (auto-converted from RGBA8)
- NOTE: C++ struct uses `uint32_t color` (RGBA8 packed). Vertex attribute format set to `SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM` which auto-converts uint8x4 → float4 in hardware. HLSL receives `float4 Color : TEXCOORD4`.
- UBO 0 (space1): ViewProjection float4x4, LightDir float3
- Output: SV_Position, WorldNormal, Color

**`shaders/source/voxel_instanced.frag.hlsl`:**
- Two-light setup: main directional + fill light
- Ambient 0.35 + main 0.50 + fill 0.15

**`shaders/source/voxel_static.vert.hlsl`:**
- Slot 0: Position float3, Normal float3, Color float3, AO float
- UBO 0: ViewProjection float4x4, LightDir float3
- Bake AO into color in vertex shader

**`shaders/source/voxel_static.frag.hlsl`:**
- Same lighting as instanced

**`shaders/source/imgui.vert.hlsl`:**
- Input: Pos float2, UV float2, Color uint
- UBO 0: OrthoProjection float4x4
- Unpack color from uint to float4

**`shaders/source/imgui.frag.hlsl`:**
- Sample texture, multiply by vertex color, output with alpha

**Verify:** All 6 shaders compile with DXC to SPIR-V without errors.

**Files:** `shaders/source/*.hlsl`

### Task 3: Shader build integration

Add CMake custom commands to compile HLSL→SPIR-V at build time using DXC:

```cmake
find_program(DXC_EXECUTABLE dxc ...)
function(compile_shader SOURCE PROFILE) ... endfunction()
```

Add `compile_shaders` target, make `mfd_eval` and `game` depend on it.
Copy compiled `.spv` files to binary output directory.

**Verify:** `cmake --build` produces `.spv` files in build dir.

**Files:** `CMakeLists.txt`, `shaders/source/`

### Task 4: GPU renderer core

Create `src/render/gpu_renderer.h` and `src/render/gpu_renderer.cpp`:

```cpp
struct GPURenderer {
    SDL_GPUDevice* device = nullptr;
    SDL_Window* window = nullptr;

    // Pipelines
    SDL_GPUGraphicsPipeline* pipeline_instanced = nullptr;
    SDL_GPUGraphicsPipeline* pipeline_static = nullptr;
    SDL_GPUGraphicsPipeline* pipeline_imgui = nullptr;

    // Shared resources
    SDL_GPUBuffer* cube_vertex_buf = nullptr;
    SDL_GPUBuffer* cube_index_buf = nullptr;
    SDL_GPUBuffer* instance_buf = nullptr;
    SDL_GPUTransferBuffer* instance_xfer = nullptr;
    SDL_GPUTexture* depth_texture = nullptr;

    // Dynamic mesh (grid surface)
    SDL_GPUBuffer* grid_vertex_buf = nullptr;
    SDL_GPUBuffer* grid_index_buf = nullptr;
    uint32_t grid_index_count = 0;

    // Limits
    uint32_t max_instances = 100000;
    int depth_w = 0, depth_h = 0;  // current depth texture dimensions
};

void gpu_init(GPURenderer& r, SDL_Window* window);
void gpu_shutdown(GPURenderer& r);
void gpu_resize(GPURenderer& r, int w, int h);  // recreate depth texture

// Upload mesh data from SimpleMesh to GPU buffers
void gpu_upload_grid_mesh(GPURenderer& r, const SimpleMesh& mesh);

// Upload instance data for active fragments
void gpu_upload_instances(GPURenderer& r, const VoxelInstance* data, uint32_t count);

// Render a full frame
void gpu_render_frame(GPURenderer& r, const Mat4& view_proj, Vec3 light_dir,
                       uint32_t instance_count);

// Screenshot capture via GPU readback
bool gpu_capture_screenshot(GPURenderer& r, const char* path);
```

Implementation:
- `gpu_init`: create device, claim window, load shaders, create pipelines, create cube buffers, create depth texture
- `gpu_render_frame`: acquire cmd → begin render pass (color+depth) → bind static pipeline → draw grid mesh → bind instanced pipeline → draw instances → end pass → submit
- Upload functions: map transfer buffer (cycle=true), memcpy, unmap, copy pass, upload

**Verify:** `gpu_init` succeeds, `gpu_render_frame` produces a rendered frame with depth.

**Files:** `src/render/gpu_renderer.h`, `src/render/gpu_renderer.cpp`

### Task 4b: Wireframe debug pipeline

Add wireframe AABB rendering to GPURenderer:
- Create a simple line-list graphics pipeline (position float3 + color float3, no depth write, depth test ON)
- `gpu_draw_wireframe_box(GPURenderer& r, Vec3 min, Vec3 max, float r, float g, float b)` — builds 24 vertices (12 edges × 2 endpoints), uploads, draws as line list
- Used for: entity AABB outlines, grid boundary, debug visualization
- Vertex buffer: persistent, resized as needed (max 1000 boxes × 24 verts × 24B = 576KB)

**Verify:** Colored wireframe box renders at correct position with depth testing.

**Files:** `src/render/gpu_renderer.h`, `src/render/gpu_renderer.cpp`, new shader `shaders/source/debug_lines.vert.hlsl` + `debug_lines.frag.hlsl`

### Task 5: ImGui GPU backend

Create `src/render/imgui_gpu_backend.h` and `src/render/imgui_gpu_backend.cpp`:

```cpp
void ImGuiGPU_Init(SDL_GPUDevice* device, SDL_GPUTextureFormat color_format);
void ImGuiGPU_Shutdown();
void ImGuiGPU_NewFrame();
void ImGuiGPU_RenderDrawData(ImDrawData* draw_data, SDL_GPUCommandBuffer* cmd,
                              SDL_GPURenderPass* pass);
```

Implementation:
- Create font texture from ImGui font atlas
- Create pipeline: 2D positions, UVs, vertex colors, alpha blend, no depth
- Per-frame: iterate ImGui draw lists, upload vertex/index data, set scissor rects, draw

Reference `imgui_impl_vulkan.cpp` or `imgui_impl_dx12.cpp` as structural guides. Realistic estimate: 300-400 lines, not 200.

**Verify:** ImGui demo window renders correctly through GPU backend.

**Files:** `src/render/imgui_gpu_backend.h`, `src/render/imgui_gpu_backend.cpp`

---

## Phase 2: Per-Vertex AO

### Task 6: Add AO to mesh extraction

Update `src/mfd/mesh_extract.h`:
- Add `std::vector<float> ao` field to SimpleMesh

Update `src/mfd/mesh_extract.cpp`:
- Implement `compute_face_ao()` using the vertexAO formula
- For each face vertex, look up 3 neighbors, compute AO value 0-3
- Map to float via `ao_curve[4] = {0.2f, 0.6f, 0.8f, 1.0f}`
- Push AO value per vertex
- Implement quad flip fix: compare `ao[0]+ao[2]` vs `ao[1]+ao[3]`, flip triangle diagonal if needed

**Verify:** AO values are non-uniform across vertices (some lit, some dark at edges/corners). Existing tests still pass.

**Files:** `src/mfd/mesh_extract.h`, `src/mfd/mesh_extract.cpp`

---

## Phase 3: Port Eval Runner

### Task 7: Port eval_main.cpp to GPU renderer

Replace SDL_Renderer with GPURenderer in visual mode:
- `SDL_CreateRenderer` → `gpu_init()`
- `ImGui_ImplSDLRenderer3_*` → `ImGuiGPU_*`
- `render_sim_frame()` → `gpu_render_frame()`
- `SDL_RenderPresent` → (handled by gpu_render_frame submit)
- `capture_screenshot` → `gpu_capture_screenshot()`
- For MENU/SUMMARY states: just render ImGui (no 3D)
- For RUN/EVAL states: upload grid mesh + instances, render 3D + ImGui

Update per-frame loop:
1. Handle `SDL_EVENT_WINDOW_RESIZED` → call `gpu_resize()` to recreate depth texture
2. Extract mesh from sim → `gpu_upload_grid_mesh()` **only when grid dirty** (track bool, set on fracture/chisel events)
3. Build instance array from sim.entities → `gpu_upload_instances()`
4. Compute VP matrix from OrbitCamera
5. `gpu_render_frame(renderer, vp, light_dir, instance_count)`
6. ImGui rendering via `ImGuiGPU_RenderDrawData()` (within the same render pass or a second pass)

Screenshot capture: use `SDL_DownloadFromGPUTexture` + `SDL_SubmitGPUCommandBufferAndAcquireFence` + `SDL_WaitForGPUFence` for async readback. Not synchronous like old SDL_RenderReadPixels.

**Verify:** `mfd_eval` opens window, shows scenario menu, runs Sledgehammer Strike visually with depth-correct rendering, ImGui panels work, E/R/Esc keys work.

**Files:** `src/eval/eval_main.cpp`

### Task 8: Update CMakeLists.txt

- Add `gpu_renderer.cpp` and `imgui_gpu_backend.cpp` to build
- Remove `imgui_impl_sdlrenderer3.cpp` from imgui target (no longer needed)
- Keep `imgui_impl_sdl3.cpp` (input handling stays)
- Add shader compilation targets
- Ensure compiled shaders copied to output directory alongside executable

**Verify:** Clean build of mfd_eval with GPU renderer.

**Files:** `CMakeLists.txt`

---

## Phase 4: Port Main Game

### Task 9: Port main.cpp to GPU renderer

Same pattern as eval_main.cpp:
- Replace SDL_Renderer setup with gpu_init()
- Replace rendering calls with gpu_render_frame()
- Add ImGui for HUD (replace SDL_RenderFillRect bars with ImGui bars)
- Remove inline rendering functions (they're now in gpu_renderer.cpp)
- Keep: event handling, camera controls, simulation stepping, chisel/strike/carry

**Verify:** `game` executable opens, renders voxel world with depth-correct 3D, interactive tools work.

**Files:** `src/main.cpp`

---

## Phase 5: Cleanup

### Task 10: Remove deprecated rendering code

- Delete `src/render/sim_render.h` (replaced by gpu_renderer)
- Remove `OrbitCamera`, `ScreenPoint`, `project()`, `draw_wireframe_box()`, `draw_filled_triangles()`, `draw_ground_grid()`, `render_sim_frame()`, `capture_screenshot()` from old locations
- Keep `OrbitCamera` (moved to gpu_renderer.h or its own header, with added `view_projection()`)
- Remove any remaining `SDL_Renderer*` references

**Verify:** Build clean with zero references to SDL_Renderer. Grep confirms no `SDL_Render` calls remain in src/.

**Files:** `src/render/sim_render.h` (delete), `src/main.cpp`, `src/eval/eval_main.cpp`

### Task 11: Run full test suite

- Build Release: `cmake -B build/rel -DCMAKE_BUILD_TYPE=Release && cmake --build build/rel`
- Run MFD tests: `mfd_tests` — all 82 must pass
- Run headless eval: `mfd_eval --headless --all` — all scenarios produce valid JSON
- Run visual eval: `mfd_eval` — visual rendering works
- Run main game: `game` — interactive mode works

**Verify:** All automated tests pass. Visual modes functional.

---

## Dependency Graph

```
Task 1 (Mat4) ────────┐
Task 2 (Shaders) ─────┤
Task 3 (Shader build) ┤
                       ├── Task 4 (GPU renderer core) ──┐
Task 5 (ImGui backend) ┘                                │
                                                         ├── Task 7 (Port eval) ── Task 8 (CMake)
Task 6 (AO in mesh) ────────────────────────────────────┘
                                                               │
                                                               ├── Task 9 (Port main game)
                                                               │
                                                               └── Task 10 (Cleanup) → Task 11 (Test)
```

Tasks 1-3 + 5-6 can run in parallel (no dependencies between them).
Task 4 depends on 1-3, 5.
Task 7 depends on 4, 6.

## Critical Path

**Task 1 → Task 2 → Task 3 → Task 4 → Task 7 → Task 8** (GPU pipeline → eval runner)
**Task 9 → Task 10 → Task 11** (main game → cleanup → test)

## Verification Criteria

| Task | Done When |
|------|-----------|
| 1 | VP matrix transforms (0,0,-1) to center of screen |
| 2 | `dxc -spirv` produces .spv for all 6 shaders, zero errors |
| 3 | `cmake --build` auto-compiles shaders, .spv in output dir |
| 4 | `gpu_init()` succeeds, renders colored cube with depth |
| 5 | ImGui demo window renders through GPU backend |
| 6 | AO values vary (corners darker), existing tests pass |
| 7 | `mfd_eval` visual mode works with GPU rendering |
| 8 | Clean build, all targets link |
| 9 | `game` renders voxel world with GPU |
| 10 | `grep -r "SDL_Render" src/` returns nothing |
| 11 | 82 tests pass, headless eval pass, visual eval functional |
