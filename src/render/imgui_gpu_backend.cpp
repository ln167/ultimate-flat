// ImGui backend for SDL3 GPU API.
// Based on imgui_impl_vulkan.cpp structure but much simpler.

#include "render/imgui_gpu_backend.h"
#include "game_math.h"
#include "log.h"
#include "imgui.h"
#include <cstring>
#include <string>

static SDL_GPUDevice*            g_Device = nullptr;
static SDL_Window*               g_Window = nullptr;
static SDL_GPUGraphicsPipeline*  g_Pipeline = nullptr;
static SDL_GPUTexture*           g_FontTexture = nullptr;
static SDL_GPUSampler*           g_FontSampler = nullptr;
static SDL_GPUBuffer*            g_VertexBuffer = nullptr;
static SDL_GPUBuffer*            g_IndexBuffer = nullptr;
static SDL_GPUTransferBuffer*    g_VertexXfer = nullptr;
static SDL_GPUTransferBuffer*    g_IndexXfer = nullptr;
static uint32_t                  g_VertexBufferSize = 0;
static uint32_t                  g_IndexBufferSize = 0;

// ── Helper: create buffer with named vars (MSVC compat) ──

static SDL_GPUBuffer* imgui_make_buffer(SDL_GPUBufferUsageFlags usage, Uint32 size) {
    SDL_GPUBufferCreateInfo ci = {}; ci.usage = usage; ci.size = size;
    return SDL_CreateGPUBuffer(g_Device, &ci);
}
static SDL_GPUTransferBuffer* imgui_make_xfer(Uint32 size) {
    SDL_GPUTransferBufferCreateInfo ci = {};
    ci.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    ci.size = size;
    return SDL_CreateGPUTransferBuffer(g_Device, &ci);
}

// ── Shader loading ──

