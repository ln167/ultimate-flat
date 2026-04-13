#pragma once
// Deferred Voxel Renderer — G-buffer + lighting pass using SDL3 GPU API.
// Renders smooth Surface-Nets meshes with PBR-ish stone materials.
// Designed for RTS/isometric camera angles.

#include "game_math.h"
#include "mfd/mesh_extract.h"
#include <SDL3/SDL.h>
#include <cstdint>

// ── G-buffer uniform data ──

struct GBufferUniforms {
    Mat4  view_projection;
    Mat4  model;
    float camera_pos[3];
    float _pad0;
};

// ── Lighting uniform data ──

struct LightUniforms {
    float camera_pos[3];
    float _pad0;
    float sun_dir[3];        // direction TO the sun
    float sun_intensity;
    float sun_color[3];
    float _pad1;
    float fill_dir[3];
    float fill_intensity;
    float fill_color[3];
    float _pad2;
    float ambient_color[3];
    float ambient_intensity;
    float sky_color[3];
    float albedo_only;   // 1.0 = output raw albedo (no lighting, no tonemapping)
    Mat4  light_view_projection; // sun's VP matrix for shadow mapping
    float shadow_bias;
    float has_shadow_map;   // 1.0 if shadow map active
    float has_ssao;         // 1.0 if SSAO active
    float swapchain_srgb;   // 1.0 if swapchain does sRGB encode (skip manual gamma)
    float has_hdri;         // 1.0 if HDRI environment map is bound
    float hdri_mip_count;   // number of mip levels in the HDRI texture
    float _pad3[2];
};

// ── Shadow uniform data (shadow depth pass) ──

struct ShadowUniforms {
    Mat4 light_view_projection;
    Mat4 model;
};

// ── SSAO uniform data ──

struct SSAOUniforms {
    Mat4  view_projection;
    float camera_pos[3];
    float _pad0;
    float screen_size[2];   // width, height
    float ssao_radius;
    float ssao_bias;
};

// ── Deferred renderer state ──

struct DeferredRenderer {
    SDL_GPUDevice* device = nullptr;
    SDL_Window*    window = nullptr;

    // Pipelines
    SDL_GPUGraphicsPipeline* pipeline_gbuffer  = nullptr;
    SDL_GPUGraphicsPipeline* pipeline_lighting  = nullptr;
    SDL_GPUGraphicsPipeline* pipeline_shadow    = nullptr;  // shadow depth pass
    SDL_GPUGraphicsPipeline* pipeline_ssao      = nullptr;  // SSAO post-process

    // G-buffer textures (render targets)
    SDL_GPUTexture* gbuf_albedo   = nullptr;  // RT0: RGBA8 (albedo + matID)
    SDL_GPUTexture* gbuf_normal   = nullptr;  // RT1: RGBA16F (normal + roughness)
    SDL_GPUTexture* gbuf_position = nullptr;  // RT2: RGBA16F (worldPos + ao)
    SDL_GPUTexture* depth_tex     = nullptr;  // D32_FLOAT
    int gbuf_width = 0, gbuf_height = 0;

    // Shadow map
    SDL_GPUTexture* shadow_depth_tex = nullptr;  // D32_FLOAT, 2048x2048
    SDL_GPUTexture* shadow_color_tex = nullptr;  // R32_FLOAT, 2048x2048 (depth as color for sampling)
    static constexpr int SHADOW_MAP_SIZE = 2048;

    // SSAO
    SDL_GPUTexture* ssao_tex = nullptr;  // R8_UNORM, screen-resolution

    // PBR rock textures (triplanar)
    SDL_GPUTexture* rock_albedo_tex   = nullptr;
    SDL_GPUTexture* rock_normal_tex   = nullptr;
    SDL_GPUTexture* rock_roughness_tex = nullptr;
    SDL_GPUTexture* rock_ao_tex       = nullptr;

    // PBR metal textures (triplanar)
    SDL_GPUTexture* metal_albedo_tex    = nullptr;
    SDL_GPUTexture* metal_normal_tex    = nullptr;
    SDL_GPUTexture* metal_roughness_tex = nullptr;
    SDL_GPUTexture* metal_ao_tex        = nullptr;
    SDL_GPUTexture* metal_metallic_tex  = nullptr;

    // HDRI environment map
    SDL_GPUTexture* hdri_env_tex = nullptr;   // equirectangular HDR float texture
    uint32_t hdri_mip_count = 0;              // mip level count for roughness-based LOD

    // Samplers
    SDL_GPUSampler* point_sampler    = nullptr;
    SDL_GPUSampler* shadow_sampler   = nullptr;  // linear + clamp for shadow PCF
    SDL_GPUSampler* triplanar_sampler = nullptr;  // linear + repeat for PBR textures
    SDL_GPUSampler* hdri_sampler     = nullptr;   // linear + clamp + trilinear for HDRI mip-based roughness

    // Mesh GPU buffers
    SDL_GPUBuffer* mesh_vb = nullptr;
    SDL_GPUBuffer* mesh_ib = nullptr;
    uint32_t mesh_vertex_count = 0;
    uint32_t mesh_index_count = 0;

    // Readback for screenshots
    SDL_GPUTexture* readback_tex = nullptr;
    SDL_GPUTransferBuffer* readback_xfer = nullptr;

    // Cached last-used uniforms (for screenshot re-render)
    LightUniforms  last_light_uniforms = {};
    ShadowUniforms last_shadow_uniforms = {};
    SSAOUniforms   last_ssao_uniforms = {};

    // Swapchain color space
    bool swapchain_is_srgb = false;  // true if swapchain format is *_SRGB (skip manual gamma)
    SDL_GPUTextureFormat swapchain_format = SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;

    const char* shader_dir = "shaders";
};

// ── Lifecycle ──

bool deferred_init(DeferredRenderer& r, SDL_Window* window, const char* shader_dir = nullptr);
void deferred_shutdown(DeferredRenderer& r);
void deferred_resize(DeferredRenderer& r, int w, int h);

// ── Data upload ──

// Upload a SimpleMesh (from surface nets) to GPU.
// Vertex format: pos(3) + normal(3) + color(3) + ao(1) + matID(1) = 44 bytes
void deferred_upload_mesh(DeferredRenderer& r, const SimpleMesh& mesh);

// ── Rendering ──

// Render one frame: shadow pass + G-buffer pass + SSAO pass + lighting pass, presenting to swapchain.
void deferred_render_frame(DeferredRenderer& r,
                           const GBufferUniforms& gbuf_uniforms,
                           const LightUniforms& light_uniforms);

// ── Screenshot ──

// Capture the last rendered frame to a BMP file.
// Must be called after deferred_render_frame.
// Returns true on success.
bool deferred_capture_screenshot(DeferredRenderer& r, const char* path);
