#include "render/gpu_renderer.h"
#include "log.h"
#include <cstring>
#include <string>
#include <vector>

// ════════════════════════════════════════════════════════════════
// SDL3 GPU C++ helpers (avoids C compound literal issues on MSVC)
// ════════════════════════════════════════════════════════════════

static SDL_GPUBuffer* make_buffer(SDL_GPUDevice* dev, SDL_GPUBufferUsageFlags usage, Uint32 size) {
    SDL_GPUBufferCreateInfo ci = {}; ci.usage = usage; ci.size = size;
    return SDL_CreateGPUBuffer(dev, &ci);
}
static SDL_GPUTransferBuffer* make_xfer(SDL_GPUDevice* dev, SDL_GPUTransferBufferUsage usage, Uint32 size) {
    SDL_GPUTransferBufferCreateInfo ci = {}; ci.usage = usage; ci.size = size;
    return SDL_CreateGPUTransferBuffer(dev, &ci);
}

// ════════════════════════════════════════════════════════════════
// Helpers
// ════════════════════════════════════════════════════════════════

static SDL_GPUShader* load_shader(SDL_GPUDevice* dev, const char* dir, const char* name,
                                   SDL_GPUShaderStage stage, int num_ubos,
                                   int num_samplers = 0, int num_storage_bufs = 0) {
    std::string path = std::string(dir) + "/" + name;
    size_t size = 0;
    void* code = SDL_LoadFile(path.c_str(), &size);
    if (!code) {
        LOG_ERROR("gpu: failed to load shader: {}", path);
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

    SDL_GPUShader* shader = SDL_CreateGPUShader(dev, &info);
    SDL_free(code);
    if (!shader) LOG_ERROR("gpu: failed to create shader: {} ({})", name, SDL_GetError());
    return shader;
}

// Unit cube: 24 vertices (4 per face × 6 faces), 36 indices
struct CubeVertex { float px, py, pz, nx, ny, nz; };

static void build_unit_cube(std::vector<CubeVertex>& verts, std::vector<uint16_t>& indices) {
    // Face normals and tangent axes
    struct FaceDef { float nx, ny, nz; float ux, uy, uz; float vx, vy, vz; float ox, oy, oz; };
    FaceDef faces[6] = {
        { 1, 0, 0,  0, 1, 0,  0, 0, 1,  0.5f, 0, 0},  // +X
        {-1, 0, 0,  0, 1, 0,  0, 0,-1, -0.5f, 0, 0},  // -X
        { 0, 1, 0,  1, 0, 0,  0, 0, 1,  0, 0.5f, 0},  // +Y
        { 0,-1, 0,  1, 0, 0,  0, 0,-1,  0,-0.5f, 0},  // -Y
        { 0, 0, 1,  1, 0, 0,  0, 1, 0,  0, 0, 0.5f},  // +Z
        { 0, 0,-1, -1, 0, 0,  0, 1, 0,  0, 0,-0.5f},  // -Z
    };
    verts.clear(); indices.clear();
    for (int f = 0; f < 6; f++) {
        auto& fd = faces[f];
        uint16_t base = static_cast<uint16_t>(verts.size());
        // 4 corners: (-u-v, +u-v, +u+v, -u+v) offset by face origin
        float du[4] = {-0.5f, 0.5f, 0.5f, -0.5f};
        float dv[4] = {-0.5f, -0.5f, 0.5f, 0.5f};
        for (int i = 0; i < 4; i++) {
            CubeVertex v;
            v.px = fd.ox + fd.ux * du[i] + fd.vx * dv[i];
            v.py = fd.oy + fd.uy * du[i] + fd.vy * dv[i];
            v.pz = fd.oz + fd.uz * du[i] + fd.vz * dv[i];
            v.nx = fd.nx; v.ny = fd.ny; v.nz = fd.nz;
            verts.push_back(v);
        }
        // Two triangles per face
        indices.push_back(base + 0); indices.push_back(base + 1); indices.push_back(base + 2);
        indices.push_back(base + 0); indices.push_back(base + 2); indices.push_back(base + 3);
    }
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

// ════════════════════════════════════════════════════════════════
// Pipeline creation
// ════════════════════════════════════════════════════════════════

static SDL_GPUGraphicsPipeline* create_instanced_pipeline(SDL_GPUDevice* dev, const char* shader_dir) {
    SDL_GPUShader* vert = load_shader(dev, shader_dir, "voxel_instanced.vert.spv",
                                       SDL_GPU_SHADERSTAGE_VERTEX, 1);
    SDL_GPUShader* frag = load_shader(dev, shader_dir, "voxel_instanced.frag.spv",
                                       SDL_GPU_SHADERSTAGE_FRAGMENT, 0);
    if (!vert || !frag) {
        if (vert) SDL_ReleaseGPUShader(dev, vert);
        if (frag) SDL_ReleaseGPUShader(dev, frag);
        return nullptr;
    }

    // Slot 0: per-vertex cube geometry
    // Slot 1: per-instance fragment data
    SDL_GPUVertexBufferDescription vb_descs[2] = {};
    vb_descs[0].slot = 0;
    vb_descs[0].input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
    vb_descs[0].pitch = sizeof(CubeVertex);
    vb_descs[1].slot = 1;
    vb_descs[1].input_rate = SDL_GPU_VERTEXINPUTRATE_INSTANCE;
    vb_descs[1].instance_step_rate = 1;
    vb_descs[1].pitch = sizeof(VoxelInstance);

    SDL_GPUVertexAttribute attribs[5] = {};
    // Slot 0: Position (float3)
    attribs[0].location = 0; attribs[0].buffer_slot = 0;
    attribs[0].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
    attribs[0].offset = 0;
    // Slot 0: Normal (float3)
    attribs[1].location = 1; attribs[1].buffer_slot = 0;
    attribs[1].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
    attribs[1].offset = 12;
    // Slot 1: WorldPos (float3)
    attribs[2].location = 2; attribs[2].buffer_slot = 1;
    attribs[2].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
    attribs[2].offset = 0;
    // Slot 1: Scale (float)
    attribs[3].location = 3; attribs[3].buffer_slot = 1;
    attribs[3].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT;
    attribs[3].offset = 12;
    // Slot 1: Color (UBYTE4_NORM — auto-converts uint8x4 to float4)
    attribs[4].location = 4; attribs[4].buffer_slot = 1;
    attribs[4].format = SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM;
    attribs[4].offset = 16;

    SDL_GPUColorTargetDescription color_desc = {};
    color_desc.format = SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM; // swapchain format

    SDL_GPUGraphicsPipelineCreateInfo info = {};
    info.vertex_shader = vert;
    info.fragment_shader = frag;
    info.vertex_input_state.num_vertex_buffers = 2;
    info.vertex_input_state.vertex_buffer_descriptions = vb_descs;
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
    if (!pipeline) LOG_ERROR("gpu: failed to create instanced pipeline: {}", SDL_GetError());
    return pipeline;
}

static SDL_GPUGraphicsPipeline* create_static_pipeline(SDL_GPUDevice* dev, const char* shader_dir) {
    SDL_GPUShader* vert = load_shader(dev, shader_dir, "voxel_static.vert.spv",
                                       SDL_GPU_SHADERSTAGE_VERTEX, 1);
    SDL_GPUShader* frag = load_shader(dev, shader_dir, "voxel_static.frag.spv",
                                       SDL_GPU_SHADERSTAGE_FRAGMENT, 0);
    if (!vert || !frag) {
        if (vert) SDL_ReleaseGPUShader(dev, vert);
        if (frag) SDL_ReleaseGPUShader(dev, frag);
        return nullptr;
    }

    // Static mesh: position(3) + normal(3) + color(3) + ao(1) = 40 bytes
    SDL_GPUVertexBufferDescription vb_desc = {};
    vb_desc.slot = 0;
    vb_desc.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
    vb_desc.pitch = 40; // 10 floats × 4 bytes

    SDL_GPUVertexAttribute attribs[4] = {};
    attribs[0].location = 0; attribs[0].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3; attribs[0].offset = 0;
    attribs[1].location = 1; attribs[1].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3; attribs[1].offset = 12;
    attribs[2].location = 2; attribs[2].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3; attribs[2].offset = 24;
    attribs[3].location = 3; attribs[3].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT;  attribs[3].offset = 36;

    SDL_GPUColorTargetDescription color_desc = {};
    color_desc.format = SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;

    SDL_GPUGraphicsPipelineCreateInfo info = {};
    info.vertex_shader = vert;
    info.fragment_shader = frag;
    info.vertex_input_state.num_vertex_buffers = 1;
    info.vertex_input_state.vertex_buffer_descriptions = &vb_desc;
    info.vertex_input_state.num_vertex_attributes = 4;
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
    if (!pipeline) LOG_ERROR("gpu: failed to create static pipeline: {}", SDL_GetError());
    return pipeline;
}

static SDL_GPUGraphicsPipeline* create_lines_pipeline(SDL_GPUDevice* dev, const char* shader_dir) {
    SDL_GPUShader* vert = load_shader(dev, shader_dir, "debug_lines.vert.spv",
                                       SDL_GPU_SHADERSTAGE_VERTEX, 1);
    SDL_GPUShader* frag = load_shader(dev, shader_dir, "debug_lines.frag.spv",
                                       SDL_GPU_SHADERSTAGE_FRAGMENT, 0);
    if (!vert || !frag) {
        if (vert) SDL_ReleaseGPUShader(dev, vert);
        if (frag) SDL_ReleaseGPUShader(dev, frag);
        return nullptr;
    }

    // Line vertex: position(3) + color(ubyte4_norm) = 16 bytes
    SDL_GPUVertexBufferDescription vb_desc = {};
    vb_desc.slot = 0;
    vb_desc.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
    vb_desc.pitch = 16;

    SDL_GPUVertexAttribute attribs[2] = {};
    attribs[0].location = 0; attribs[0].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3; attribs[0].offset = 0;
    attribs[1].location = 1; attribs[1].format = SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM; attribs[1].offset = 12;

    SDL_GPUColorTargetDescription color_desc = {};
    color_desc.format = SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;

    SDL_GPUGraphicsPipelineCreateInfo info = {};
    info.vertex_shader = vert;
    info.fragment_shader = frag;
    info.vertex_input_state.num_vertex_buffers = 1;
    info.vertex_input_state.vertex_buffer_descriptions = &vb_desc;
    info.vertex_input_state.num_vertex_attributes = 2;
    info.vertex_input_state.vertex_attributes = attribs;
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_LINELIST;
    info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    info.depth_stencil_state.enable_depth_test = true;
    info.depth_stencil_state.enable_depth_write = false;
    info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
    info.target_info.num_color_targets = 1;
    info.target_info.color_target_descriptions = &color_desc;
    info.target_info.has_depth_stencil_target = true;
    info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;

    SDL_GPUGraphicsPipeline* pipeline = SDL_CreateGPUGraphicsPipeline(dev, &info);
    SDL_ReleaseGPUShader(dev, vert);
    SDL_ReleaseGPUShader(dev, frag);
    if (!pipeline) LOG_ERROR("gpu: failed to create lines pipeline: {}", SDL_GetError());
    return pipeline;
}

// ════════════════════════════════════════════════════════════════
// Lifecycle
// ════════════════════════════════════════════════════════════════

bool gpu_init(GPURenderer& r, SDL_Window* window, const char* shader_dir) {
    r.window = window;
    if (shader_dir) r.shader_dir = shader_dir;

    // Create GPU device
    r.device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV, true, nullptr);
    if (!r.device) {
        LOG_ERROR("gpu: SDL_CreateGPUDevice failed: {}", SDL_GetError());
        return false;
    }
    if (!SDL_ClaimWindowForGPUDevice(r.device, window)) {
        LOG_ERROR("gpu: SDL_ClaimWindowForGPUDevice failed: {}", SDL_GetError());
        return false;
    }
    LOG_INFO("gpu: device created ({})", SDL_GetGPUDeviceDriver(r.device));

    // Create pipelines
    r.pipeline_instanced = create_instanced_pipeline(r.device, r.shader_dir);
    r.pipeline_static = create_static_pipeline(r.device, r.shader_dir);
    r.pipeline_lines = create_lines_pipeline(r.device, r.shader_dir);
    if (!r.pipeline_instanced || !r.pipeline_static || !r.pipeline_lines) return false;

    // Create unit cube geometry
    std::vector<CubeVertex> cube_verts;
    std::vector<uint16_t> cube_indices;
    build_unit_cube(cube_verts, cube_indices);

    r.cube_vb = make_buffer(r.device, SDL_GPU_BUFFERUSAGE_VERTEX,
                            static_cast<Uint32>(cube_verts.size() * sizeof(CubeVertex)));
    r.cube_ib = make_buffer(r.device, SDL_GPU_BUFFERUSAGE_INDEX,
                            static_cast<Uint32>(cube_indices.size() * sizeof(uint16_t)));
    upload_buffer(r.device, r.cube_vb, cube_verts.data(),
                  static_cast<uint32_t>(cube_verts.size() * sizeof(CubeVertex)));
    upload_buffer(r.device, r.cube_ib, cube_indices.data(),
                  static_cast<uint32_t>(cube_indices.size() * sizeof(uint16_t)));

    // Create instance buffer + persistent transfer buffer
    uint32_t inst_size = r.max_instances * sizeof(VoxelInstance);
    r.instance_buf = make_buffer(r.device, SDL_GPU_BUFFERUSAGE_VERTEX, inst_size);
    r.instance_xfer = make_xfer(r.device, SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, inst_size);

    // Create debug lines buffer
    uint32_t lines_size = r.max_line_vertices * 16; // 16 bytes per line vertex
    r.lines_vb = make_buffer(r.device, SDL_GPU_BUFFERUSAGE_VERTEX, lines_size);
    r.lines_xfer = make_xfer(r.device, SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, lines_size);

    // Create depth texture
    int w, h;
    SDL_GetWindowSize(window, &w, &h);
    gpu_resize(r, w, h);

    LOG_INFO("gpu: initialized ({}x{}, {} max instances)", w, h, r.max_instances);
    return true;
}

void gpu_shutdown(GPURenderer& r) {
    if (!r.device) return;
    SDL_ReleaseGPUGraphicsPipeline(r.device, r.pipeline_instanced);
    SDL_ReleaseGPUGraphicsPipeline(r.device, r.pipeline_static);
    SDL_ReleaseGPUGraphicsPipeline(r.device, r.pipeline_lines);
    SDL_ReleaseGPUBuffer(r.device, r.cube_vb);
    SDL_ReleaseGPUBuffer(r.device, r.cube_ib);
    SDL_ReleaseGPUBuffer(r.device, r.instance_buf);
    SDL_ReleaseGPUTransferBuffer(r.device, r.instance_xfer);
    SDL_ReleaseGPUBuffer(r.device, r.lines_vb);
    SDL_ReleaseGPUTransferBuffer(r.device, r.lines_xfer);
    if (r.grid_vb) SDL_ReleaseGPUBuffer(r.device, r.grid_vb);
    if (r.grid_ib) SDL_ReleaseGPUBuffer(r.device, r.grid_ib);
    if (r.depth_tex) SDL_ReleaseGPUTexture(r.device, r.depth_tex);
    SDL_DestroyGPUDevice(r.device);
    r.device = nullptr;
    LOG_INFO("gpu: shutdown");
}

void gpu_resize(GPURenderer& r, int w, int h) {
    if (w == r.depth_w && h == r.depth_h) return;
    if (r.depth_tex) SDL_ReleaseGPUTexture(r.device, r.depth_tex);

    SDL_GPUTextureCreateInfo tex_info = {};
    tex_info.type = SDL_GPU_TEXTURETYPE_2D;
    tex_info.width = static_cast<Uint32>(w);
    tex_info.height = static_cast<Uint32>(h);
    tex_info.layer_count_or_depth = 1;
    tex_info.num_levels = 1;
    tex_info.sample_count = SDL_GPU_SAMPLECOUNT_1;
    tex_info.format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
    tex_info.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;

    r.depth_tex = SDL_CreateGPUTexture(r.device, &tex_info);
    r.depth_w = w;
    r.depth_h = h;
}

// ════════════════════════════════════════════════════════════════
// Data upload
// ════════════════════════════════════════════════════════════════

void gpu_upload_grid_mesh(GPURenderer& r, const SimpleMesh& mesh) {
    if (mesh.index_count == 0) { r.grid_index_count = 0; return; }

    // Build interleaved vertex data: pos(3) + normal(3) + color(3) + ao(1) = 40 bytes
    uint32_t vert_count = mesh.vertex_count;
    uint32_t vb_size = vert_count * 40;
    uint32_t ib_size = mesh.index_count * sizeof(uint32_t);

    // Recreate buffers if size changed
    if (r.grid_vertex_count < vert_count || !r.grid_vb) {
        if (r.grid_vb) SDL_ReleaseGPUBuffer(r.device, r.grid_vb);
        r.grid_vb = make_buffer(r.device, SDL_GPU_BUFFERUSAGE_VERTEX, vb_size);
        r.grid_vertex_count = vert_count;
    }
    if (r.grid_index_count < mesh.index_count || !r.grid_ib) {
        if (r.grid_ib) SDL_ReleaseGPUBuffer(r.device, r.grid_ib);
        r.grid_ib = make_buffer(r.device, SDL_GPU_BUFFERUSAGE_INDEX, ib_size);
    }
    r.grid_index_count = mesh.index_count;

    // Build interleaved data
    std::vector<float> vdata(vert_count * 10);
    for (uint32_t i = 0; i < vert_count; i++) {
        vdata[i*10 + 0] = mesh.positions[i*3 + 0];
        vdata[i*10 + 1] = mesh.positions[i*3 + 1];
        vdata[i*10 + 2] = mesh.positions[i*3 + 2];
        vdata[i*10 + 3] = mesh.normals[i*3 + 0];
        vdata[i*10 + 4] = mesh.normals[i*3 + 1];
        vdata[i*10 + 5] = mesh.normals[i*3 + 2];
        vdata[i*10 + 6] = mesh.colors[i*3 + 0] / 255.0f;
        vdata[i*10 + 7] = mesh.colors[i*3 + 1] / 255.0f;
        vdata[i*10 + 8] = mesh.colors[i*3 + 2] / 255.0f;
        vdata[i*10 + 9] = (i < mesh.ao.size()) ? mesh.ao[i] : 1.0f;
    }

    upload_buffer(r.device, r.grid_vb, vdata.data(), vb_size);
    upload_buffer(r.device, r.grid_ib, mesh.indices.data(), ib_size);
}

// ════════════════════════════════════════════════════════════════
// Rendering — frame lifecycle
// ════════════════════════════════════════════════════════════════

GPUFrame gpu_acquire_frame(GPURenderer& r) {
    GPUFrame frame;
    frame.cmd = SDL_AcquireGPUCommandBuffer(r.device);
    if (!frame.cmd) return frame;

    Uint32 sw = 0, sh = 0;
    SDL_GPUTexture* sc_tex = nullptr;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(frame.cmd, r.window, &sc_tex, &sw, &sh) || !sc_tex) {
        SDL_CancelGPUCommandBuffer(frame.cmd);
        frame.cmd = nullptr;
        return frame;
    }
    frame.swapchain_tex = sc_tex;
    gpu_resize(r, static_cast<int>(sw), static_cast<int>(sh));
    return frame;
}

