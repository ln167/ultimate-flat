#include "render/deferred_renderer.h"
#include "log.h"
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_HDR
#include "render/stb_image.h"

// ════════════════════════════════════════════════════════════════
// SDL3 GPU helpers (MSVC-compatible, no C compound literals)
// ════════════════════════════════════════════════════════════════

static SDL_GPUBuffer* make_buffer(SDL_GPUDevice* dev, SDL_GPUBufferUsageFlags usage, Uint32 size) {
    SDL_GPUBufferCreateInfo ci = {}; ci.usage = usage; ci.size = size;
    return SDL_CreateGPUBuffer(dev, &ci);
}

static SDL_GPUTransferBuffer* make_xfer(SDL_GPUDevice* dev, SDL_GPUTransferBufferUsage usage, Uint32 size) {
    SDL_GPUTransferBufferCreateInfo ci = {}; ci.usage = usage; ci.size = size;
    return SDL_CreateGPUTransferBuffer(dev, &ci);
}

static void upload_buffer(SDL_GPUDevice* dev, SDL_GPUBuffer* buf,
                           const void* data, uint32_t size) {
    SDL_GPUTransferBuffer* xfer = make_xfer(dev, SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, size);
    void* ptr = SDL_MapGPUTransferBuffer(dev, xfer, false);
    std::memcpy(ptr, data, size);
    SDL_UnmapGPUTransferBuffer(dev, xfer);

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(dev);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTransferBufferLocation src = {}; src.transfer_buffer = xfer;
    SDL_GPUBufferRegion dst = {}; dst.buffer = buf; dst.size = size;
    SDL_UploadToGPUBuffer(copy, &src, &dst, false);
    SDL_EndGPUCopyPass(copy);
    SDL_SubmitGPUCommandBuffer(cmd);
    SDL_ReleaseGPUTransferBuffer(dev, xfer);
}

static SDL_GPUShader* load_shader(SDL_GPUDevice* dev, const char* dir, const char* name,
                                   SDL_GPUShaderStage stage, int num_ubos,
                                   int num_samplers = 0, int num_storage_bufs = 0,
                                   int num_storage_textures = 0) {
    std::string path = std::string(dir) + "/" + name;
    size_t size = 0;
    void* code = SDL_LoadFile(path.c_str(), &size);
    if (!code) {
        LOG_ERROR("deferred: failed to load shader: {}", path);
        return nullptr;
    }

    SDL_GPUShaderCreateInfo info = {};
    info.code = static_cast<const Uint8*>(code);
    info.code_size = size;
    info.entrypoint = "main";
    info.format = SDL_GPU_SHADERFORMAT_SPIRV;
    info.stage = stage;
    info.num_uniform_buffers = static_cast<Uint32>(num_ubos);
    info.num_samplers = static_cast<Uint32>(num_samplers);
    info.num_storage_buffers = static_cast<Uint32>(num_storage_bufs);
    info.num_storage_textures = static_cast<Uint32>(num_storage_textures);

    SDL_GPUShader* shader = SDL_CreateGPUShader(dev, &info);
    SDL_free(code);
    if (!shader) LOG_ERROR("deferred: failed to create shader: {} ({})", name, SDL_GetError());
    return shader;
}

// ════════════════════════════════════════════════════════════════
// Texture loading (JPG via stb_image → SDL_GPUTexture)
// ════════════════════════════════════════════════════════════════

// CPU box-filter downsample: halves width and height.
// src must be RGBA8 (4 bytes per pixel). Returns malloc'd buffer (caller frees).
static unsigned char* box_filter_downsample(const unsigned char* src, int src_w, int src_h,
                                             int* out_w, int* out_h) {
    int dst_w = src_w > 1 ? src_w / 2 : 1;
    int dst_h = src_h > 1 ? src_h / 2 : 1;
    unsigned char* dst = static_cast<unsigned char*>(malloc(dst_w * dst_h * 4));
    for (int y = 0; y < dst_h; y++) {
        for (int x = 0; x < dst_w; x++) {
            int sx = x * 2;
            int sy = y * 2;
            // Average 2x2 block (clamp for odd sizes)
            int sx1 = (sx + 1 < src_w) ? sx + 1 : sx;
            int sy1 = (sy + 1 < src_h) ? sy + 1 : sy;
            for (int c = 0; c < 4; c++) {
                int sum = src[(sy  * src_w + sx ) * 4 + c]
                        + src[(sy  * src_w + sx1) * 4 + c]
                        + src[(sy1 * src_w + sx ) * 4 + c]
                        + src[(sy1 * src_w + sx1) * 4 + c];
                dst[(y * dst_w + x) * 4 + c] = static_cast<unsigned char>((sum + 2) / 4);
            }
        }
    }
    *out_w = dst_w;
    *out_h = dst_h;
    return dst;
}

static SDL_GPUTexture* load_texture_from_file(SDL_GPUDevice* dev, const char* path,
                                               bool srgb = false) {
    int w, h, channels;
    unsigned char* pixels = stbi_load(path, &w, &h, &channels, 4); // force RGBA
    if (!pixels) {
        LOG_ERROR("deferred: failed to load texture: {} ({})", path, stbi_failure_reason());
        return nullptr;
    }

    // Compute mip levels: floor(log2(max(w,h))) + 1
    uint32_t num_levels = static_cast<uint32_t>(std::floor(std::log2(std::fmax(w, h)))) + 1;

    SDL_GPUTextureCreateInfo ci = {};
    ci.type = SDL_GPU_TEXTURETYPE_2D;
    ci.width = static_cast<Uint32>(w);
    ci.height = static_cast<Uint32>(h);
    ci.layer_count_or_depth = 1;
    ci.num_levels = num_levels;
    ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
    ci.format = srgb ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    SDL_GPUTexture* tex = SDL_CreateGPUTexture(dev, &ci);
    if (!tex) {
        LOG_ERROR("deferred: failed to create GPU texture for: {}", path);
        stbi_image_free(pixels);
        return nullptr;
    }

    // Build mip chain on CPU: generate all levels first, then upload all at once
    struct MipLevel {
        unsigned char* data;
        int w, h;
        bool owned; // true = must free
    };
    std::vector<MipLevel> mips(num_levels);
    mips[0] = { pixels, w, h, false }; // level 0 = original (freed via stbi_image_free)

    for (uint32_t i = 1; i < num_levels; i++) {
        int mw, mh;
        mips[i].data = box_filter_downsample(mips[i-1].data, mips[i-1].w, mips[i-1].h, &mw, &mh);
        mips[i].w = mw;
        mips[i].h = mh;
        mips[i].owned = true;
    }

    // Compute total upload size for all mip levels
    uint32_t total_size = 0;
    for (uint32_t i = 0; i < num_levels; i++) {
        total_size += static_cast<uint32_t>(mips[i].w) * static_cast<uint32_t>(mips[i].h) * 4;
    }

    SDL_GPUTransferBuffer* xfer = make_xfer(dev, SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, total_size);
    void* mapped = SDL_MapGPUTransferBuffer(dev, xfer, false);
    // Copy all mip levels into transfer buffer sequentially
    uint32_t offset = 0;
    for (uint32_t i = 0; i < num_levels; i++) {
        uint32_t level_size = static_cast<uint32_t>(mips[i].w) * static_cast<uint32_t>(mips[i].h) * 4;
        std::memcpy(static_cast<char*>(mapped) + offset, mips[i].data, level_size);
        offset += level_size;
    }
    SDL_UnmapGPUTransferBuffer(dev, xfer);

    // Upload each mip level
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(dev);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);

    offset = 0;
    for (uint32_t i = 0; i < num_levels; i++) {
        SDL_GPUTextureTransferInfo src = {};
        src.transfer_buffer = xfer;
        src.offset = offset;
        src.pixels_per_row = static_cast<Uint32>(mips[i].w);
        src.rows_per_layer = static_cast<Uint32>(mips[i].h);
        SDL_GPUTextureRegion dst = {};
        dst.texture = tex;
        dst.mip_level = i;
        dst.w = static_cast<Uint32>(mips[i].w);
        dst.h = static_cast<Uint32>(mips[i].h);
        dst.d = 1;
        SDL_UploadToGPUTexture(copy, &src, &dst, false);
        offset += static_cast<uint32_t>(mips[i].w) * static_cast<uint32_t>(mips[i].h) * 4;
    }

    SDL_EndGPUCopyPass(copy);
    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    SDL_WaitForGPUFences(dev, true, &fence, 1);
    SDL_ReleaseGPUFence(dev, fence);
    SDL_ReleaseGPUTransferBuffer(dev, xfer);

    // Free mip data
    stbi_image_free(pixels);
    for (uint32_t i = 1; i < num_levels; i++) {
        if (mips[i].owned) free(mips[i].data);
    }

    LOG_INFO("deferred: loaded texture {}x{} ({} mips) from {}", w, h, num_levels, path);
    return tex;
}

