#include "gpu/gpu_renderer.hpp"
#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlgpu3.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace canvas {

namespace {

struct QuadVertex {
    float pos[2];
    float uv[2];
};

struct alignas(16) TileVertUniforms {
    float viewportSize[2];
    float camPos[2];
    float zoom;
    float cosRot;
    float sinRot;
    float flipX;
    float flipY;
    float opacity;
    float tileOrigin[2];
    float tileSize[2];
    float pad[2];
};

struct alignas(16) TileFragUniforms {
    float opacity;
    float exposure;
    float pad[2];
};

// Matches shaders/dab_quad.vert.hlsl `DabUniforms` (camera only; dab data is
// per-instance). 32 bytes, 16-byte multiple as cbuffers require.
struct DabVertUniforms {
    float viewportSize[2];
    float camPos[2];
    float zoom;
    float cosRot;
    float sinRot;
    float flipX;
    float flipY;
};

// Matches shaders/dab_quad.frag.hlsl `DabFragUniforms`.
struct alignas(16) DabFragUniforms {
    float color[3];
    float pad;
};

// Per-instance dab data; layout must match the pipeline's instance attributes.
struct alignas(4) DabInstance {
    float center[2];
    float radius;
    float cosA;
    float sinA;
    float roundness;
    float hardness;
    float alpha;
};
static_assert(sizeof(DabInstance) == 32, "dab instance layout must stay 32 bytes");

std::vector<uint8_t> readBinaryFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return {};
    auto sz = f.tellg();
    if (sz <= 0) return {};
    std::vector<uint8_t> data(static_cast<size_t>(sz));
    f.seekg(0, std::ios::beg);
    f.read(reinterpret_cast<char*>(data.data()), sz);
    return data;
}

} // namespace

GPURenderer::~GPURenderer() {
    shutdown();
}