static SDL_GPUShader* load_imgui_shader(const char* filename, SDL_GPUShaderStage stage,
                                         int num_ubos, int num_samplers) {
    // Try relative to exe first, then absolute
    size_t size = 0;
    void* code = SDL_LoadFile(filename, &size);
    if (!code) {
        std::string alt = "shaders/compiled/" + std::string(filename);
        code = SDL_LoadFile(alt.c_str(), &size);
    }
    if (!code) {
        LOG_ERROR("imgui_gpu: failed to load shader: {}", filename);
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

    SDL_GPUShader* shader = SDL_CreateGPUShader(g_Device, &info);
    SDL_free(code);
    return shader;
}

// ── Init ──

void ImGuiGPU_Init(SDL_GPUDevice* device, SDL_Window* window) {
    g_Device = device;
    g_Window = window;

    // Load shaders
    SDL_GPUShader* vert = load_imgui_shader("imgui.vert.spv", SDL_GPU_SHADERSTAGE_VERTEX, 1, 0);
    SDL_GPUShader* frag = load_imgui_shader("imgui.frag.spv", SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 1);
    if (!vert || !frag) {
        LOG_ERROR("imgui_gpu: failed to load shaders");
        return;
    }

    // Vertex layout: ImDrawVert = { float2 pos, float2 uv, uint32 col }
    SDL_GPUVertexBufferDescription vb_desc = {};
    vb_desc.slot = 0;
    vb_desc.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
    vb_desc.pitch = sizeof(ImDrawVert);

    SDL_GPUVertexAttribute attribs[3] = {};
    attribs[0].location = 0; attribs[0].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attribs[0].offset = offsetof(ImDrawVert, pos);
    attribs[1].location = 1; attribs[1].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attribs[1].offset = offsetof(ImDrawVert, uv);
    attribs[2].location = 2; attribs[2].format = SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM;
    attribs[2].offset = offsetof(ImDrawVert, col);

    // Pipeline: alpha blend, no depth, no cull
    SDL_GPUColorTargetDescription color_desc = {};
    color_desc.format = SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;
    color_desc.blend_state.enable_blend = true;
    color_desc.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    color_desc.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    color_desc.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    color_desc.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    color_desc.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    color_desc.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    color_desc.blend_state.color_write_mask = 0xF;

    SDL_GPUGraphicsPipelineCreateInfo pi = {};
    pi.vertex_shader = vert;
    pi.fragment_shader = frag;
    pi.vertex_input_state.num_vertex_buffers = 1;
    pi.vertex_input_state.vertex_buffer_descriptions = &vb_desc;
    pi.vertex_input_state.num_vertex_attributes = 3;
    pi.vertex_input_state.vertex_attributes = attribs;
    pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pi.target_info.num_color_targets = 1;
    pi.target_info.color_target_descriptions = &color_desc;
    pi.target_info.has_depth_stencil_target = false;

    g_Pipeline = SDL_CreateGPUGraphicsPipeline(g_Device, &pi);
    SDL_ReleaseGPUShader(g_Device, vert);
    SDL_ReleaseGPUShader(g_Device, frag);

    if (!g_Pipeline) {
        LOG_ERROR("imgui_gpu: failed to create pipeline: {}", SDL_GetError());
        return;
    }

    // Upload font texture
    ImGuiIO& io = ImGui::GetIO();
    unsigned char* pixels;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);

    SDL_GPUTextureCreateInfo tex_info = {};
    tex_info.type = SDL_GPU_TEXTURETYPE_2D;
    tex_info.width = static_cast<Uint32>(width);
    tex_info.height = static_cast<Uint32>(height);
    tex_info.layer_count_or_depth = 1;
    tex_info.num_levels = 1;
    tex_info.sample_count = SDL_GPU_SAMPLECOUNT_1;
    tex_info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    tex_info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;

    g_FontTexture = SDL_CreateGPUTexture(g_Device, &tex_info);

    // Upload pixels
    uint32_t tex_size = static_cast<uint32_t>(width * height * 4);
    SDL_GPUTransferBuffer* tex_xfer = imgui_make_xfer(tex_size);
    void* ptr = SDL_MapGPUTransferBuffer(g_Device, tex_xfer, false);
    std::memcpy(ptr, pixels, tex_size);
    SDL_UnmapGPUTransferBuffer(g_Device, tex_xfer);

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(g_Device);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);

    SDL_GPUTextureTransferInfo src = {};
    src.transfer_buffer = tex_xfer;
    src.offset = 0;

    SDL_GPUTextureRegion dst_region = {};
    dst_region.texture = g_FontTexture;
    dst_region.w = static_cast<Uint32>(width);
    dst_region.h = static_cast<Uint32>(height);
    dst_region.d = 1;

    SDL_UploadToGPUTexture(copy, &src, &dst_region, false);
    SDL_EndGPUCopyPass(copy);
    SDL_SubmitGPUCommandBuffer(cmd);
    SDL_ReleaseGPUTransferBuffer(g_Device, tex_xfer);

    // Create sampler
    SDL_GPUSamplerCreateInfo sampler_info = {};
    sampler_info.min_filter = SDL_GPU_FILTER_LINEAR;
    sampler_info.mag_filter = SDL_GPU_FILTER_LINEAR;
    sampler_info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sampler_info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    g_FontSampler = SDL_CreateGPUSampler(g_Device, &sampler_info);

    io.Fonts->SetTexID(reinterpret_cast<ImTextureID>(g_FontTexture));

    LOG_INFO("imgui_gpu: initialized (font {}x{})", width, height);
}

void ImGuiGPU_Shutdown() {
    if (g_Pipeline) SDL_ReleaseGPUGraphicsPipeline(g_Device, g_Pipeline);
    if (g_FontTexture) SDL_ReleaseGPUTexture(g_Device, g_FontTexture);
    if (g_FontSampler) SDL_ReleaseGPUSampler(g_Device, g_FontSampler);
    if (g_VertexBuffer) SDL_ReleaseGPUBuffer(g_Device, g_VertexBuffer);
    if (g_IndexBuffer) SDL_ReleaseGPUBuffer(g_Device, g_IndexBuffer);
    if (g_VertexXfer) SDL_ReleaseGPUTransferBuffer(g_Device, g_VertexXfer);
    if (g_IndexXfer) SDL_ReleaseGPUTransferBuffer(g_Device, g_IndexXfer);
    g_Pipeline = nullptr; g_FontTexture = nullptr; g_FontSampler = nullptr;
    g_VertexBuffer = nullptr; g_IndexBuffer = nullptr;
    g_VertexXfer = nullptr; g_IndexXfer = nullptr;
    LOG_INFO("imgui_gpu: shutdown");
}