// ════════════════════════════════════════════════════════════════
// HDR texture loading (Radiance .hdr via stbi_loadf → SDL_GPUTexture)
// ════════════════════════════════════════════════════════════════

// CPU box-filter downsample for float RGBA data (4 floats per pixel).
// Returns malloc'd buffer (caller frees).
static float* box_filter_downsample_f32(const float* src, int src_w, int src_h,
                                         int* out_w, int* out_h) {
    int dst_w = src_w > 1 ? src_w / 2 : 1;
    int dst_h = src_h > 1 ? src_h / 2 : 1;
    float* dst = static_cast<float*>(malloc(dst_w * dst_h * 4 * sizeof(float)));
    for (int y = 0; y < dst_h; y++) {
        for (int x = 0; x < dst_w; x++) {
            int sx = x * 2;
            int sy = y * 2;
            int sx1 = (sx + 1 < src_w) ? sx + 1 : sx;
            int sy1 = (sy + 1 < src_h) ? sy + 1 : sy;
            for (int c = 0; c < 4; c++) {
                float sum = src[(sy  * src_w + sx ) * 4 + c]
                          + src[(sy  * src_w + sx1) * 4 + c]
                          + src[(sy1 * src_w + sx ) * 4 + c]
                          + src[(sy1 * src_w + sx1) * 4 + c];
                dst[(y * dst_w + x) * 4 + c] = sum * 0.25f;
            }
        }
    }
    *out_w = dst_w;
    *out_h = dst_h;
    return dst;
}

// ════════════════════════════════════════════════════════════════
// GGX Importance-Sampled Pre-filtered Environment Map
// ════════════════════════════════════════════════════════════════
// Generates mip levels where each level is the HDRI convolved with a GGX
// lobe at increasing roughness. This produces physically correct specular
// reflections when used with the split-sum IBL approximation.
//
// Reference: Epic Games, "Real Shading in Unreal Engine 4" (Karis, 2013)
//            LearnOpenGL IBL Specular tutorial
// ────────────────────────────────────────────────────────────────

static constexpr float GGX_PI = 3.14159265358979323846f;

// Van der Corput radical inverse (bit reversal)
static float radical_inverse_vdc(uint32_t bits) {
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return static_cast<float>(bits) * 2.3283064365386963e-10f;
}

// Hammersley low-discrepancy sequence point
static void hammersley(uint32_t i, uint32_t N, float& u, float& v) {
    u = static_cast<float>(i) / static_cast<float>(N);
    v = radical_inverse_vdc(i);
}

// GGX importance sampling: given 2D quasi-random point and normal N,
// returns a half-vector distributed according to the GGX NDF.
static Vec3 importance_sample_ggx(float xi1, float xi2, Vec3 N, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float phi = 2.0f * GGX_PI * xi1;
    float cos_theta = std::sqrt((1.0f - xi2) / (1.0f + (a2 - 1.0f) * xi2));
    float sin_theta = std::sqrt(1.0f - cos_theta * cos_theta);

    // Tangent-space half vector
    float hx = std::cos(phi) * sin_theta;
    float hy = std::sin(phi) * sin_theta;
    float hz = cos_theta;

    // Build TBN from N
    Vec3 up = std::abs(N.z) < 0.999f ? Vec3{0, 0, 1} : Vec3{1, 0, 0};
    Vec3 tangent = norm(cross(up, N));
    Vec3 bitangent = cross(N, tangent);

    return norm(Vec3{
        tangent.x * hx + bitangent.x * hy + N.x * hz,
        tangent.y * hx + bitangent.y * hy + N.y * hz,
        tangent.z * hx + bitangent.z * hy + N.z * hz
    });
}

// Bilinear sample from equirectangular float RGBA data.
// dir: world-space direction. Returns RGB in r,g,b.
static void sample_equirect_bilinear(const float* data, int w, int h,
                                      Vec3 dir, float& r, float& g, float& b) {
    float phi = std::atan2(dir.z, dir.x);
    float theta = std::acos(std::max(-1.0f, std::min(1.0f, dir.y)));
    float u = phi / (2.0f * GGX_PI) + 0.5f;
    float v = theta / GGX_PI;

    float fx = u * w - 0.5f;
    float fy = v * h - 0.5f;
    int x0 = static_cast<int>(std::floor(fx));
    int y0 = static_cast<int>(std::floor(fy));
    float sx = fx - x0;
    float sy = fy - y0;

    // Wrap x (longitude), clamp y (latitude)
    auto wrap_x = [w](int x) -> int { return ((x % w) + w) % w; };
    auto clamp_y = [h](int y) -> int { return y < 0 ? 0 : (y >= h ? h - 1 : y); };

    int x1 = wrap_x(x0 + 1);
    int y1 = clamp_y(y0 + 1);
    x0 = wrap_x(x0);
    y0 = clamp_y(y0);

    const float* p00 = data + (y0 * w + x0) * 4;
    const float* p10 = data + (y0 * w + x1) * 4;
    const float* p01 = data + (y1 * w + x0) * 4;
    const float* p11 = data + (y1 * w + x1) * 4;

    r = p00[0]*(1-sx)*(1-sy) + p10[0]*sx*(1-sy) + p01[0]*(1-sx)*sy + p11[0]*sx*sy;
    g = p00[1]*(1-sx)*(1-sy) + p10[1]*sx*(1-sy) + p01[1]*(1-sx)*sy + p11[1]*sx*sy;
    b = p00[2]*(1-sx)*(1-sy) + p10[2]*sx*(1-sy) + p01[2]*(1-sx)*sy + p11[2]*sx*sy;
}

// Generate one GGX pre-filtered mip level.
// Convolves the source HDRI with the GGX NDF at the given roughness.
// Each output pixel: convert UV→direction, importance-sample GGX around it,
// accumulate weighted environment samples.
// Returns malloc'd float RGBA buffer (caller frees).
static float* prefilter_env_mip(const float* src, int src_w, int src_h,
                                 int out_w, int out_h, float roughness,
                                 uint32_t num_samples) {
    float* dst = static_cast<float*>(malloc(out_w * out_h * 4 * sizeof(float)));

    for (int py = 0; py < out_h; py++) {
        for (int px = 0; px < out_w; px++) {
            // Pixel center → equirectangular direction
            float u = (px + 0.5f) / out_w;
            float v = (py + 0.5f) / out_h;
            float phi = (u - 0.5f) * 2.0f * GGX_PI;
            float theta = v * GGX_PI;
            Vec3 N = {
                std::cos(phi) * std::sin(theta),
                std::cos(theta),
                std::sin(phi) * std::sin(theta)
            };
            // For pre-filtered env map: R = V = N (isotropic assumption)

            float r_sum = 0, g_sum = 0, b_sum = 0;
            float total_weight = 0;

            for (uint32_t i = 0; i < num_samples; i++) {
                float xi1, xi2;
                hammersley(i, num_samples, xi1, xi2);
                Vec3 H = importance_sample_ggx(xi1, xi2, N, roughness);
                // L = reflect(-V, H) = 2 * dot(V,H) * H - V, with V = N
                float VdotH = std::max(dot(N, H), 0.0f);
                Vec3 L = H * (2.0f * VdotH) - N;
                float NdotL = dot(N, L);
                if (NdotL > 0.0f) {
                    float sr, sg, sb;
                    sample_equirect_bilinear(src, src_w, src_h, L, sr, sg, sb);
                    r_sum += sr * NdotL;
                    g_sum += sg * NdotL;
                    b_sum += sb * NdotL;
                    total_weight += NdotL;
                }
            }

            float inv_w = (total_weight > 0) ? 1.0f / total_weight : 0;
            float* p = dst + (py * out_w + px) * 4;
            p[0] = r_sum * inv_w;
            p[1] = g_sum * inv_w;
            p[2] = b_sum * inv_w;
            p[3] = 1.0f;
        }
    }
    return dst;
}