bool GPURenderer::init(SDL_Window* window, const std::string& shaderDir) {
    window_ = window;
    shaderDir_ = shaderDir;

    SDL_GPUShaderFormat availableFormats = 0;
    if (std::filesystem::exists(shaderDir_ + "/tile_quad.vert.dxil")) {
        availableFormats |= SDL_GPU_SHADERFORMAT_DXIL;
    }
    if (std::filesystem::exists(shaderDir_ + "/tile_quad.vert.spv")) {
        availableFormats |= SDL_GPU_SHADERFORMAT_SPIRV;
    }
    if (std::filesystem::exists(shaderDir_ + "/tile_quad.vert.msl")) {
        availableFormats |= SDL_GPU_SHADERFORMAT_MSL;
    }
    if (availableFormats == 0) {
        availableFormats = SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL;
    }

    device_ = SDL_CreateGPUDevice(availableFormats, false, nullptr);
    if (!device_) {
        std::fprintf(stderr, "SDL_CreateGPUDevice failed: %s\n", SDL_GetError());
        return false;
    }
    driverName_ = SDL_GetGPUDeviceDriver(device_) ? SDL_GetGPUDeviceDriver(device_) : "unknown";

    if (!SDL_ClaimWindowForGPUDevice(device_, window_)) {
        std::fprintf(stderr, "SDL_ClaimWindowForGPUDevice failed: %s\n", SDL_GetError());
        return false;
    }

    swapchainFormat_ = SDL_GetGPUSwapchainTextureFormat(device_, window_);

    // Create quad vertex buffer (2 triangles covering 0..1)
    static const QuadVertex kQuadVerts[6] = {
        {{0.0f, 0.0f}, {0.0f, 0.0f}},
        {{1.0f, 0.0f}, {1.0f, 0.0f}},
        {{1.0f, 1.0f}, {1.0f, 1.0f}},
        {{0.0f, 0.0f}, {0.0f, 0.0f}},
        {{1.0f, 1.0f}, {1.0f, 1.0f}},
        {{0.0f, 1.0f}, {0.0f, 1.0f}},
    };

    SDL_GPUBufferCreateInfo vbInfo{};
    vbInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    vbInfo.size = sizeof(kQuadVerts);
    quadVertexBuffer_ = SDL_CreateGPUBuffer(device_, &vbInfo);

    SDL_GPUTransferBufferCreateInfo tbInfo{};
    tbInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tbInfo.size = sizeof(kQuadVerts);
    SDL_GPUTransferBuffer* vbTransfer = SDL_CreateGPUTransferBuffer(device_, &tbInfo);
    void* mapped = SDL_MapGPUTransferBuffer(device_, vbTransfer, false);
    std::memcpy(mapped, kQuadVerts, sizeof(kQuadVerts));
    SDL_UnmapGPUTransferBuffer(device_, vbTransfer);

    SDL_GPUCommandBuffer* uploadCmd = SDL_AcquireGPUCommandBuffer(device_);
    SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(uploadCmd);
    SDL_GPUTransferBufferLocation srcLoc{};
    srcLoc.transfer_buffer = vbTransfer;
    srcLoc.offset = 0;
    SDL_GPUBufferRegion dstReg{};
    dstReg.buffer = quadVertexBuffer_;
    dstReg.offset = 0;
    dstReg.size = sizeof(kQuadVerts);
    SDL_UploadToGPUBuffer(copyPass, &srcLoc, &dstReg, false);
    SDL_EndGPUCopyPass(copyPass);
    SDL_SubmitGPUCommandBuffer(uploadCmd);
    SDL_ReleaseGPUTransferBuffer(device_, vbTransfer);

    // Staging buffer for one frame of tile uploads. Uploads are packed as
    // dirty sub-rectangles within a fixed byte budget (see uploadDirtyTiles),
    // so the buffer never has to grow to whole-project size on load.
    SDL_GPUTransferBufferCreateInfo tileTbInfo{};
    tileTbInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tileTbInfo.size = static_cast<Uint32>(kUploadBudgetBytes);
    tileUploadTransfer_ = SDL_CreateGPUTransferBuffer(device_, &tileTbInfo);

    // Sampler for RGBA16F tiles (trilinear mipmapped filtering when supported for crisp downsampling at 35% zoom)
    supportsTileMipmaps_ = SDL_GPUTextureSupportsFormat(
        device_, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, SDL_GPU_TEXTURETYPE_2D,
        SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET);

    SDL_GPUSamplerCreateInfo sampInfo{};
    sampInfo.min_filter = SDL_GPU_FILTER_LINEAR;
    sampInfo.mag_filter = SDL_GPU_FILTER_NEAREST; // Magnification (zoomed past 100%): nearest so individual canvas pixels stay square and visible, instead of a blurry smooth upscale. Minification above stays LINEAR+mipmapped for clean zoomed-out rendering.
    sampInfo.mipmap_mode = supportsTileMipmaps_ ? SDL_GPU_SAMPLERMIPMAPMODE_LINEAR : SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    sampInfo.min_lod = 0.0f;
    sampInfo.max_lod = supportsTileMipmaps_ ? 4.0f : 0.0f;
    sampInfo.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sampInfo.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sampInfo.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    tileSampler_ = SDL_CreateGPUSampler(device_, &sampInfo);

    // Load shaders and build tile graphics pipeline
    SDL_GPUShader* vs = loadShader("tile_quad.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
    SDL_GPUShader* fs = loadShader("tile_quad.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
    if (!vs || !fs) {
        std::fprintf(stderr, "Failed to load tile shaders from %s\n", shaderDir_.c_str());
        if (vs) SDL_ReleaseGPUShader(device_, vs);
        if (fs) SDL_ReleaseGPUShader(device_, fs);
        return false;
    }

    SDL_GPUVertexBufferDescription vbDesc{};
    vbDesc.slot = 0;
    vbDesc.pitch = sizeof(QuadVertex);
    vbDesc.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;

    SDL_GPUVertexAttribute attrs[2]{};
    attrs[0].location = 0;
    attrs[0].buffer_slot = 0;
    attrs[0].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attrs[0].offset = 0;
    attrs[1].location = 1;
    attrs[1].buffer_slot = 0;
    attrs[1].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attrs[1].offset = sizeof(float) * 2;

    SDL_GPUColorTargetDescription colorTarget{};
    colorTarget.format = swapchainFormat_;
    colorTarget.blend_state.enable_blend = true;
    colorTarget.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    colorTarget.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    colorTarget.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    colorTarget.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    colorTarget.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    colorTarget.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;

    SDL_GPUGraphicsPipelineCreateInfo pipeInfo{};
    pipeInfo.vertex_shader = vs;
    pipeInfo.fragment_shader = fs;
    pipeInfo.vertex_input_state.vertex_buffer_descriptions = &vbDesc;
    pipeInfo.vertex_input_state.num_vertex_buffers = 1;
    pipeInfo.vertex_input_state.vertex_attributes = attrs;
    pipeInfo.vertex_input_state.num_vertex_attributes = 2;
    pipeInfo.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pipeInfo.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pipeInfo.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pipeInfo.target_info.color_target_descriptions = &colorTarget;
    pipeInfo.target_info.num_color_targets = 1;

    auto setBlend = [&](SDL_GPUBlendFactor srcColor, SDL_GPUBlendFactor dstColor,
                        SDL_GPUBlendFactor srcAlpha, SDL_GPUBlendFactor dstAlpha) {
        colorTarget.blend_state.enable_blend = true;
        colorTarget.blend_state.src_color_blendfactor = srcColor;
        colorTarget.blend_state.dst_color_blendfactor = dstColor;
        colorTarget.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
        colorTarget.blend_state.src_alpha_blendfactor = srcAlpha;
        colorTarget.blend_state.dst_alpha_blendfactor = dstAlpha;
        colorTarget.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    };

    bool pipelinesOk = true;
    for (int mode = 0; mode < 5; ++mode) {
        switch (mode) {
            case 1: // Multiply
                setBlend(SDL_GPU_BLENDFACTOR_DST_COLOR, SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,
                         SDL_GPU_BLENDFACTOR_ONE, SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA);
                break;
            case 2: // Screen
                setBlend(SDL_GPU_BLENDFACTOR_ONE, SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_COLOR,
                         SDL_GPU_BLENDFACTOR_ONE, SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA);
                break;
            case 4: // Add
                setBlend(SDL_GPU_BLENDFACTOR_ONE, SDL_GPU_BLENDFACTOR_ONE,
                         SDL_GPU_BLENDFACTOR_ONE, SDL_GPU_BLENDFACTOR_ONE);
                break;
            default: // Normal (3 = Overlay uses Normal fallback; main uses CPU for Overlay)
                setBlend(SDL_GPU_BLENDFACTOR_ONE, SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,
                         SDL_GPU_BLENDFACTOR_ONE, SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA);
                break;
        }
        tilePipelines_[mode] = SDL_CreateGPUGraphicsPipeline(device_, &pipeInfo);
        if (!tilePipelines_[mode]) pipelinesOk = false;
    }
    SDL_ReleaseGPUShader(device_, vs);
    SDL_ReleaseGPUShader(device_, fs);

    if (!pipelinesOk) {
        std::fprintf(stderr, "SDL_CreateGPUGraphicsPipeline failed: %s\n", SDL_GetError());
        return false;
    }

    // Live stroke preview pipelines (paint + eraser).
    {
        SDL_GPUShader* dabVs = loadShader("dab_quad.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
        SDL_GPUShader* dabFs = loadShader("dab_quad.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 1);
        if (dabVs && dabFs) {
            if (!createDabPipelines(dabVs, dabFs)) {
                std::fprintf(stderr, "dab pipeline creation failed: %s\n", SDL_GetError());
            }
        } else {
            std::fprintf(stderr, "dab shaders unavailable; stroke preview disabled\n");
        }
        if (dabVs) SDL_ReleaseGPUShader(device_, dabVs);
        if (dabFs) SDL_ReleaseGPUShader(device_, dabFs);
    }

    // Initialize Dear ImGui SDL3 + SDL_GPU3 backends
    ImGui_ImplSDL3_InitForSDLGPU(window_);
    // Prevent Win32 SetCapture during pen strokes (breaks WM_POINTERCAPTURECHANGED & causes flicker/jumps)
    ImGui_ImplSDL3_SetMouseCaptureMode(ImGui_ImplSDL3_MouseCaptureMode_Disabled);
    // Restore DWM-friendly borderless windowed style after ImGui_ImplSDL3_Init flips it
    SDL_SetHint("SDL_BORDERLESS_WINDOWED_STYLE", "1");
    SDL_SetGPUSwapchainParameters(device_, window_, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, SDL_GPU_PRESENTMODE_VSYNC);
    ImGui_ImplSDLGPU3_InitInfo imguiInit{};
    imguiInit.Device = device_;
    imguiInit.ColorTargetFormat = swapchainFormat_;
    imguiInit.MSAASamples = SDL_GPU_SAMPLECOUNT_1;
    ImGui_ImplSDLGPU3_Init(&imguiInit);
    imguiInitialized_ = true;

    return true;
}

bool GPURenderer::createDabPipelines(SDL_GPUShader* vs, SDL_GPUShader* fs) {
    SDL_GPUVertexBufferDescription vbDesc[2]{};
    vbDesc[0].slot = 0;
    vbDesc[0].pitch = sizeof(QuadVertex);
    vbDesc[0].input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
    vbDesc[1].slot = 1;
    vbDesc[1].pitch = sizeof(DabInstance);
    vbDesc[1].input_rate = SDL_GPU_VERTEXINPUTRATE_INSTANCE;

    SDL_GPUVertexAttribute attrs[9]{};
    attrs[0].location = 0; // quad corner
    attrs[0].buffer_slot = 0;
    attrs[0].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attrs[0].offset = 0;
    attrs[1].location = 1; // quad uv (unused by the dab shader)
    attrs[1].buffer_slot = 0;
    attrs[1].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attrs[1].offset = sizeof(float) * 2;
    const SDL_GPUVertexElementFormat instFormat[7] = {
        SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT,
        SDL_GPU_VERTEXELEMENTFORMAT_FLOAT,  SDL_GPU_VERTEXELEMENTFORMAT_FLOAT,
        SDL_GPU_VERTEXELEMENTFORMAT_FLOAT,  SDL_GPU_VERTEXELEMENTFORMAT_FLOAT,
        SDL_GPU_VERTEXELEMENTFORMAT_FLOAT};
    // Offsets follow DabInstance: center(2), radius, cosA, sinA, roundness,
    // hardness, alpha.
    static const Uint32 instOffset[7] = {0u, 8u, 12u, 16u, 20u, 24u, 28u};
    for (int i = 0; i < 7; ++i) {
        attrs[2 + i].location = static_cast<Uint32>(2 + i);
        attrs[2 + i].buffer_slot = 1;
        attrs[2 + i].format = instFormat[i];
        attrs[2 + i].offset = instOffset[i];
    }

    SDL_GPUColorTargetDescription colorTarget{};
    colorTarget.format = swapchainFormat_;
    colorTarget.blend_state.enable_blend = true;
    colorTarget.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    colorTarget.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;

    SDL_GPUGraphicsPipelineCreateInfo pipeInfo{};
    pipeInfo.vertex_shader = vs;
    pipeInfo.fragment_shader = fs;
    pipeInfo.vertex_input_state.vertex_buffer_descriptions = vbDesc;
    pipeInfo.vertex_input_state.num_vertex_buffers = 2;
    pipeInfo.vertex_input_state.vertex_attributes = attrs;
    pipeInfo.vertex_input_state.num_vertex_attributes = 9;
    pipeInfo.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pipeInfo.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pipeInfo.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pipeInfo.target_info.color_target_descriptions = &colorTarget;
    pipeInfo.target_info.num_color_targets = 1;

    // Paint: premultiplied source-over, matching the tile pipeline.
    colorTarget.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    colorTarget.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    colorTarget.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    colorTarget.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    dabPipeline_ = SDL_CreateGPUGraphicsPipeline(device_, &pipeInfo);

    // Eraser: destination-out, so the preview subtracts exactly like the CPU
    // eraser (dst = dst * (1 - srcA)).
    colorTarget.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
    colorTarget.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    colorTarget.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
    colorTarget.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    dabErasePipeline_ = SDL_CreateGPUGraphicsPipeline(device_, &pipeInfo);

    return dabPipeline_ != nullptr && dabErasePipeline_ != nullptr;
}

void GPURenderer::setStrokePreview(std::vector<StrokePreviewDab> dabs, uint64_t layerId,
                                   bool eraser, float r, float g, float b) {
    previewDabs_ = std::move(dabs);
    previewLayerId_ = layerId;
    previewEraser_ = eraser;
    previewColor_[0] = r;
    previewColor_[1] = g;
    previewColor_[2] = b;
}

void GPURenderer::clearStrokePreview() {
    previewDabs_.clear();
    previewDrewLastFrame_ = false;
}

void GPURenderer::releaseStrokePreviewResources() {
    if (dabInstanceBuffer_) {
        SDL_ReleaseGPUBuffer(device_, dabInstanceBuffer_);
        dabInstanceBuffer_ = nullptr;
    }
    if (dabInstanceTransfer_) {
        SDL_ReleaseGPUTransferBuffer(device_, dabInstanceTransfer_);
        dabInstanceTransfer_ = nullptr;
    }
    dabInstanceCapacity_ = 0;
    if (dabPipeline_) {
        SDL_ReleaseGPUGraphicsPipeline(device_, dabPipeline_);
        dabPipeline_ = nullptr;
    }
    if (dabErasePipeline_) {
        SDL_ReleaseGPUGraphicsPipeline(device_, dabErasePipeline_);
        dabErasePipeline_ = nullptr;
    }
}

void GPURenderer::uploadStrokePreview(SDL_GPUCommandBuffer* cmdBuf) {
    previewDrewLastFrame_ = false;
    if (previewDabs_.empty() || !dabPipeline_ || !cmdBuf) return;

    const uint32_t needed = static_cast<uint32_t>(previewDabs_.size());
    if (needed > dabInstanceCapacity_) {
        // Grow only the buffers; the pipelines are weight-independent.
        if (dabInstanceBuffer_) SDL_ReleaseGPUBuffer(device_, dabInstanceBuffer_);
        if (dabInstanceTransfer_) SDL_ReleaseGPUTransferBuffer(device_, dabInstanceTransfer_);
        dabInstanceBuffer_ = nullptr;
        dabInstanceTransfer_ = nullptr;
        uint32_t cap = 256;
        while (cap < needed) cap *= 2;
        SDL_GPUBufferCreateInfo bi{};
        bi.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        bi.size = cap * sizeof(DabInstance);
        dabInstanceBuffer_ = SDL_CreateGPUBuffer(device_, &bi);
        SDL_GPUTransferBufferCreateInfo ti{};
        ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        ti.size = bi.size;
        dabInstanceTransfer_ = SDL_CreateGPUTransferBuffer(device_, &ti);
        dabInstanceCapacity_ = cap;
    }
    if (!dabInstanceBuffer_ || !dabInstanceTransfer_) return;

    auto* mapped = static_cast<DabInstance*>(
        SDL_MapGPUTransferBuffer(device_, dabInstanceTransfer_, true));
    if (!mapped) return;
    for (uint32_t i = 0; i < needed; ++i) {
        const StrokePreviewDab& d = previewDabs_[i];
        DabInstance& out = mapped[i];
        out.center[0] = d.x;
        out.center[1] = d.y;
        out.radius = d.radius;
        out.cosA = d.cosA;
        out.sinA = d.sinA;
        out.roundness = d.roundness;
        out.hardness = d.hardness;
        out.alpha = d.alpha;
    }
    SDL_UnmapGPUTransferBuffer(device_, dabInstanceTransfer_);

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmdBuf);
    SDL_GPUTransferBufferLocation src{};
    src.transfer_buffer = dabInstanceTransfer_;
    src.offset = 0;
    SDL_GPUBufferRegion dst{};
    dst.buffer = dabInstanceBuffer_;
    dst.offset = 0;
    dst.size = needed * sizeof(DabInstance);
    SDL_UploadToGPUBuffer(copy, &src, &dst, true);
    SDL_EndGPUCopyPass(copy);
    previewDrewLastFrame_ = true;
}

void GPURenderer::shutdown() {
    if (!device_) return;
    SDL_WaitForGPUIdle(device_);
    if (imguiInitialized_) {
        ImGui_ImplSDLGPU3_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        imguiInitialized_ = false;
    }
    clearAllTileTextures();
    releasePreviewTexture();
    releaseStrokePreviewResources();
    for (auto*& pipeline : tilePipelines_) {
        if (pipeline) { SDL_ReleaseGPUGraphicsPipeline(device_, pipeline); pipeline = nullptr; }
    }
    if (quadVertexBuffer_) { SDL_ReleaseGPUBuffer(device_, quadVertexBuffer_); quadVertexBuffer_ = nullptr; }
    if (tileSampler_) { SDL_ReleaseGPUSampler(device_, tileSampler_); tileSampler_ = nullptr; }
    if (tileUploadTransfer_) { SDL_ReleaseGPUTransferBuffer(device_, tileUploadTransfer_); tileUploadTransfer_ = nullptr; }
    if (window_) { SDL_ReleaseWindowFromGPUDevice(device_, window_); window_ = nullptr; }
    SDL_DestroyGPUDevice(device_);
    device_ = nullptr;
}

SDL_GPUShader* GPURenderer::loadShader(const std::string& baseName,
                                       SDL_GPUShaderStage stage,
                                       uint32_t numSamplers,
                                       uint32_t numUniformBuffers) {
    SDL_GPUShaderFormat supported = SDL_GetGPUShaderFormats(device_);
    SDL_GPUShaderFormat fmt = SDL_GPU_SHADERFORMAT_INVALID;
    std::string ext;
    const char* entry = "main";

    if (supported & SDL_GPU_SHADERFORMAT_DXIL) {
        fmt = SDL_GPU_SHADERFORMAT_DXIL;
        ext = ".dxil";
    } else if (supported & SDL_GPU_SHADERFORMAT_SPIRV) {
        fmt = SDL_GPU_SHADERFORMAT_SPIRV;
        ext = ".spv";
    } else if (supported & SDL_GPU_SHADERFORMAT_MSL) {
        fmt = SDL_GPU_SHADERFORMAT_MSL;
        ext = ".msl";
        entry = "main0";
    } else {
        return nullptr;
    }

    std::string fullPath = shaderDir_ + "/" + baseName + ext;
    auto code = readBinaryFile(fullPath);
    if (code.empty()) {
        std::fprintf(stderr, "Missing shader bytecode: %s\n", fullPath.c_str());
        return nullptr;
    }

    SDL_GPUShaderCreateInfo info{};
    info.code = code.data();
    info.code_size = code.size();
    info.entrypoint = entry;
    info.format = fmt;
    info.stage = stage;
    info.num_samplers = numSamplers;
    info.num_uniform_buffers = numUniformBuffers;
    return SDL_CreateGPUShader(device_, &info);
}

void GPURenderer::releaseLayerTiles(uint64_t layerId) {
    if (!device_) return;
    for (auto it = tileTextures_.begin(); it != tileTextures_.end(); ) {
        if (it->first.layerId == layerId) {
            if (it->second.texture) SDL_ReleaseGPUTexture(device_, it->second.texture);
            it = tileTextures_.erase(it);
        } else {
            ++it;
        }
    }
}

void GPURenderer::clearAllTileTextures() {
    if (!device_) return;
    for (auto& [k, e] : tileTextures_) {
        if (e.texture) SDL_ReleaseGPUTexture(device_, e.texture);
    }
    tileTextures_.clear();
}

void GPURenderer::uploadDirtyTiles(SDL_GPUCommandBuffer* cmdBuf, const std::vector<GPULayerView>& layers) {
    // Prune GPU tile textures that are no longer present in active layers (prevents VRAM leak on undo/clear)
    for (auto it = tileTextures_.begin(); it != tileTextures_.end(); ) {
        bool stillUsed = false;
        for (const auto& lv : layers) {
            if (lv.layerId == it->first.layerId && lv.grid &&
                lv.grid->getTile(TileKey{it->first.tx, it->first.ty}) != nullptr) {
                stillUsed = true;
                break;
            }
        }
        if (!stillUsed) {
            if (it->second.texture) SDL_ReleaseGPUTexture(device_, it->second.texture);
            it = tileTextures_.erase(it);
        } else {
            ++it;
        }
    }

    // Collect dirty tiles first, then stage the whole frame in ONE transfer
    // buffer at per-tile offsets. The previous per-tile map/fill/unmap loop
    // reused a single 512KB buffer for every tile: all copy passes are only
    // executed at submit, so once SDL's cycle pool wrapped, later fills
    // overwrote data earlier copies still referenced — scattered corrupted
    // texels ("white confetti") and stale tile rectangles during fast strokes.
    struct DirtyTile {
        GPUTileEntry* entry;
        Tile* tile;
    };
    std::vector<DirtyTile> dirty;
    for (const auto& lv : layers) {
        if (!lv.visible || !lv.grid) continue;
        for (const auto& [tk, tilePtr] : lv.grid->tiles()) {
            if (!tilePtr) continue;
            GPUTileKey gk{lv.layerId, tk.tx, tk.ty};
            auto& entry = tileTextures_[gk];
            // Do NOT create the GPU texture here. A texture allocated now but
            // left out of this frame's upload budget would be rendered with
            // uninitialized VRAM -- the solid square patches seen inside huge
            // strokes. Textures are created in the upload phase, immediately
            // before the data that fills them.
            if (!entry.texture ||
                entry.uploadedVersion != tilePtr->version || tilePtr->dirtyGPU) {
                dirty.push_back({&entry, tilePtr.get()});
            }
        }
    }
    if (dirty.empty()) return;

    // Upload the most recently painted tiles first: if a load or a very fast
    // huge stroke outruns the byte budget, the stroke under the cursor stays
    // current and the backlog drains from the tail.
    std::sort(dirty.begin(), dirty.end(), [](const DirtyTile& a, const DirtyTile& b) {
        return a.tile->touchedSeq > b.tile->touchedSeq;
    });

    struct PackedRegion {
        DirtyTile d;
        size_t offset;
    };
    std::vector<PackedRegion> packed;
    constexpr size_t kAlign = 256;
    constexpr size_t kTileBytes = static_cast<size_t>(kTilePixelCount) * sizeof(RGBA16F);
    size_t cursor = 0;
    for (auto& d : dirty) {
        const size_t offset = (cursor + kAlign - 1) / kAlign * kAlign;
        if (offset + kTileBytes > kUploadBudgetBytes) break; // defer to next frame
        packed.push_back({d, offset});
        cursor = offset + kTileBytes;
    }
    if (packed.empty() || !tileUploadTransfer_) return; // retry next frame

    // Textures are created here, in lockstep with the upload, so every
    // allocated tile texture is guaranteed to be filled in this same frame.
    for (auto& p : packed) {
        if (p.d.entry->texture) continue;
        SDL_GPUTextureCreateInfo texInfo{};
        texInfo.type = SDL_GPU_TEXTURETYPE_2D;
        texInfo.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
        texInfo.usage = supportsTileMipmaps_
            ? (SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET)
            : SDL_GPU_TEXTUREUSAGE_SAMPLER;
        texInfo.width = static_cast<Uint32>(kTileSize);
        texInfo.height = static_cast<Uint32>(kTileSize);
        texInfo.layer_count_or_depth = 1;
        texInfo.num_levels = supportsTileMipmaps_ ? 5u : 1u;
        p.d.entry->texture = SDL_CreateGPUTexture(device_, &texInfo);
        p.d.entry->uploadedVersion = 0;
    }

    auto* mappedBytes = static_cast<uint8_t*>(
        SDL_MapGPUTransferBuffer(device_, tileUploadTransfer_, true));
    if (!mappedBytes) return; // staging unavailable this frame; retry next frame
    for (auto& p : packed) {
        RGBA16F* dstBase = reinterpret_cast<RGBA16F*>(mappedBytes + p.offset);
        const RGBA16F* srcPx = p.d.tile->pixels.data();
        for (size_t i = 0; i < static_cast<size_t>(kTilePixelCount); ++i) {
            const RGBA16F& px = srcPx[i];
            if (px.a == 0) {
                dstBase[i] = RGBA16F{};
            } else {
                float r, g, b, a;
                px.toLinear(r, g, b, a);
                dstBase[i] = RGBA16F::fromLinear(r * a, g * a, b * a, a);
            }
        }
    }
    SDL_UnmapGPUTransferBuffer(device_, tileUploadTransfer_);

    SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(cmdBuf);
    for (const auto& p : packed) {
        SDL_GPUTextureTransferInfo src{};
        src.transfer_buffer = tileUploadTransfer_;
        src.offset = static_cast<Uint32>(p.offset);
        src.pixels_per_row = static_cast<Uint32>(kTileSize);
        src.rows_per_layer = static_cast<Uint32>(kTileSize);

        SDL_GPUTextureRegion dst{};
        dst.texture = p.d.entry->texture;
        dst.w = static_cast<Uint32>(kTileSize);
        dst.h = static_cast<Uint32>(kTileSize);
        dst.d = 1;

        // cycle=true is REQUIRED here: tile textures are bound by the
        // render pass every frame, and a previous frame's command
        // buffer may still be executing against this texture while we
        // upload the next update. cycle=false overwrites the bound
        // texture underneath it -> intermittent stale/garbage tile
        // rectangles on screen. Cycling rotates to a fresh internal
        // texture instance when the old one is still bound. This also
        // means uploads MUST cover the whole tile: cycling makes the rest
        // of the texture's contents undefined.
        SDL_UploadToGPUTexture(copyPass, &src, &dst, true);
    }
    SDL_EndGPUCopyPass(copyPass);

    for (auto& p : packed) {
        if (supportsTileMipmaps_) {
            SDL_GenerateMipmapsForGPUTexture(cmdBuf, p.d.entry->texture);
        }
        p.d.entry->uploadedVersion = p.d.tile->version;
        p.d.tile->dirtyGPU = false;
    }
}

bool GPURenderer::saveTextureToBMP(SDL_GPUTexture* tex, uint32_t w, uint32_t h, const std::string& path) {
    const uint32_t byteSize = w * h * 4;
    SDL_GPUTransferBufferCreateInfo tbInfo{};
    tbInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    tbInfo.size = byteSize;
    SDL_GPUTransferBuffer* dlBuf = SDL_CreateGPUTransferBuffer(device_, &tbInfo);
    if (!dlBuf) return false;

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
    SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureRegion src{};
    src.texture = tex;
    src.w = w;
    src.h = h;
    src.d = 1;
    SDL_GPUTextureTransferInfo dst{};
    dst.transfer_buffer = dlBuf;
    dst.pixels_per_row = w;
    dst.rows_per_layer = h;
    SDL_DownloadFromGPUTexture(cp, &src, &dst);
    SDL_EndGPUCopyPass(cp);
    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    SDL_WaitForGPUFences(device_, true, &fence, 1);
    SDL_ReleaseGPUFence(device_, fence);

    const uint8_t* pixels = static_cast<const uint8_t*>(SDL_MapGPUTransferBuffer(device_, dlBuf, false));
    bool ok = false;
    if (pixels) {
        bool isBGRA = (swapchainFormat_ == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM ||
                       swapchainFormat_ == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB);
        SDL_PixelFormat sdlFmt = isBGRA ? SDL_PIXELFORMAT_BGRA32 : SDL_PIXELFORMAT_RGBA32;
        SDL_Surface* surf = SDL_CreateSurfaceFrom(static_cast<int>(w), static_cast<int>(h), sdlFmt,
                                                  const_cast<uint8_t*>(pixels), static_cast<int>(w * 4));
        if (surf) {
            ok = SDL_SaveBMP(surf, path.c_str());
            SDL_DestroySurface(surf);
        }
        SDL_UnmapGPUTransferBuffer(device_, dlBuf);
    }
    SDL_ReleaseGPUTransferBuffer(device_, dlBuf);
    return ok;
}

bool GPURenderer::renderFrame(SDL_Window* window,
                              const Camera& cam,
                              const std::vector<GPULayerView>& layers,
                              const float bgRGBA[4],
                              const std::string& captureBMPPath,
                              const std::vector<GPULayerView>* uploadOnlyLayers) {
    ImDrawData* drawData = ImGui::GetDrawData();
    SDL_GPUCommandBuffer* cmdBuf = SDL_AcquireGPUCommandBuffer(device_);
    if (!cmdBuf) return false;

    SDL_GPUTexture* swapchainTex = nullptr;
    Uint32 sw = 0, sh = 0;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmdBuf, window, &swapchainTex, &sw, &sh)) {
        SDL_CancelGPUCommandBuffer(cmdBuf);
        return false;
    }
    if (!swapchainTex || sw == 0 || sh == 0) {
        SDL_SubmitGPUCommandBuffer(cmdBuf);
        return true;
    }

    // Upload dirty tiles before render pass (including offscreen layer caches used for drag previews)
    if (uploadOnlyLayers) {
        std::vector<GPULayerView> uploadSet = layers;
        uploadSet.insert(uploadSet.end(), uploadOnlyLayers->begin(), uploadOnlyLayers->end());
        uploadDirtyTiles(cmdBuf, uploadSet);
    } else {
        uploadDirtyTiles(cmdBuf, layers);
    }
    uploadStrokePreview(cmdBuf);

    // Prepare ImGui draw data before render pass
    if (drawData) {
        ImGui_ImplSDLGPU3_PrepareDrawData(drawData, cmdBuf);
    }

    SDL_GPUTexture* renderTarget = swapchainTex;
    SDL_GPUTexture* offscreenTex = nullptr;
    if (!captureBMPPath.empty()) {
        SDL_GPUTextureCreateInfo rtInfo{};
        rtInfo.type = SDL_GPU_TEXTURETYPE_2D;
        rtInfo.format = swapchainFormat_;
        rtInfo.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
        rtInfo.width = sw;
        rtInfo.height = sh;
        rtInfo.layer_count_or_depth = 1;
        rtInfo.num_levels = 1;
        offscreenTex = SDL_CreateGPUTexture(device_, &rtInfo);
        if (offscreenTex) renderTarget = offscreenTex;
    }

    SDL_GPUColorTargetInfo colorTarget{};
    colorTarget.texture = renderTarget;
    colorTarget.clear_color = {bgRGBA[0], bgRGBA[1], bgRGBA[2], bgRGBA[3]};
    colorTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    colorTarget.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmdBuf, &colorTarget, 1, nullptr);

    // Render sparse RGBA16F tiles for all visible layers
    SDL_GPUBufferBinding vbBind{};
    vbBind.buffer = quadVertexBuffer_;
    vbBind.offset = 0;
    SDL_BindGPUVertexBuffers(pass, 0, &vbBind, 1);

    float cosR = std::cos(cam.rotation);
    float sinR = std::sin(cam.rotation);
    const float vpW = static_cast<float>(sw);
    const float vpH = static_cast<float>(sh);

    for (const auto& lv : layers) {
        if (!lv.visible || !lv.grid || lv.opacity <= 0.001f) continue;

        // Only Normal(0)/Multiply(1)/Screen(2)/Add(4) have pipelines; anything
        // else reaching here (e.g. a live drag preview over a CPU-composited
        // document) falls back to Normal instead of wrapping to Add.
        int blendMode = std::clamp(lv.blendMode, 0, 4);
        if (blendMode == 3) blendMode = 0; // Overlay is handled by CPU compositing in main
        if (lv.blendMode < 0 || lv.blendMode >= 5) blendMode = 0;
        SDL_BindGPUGraphicsPipeline(pass, tilePipelines_[blendMode]);
        SDL_BindGPUVertexBuffers(pass, 0, &vbBind, 1);

        TileFragUniforms fu{};
        fu.opacity = lv.opacity;
        fu.exposure = 1.0f;
        SDL_PushGPUFragmentUniformData(cmdBuf, 0, &fu, sizeof(fu));

        for (const auto& [tk, tilePtr] : lv.grid->tiles()) {
            if (!tilePtr) continue;
            auto it = tileTextures_.find(GPUTileKey{lv.layerId, tk.tx, tk.ty});
            if (it == tileTextures_.end() || !it->second.texture) continue;

            TileVertUniforms vu{};
            vu.viewportSize[0] = vpW;
            vu.viewportSize[1] = vpH;
            vu.camPos[0] = cam.x;
            vu.camPos[1] = cam.y;
            vu.zoom = cam.physicalScale();
            vu.cosRot = cosR;
            vu.sinRot = sinR;
            vu.flipX = cam.flipX ? -1.0f : 1.0f;
            vu.flipY = cam.flipY ? -1.0f : 1.0f;
            vu.opacity = lv.opacity;
            const float baseX = static_cast<float>(tk.tx * kTileSize);
            const float baseY = static_cast<float>(tk.ty * kTileSize);
            vu.tileOrigin[0] = lv.pivotX + (baseX - lv.pivotX) * lv.scaleX + lv.offsetX;
            vu.tileOrigin[1] = lv.pivotY + (baseY - lv.pivotY) * lv.scaleY + lv.offsetY;
            vu.tileSize[0] = static_cast<float>(kTileSize) * lv.scaleX;
            vu.tileSize[1] = static_cast<float>(kTileSize) * lv.scaleY;
            SDL_PushGPUVertexUniformData(cmdBuf, 0, &vu, sizeof(vu));

            SDL_GPUTextureSamplerBinding tsBind{};
            tsBind.texture = it->second.texture;
            tsBind.sampler = tileSampler_;
            SDL_BindGPUFragmentSamplers(pass, 0, &tsBind, 1);

            SDL_DrawGPUPrimitives(pass, 6, 1, 0, 0);
        }

        // Live stroke preview for this layer: drawn right after its tiles so
        // layers above still cover it. Never written back to the document.
        if (!previewDabs_.empty() && previewLayerId_ == lv.layerId && previewDrewLastFrame_ &&
            dabInstanceBuffer_) {
            SDL_GPUGraphicsPipeline* previewPipe =
                previewEraser_ && dabErasePipeline_ ? dabErasePipeline_ : dabPipeline_;
            if (previewPipe) {
                DabVertUniforms dvu{};
                dvu.viewportSize[0] = vpW;
                dvu.viewportSize[1] = vpH;
                dvu.camPos[0] = cam.x;
                dvu.camPos[1] = cam.y;
                dvu.zoom = cam.physicalScale();
                dvu.cosRot = cosR;
                dvu.sinRot = sinR;
                dvu.flipX = cam.flipX ? -1.0f : 1.0f;
                dvu.flipY = cam.flipY ? -1.0f : 1.0f;
                SDL_PushGPUVertexUniformData(cmdBuf, 0, &dvu, sizeof(dvu));

                DabFragUniforms dfu{};
                dfu.color[0] = previewColor_[0];
                dfu.color[1] = previewColor_[1];
                dfu.color[2] = previewColor_[2];
                SDL_PushGPUFragmentUniformData(cmdBuf, 0, &dfu, sizeof(dfu));

                SDL_BindGPUGraphicsPipeline(pass, previewPipe);
                SDL_GPUBufferBinding binds[2]{};
                binds[0].buffer = quadVertexBuffer_;
                binds[0].offset = 0;
                binds[1].buffer = dabInstanceBuffer_;
                binds[1].offset = 0;
                SDL_BindGPUVertexBuffers(pass, 0, binds, 2);
                SDL_DrawGPUPrimitives(pass, 6, static_cast<Uint32>(previewDabs_.size()), 0, 0);
            }
        }
    }

    // Render ImGui Studio UI on top
    if (drawData) {
        ImGui_ImplSDLGPU3_RenderDrawData(drawData, cmdBuf, pass);
    }

    SDL_EndGPURenderPass(pass);

    if (offscreenTex) {
        // Blit offscreen to swapchain as well
        SDL_GPUBlitInfo blit{};
        blit.source.texture = offscreenTex;
        blit.source.w = sw;
        blit.source.h = sh;
        blit.destination.texture = swapchainTex;
        blit.destination.w = sw;
        blit.destination.h = sh;
        blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
        blit.filter = SDL_GPU_FILTER_NEAREST;
        SDL_BlitGPUTexture(cmdBuf, &blit);
    }

    SDL_SubmitGPUCommandBuffer(cmdBuf);

    if (offscreenTex) {
        saveTextureToBMP(offscreenTex, sw, sh, captureBMPPath);
        SDL_ReleaseGPUTexture(device_, offscreenTex);
    }

    return true;
}