void gpu_upload_frame_data(GPURenderer& r, GPUFrame& frame,
                            const VoxelInstance* instances, uint32_t inst_count) {
    if (!frame.cmd) return;
    if (inst_count > r.max_instances) inst_count = r.max_instances;

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(frame.cmd);

    // Upload instances
    if (instances && inst_count > 0) {
        uint32_t size = inst_count * sizeof(VoxelInstance);
        void* ptr = SDL_MapGPUTransferBuffer(r.device, r.instance_xfer, true);
        std::memcpy(ptr, instances, size);
        SDL_UnmapGPUTransferBuffer(r.device, r.instance_xfer);

        SDL_GPUTransferBufferLocation src = {}; src.transfer_buffer = r.instance_xfer;
        SDL_GPUBufferRegion dst = {}; dst.buffer = r.instance_buf; dst.size = size;
        SDL_UploadToGPUBuffer(copy, &src, &dst, true);
    }

    SDL_EndGPUCopyPass(copy);
}

void gpu_begin_3d_pass(GPURenderer& r, GPUFrame& frame, bool with_depth) {
    if (!frame.cmd || !frame.swapchain_tex) return;

    SDL_GPUColorTargetInfo color_info = {};
    color_info.texture = frame.swapchain_tex;
    color_info.load_op = SDL_GPU_LOADOP_CLEAR;
    color_info.store_op = SDL_GPU_STOREOP_STORE;
    color_info.clear_color = {0.08f, 0.08f, 0.10f, 1.0f};

    if (with_depth) {
        SDL_GPUDepthStencilTargetInfo depth_info = {};
        depth_info.texture = r.depth_tex;
        depth_info.load_op = SDL_GPU_LOADOP_CLEAR;
        depth_info.store_op = SDL_GPU_STOREOP_DONT_CARE;
        depth_info.clear_depth = 1.0f;
        depth_info.cycle = false;  // no cycling needed — we clear every frame
        frame.pass = SDL_BeginGPURenderPass(frame.cmd, &color_info, 1, &depth_info);
    } else {
        frame.pass = SDL_BeginGPURenderPass(frame.cmd, &color_info, 1, nullptr);
    }
}