// Load an HDR equirectangular image as a float RGBA texture with mips.
// Returns null on failure. Sets out_mip_count if non-null.
static SDL_GPUTexture* load_hdri_texture(SDL_GPUDevice* dev, const char* path,
                                          uint32_t* out_mip_count = nullptr) {
    int w, h, channels;
    float* pixels = stbi_loadf(path, &w, &h, &channels, 4); // force RGBA
    if (!pixels) {
        LOG_ERROR("deferred: failed to load HDRI: {} ({})", path, stbi_failure_reason());
        return nullptr;
    }

    // Compute mip levels
    uint32_t num_levels = static_cast<uint32_t>(std::floor(std::log2(std::fmax(w, h)))) + 1;
    if (out_mip_count) *out_mip_count = num_levels;

    SDL_GPUTextureCreateInfo ci = {};
    ci.type = SDL_GPU_TEXTURETYPE_2D;
    ci.width = static_cast<Uint32>(w);
    ci.height = static_cast<Uint32>(h);
    ci.layer_count_or_depth = 1;
    ci.num_levels = num_levels;
    ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
    ci.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT; // half-float saves VRAM vs R32G32B32A32
    ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    SDL_GPUTexture* tex = SDL_CreateGPUTexture(dev, &ci);
    if (!tex) {
        LOG_ERROR("deferred: failed to create HDRI GPU texture for: {}", path);
        stbi_image_free(pixels);
        return nullptr;
    }

    // Build mip chain using GGX importance-sampled pre-filtering.
    // Each mip level is convolved with GGX NDF at increasing roughness,
    // producing physically correct specular reflections for split-sum IBL.
    // Mip 0 = source (roughness 0, perfect mirror). Mip N-1 = roughness 1.
    struct MipLevelF {
        float* data;
        int w, h;
        bool owned;
    };
    std::vector<MipLevelF> mips(num_levels);
    mips[0] = { pixels, w, h, false };

    for (uint32_t i = 1; i < num_levels; i++) {
        int mw = mips[i-1].w > 1 ? mips[i-1].w / 2 : 1;
        int mh = mips[i-1].h > 1 ? mips[i-1].h / 2 : 1;
        float roughness = static_cast<float>(i) / static_cast<float>(num_levels - 1);
        // Sample count: 512 for quality. Each mip is small so this is fast.
        uint32_t samples = 512;
        mips[i].data = prefilter_env_mip(pixels, w, h, mw, mh, roughness, samples);
        mips[i].w = mw;
        mips[i].h = mh;
        mips[i].owned = true;
    }
    LOG_INFO("deferred: GGX pre-filtered {} HDRI mip levels", num_levels);

    // Convert float32 RGBA -> float16 RGBA for upload.
    // We use a simple float-to-half conversion.
    auto float_to_half = [](float f) -> uint16_t {
        // IEEE 754 float32 to float16 conversion
        uint32_t bits;
        std::memcpy(&bits, &f, 4);
        uint32_t sign = (bits >> 16) & 0x8000;
        int32_t exponent = ((bits >> 23) & 0xFF) - 127;
        uint32_t mantissa = bits & 0x7FFFFF;

        if (exponent > 15) {
            // Overflow: clamp to max half
            return static_cast<uint16_t>(sign | 0x7BFF);
        } else if (exponent < -14) {
            // Underflow: denorm or zero
            if (exponent < -24) return static_cast<uint16_t>(sign);
            mantissa |= 0x800000; // add implicit 1
            int shift = -1 - exponent;
            mantissa >>= shift;
            return static_cast<uint16_t>(sign | (mantissa >> 13));
        } else {
            return static_cast<uint16_t>(sign | ((exponent + 15) << 10) | (mantissa >> 13));
        }
    };

    // Compute total upload size (2 bytes per half-float component, 4 components per pixel)
    uint32_t total_size = 0;
    for (uint32_t i = 0; i < num_levels; i++) {
        total_size += static_cast<uint32_t>(mips[i].w) * static_cast<uint32_t>(mips[i].h) * 4 * sizeof(uint16_t);
    }

    SDL_GPUTransferBuffer* xfer = make_xfer(dev, SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, total_size);
    void* mapped = SDL_MapGPUTransferBuffer(dev, xfer, false);

    uint32_t offset = 0;
    for (uint32_t i = 0; i < num_levels; i++) {
        int mw = mips[i].w;
        int mh = mips[i].h;
        int pixel_count = mw * mh;
        uint16_t* dst = reinterpret_cast<uint16_t*>(static_cast<char*>(mapped) + offset);
        const float* src = mips[i].data;
        for (int p = 0; p < pixel_count * 4; p++) {
            dst[p] = float_to_half(src[p]);
        }
        offset += static_cast<uint32_t>(pixel_count) * 4 * sizeof(uint16_t);
    }
    SDL_UnmapGPUTransferBuffer(dev, xfer);

    // Upload each mip level
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(dev);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);

    offset = 0;
    for (uint32_t i = 0; i < num_levels; i++) {
        SDL_GPUTextureTransferInfo src = {};
        src.transfer_buffer = xfer;
        src.offset = offset;
        src.pixels_per_row = static_cast<Uint32>(mips[i].w);
        src.rows_per_layer = static_cast<Uint32>(mips[i].h);
        SDL_GPUTextureRegion dst = {};
        dst.texture = tex;
        dst.mip_level = i;
        dst.w = static_cast<Uint32>(mips[i].w);
        dst.h = static_cast<Uint32>(mips[i].h);
        dst.d = 1;
        SDL_UploadToGPUTexture(copy, &src, &dst, false);
        offset += static_cast<uint32_t>(mips[i].w) * static_cast<uint32_t>(mips[i].h) * 4 * sizeof(uint16_t);
    }

    SDL_EndGPUCopyPass(copy);
    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    SDL_WaitForGPUFences(dev, true, &fence, 1);
    SDL_ReleaseGPUFence(dev, fence);
    SDL_ReleaseGPUTransferBuffer(dev, xfer);

    // Free mip data
    stbi_image_free(pixels);
    for (uint32_t i = 1; i < num_levels; i++) {
        if (mips[i].owned) free(mips[i].data);
    }

    LOG_INFO("deferred: loaded HDRI {}x{} ({} mips) from {}", w, h, num_levels, path);
    return tex;
}

// ════════════════════════════════════════════════════════════════
// G-buffer texture creation
// ════════════════════════════════════════════════════════════════

static SDL_GPUTexture* create_rt_texture(SDL_GPUDevice* dev, int w, int h,
                                          SDL_GPUTextureFormat format,
                                          SDL_GPUTextureUsageFlags extra_usage = 0) {
    SDL_GPUTextureCreateInfo ci = {};
    ci.type = SDL_GPU_TEXTURETYPE_2D;
    ci.width = static_cast<Uint32>(w);
    ci.height = static_cast<Uint32>(h);
    ci.layer_count_or_depth = 1;
    ci.num_levels = 1;
    ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
    ci.format = format;
    ci.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER | extra_usage;
    return SDL_CreateGPUTexture(dev, &ci);
}

// ════════════════════════════════════════════════════════════════
// Pipeline creation
// ════════════════════════════════════════════════════════════════

static SDL_GPUGraphicsPipeline* create_gbuffer_pipeline(SDL_GPUDevice* dev, const char* shader_dir) {
    SDL_GPUShader* vert = load_shader(dev, shader_dir, "deferred_gbuffer.vert.spv",
                                       SDL_GPU_SHADERSTAGE_VERTEX, 1);
    // Fragment shader: 0 UBOs, 9 samplers (4 rock + 5 metal PBR triplanar)
    SDL_GPUShader* frag = load_shader(dev, shader_dir, "deferred_gbuffer.frag.spv",
                                       SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 9);
    if (!vert || !frag) {
        if (vert) SDL_ReleaseGPUShader(dev, vert);
        if (frag) SDL_ReleaseGPUShader(dev, frag);
        return nullptr;
    }

    // Vertex format: pos(3) + normal(3) + color(3) + ao(1) + matID(1) = 11 floats = 44 bytes
    SDL_GPUVertexBufferDescription vb_desc = {};
    vb_desc.slot = 0;
    vb_desc.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
    vb_desc.pitch = 44;

    SDL_GPUVertexAttribute attribs[5] = {};
    attribs[0].location = 0; attribs[0].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3; attribs[0].offset = 0;  // position
    attribs[1].location = 1; attribs[1].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3; attribs[1].offset = 12; // normal
    attribs[2].location = 2; attribs[2].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3; attribs[2].offset = 24; // color
    attribs[3].location = 3; attribs[3].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT;  attribs[3].offset = 36; // ao
    attribs[4].location = 4; attribs[4].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT;  attribs[4].offset = 40; // matID

    // 3 color targets for G-buffer
    SDL_GPUColorTargetDescription color_descs[3] = {};
    color_descs[0].format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB; // albedo + matID (sRGB preserves dark precision)
    color_descs[1].format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT; // normal + roughness
    color_descs[2].format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT; // position + ao

    SDL_GPUGraphicsPipelineCreateInfo info = {};
    info.vertex_shader = vert;
    info.fragment_shader = frag;
    info.vertex_input_state.num_vertex_buffers = 1;
    info.vertex_input_state.vertex_buffer_descriptions = &vb_desc;
    info.vertex_input_state.num_vertex_attributes = 5;
    info.vertex_input_state.vertex_attributes = attribs;
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_BACK;
    info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    info.depth_stencil_state.enable_depth_test = true;
    info.depth_stencil_state.enable_depth_write = true;
    info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
    info.target_info.num_color_targets = 3;
    info.target_info.color_target_descriptions = color_descs;
    info.target_info.has_depth_stencil_target = true;
    info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;

    SDL_GPUGraphicsPipeline* pipeline = SDL_CreateGPUGraphicsPipeline(dev, &info);
    SDL_ReleaseGPUShader(dev, vert);
    SDL_ReleaseGPUShader(dev, frag);
    if (!pipeline) LOG_ERROR("deferred: failed to create gbuffer pipeline: {}", SDL_GetError());
    return pipeline;
}