void GPURenderer::releasePreviewTexture() {
    if (device_ && previewTex_) {
        SDL_ReleaseGPUTexture(device_, previewTex_);
        previewTex_ = nullptr;
        previewTexW_ = 0;
        previewTexH_ = 0;
    }
}

SDL_GPUTexture* GPURenderer::uploadPreviewRGBA8(const uint8_t* rgba, int32_t w, int32_t h) {
    if (!device_ || !rgba || w <= 0 || h <= 0) return nullptr;
    if (!previewTex_ || previewTexW_ != w || previewTexH_ != h) {
        releasePreviewTexture();
        SDL_GPUTextureCreateInfo texInfo{};
        texInfo.type = SDL_GPU_TEXTURETYPE_2D;
        texInfo.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        texInfo.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        texInfo.width = static_cast<Uint32>(w);
        texInfo.height = static_cast<Uint32>(h);
        texInfo.layer_count_or_depth = 1;
        texInfo.num_levels = 1;
        previewTex_ = SDL_CreateGPUTexture(device_, &texInfo);
        if (!previewTex_) return nullptr;
        previewTexW_ = w;
        previewTexH_ = h;
    }

    const Uint32 byteSize = static_cast<Uint32>(w) * static_cast<Uint32>(h) * 4u;
    SDL_GPUTransferBufferCreateInfo tbInfo{};
    tbInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tbInfo.size = byteSize;
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(device_, &tbInfo);
    if (!tb) return previewTex_;

    void* mapped = SDL_MapGPUTransferBuffer(device_, tb, false);
    if (mapped) {
        std::memcpy(mapped, rgba, byteSize);
        SDL_UnmapGPUTransferBuffer(device_, tb);
    }

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
    if (cmd) {
        SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTextureTransferInfo src{};
        src.transfer_buffer = tb;
        src.offset = 0;
        src.pixels_per_row = static_cast<Uint32>(w);
        src.rows_per_layer = static_cast<Uint32>(h);
        SDL_GPUTextureRegion dst{};
        dst.texture = previewTex_;
        dst.w = static_cast<Uint32>(w);
        dst.h = static_cast<Uint32>(h);
        dst.d = 1;
        SDL_UploadToGPUTexture(cp, &src, &dst, true); // preview texture is sampled while updates stream in: cycle like tiles
        SDL_EndGPUCopyPass(cp);
        SDL_SubmitGPUCommandBuffer(cmd);
    }
    SDL_ReleaseGPUTransferBuffer(device_, tb);
    return previewTex_;
}

} // namespace canvas