void gpu_draw_static_mesh(GPURenderer& r, GPUFrame& frame, const SceneUniforms& uniforms) {
    if (!frame.pass || r.grid_index_count == 0) return;
    SDL_BindGPUGraphicsPipeline(frame.pass, r.pipeline_static);
    SDL_GPUBufferBinding vb_bind = {}; vb_bind.buffer = r.grid_vb;
    SDL_BindGPUVertexBuffers(frame.pass, 0, &vb_bind, 1);
    SDL_GPUBufferBinding ib_bind = {}; ib_bind.buffer = r.grid_ib;
    SDL_BindGPUIndexBuffer(frame.pass, &ib_bind, SDL_GPU_INDEXELEMENTSIZE_32BIT);
    SDL_PushGPUVertexUniformData(frame.cmd, 0, &uniforms, sizeof(uniforms));
    SDL_DrawGPUIndexedPrimitives(frame.pass, r.grid_index_count, 1, 0, 0, 0);
}

void gpu_draw_instances(GPURenderer& r, GPUFrame& frame, const SceneUniforms& uniforms, uint32_t count) {
    if (!frame.pass || count == 0) return;
    SDL_BindGPUGraphicsPipeline(frame.pass, r.pipeline_instanced);
    SDL_GPUBufferBinding bindings[2] = {};
    bindings[0].buffer = r.cube_vb;
    bindings[1].buffer = r.instance_buf;
    SDL_BindGPUVertexBuffers(frame.pass, 0, bindings, 2);
    SDL_GPUBufferBinding ib_bind = {}; ib_bind.buffer = r.cube_ib;
    SDL_BindGPUIndexBuffer(frame.pass, &ib_bind, SDL_GPU_INDEXELEMENTSIZE_16BIT);
    SDL_PushGPUVertexUniformData(frame.cmd, 0, &uniforms, sizeof(uniforms));
    SDL_DrawGPUIndexedPrimitives(frame.pass, 36, count, 0, 0, 0);
}

// Wireframe box rendering removed — requires batching line vertices
// into the copy pass before the render pass begins. Will be added
// when debug visualization is needed.

void gpu_end_3d_pass(GPURenderer& r, GPUFrame& frame) {
    if (frame.pass) {
        SDL_EndGPURenderPass(frame.pass);
        frame.pass = nullptr;
    }
}

void gpu_submit_frame(GPURenderer& r, GPUFrame& frame) {
    if (frame.cmd) SDL_SubmitGPUCommandBuffer(frame.cmd);
    frame.cmd = nullptr;
}

bool gpu_capture_screenshot(GPURenderer& r, const char* path) {
    // For now, use SDL_SaveBMP workaround — proper GPU readback is async
    // and requires fence synchronization. Implement later.
    LOG_WARN("gpu: screenshot capture not yet implemented for GPU renderer");
    return false;
}