static SDL_GPUGraphicsPipeline* create_lighting_pipeline(SDL_GPUDevice* dev, const char* shader_dir,
                                                          SDL_GPUTextureFormat target_format = SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM) {
    // Lighting vertex shader: no vertex input (fullscreen triangle via SV_VertexID)
    SDL_GPUShader* vert = load_shader(dev, shader_dir, "deferred_lighting.vert.spv",
                                       SDL_GPU_SHADERSTAGE_VERTEX, 0);
    // Lighting fragment shader: reads 6 textures (3 G-buffer + shadow map + SSAO + HDRI) + 1 UBO
    // num_samplers = 6 (6 texture+sampler pairs in SDL3 GPU terminology)
    SDL_GPUShader* frag = load_shader(dev, shader_dir, "deferred_lighting.frag.spv",
                                       SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 6, 0, 0);
    if (!vert || !frag) {
        if (vert) SDL_ReleaseGPUShader(dev, vert);
        if (frag) SDL_ReleaseGPUShader(dev, frag);
        return nullptr;
    }

    // No vertex input — fullscreen triangle from SV_VertexID
    SDL_GPUColorTargetDescription color_desc = {};
    color_desc.format = target_format; // match actual swapchain format

    SDL_GPUGraphicsPipelineCreateInfo info = {};
    info.vertex_shader = vert;
    info.fragment_shader = frag;
    info.vertex_input_state.num_vertex_buffers = 0;
    info.vertex_input_state.num_vertex_attributes = 0;
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    info.depth_stencil_state.enable_depth_test = false;
    info.depth_stencil_state.enable_depth_write = false;
    info.target_info.num_color_targets = 1;
    info.target_info.color_target_descriptions = &color_desc;
    info.target_info.has_depth_stencil_target = false;

    SDL_GPUGraphicsPipeline* pipeline = SDL_CreateGPUGraphicsPipeline(dev, &info);
    SDL_ReleaseGPUShader(dev, vert);
    SDL_ReleaseGPUShader(dev, frag);
    if (!pipeline) LOG_ERROR("deferred: failed to create lighting pipeline: {}", SDL_GetError());
    return pipeline;
}

static SDL_GPUGraphicsPipeline* create_shadow_pipeline(SDL_GPUDevice* dev, const char* shader_dir) {
    // Shadow depth pass: renders depth as R32_FLOAT color output for easy sampling
    SDL_GPUShader* vert = load_shader(dev, shader_dir, "shadow_depth.vert.spv",
                                       SDL_GPU_SHADERSTAGE_VERTEX, 1);
    SDL_GPUShader* frag = load_shader(dev, shader_dir, "shadow_depth.frag.spv",
                                       SDL_GPU_SHADERSTAGE_FRAGMENT, 0);
    if (!vert || !frag) {
        if (vert) SDL_ReleaseGPUShader(dev, vert);
        if (frag) SDL_ReleaseGPUShader(dev, frag);
        return nullptr;
    }

    // Same vertex layout as G-buffer (reuse same mesh)
    SDL_GPUVertexBufferDescription vb_desc = {};
    vb_desc.slot = 0;
    vb_desc.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
    vb_desc.pitch = 44;

    SDL_GPUVertexAttribute attribs[5] = {};
    attribs[0].location = 0; attribs[0].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3; attribs[0].offset = 0;
    attribs[1].location = 1; attribs[1].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3; attribs[1].offset = 12;
    attribs[2].location = 2; attribs[2].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3; attribs[2].offset = 24;
    attribs[3].location = 3; attribs[3].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT;  attribs[3].offset = 36;
    attribs[4].location = 4; attribs[4].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT;  attribs[4].offset = 40;

    // Color target: R32_FLOAT for shadow depth values
    SDL_GPUColorTargetDescription color_desc = {};
    color_desc.format = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;

    SDL_GPUGraphicsPipelineCreateInfo info = {};
    info.vertex_shader = vert;
    info.fragment_shader = frag;
    info.vertex_input_state.num_vertex_buffers = 1;
    info.vertex_input_state.vertex_buffer_descriptions = &vb_desc;
    info.vertex_input_state.num_vertex_attributes = 5;
    info.vertex_input_state.vertex_attributes = attribs;
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_BACK;
    info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    info.depth_stencil_state.enable_depth_test = true;
    info.depth_stencil_state.enable_depth_write = true;
    info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
    info.target_info.num_color_targets = 1;
    info.target_info.color_target_descriptions = &color_desc;
    info.target_info.has_depth_stencil_target = true;
    info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;

    SDL_GPUGraphicsPipeline* pipeline = SDL_CreateGPUGraphicsPipeline(dev, &info);
    SDL_ReleaseGPUShader(dev, vert);
    SDL_ReleaseGPUShader(dev, frag);
    if (!pipeline) LOG_ERROR("deferred: failed to create shadow pipeline: {}", SDL_GetError());
    return pipeline;
}

static SDL_GPUGraphicsPipeline* create_ssao_pipeline(SDL_GPUDevice* dev, const char* shader_dir) {
    // SSAO: fullscreen triangle (reuse lighting vert shader) + SSAO frag shader
    SDL_GPUShader* vert = load_shader(dev, shader_dir, "deferred_lighting.vert.spv",
                                       SDL_GPU_SHADERSTAGE_VERTEX, 0);
    // SSAO frag: reads 2 G-buffer textures (normal + position) + 1 UBO
    SDL_GPUShader* frag = load_shader(dev, shader_dir, "ssao.frag.spv",
                                       SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 2, 0, 0);
    if (!vert || !frag) {
        if (vert) SDL_ReleaseGPUShader(dev, vert);
        if (frag) SDL_ReleaseGPUShader(dev, frag);
        return nullptr;
    }

    // Output to R8 UNORM (single channel AO)
    SDL_GPUColorTargetDescription color_desc = {};
    color_desc.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;

    SDL_GPUGraphicsPipelineCreateInfo info = {};
    info.vertex_shader = vert;
    info.fragment_shader = frag;
    info.vertex_input_state.num_vertex_buffers = 0;
    info.vertex_input_state.num_vertex_attributes = 0;
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    info.depth_stencil_state.enable_depth_test = false;
    info.depth_stencil_state.enable_depth_write = false;
    info.target_info.num_color_targets = 1;
    info.target_info.color_target_descriptions = &color_desc;
    info.target_info.has_depth_stencil_target = false;

    SDL_GPUGraphicsPipeline* pipeline = SDL_CreateGPUGraphicsPipeline(dev, &info);
    SDL_ReleaseGPUShader(dev, vert);
    SDL_ReleaseGPUShader(dev, frag);
    if (!pipeline) LOG_ERROR("deferred: failed to create SSAO pipeline: {}", SDL_GetError());
    return pipeline;
}

// ════════════════════════════════════════════════════════════════
// Lifecycle
// ════════════════════════════════════════════════════════════════

