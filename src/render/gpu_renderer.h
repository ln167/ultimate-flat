#pragma once
// SDL3 GPU Renderer — replaces SDL_Renderer for all 3D/2D rendering.
// Uses SDL_gpu.h (Vulkan/D3D12/Metal backends).
// See: .claude/references/sdl3-gpu-patterns.md

#include "game_math.h"
#include "mfd/mesh_extract.h"
#include "mfd/simulation.h"
#include <SDL3/SDL.h>
#include <cstdint>

// ── Instance data for active fragments ──

struct VoxelInstance {
    float px, py, pz;   // 12B: world position
    float scale;         //  4B: cell_size
    uint32_t color;      //  4B: RGBA8 packed
    uint32_t _pad;       //  4B: alignment
};                       // 24B total

// ── Orbit camera (shared with old code, adds VP matrix) ──

struct OrbitCamera {
    float yaw   = 0.8f;
    float pitch  = 0.5f;
    float dist   = 5.0f;
    Vec3  target = {0, 0, 0};
    float fov_deg = 60.0f;

    void rotate(float dyaw, float dpitch) {
        yaw += dyaw; pitch += dpitch;
        if (pitch >  1.4f) pitch =  1.4f;
        if (pitch < -0.2f) pitch = -0.2f;
    }
    void zoom(float delta) {
        dist += delta;
        if (dist < 1.0f) dist = 1.0f;
        if (dist > 50.0f) dist = 50.0f;
    }
    Vec3 eye() const {
        float cp = std::cos(pitch);
        return { target.x + dist * cp * std::sin(yaw),
                 target.y + dist * std::sin(pitch),
                 target.z + dist * cp * std::cos(yaw) };
    }
    Mat4 view_projection(float aspect) const {
        float fov_rad = fov_deg * 3.14159265f / 180.0f;
        Mat4 view = mat4_look_at(eye(), target, {0, 1, 0});
        Mat4 proj = mat4_perspective(fov_rad, aspect, 0.01f, 100.0f);
        return mat4_mul(proj, view);
    }
};

// ── GPU Renderer state ──

struct GPURenderer {
    SDL_GPUDevice* device = nullptr;
    SDL_Window* window = nullptr;

    // Pipelines
    SDL_GPUGraphicsPipeline* pipeline_instanced = nullptr;
    SDL_GPUGraphicsPipeline* pipeline_static = nullptr;
    SDL_GPUGraphicsPipeline* pipeline_lines = nullptr;

    // Shared cube geometry
    SDL_GPUBuffer* cube_vb = nullptr;
    SDL_GPUBuffer* cube_ib = nullptr;

    // Instance buffer (active fragments)
    SDL_GPUBuffer* instance_buf = nullptr;
    SDL_GPUTransferBuffer* instance_xfer = nullptr;
    uint32_t max_instances = 100000;

    // Grid surface mesh (static, re-uploaded when dirty)
    SDL_GPUBuffer* grid_vb = nullptr;
    SDL_GPUBuffer* grid_ib = nullptr;
    uint32_t grid_vertex_count = 0;
    uint32_t grid_index_count = 0;

    // Debug lines (wireframe boxes)
    SDL_GPUBuffer* lines_vb = nullptr;
    SDL_GPUTransferBuffer* lines_xfer = nullptr;
    uint32_t lines_vertex_count = 0;
    uint32_t max_line_vertices = 24000; // 1000 boxes × 24 verts

    // Depth texture
    SDL_GPUTexture* depth_tex = nullptr;
    int depth_w = 0, depth_h = 0;

    // Shader paths (relative to exe)
    const char* shader_dir = "shaders/compiled";
};

// ── Scene uniforms (pushed per-frame) ──

struct SceneUniforms {
    Mat4 view_projection;
    float light_dir[3];
    float _pad;
};

// ── Lifecycle ──

bool gpu_init(GPURenderer& r, SDL_Window* window, const char* shader_dir = nullptr);
void gpu_shutdown(GPURenderer& r);
void gpu_resize(GPURenderer& r, int w, int h);

// ── Data upload ──

void gpu_upload_grid_mesh(GPURenderer& r, const SimpleMesh& mesh);
// Instance upload now happens via gpu_upload_frame_data (on the frame's command buffer)

// ── Rendering ──

// Begins a frame: acquires command buffer, begins render pass, returns both.
// Call gpu_end_frame() when done.
struct GPUFrame {
    SDL_GPUCommandBuffer* cmd = nullptr;
    SDL_GPURenderPass* pass = nullptr;
    SDL_GPUTexture* swapchain_tex = nullptr;
};

// Frame lifecycle: acquire → upload → begin_pass → draw → end_pass → imgui → submit
GPUFrame gpu_acquire_frame(GPURenderer& r);                   // acquires cmd + swapchain texture
void gpu_upload_frame_data(GPURenderer& r, GPUFrame& frame,   // copy pass for instance + line data
                            const VoxelInstance* instances, uint32_t inst_count);
void gpu_begin_3d_pass(GPURenderer& r, GPUFrame& frame, bool with_depth = true);
void gpu_draw_static_mesh(GPURenderer& r, GPUFrame& frame, const SceneUniforms& uniforms);
void gpu_draw_instances(GPURenderer& r, GPUFrame& frame, const SceneUniforms& uniforms, uint32_t count);
void gpu_end_3d_pass(GPURenderer& r, GPUFrame& frame);
void gpu_submit_frame(GPURenderer& r, GPUFrame& frame);

// ── Utility ──

bool gpu_capture_screenshot(GPURenderer& r, const char* path);

// ── Helper: pack RGBA into uint32 ──

inline uint32_t pack_rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    return r | (g << 8) | (b << 16) | (a << 24);
}