void ImGuiGPU_NewFrame() {
    // Nothing needed — ImGui_ImplSDL3_NewFrame handles input
}

// ── Render ──

void ImGuiGPU_RenderDrawData(ImDrawData* draw_data,
                              SDL_GPUCommandBuffer* cmd,
                              SDL_GPUTexture* render_target) {
    if (!draw_data || draw_data->TotalVtxCount == 0 || !g_Pipeline) return;

    int fb_width = static_cast<int>(draw_data->DisplaySize.x * draw_data->FramebufferScale.x);
    int fb_height = static_cast<int>(draw_data->DisplaySize.y * draw_data->FramebufferScale.y);
    if (fb_width <= 0 || fb_height <= 0) return;

    // Grow buffers if needed
    uint32_t vtx_size = static_cast<uint32_t>(draw_data->TotalVtxCount) * sizeof(ImDrawVert);
    uint32_t idx_size = static_cast<uint32_t>(draw_data->TotalIdxCount) * sizeof(ImDrawIdx);

    if (vtx_size > g_VertexBufferSize) {
        if (g_VertexBuffer) SDL_ReleaseGPUBuffer(g_Device, g_VertexBuffer);
        if (g_VertexXfer) SDL_ReleaseGPUTransferBuffer(g_Device, g_VertexXfer);
        g_VertexBufferSize = vtx_size + 4096; // grow with headroom
        g_VertexBuffer = imgui_make_buffer(SDL_GPU_BUFFERUSAGE_VERTEX, g_VertexBufferSize);
        g_VertexXfer = imgui_make_xfer(g_VertexBufferSize);
    }
    if (idx_size > g_IndexBufferSize) {
        if (g_IndexBuffer) SDL_ReleaseGPUBuffer(g_Device, g_IndexBuffer);
        if (g_IndexXfer) SDL_ReleaseGPUTransferBuffer(g_Device, g_IndexXfer);
        g_IndexBufferSize = idx_size + 4096;
        g_IndexBuffer = imgui_make_buffer(SDL_GPU_BUFFERUSAGE_INDEX, g_IndexBufferSize);
        g_IndexXfer = imgui_make_xfer(g_IndexBufferSize);
    }

    // Upload vertex + index data
    {
        ImDrawVert* vtx_dst = static_cast<ImDrawVert*>(SDL_MapGPUTransferBuffer(g_Device, g_VertexXfer, true));
        ImDrawIdx* idx_dst = static_cast<ImDrawIdx*>(SDL_MapGPUTransferBuffer(g_Device, g_IndexXfer, true));
        for (int n = 0; n < draw_data->CmdListsCount; n++) {
            const ImDrawList* dl = draw_data->CmdLists[n];
            std::memcpy(vtx_dst, dl->VtxBuffer.Data, dl->VtxBuffer.Size * sizeof(ImDrawVert));
            std::memcpy(idx_dst, dl->IdxBuffer.Data, dl->IdxBuffer.Size * sizeof(ImDrawIdx));
            vtx_dst += dl->VtxBuffer.Size;
            idx_dst += dl->IdxBuffer.Size;
        }
        SDL_UnmapGPUTransferBuffer(g_Device, g_VertexXfer);
        SDL_UnmapGPUTransferBuffer(g_Device, g_IndexXfer);
    }

    // Copy to GPU
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    {
        SDL_GPUTransferBufferLocation src = {}; src.transfer_buffer = g_VertexXfer;
        SDL_GPUBufferRegion dst = {}; dst.buffer = g_VertexBuffer; dst.size = vtx_size;
        SDL_UploadToGPUBuffer(copy, &src, &dst, true);
    }
    {
        SDL_GPUTransferBufferLocation src = {}; src.transfer_buffer = g_IndexXfer;
        SDL_GPUBufferRegion dst = {}; dst.buffer = g_IndexBuffer; dst.size = idx_size;
        SDL_UploadToGPUBuffer(copy, &src, &dst, true);
    }
    SDL_EndGPUCopyPass(copy);

    // Begin render pass for ImGui (no depth)
    SDL_GPUColorTargetInfo color_info = {};
    color_info.texture = render_target;
    color_info.load_op = SDL_GPU_LOADOP_LOAD; // preserve 3D content underneath
    color_info.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color_info, 1, nullptr);
    SDL_BindGPUGraphicsPipeline(pass, g_Pipeline);

    // Ortho projection
    float L = draw_data->DisplayPos.x;
    float R = draw_data->DisplayPos.x + draw_data->DisplaySize.x;
    float T = draw_data->DisplayPos.y;
    float B = draw_data->DisplayPos.y + draw_data->DisplaySize.y;
    Mat4 ortho = mat4_ortho(L, R, B, T, -1.0f, 1.0f);
    SDL_PushGPUVertexUniformData(cmd, 0, &ortho, sizeof(ortho));

    // Bind buffers
    SDL_GPUBufferBinding vb_bind = {}; vb_bind.buffer = g_VertexBuffer;
    SDL_BindGPUVertexBuffers(pass, 0, &vb_bind, 1);
    SDL_GPUBufferBinding ib_bind = {}; ib_bind.buffer = g_IndexBuffer;
    SDL_BindGPUIndexBuffer(pass, &ib_bind,
        sizeof(ImDrawIdx) == 2 ? SDL_GPU_INDEXELEMENTSIZE_16BIT : SDL_GPU_INDEXELEMENTSIZE_32BIT);

    // Bind font texture
    SDL_GPUTextureSamplerBinding tex_bind = {};
    tex_bind.texture = g_FontTexture;
    tex_bind.sampler = g_FontSampler;
    SDL_BindGPUFragmentSamplers(pass, 0, &tex_bind, 1);

    // Draw commands
    ImVec2 clip_off = draw_data->DisplayPos;
    ImVec2 clip_scale = draw_data->FramebufferScale;
    int global_vtx_offset = 0;
    int global_idx_offset = 0;

    for (int n = 0; n < draw_data->CmdListsCount; n++) {
        const ImDrawList* dl = draw_data->CmdLists[n];
        for (int cmd_i = 0; cmd_i < dl->CmdBuffer.Size; cmd_i++) {
            const ImDrawCmd& pcmd = dl->CmdBuffer[cmd_i];
            if (pcmd.UserCallback) {
                pcmd.UserCallback(dl, &pcmd);
                continue;
            }

            // Scissor rect
            ImVec2 clip_min = {(pcmd.ClipRect.x - clip_off.x) * clip_scale.x,
                               (pcmd.ClipRect.y - clip_off.y) * clip_scale.y};
            ImVec2 clip_max = {(pcmd.ClipRect.z - clip_off.x) * clip_scale.x,
                               (pcmd.ClipRect.w - clip_off.y) * clip_scale.y};
            if (clip_max.x <= clip_min.x || clip_max.y <= clip_min.y) continue;

            SDL_Rect scissor;
            scissor.x = static_cast<int>(clip_min.x);
            scissor.y = static_cast<int>(clip_min.y);
            scissor.w = static_cast<int>(clip_max.x - clip_min.x);
            scissor.h = static_cast<int>(clip_max.y - clip_min.y);
            SDL_SetGPUScissor(pass, &scissor);

            // Rebind texture if it changed (for image widgets)
            SDL_GPUTexture* tex = reinterpret_cast<SDL_GPUTexture*>(pcmd.GetTexID());
            if (tex != g_FontTexture) {
                tex_bind.texture = tex;
                SDL_BindGPUFragmentSamplers(pass, 0, &tex_bind, 1);
            }

            SDL_DrawGPUIndexedPrimitives(pass,
                pcmd.ElemCount, 1,
                static_cast<Uint32>(pcmd.IdxOffset + global_idx_offset),
                static_cast<Sint32>(pcmd.VtxOffset + global_vtx_offset),
                0);
        }
        global_vtx_offset += dl->VtxBuffer.Size;
        global_idx_offset += dl->IdxBuffer.Size;
    }

    SDL_EndGPURenderPass(pass);
}