bool deferred_init(DeferredRenderer& r, SDL_Window* window, const char* shader_dir) {
    r.window = window;
    if (shader_dir) r.shader_dir = shader_dir;

    r.device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV, true, nullptr);
    if (!r.device) {
        LOG_ERROR("deferred: SDL_CreateGPUDevice failed: {}", SDL_GetError());
        return false;
    }
    if (!SDL_ClaimWindowForGPUDevice(r.device, window)) {
        LOG_ERROR("deferred: SDL_ClaimWindowForGPUDevice failed: {}", SDL_GetError());
        return false;
    }
    LOG_INFO("deferred: device created ({})", SDL_GetGPUDeviceDriver(r.device));

    // Detect swapchain color space for correct gamma handling
    {
        SDL_GPUTextureFormat fmt = SDL_GetGPUSwapchainTextureFormat(r.device, window);
        r.swapchain_format = fmt;
        r.swapchain_is_srgb = (fmt == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB ||
                                fmt == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB);
        LOG_INFO("deferred: swapchain format={}, srgb={}", (int)fmt, r.swapchain_is_srgb);
    }

    // Create pipelines
    r.pipeline_gbuffer = create_gbuffer_pipeline(r.device, r.shader_dir);
    SDL_GPUTextureFormat sc_fmt = SDL_GetGPUSwapchainTextureFormat(r.device, window);
    r.pipeline_lighting = create_lighting_pipeline(r.device, r.shader_dir, sc_fmt);
    if (!r.pipeline_gbuffer || !r.pipeline_lighting) return false;

    // Shadow pipeline (optional — continues without it if shader not found)
    r.pipeline_shadow = create_shadow_pipeline(r.device, r.shader_dir);
    if (r.pipeline_shadow) {
        LOG_INFO("deferred: shadow mapping pipeline created");
    } else {
        LOG_WARN("deferred: shadow pipeline creation failed — shadows disabled");
    }

    // SSAO pipeline (optional)
    r.pipeline_ssao = create_ssao_pipeline(r.device, r.shader_dir);
    if (r.pipeline_ssao) {
        LOG_INFO("deferred: SSAO pipeline created");
    } else {
        LOG_WARN("deferred: SSAO pipeline creation failed — SSAO disabled");
    }

    // Create point sampler for G-buffer reads
    SDL_GPUSamplerCreateInfo sampler_ci = {};
    sampler_ci.min_filter = SDL_GPU_FILTER_NEAREST;
    sampler_ci.mag_filter = SDL_GPU_FILTER_NEAREST;
    sampler_ci.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    sampler_ci.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sampler_ci.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sampler_ci.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    r.point_sampler = SDL_CreateGPUSampler(r.device, &sampler_ci);
    if (!r.point_sampler) {
        LOG_ERROR("deferred: failed to create sampler: {}", SDL_GetError());
        return false;
    }

    // Create linear sampler for shadow map (PCF filtering)
    SDL_GPUSamplerCreateInfo shadow_sampler_ci = {};
    shadow_sampler_ci.min_filter = SDL_GPU_FILTER_LINEAR;
    shadow_sampler_ci.mag_filter = SDL_GPU_FILTER_LINEAR;
    shadow_sampler_ci.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    shadow_sampler_ci.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    shadow_sampler_ci.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    shadow_sampler_ci.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    r.shadow_sampler = SDL_CreateGPUSampler(r.device, &shadow_sampler_ci);

    // Create triplanar sampler for PBR textures (trilinear + repeat)
    SDL_GPUSamplerCreateInfo tri_sampler_ci = {};
    tri_sampler_ci.min_filter = SDL_GPU_FILTER_LINEAR;
    tri_sampler_ci.mag_filter = SDL_GPU_FILTER_LINEAR;
    tri_sampler_ci.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;  // trilinear (smooth mip transitions)
    tri_sampler_ci.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
    tri_sampler_ci.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
    tri_sampler_ci.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
    tri_sampler_ci.min_lod = 0.0f;
    tri_sampler_ci.max_lod = 16.0f;  // allow full mip chain
    r.triplanar_sampler = SDL_CreateGPUSampler(r.device, &tri_sampler_ci);
    if (!r.triplanar_sampler) {
        LOG_ERROR("deferred: failed to create triplanar sampler: {}", SDL_GetError());
        return false;
    }

    // Load PBR rock textures (albedo is sRGB; normal/roughness/AO are linear data)
    r.rock_albedo_tex    = load_texture_from_file(r.device, "assets/textures/rock/dry_riverbed_albedo.jpg", true);
    r.rock_normal_tex    = load_texture_from_file(r.device, "assets/textures/rock/dry_riverbed_normal.jpg");
    r.rock_roughness_tex = load_texture_from_file(r.device, "assets/textures/rock/dry_riverbed_roughness.jpg");
    r.rock_ao_tex        = load_texture_from_file(r.device, "assets/textures/rock/dry_riverbed_ao.jpg");
    if (!r.rock_albedo_tex || !r.rock_normal_tex || !r.rock_roughness_tex || !r.rock_ao_tex) {
        LOG_WARN("deferred: some rock PBR textures failed to load — shader will use fallback");
    }

    // Load PBR metal textures (albedo is sRGB; others are linear data)
    r.metal_albedo_tex    = load_texture_from_file(r.device, "assets/textures/ground/sand_rocks_albedo.jpg", true);
    r.metal_normal_tex    = load_texture_from_file(r.device, "assets/textures/ground/sand_rocks_normal.jpg");
    r.metal_roughness_tex = load_texture_from_file(r.device, "assets/textures/ground/sand_rocks_roughness.jpg");
    r.metal_ao_tex        = load_texture_from_file(r.device, "assets/textures/ground/sand_rocks_ao.jpg");
    r.metal_metallic_tex  = load_texture_from_file(r.device, "assets/textures/ground/sand_rocks_ao.jpg"); // no metallic for ground, reuse AO
    if (!r.metal_albedo_tex || !r.metal_normal_tex || !r.metal_roughness_tex ||
        !r.metal_ao_tex || !r.metal_metallic_tex) {
        LOG_WARN("deferred: some metal PBR textures failed to load — shader will use fallback");
    }

    // Load HDRI environment map (equirectangular, float16, with mips for roughness-based LOD)
    {
        uint32_t mip_count = 0;
        r.hdri_env_tex = load_hdri_texture(r.device, "assets/hdri/outdoor.hdr", &mip_count);
        r.hdri_mip_count = mip_count;
        if (r.hdri_env_tex) {
            LOG_INFO("deferred: HDRI environment map loaded ({} mips)", mip_count);
        } else {
            LOG_WARN("deferred: HDRI not loaded — falling back to analytical sky gradient");
        }
    }

    // Create HDRI sampler (trilinear + clamp for equirectangular sampling)
    {
        SDL_GPUSamplerCreateInfo hdri_ci = {};
        hdri_ci.min_filter = SDL_GPU_FILTER_LINEAR;
        hdri_ci.mag_filter = SDL_GPU_FILTER_LINEAR;
        hdri_ci.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;  // trilinear for smooth roughness LOD
        hdri_ci.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;  // wrap horizontally (phi wraps)
        hdri_ci.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;  // clamp vertically (theta)
        hdri_ci.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        hdri_ci.min_lod = 0.0f;
        hdri_ci.max_lod = 16.0f;  // allow full mip chain
        r.hdri_sampler = SDL_CreateGPUSampler(r.device, &hdri_ci);
        if (!r.hdri_sampler) {
            LOG_ERROR("deferred: failed to create HDRI sampler: {}", SDL_GetError());
        }
    }

    // Create shadow map textures (fixed 2048x2048)
    if (r.pipeline_shadow) {
        // Depth texture for shadow rendering
        SDL_GPUTextureCreateInfo sdepth_ci = {};
        sdepth_ci.type = SDL_GPU_TEXTURETYPE_2D;
        sdepth_ci.width = DeferredRenderer::SHADOW_MAP_SIZE;
        sdepth_ci.height = DeferredRenderer::SHADOW_MAP_SIZE;
        sdepth_ci.layer_count_or_depth = 1;
        sdepth_ci.num_levels = 1;
        sdepth_ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
        sdepth_ci.format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
        sdepth_ci.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
        r.shadow_depth_tex = SDL_CreateGPUTexture(r.device, &sdepth_ci);

        // Color texture (R32F) that we'll copy shadow depth into for sampling
        r.shadow_color_tex = create_rt_texture(r.device,
            DeferredRenderer::SHADOW_MAP_SIZE, DeferredRenderer::SHADOW_MAP_SIZE,
            SDL_GPU_TEXTUREFORMAT_R32_FLOAT);
    }

    // Create G-buffer textures
    int w, h;
    SDL_GetWindowSize(window, &w, &h);
    deferred_resize(r, w, h);

    LOG_INFO("deferred: initialized ({}x{})", w, h);
    return true;
}

void deferred_shutdown(DeferredRenderer& r) {
    if (!r.device) return;
    if (r.pipeline_gbuffer) SDL_ReleaseGPUGraphicsPipeline(r.device, r.pipeline_gbuffer);
    if (r.pipeline_lighting) SDL_ReleaseGPUGraphicsPipeline(r.device, r.pipeline_lighting);
    if (r.pipeline_shadow) SDL_ReleaseGPUGraphicsPipeline(r.device, r.pipeline_shadow);
    if (r.pipeline_ssao) SDL_ReleaseGPUGraphicsPipeline(r.device, r.pipeline_ssao);
    if (r.point_sampler) SDL_ReleaseGPUSampler(r.device, r.point_sampler);
    if (r.shadow_sampler) SDL_ReleaseGPUSampler(r.device, r.shadow_sampler);
    if (r.triplanar_sampler) SDL_ReleaseGPUSampler(r.device, r.triplanar_sampler);
    if (r.hdri_sampler) SDL_ReleaseGPUSampler(r.device, r.hdri_sampler);
    if (r.hdri_env_tex) SDL_ReleaseGPUTexture(r.device, r.hdri_env_tex);
    if (r.rock_albedo_tex) SDL_ReleaseGPUTexture(r.device, r.rock_albedo_tex);
    if (r.rock_normal_tex) SDL_ReleaseGPUTexture(r.device, r.rock_normal_tex);
    if (r.rock_roughness_tex) SDL_ReleaseGPUTexture(r.device, r.rock_roughness_tex);
    if (r.rock_ao_tex) SDL_ReleaseGPUTexture(r.device, r.rock_ao_tex);
    if (r.metal_albedo_tex) SDL_ReleaseGPUTexture(r.device, r.metal_albedo_tex);
    if (r.metal_normal_tex) SDL_ReleaseGPUTexture(r.device, r.metal_normal_tex);
    if (r.metal_roughness_tex) SDL_ReleaseGPUTexture(r.device, r.metal_roughness_tex);
    if (r.metal_ao_tex) SDL_ReleaseGPUTexture(r.device, r.metal_ao_tex);
    if (r.metal_metallic_tex) SDL_ReleaseGPUTexture(r.device, r.metal_metallic_tex);
    if (r.gbuf_albedo) SDL_ReleaseGPUTexture(r.device, r.gbuf_albedo);
    if (r.gbuf_normal) SDL_ReleaseGPUTexture(r.device, r.gbuf_normal);
    if (r.gbuf_position) SDL_ReleaseGPUTexture(r.device, r.gbuf_position);
    if (r.depth_tex) SDL_ReleaseGPUTexture(r.device, r.depth_tex);
    if (r.shadow_depth_tex) SDL_ReleaseGPUTexture(r.device, r.shadow_depth_tex);
    if (r.shadow_color_tex) SDL_ReleaseGPUTexture(r.device, r.shadow_color_tex);
    if (r.ssao_tex) SDL_ReleaseGPUTexture(r.device, r.ssao_tex);
    if (r.mesh_vb) SDL_ReleaseGPUBuffer(r.device, r.mesh_vb);
    if (r.mesh_ib) SDL_ReleaseGPUBuffer(r.device, r.mesh_ib);
    if (r.readback_tex) SDL_ReleaseGPUTexture(r.device, r.readback_tex);
    if (r.readback_xfer) SDL_ReleaseGPUTransferBuffer(r.device, r.readback_xfer);
    SDL_DestroyGPUDevice(r.device);
    r.device = nullptr;
    LOG_INFO("deferred: shutdown");
}

void deferred_resize(DeferredRenderer& r, int w, int h) {
    if (w == r.gbuf_width && h == r.gbuf_height) return;
    if (w <= 0 || h <= 0) return;

    // Release old textures
    if (r.gbuf_albedo) SDL_ReleaseGPUTexture(r.device, r.gbuf_albedo);
    if (r.gbuf_normal) SDL_ReleaseGPUTexture(r.device, r.gbuf_normal);
    if (r.gbuf_position) SDL_ReleaseGPUTexture(r.device, r.gbuf_position);
    if (r.depth_tex) SDL_ReleaseGPUTexture(r.device, r.depth_tex);
    if (r.ssao_tex) SDL_ReleaseGPUTexture(r.device, r.ssao_tex);
    if (r.readback_tex) SDL_ReleaseGPUTexture(r.device, r.readback_tex);
    if (r.readback_xfer) SDL_ReleaseGPUTransferBuffer(r.device, r.readback_xfer);

    r.gbuf_albedo   = create_rt_texture(r.device, w, h, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB);
    r.gbuf_normal   = create_rt_texture(r.device, w, h, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
    r.gbuf_position = create_rt_texture(r.device, w, h, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);

    // SSAO texture (screen resolution)
    if (r.pipeline_ssao) {
        r.ssao_tex = create_rt_texture(r.device, w, h, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);
    }

    // Depth texture
    SDL_GPUTextureCreateInfo depth_ci = {};
    depth_ci.type = SDL_GPU_TEXTURETYPE_2D;
    depth_ci.width = static_cast<Uint32>(w);
    depth_ci.height = static_cast<Uint32>(h);
    depth_ci.layer_count_or_depth = 1;
    depth_ci.num_levels = 1;
    depth_ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
    depth_ci.format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
    depth_ci.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    r.depth_tex = SDL_CreateGPUTexture(r.device, &depth_ci);

    // Readback texture for screenshots (RGBA8 + download usage)
    SDL_GPUTextureCreateInfo rb_ci = {};
    rb_ci.type = SDL_GPU_TEXTURETYPE_2D;
    rb_ci.width = static_cast<Uint32>(w);
    rb_ci.height = static_cast<Uint32>(h);
    rb_ci.layer_count_or_depth = 1;
    rb_ci.num_levels = 1;
    rb_ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
    rb_ci.format = r.swapchain_format;
    rb_ci.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    r.readback_tex = SDL_CreateGPUTexture(r.device, &rb_ci);

    // Readback transfer buffer
    uint32_t rb_size = static_cast<uint32_t>(w) * static_cast<uint32_t>(h) * 4;
    r.readback_xfer = make_xfer(r.device, SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, rb_size);

    r.gbuf_width = w;
    r.gbuf_height = h;
    LOG_INFO("deferred: resized G-buffer to {}x{}", w, h);
}

// ════════════════════════════════════════════════════════════════
// Data upload
// ════════════════════════════════════════════════════════════════

void deferred_upload_mesh(DeferredRenderer& r, const SimpleMesh& mesh) {
    if (mesh.index_count == 0) { r.mesh_index_count = 0; return; }

    uint32_t vert_count = mesh.vertex_count;
    // Vertex format: pos(3) + normal(3) + color(3) + ao(1) + matID(1) = 11 floats = 44 bytes
    uint32_t vb_size = vert_count * 44;
    uint32_t ib_size = mesh.index_count * sizeof(uint32_t);

    // Recreate if needed
    if (r.mesh_vertex_count < vert_count || !r.mesh_vb) {
        if (r.mesh_vb) SDL_ReleaseGPUBuffer(r.device, r.mesh_vb);
        r.mesh_vb = make_buffer(r.device, SDL_GPU_BUFFERUSAGE_VERTEX, vb_size);
    }
    if (r.mesh_index_count < mesh.index_count || !r.mesh_ib) {
        if (r.mesh_ib) SDL_ReleaseGPUBuffer(r.device, r.mesh_ib);
        r.mesh_ib = make_buffer(r.device, SDL_GPU_BUFFERUSAGE_INDEX, ib_size);
    }
    r.mesh_vertex_count = vert_count;
    r.mesh_index_count = mesh.index_count;

    // Build interleaved vertex data
    std::vector<float> vdata(vert_count * 11);
    for (uint32_t i = 0; i < vert_count; i++) {
        vdata[i*11 + 0] = mesh.positions[i*3 + 0];
        vdata[i*11 + 1] = mesh.positions[i*3 + 1];
        vdata[i*11 + 2] = mesh.positions[i*3 + 2];
        vdata[i*11 + 3] = mesh.normals[i*3 + 0];
        vdata[i*11 + 4] = mesh.normals[i*3 + 1];
        vdata[i*11 + 5] = mesh.normals[i*3 + 2];
        vdata[i*11 + 6] = mesh.colors[i*3 + 0] / 255.0f;
        vdata[i*11 + 7] = mesh.colors[i*3 + 1] / 255.0f;
        vdata[i*11 + 8] = mesh.colors[i*3 + 2] / 255.0f;
        vdata[i*11 + 9] = (i < mesh.ao.size()) ? mesh.ao[i] : 1.0f;
        vdata[i*11 + 10] = (i < mesh.material_ids.size()) ? mesh.material_ids[i] : 1.0f;
    }

    upload_buffer(r.device, r.mesh_vb, vdata.data(), vb_size);
    upload_buffer(r.device, r.mesh_ib, mesh.indices.data(), ib_size);
}

// ════════════════════════════════════════════════════════════════
// Rendering
// ════════════════════════════════════════════════════════════════

// Helper: render the lighting pass to a given color target texture
static void render_lighting_pass(DeferredRenderer& r, SDL_GPUCommandBuffer* cmd,
                                  SDL_GPUTexture* target, const LightUniforms& light_uniforms) {
    SDL_GPUColorTargetInfo color_info = {};
    color_info.texture = target;
    color_info.load_op = SDL_GPU_LOADOP_CLEAR;
    color_info.store_op = SDL_GPU_STOREOP_STORE;
    color_info.clear_color = {0.02f, 0.02f, 0.03f, 1.0f};

    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color_info, 1, nullptr);
    if (pass) {
        SDL_BindGPUGraphicsPipeline(pass, r.pipeline_lighting);

        // Bind all 6 textures: 3 G-buffer + shadow map + SSAO + HDRI
        SDL_GPUTextureSamplerBinding tex_bindings[6] = {};
        tex_bindings[0].texture = r.gbuf_albedo;
        tex_bindings[0].sampler = r.point_sampler;
        tex_bindings[1].texture = r.gbuf_normal;
        tex_bindings[1].sampler = r.point_sampler;
        tex_bindings[2].texture = r.gbuf_position;
        tex_bindings[2].sampler = r.point_sampler;
        // Shadow map (use shadow_color_tex if available, fall back to albedo as dummy)
        tex_bindings[3].texture = r.shadow_color_tex ? r.shadow_color_tex : r.gbuf_albedo;
        tex_bindings[3].sampler = r.shadow_sampler ? r.shadow_sampler : r.point_sampler;
        // SSAO (use ssao_tex if available, fall back to albedo as dummy)
        tex_bindings[4].texture = r.ssao_tex ? r.ssao_tex : r.gbuf_albedo;
        tex_bindings[4].sampler = r.point_sampler;
        // HDRI environment map (use hdri_env_tex if available, fall back to albedo as dummy)
        tex_bindings[5].texture = r.hdri_env_tex ? r.hdri_env_tex : r.gbuf_albedo;
        tex_bindings[5].sampler = r.hdri_sampler ? r.hdri_sampler : r.point_sampler;
        SDL_BindGPUFragmentSamplers(pass, 0, tex_bindings, 6);

        SDL_PushGPUFragmentUniformData(cmd, 0, &light_uniforms, sizeof(light_uniforms));

        // Draw fullscreen triangle (3 vertices, no vertex buffer)
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);

        SDL_EndGPURenderPass(pass);
    }
}

void deferred_render_frame(DeferredRenderer& r,
                           const GBufferUniforms& gbuf_uniforms,
                           const LightUniforms& light_uniforms) {
    // Compute shadow VP matrix: orthographic projection from sun direction
    // covering the scene bounds (boulder is ~1m centered at 0.48,0.48,0.48)
    LightUniforms lu = light_uniforms;
    ShadowUniforms su = {};
    SSAOUniforms ssao_u = {};

    bool do_shadow = (r.pipeline_shadow != nullptr && r.shadow_depth_tex != nullptr && r.shadow_color_tex != nullptr);
    bool do_ssao = (r.pipeline_ssao != nullptr && r.ssao_tex != nullptr);

    if (do_shadow) {
        // Sun direction (from surface TO sun)
        Vec3 sun_dir = {lu.sun_dir[0], lu.sun_dir[1], lu.sun_dir[2]};
        // Light position: center + offset along sun direction
        Vec3 center = {0.48f, 0.48f, 0.48f};
        Vec3 light_pos = center + sun_dir * 5.0f;
        Mat4 light_view = mat4_look_at(light_pos, center, {0, 1, 0});
        // Orthographic projection covering boulder + ground plane
        float ortho_size = 3.5f;
        Mat4 light_proj = mat4_ortho(-ortho_size, ortho_size, -ortho_size, ortho_size, 0.1f, 12.0f);
        Mat4 light_vp = mat4_mul(light_proj, light_view);

        su.light_view_projection = light_vp;
        su.model = gbuf_uniforms.model;

        lu.light_view_projection = light_vp;
        lu.shadow_bias = 0.005f;
        lu.has_shadow_map = 1.0f;
    } else {
        lu.light_view_projection = mat4_identity();
        lu.shadow_bias = 0.005f;
        lu.has_shadow_map = 0.0f;
    }

    lu.has_ssao = do_ssao ? 1.0f : 0.0f;
    lu.swapchain_srgb = r.swapchain_is_srgb ? 1.0f : 0.0f;
    lu.has_hdri = (r.hdri_env_tex != nullptr) ? 1.0f : 0.0f;
    lu.hdri_mip_count = static_cast<float>(r.hdri_mip_count);

    r.last_light_uniforms = lu;
    r.last_shadow_uniforms = su;

    if (do_ssao) {
        ssao_u.view_projection = gbuf_uniforms.view_projection;
        ssao_u.camera_pos[0] = gbuf_uniforms.camera_pos[0];
        ssao_u.camera_pos[1] = gbuf_uniforms.camera_pos[1];
        ssao_u.camera_pos[2] = gbuf_uniforms.camera_pos[2];
        ssao_u.screen_size[0] = static_cast<float>(r.gbuf_width);
        ssao_u.screen_size[1] = static_cast<float>(r.gbuf_height);
        ssao_u.ssao_radius = 0.06f;  // world-space radius
        ssao_u.ssao_bias = 0.002f;
        r.last_ssao_uniforms = ssao_u;
    }

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(r.device);
    if (!cmd) return;

    // Acquire swapchain texture
    Uint32 sw = 0, sh = 0;
    SDL_GPUTexture* sc_tex = nullptr;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, r.window, &sc_tex, &sw, &sh) || !sc_tex) {
        SDL_CancelGPUCommandBuffer(cmd);
        return;
    }
    deferred_resize(r, static_cast<int>(sw), static_cast<int>(sh));

    // ── Pass 1: Shadow depth (sun perspective) ──
    if (do_shadow && r.mesh_index_count > 0) {
        // Render depth as R32_FLOAT color + use D32_FLOAT for depth testing
        SDL_GPUColorTargetInfo shadow_color = {};
        shadow_color.texture = r.shadow_color_tex;
        shadow_color.load_op = SDL_GPU_LOADOP_CLEAR;
        shadow_color.store_op = SDL_GPU_STOREOP_STORE;
        shadow_color.clear_color = {1.0f, 0.0f, 0.0f, 1.0f}; // max depth = 1.0

        SDL_GPUDepthStencilTargetInfo depth_info = {};
        depth_info.texture = r.shadow_depth_tex;
        depth_info.load_op = SDL_GPU_LOADOP_CLEAR;
        depth_info.store_op = SDL_GPU_STOREOP_DONT_CARE;
        depth_info.clear_depth = 1.0f;
        depth_info.cycle = false;

        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &shadow_color, 1, &depth_info);
        if (pass) {
            SDL_BindGPUGraphicsPipeline(pass, r.pipeline_shadow);
            SDL_GPUBufferBinding vb_bind = {}; vb_bind.buffer = r.mesh_vb;
            SDL_BindGPUVertexBuffers(pass, 0, &vb_bind, 1);
            SDL_GPUBufferBinding ib_bind = {}; ib_bind.buffer = r.mesh_ib;
            SDL_BindGPUIndexBuffer(pass, &ib_bind, SDL_GPU_INDEXELEMENTSIZE_32BIT);

            SDL_GPUViewport vp = {};
            vp.x = 0; vp.y = 0;
            vp.w = static_cast<float>(DeferredRenderer::SHADOW_MAP_SIZE);
            vp.h = static_cast<float>(DeferredRenderer::SHADOW_MAP_SIZE);
            vp.min_depth = 0.0f; vp.max_depth = 1.0f;
            SDL_SetGPUViewport(pass, &vp);

            SDL_PushGPUVertexUniformData(cmd, 0, &su, sizeof(su));
            SDL_DrawGPUIndexedPrimitives(pass, r.mesh_index_count, 1, 0, 0, 0);
            SDL_EndGPURenderPass(pass);
        }
    }

    // ── Pass 2: G-buffer (camera perspective) ──
    {
        SDL_GPUColorTargetInfo color_targets[3] = {};

        color_targets[0].texture = r.gbuf_albedo;
        color_targets[0].load_op = SDL_GPU_LOADOP_CLEAR;
        color_targets[0].store_op = SDL_GPU_STOREOP_STORE;
        color_targets[0].clear_color = {0.0f, 0.0f, 0.0f, 0.0f};

        color_targets[1].texture = r.gbuf_normal;
        color_targets[1].load_op = SDL_GPU_LOADOP_CLEAR;
        color_targets[1].store_op = SDL_GPU_STOREOP_STORE;
        color_targets[1].clear_color = {0.5f, 0.5f, 0.5f, 0.0f}; // encoded zero normal

        color_targets[2].texture = r.gbuf_position;
        color_targets[2].load_op = SDL_GPU_LOADOP_CLEAR;
        color_targets[2].store_op = SDL_GPU_STOREOP_STORE;
        color_targets[2].clear_color = {0.0f, 0.0f, 0.0f, 0.0f};

        SDL_GPUDepthStencilTargetInfo depth_info = {};
        depth_info.texture = r.depth_tex;
        depth_info.load_op = SDL_GPU_LOADOP_CLEAR;
        depth_info.store_op = SDL_GPU_STOREOP_DONT_CARE;
        depth_info.clear_depth = 1.0f;
        depth_info.cycle = false;

        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, color_targets, 3, &depth_info);
        if (pass && r.mesh_index_count > 0) {
            SDL_BindGPUGraphicsPipeline(pass, r.pipeline_gbuffer);
            SDL_GPUBufferBinding vb_bind = {}; vb_bind.buffer = r.mesh_vb;
            SDL_BindGPUVertexBuffers(pass, 0, &vb_bind, 1);
            SDL_GPUBufferBinding ib_bind = {}; ib_bind.buffer = r.mesh_ib;
            SDL_BindGPUIndexBuffer(pass, &ib_bind, SDL_GPU_INDEXELEMENTSIZE_32BIT);

            // Bind PBR textures for triplanar sampling
            // Slots 0-3: rock (albedo, normal, roughness, AO)
            // Slots 4-8: metal (albedo, normal, roughness, AO, metallic)
            SDL_GPUTextureSamplerBinding pbr_bindings[9] = {};
            pbr_bindings[0].texture = r.rock_albedo_tex;
            pbr_bindings[0].sampler = r.triplanar_sampler;
            pbr_bindings[1].texture = r.rock_normal_tex;
            pbr_bindings[1].sampler = r.triplanar_sampler;
            pbr_bindings[2].texture = r.rock_roughness_tex;
            pbr_bindings[2].sampler = r.triplanar_sampler;
            pbr_bindings[3].texture = r.rock_ao_tex;
            pbr_bindings[3].sampler = r.triplanar_sampler;
            pbr_bindings[4].texture = r.metal_albedo_tex;
            pbr_bindings[4].sampler = r.triplanar_sampler;
            pbr_bindings[5].texture = r.metal_normal_tex;
            pbr_bindings[5].sampler = r.triplanar_sampler;
            pbr_bindings[6].texture = r.metal_roughness_tex;
            pbr_bindings[6].sampler = r.triplanar_sampler;
            pbr_bindings[7].texture = r.metal_ao_tex;
            pbr_bindings[7].sampler = r.triplanar_sampler;
            pbr_bindings[8].texture = r.metal_metallic_tex;
            pbr_bindings[8].sampler = r.triplanar_sampler;
            SDL_BindGPUFragmentSamplers(pass, 0, pbr_bindings, 9);

            SDL_PushGPUVertexUniformData(cmd, 0, &gbuf_uniforms, sizeof(gbuf_uniforms));
            SDL_DrawGPUIndexedPrimitives(pass, r.mesh_index_count, 1, 0, 0, 0);
        }
        if (pass) SDL_EndGPURenderPass(pass);
    }

    // ── Pass 3: SSAO (reads G-buffer position+normal, writes occlusion) ──
    if (do_ssao) {
        // Update screen size in case of resize
        ssao_u.screen_size[0] = static_cast<float>(r.gbuf_width);
        ssao_u.screen_size[1] = static_cast<float>(r.gbuf_height);

        SDL_GPUColorTargetInfo color_info = {};
        color_info.texture = r.ssao_tex;
        color_info.load_op = SDL_GPU_LOADOP_CLEAR;
        color_info.store_op = SDL_GPU_STOREOP_STORE;
        color_info.clear_color = {1.0f, 1.0f, 1.0f, 1.0f}; // default: fully lit

        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color_info, 1, nullptr);
        if (pass) {
            SDL_BindGPUGraphicsPipeline(pass, r.pipeline_ssao);

            // Bind G-buffer normal + position as fragment samplers
            SDL_GPUTextureSamplerBinding tex_bindings[2] = {};
            tex_bindings[0].texture = r.gbuf_normal;
            tex_bindings[0].sampler = r.point_sampler;
            tex_bindings[1].texture = r.gbuf_position;
            tex_bindings[1].sampler = r.point_sampler;
            SDL_BindGPUFragmentSamplers(pass, 0, tex_bindings, 2);

            SDL_PushGPUFragmentUniformData(cmd, 0, &ssao_u, sizeof(ssao_u));

            SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
            SDL_EndGPURenderPass(pass);
        }
    }

    // ── Pass 4: Lighting (fullscreen triangle → swapchain) ──
    render_lighting_pass(r, cmd, sc_tex, lu);

    SDL_SubmitGPUCommandBuffer(cmd);
}

// ════════════════════════════════════════════════════════════════
// Screenshot
// ════════════════════════════════════════════════════════════════

bool deferred_capture_screenshot(DeferredRenderer& r, const char* path) {
    if (!r.device || r.gbuf_width <= 0 || r.gbuf_height <= 0) return false;

    int w = r.gbuf_width;
    int h = r.gbuf_height;

    // We need to render one more frame but blit to readback_tex, then download.
    // Instead, use SDL_GPUFence + download from swapchain via readback texture.
    // SDL3 approach: blit from a rendered texture → download.

    // Since we can't directly readback the swapchain, we'll do a separate render
    // to the readback texture, then download it.
    // Actually: let's render the lighting pass to readback_tex instead, then download.

    // Simpler approach: use SDL surface screenshot for now.
    // SDL3 GPU doesn't have a trivial swapchain readback.
    // We'll render an extra frame targeting readback_tex.

    // For BMP output: render to readback_tex, then download
    // Actually we need to use a technique that works: render frame, copy, download.

    // Use SDL3's built-in: DownloadFromGPUTexture with fence
    // We'll do a blit from albedo (just for proof), or better,
    // we re-render lighting to readback_tex.

    LOG_INFO("deferred: capturing screenshot to {}", path);

    // Create a transfer buffer for download
    uint32_t pixel_size = static_cast<uint32_t>(w) * static_cast<uint32_t>(h) * 4;

    // Reallocate readback transfer buffer
    if (r.readback_xfer) SDL_ReleaseGPUTransferBuffer(r.device, r.readback_xfer);
    r.readback_xfer = make_xfer(r.device, SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, pixel_size);
    if (!r.readback_xfer) {
        LOG_ERROR("deferred: failed to create readback transfer buffer");
        return false;
    }

    // Render the lighting pass to readback_tex (separate command buffer)
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(r.device);
    if (!cmd) return false;

    // Render lighting pass to readback_tex using the shared helper
    render_lighting_pass(r, cmd, r.readback_tex, r.last_light_uniforms);

    // Copy from readback_tex to transfer buffer
    {
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTextureRegion src_region = {};
        src_region.texture = r.readback_tex;
        src_region.w = static_cast<Uint32>(w);
        src_region.h = static_cast<Uint32>(h);
        src_region.d = 1;

        SDL_GPUTextureTransferInfo dst_info = {};
        dst_info.transfer_buffer = r.readback_xfer;
        dst_info.offset = 0;
        dst_info.pixels_per_row = static_cast<Uint32>(w);
        dst_info.rows_per_layer = static_cast<Uint32>(h);

        SDL_DownloadFromGPUTexture(copy, &src_region, &dst_info);
        SDL_EndGPUCopyPass(copy);
    }

    // Submit and wait with fence
    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    SDL_WaitForGPUFences(r.device, true, &fence, 1);
    SDL_ReleaseGPUFence(r.device, fence);

    // Map the transfer buffer and create SDL_Surface
    void* pixels = SDL_MapGPUTransferBuffer(r.device, r.readback_xfer, false);
    if (!pixels) {
        LOG_ERROR("deferred: failed to map readback buffer");
        return false;
    }

    // GPU format B8G8R8A8_UNORM = bytes [B,G,R,A] in memory.
    // SDL_PIXELFORMAT_ARGB8888 = packed ARGB MSB→LSB = little-endian bytes [B,G,R,A].
    SDL_Surface* surface = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_ARGB8888,
                                                  pixels, w * 4);
    bool ok = false;
    if (surface) {
        ok = SDL_SaveBMP(surface, path);
        SDL_DestroySurface(surface);
    }

    SDL_UnmapGPUTransferBuffer(r.device, r.readback_xfer);

    if (ok) LOG_INFO("deferred: screenshot saved to {}", path);
    else LOG_ERROR("deferred: failed to save screenshot: {}", SDL_GetError());
    return ok;
}
