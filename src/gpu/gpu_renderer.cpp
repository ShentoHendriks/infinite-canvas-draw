#include "gpu/gpu_renderer.hpp"
#include "gpu/dab_stamper.hpp"
#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlgpu3.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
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

struct TileInstance {
    float origin[2];
    float size[2];
};

struct alignas(16) TileVertUniforms {
    float viewportSize[2];
    float camPos[2];
    float zoom;
    float cosRot;
    float sinRot;
    float flipX;
    float flipY;
    float pad[3];
};

struct alignas(16) TileFragUniforms {
    float opacity;
    float exposure;
    float pad[2];
};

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

GPURenderer::GPURenderer() = default;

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

    const bool gpuDebug = std::getenv("ATELIER_GPU_DEBUG") != nullptr;
    device_ = SDL_CreateGPUDevice(availableFormats, gpuDebug, nullptr);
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

    // Double-buffered staging slots for tile uploads (kUploadBatchTiles * 512 KB each).
    // Fixed capacity keeps peak upload staging bounded at 32 MB even on huge project opens.
    SDL_GPUTransferBufferCreateInfo tileTbInfo{};
    tileTbInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tileTbInfo.size = static_cast<Uint32>(kUploadBatchTiles * kTilePixelCount * sizeof(RGBA16F));
    for (size_t s = 0; s < kUploadSlots; ++s) {
        tileUploadTransfer_[s] = SDL_CreateGPUTransferBuffer(device_, &tileTbInfo);
    }
    tileUploadCapacityTiles_ = tileUploadTransfer_[0] ? kUploadBatchTiles : 0;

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

    // Probe compute-storage support on the exact tile texture configuration
    // (sampler + color target + simultaneous storage read/write, with and
    // without the mip chain). Failure just disables GPU dab stamping; tile
    // textures then keep their pre-compute usage flags.
    {
        auto probeStorage = [&](uint32_t levels) {
            SDL_GPUTextureCreateInfo pi{};
            pi.type = SDL_GPU_TEXTURETYPE_2D;
            pi.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
            pi.usage = (supportsTileMipmaps_
                            ? (SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET)
                            : SDL_GPU_TEXTUREUSAGE_SAMPLER) |
                       SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_SIMULTANEOUS_READ_WRITE;
            pi.width = static_cast<Uint32>(kTileSize);
            pi.height = static_cast<Uint32>(kTileSize);
            pi.layer_count_or_depth = 1;
            pi.num_levels = levels;
            SDL_GPUTexture* t = SDL_CreateGPUTexture(device_, &pi);
            if (!t) return false;
            SDL_ReleaseGPUTexture(device_, t);
            return true;
        };
        if (supportsTileMipmaps_ && probeStorage(5)) {
            tileStorageSupported_ = true;
            tileStorageMips_ = true;
        } else if (probeStorage(1)) {
            tileStorageSupported_ = true;
        }
    }
    if (tileStorageSupported_) {
        dabStamper_ = std::make_unique<DabStamper>();
        if (!dabStamper_->init(device_, shaderDir_)) dabStamper_.reset();
    }

    // Load shaders and build tile graphics pipeline
    SDL_GPUShader* vs = loadShader("tile_quad.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
    SDL_GPUShader* fs = loadShader("tile_quad.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
    if (!vs || !fs) {
        std::fprintf(stderr, "Failed to load tile shaders from %s\n", shaderDir_.c_str());
        if (vs) SDL_ReleaseGPUShader(device_, vs);
        if (fs) SDL_ReleaseGPUShader(device_, fs);
        return false;
    }

    SDL_GPUVertexBufferDescription vbDescs[2]{};
    vbDescs[0].slot = 0;
    vbDescs[0].pitch = sizeof(QuadVertex);
    vbDescs[0].input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
    vbDescs[1].slot = 1;
    vbDescs[1].pitch = sizeof(TileInstance);
    vbDescs[1].input_rate = SDL_GPU_VERTEXINPUTRATE_INSTANCE;

    SDL_GPUVertexAttribute attrs[4]{};
    attrs[0].location = 0;
    attrs[0].buffer_slot = 0;
    attrs[0].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attrs[0].offset = 0;
    attrs[1].location = 1;
    attrs[1].buffer_slot = 0;
    attrs[1].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attrs[1].offset = sizeof(float) * 2;
    attrs[2].location = 2;
    attrs[2].buffer_slot = 1;
    attrs[2].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attrs[2].offset = 0;
    attrs[3].location = 3;
    attrs[3].buffer_slot = 1;
    attrs[3].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attrs[3].offset = sizeof(float) * 2;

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
    pipeInfo.vertex_input_state.vertex_buffer_descriptions = vbDescs;
    pipeInfo.vertex_input_state.num_vertex_buffers = 2;
    pipeInfo.vertex_input_state.vertex_attributes = attrs;
    pipeInfo.vertex_input_state.num_vertex_attributes = 4;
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
    for (auto*& pipeline : tilePipelines_) {
        if (pipeline) { SDL_ReleaseGPUGraphicsPipeline(device_, pipeline); pipeline = nullptr; }
    }
    if (quadVertexBuffer_) { SDL_ReleaseGPUBuffer(device_, quadVertexBuffer_); quadVertexBuffer_ = nullptr; }
    if (tileInstanceBuffer_) { SDL_ReleaseGPUBuffer(device_, tileInstanceBuffer_); tileInstanceBuffer_ = nullptr; }
    if (tileInstanceTransfer_) { SDL_ReleaseGPUTransferBuffer(device_, tileInstanceTransfer_); tileInstanceTransfer_ = nullptr; }
    tileInstanceCapacity_ = 0;
    if (tileSampler_) { SDL_ReleaseGPUSampler(device_, tileSampler_); tileSampler_ = nullptr; }
    for (size_t s = 0; s < kUploadSlots; ++s) {
        if (tileUploadTransfer_[s]) {
            SDL_ReleaseGPUTransferBuffer(device_, tileUploadTransfer_[s]);
            tileUploadTransfer_[s] = nullptr;
        }
    }
    tileUploadCapacityTiles_ = 0;
    if (stampUploadTransfer_) { SDL_ReleaseGPUTransferBuffer(device_, stampUploadTransfer_); stampUploadTransfer_ = nullptr; stampUploadCapacity_ = 0; }
    if (stampDownloadTransfer_) { SDL_ReleaseGPUTransferBuffer(device_, stampDownloadTransfer_); stampDownloadTransfer_ = nullptr; stampDownloadCapacity_ = 0; }
    if (dabStamper_) { dabStamper_->shutdown(device_); dabStamper_.reset(); }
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

    // Collect visible tile instances and upload them once in a single vertex
    // instance buffer so we push vertex uniforms only ONCE per frame (avoids
    // SDL3 D3D12's 32 KB uniform-buffer rollover corruption at draw #127/254/...).
    const float cosR = std::cos(cam.rotation);
    const float sinR = std::sin(cam.rotation);
    const float flipX = cam.flipX ? -1.0f : 1.0f;
    const float flipY = cam.flipY ? -1.0f : 1.0f;
    const float zoom = cam.physicalScale();
    const float vpW = static_cast<float>(sw);
    const float vpH = static_cast<float>(sh);

    auto projectToScreen = [&](float wx, float wy) -> std::pair<float, float> {
        const float rx = (wx - cam.x) * flipX;
        const float ry = (wy - cam.y) * flipY;
        const float sx = (rx * cosR - ry * sinR) * zoom + vpW * 0.5f;
        const float sy = (rx * sinR + ry * cosR) * zoom + vpH * 0.5f;
        return {sx, sy};
    };

    struct LayerDrawRange {
        int blendMode = 0;
        float opacity = 1.0f;
        uint32_t start = 0;
        uint32_t count = 0;
    };
    std::vector<TileInstance> instances;
    std::vector<SDL_GPUTexture*> instanceTextures;
    std::vector<LayerDrawRange> layerRanges;
    layerRanges.reserve(layers.size());

    for (const auto& lv : layers) {
        if (!lv.visible || !lv.grid || lv.opacity <= 0.001f) continue;

        int blendMode = std::clamp(lv.blendMode, 0, 4);
        if (blendMode == 3) blendMode = 0; // Overlay is handled by CPU compositing in main
        if (lv.blendMode < 0 || lv.blendMode >= 5) blendMode = 0;

        const uint32_t startIdx = static_cast<uint32_t>(instances.size());
        const float tileW = static_cast<float>(kTileSize) * lv.scaleX;
        const float tileH = static_cast<float>(kTileSize) * lv.scaleY;

        for (const auto& [tk, tilePtr] : lv.grid->tiles()) {
            if (!tilePtr) continue;
            auto it = tileTextures_.find(GPUTileKey{lv.layerId, tk.tx, tk.ty});
            if (it == tileTextures_.end() || !it->second.texture) continue;

            const float baseX = static_cast<float>(tk.tx * kTileSize);
            const float baseY = static_cast<float>(tk.ty * kTileSize);
            const float ox = lv.pivotX + (baseX - lv.pivotX) * lv.scaleX + lv.offsetX;
            const float oy = lv.pivotY + (baseY - lv.pivotY) * lv.scaleY + lv.offsetY;

            // Frustum-cull tiles completely outside the viewport.
            auto [s0x, s0y] = projectToScreen(ox, oy);
            auto [s1x, s1y] = projectToScreen(ox + tileW, oy);
            auto [s2x, s2y] = projectToScreen(ox + tileW, oy + tileH);
            auto [s3x, s3y] = projectToScreen(ox, oy + tileH);
            const float minSx = std::min({s0x, s1x, s2x, s3x});
            const float maxSx = std::max({s0x, s1x, s2x, s3x});
            const float minSy = std::min({s0y, s1y, s2y, s3y});
            const float maxSy = std::max({s0y, s1y, s2y, s3y});
            if (maxSx < 0.0f || minSx > vpW || maxSy < 0.0f || minSy > vpH) continue;

            TileInstance inst{};
            inst.origin[0] = ox;
            inst.origin[1] = oy;
            inst.size[0] = tileW;
            inst.size[1] = tileH;
            instances.push_back(inst);
            instanceTextures.push_back(it->second.texture);
        }

        const uint32_t cnt = static_cast<uint32_t>(instances.size()) - startIdx;
        if (cnt > 0) {
            layerRanges.push_back({blendMode, lv.opacity, startIdx, cnt});
        }
    }

    bool instancesReady = false;
    if (!instances.empty()) {
        const size_t bytes = instances.size() * sizeof(TileInstance);
        if (!tileInstanceBuffer_ || !tileInstanceTransfer_ || tileInstanceCapacity_ < bytes) {
            const size_t allocBytes = std::max(bytes, size_t(256) * sizeof(TileInstance));
            if (tileInstanceBuffer_) SDL_ReleaseGPUBuffer(device_, tileInstanceBuffer_);
            if (tileInstanceTransfer_) SDL_ReleaseGPUTransferBuffer(device_, tileInstanceTransfer_);
            SDL_GPUBufferCreateInfo bInfo{};
            bInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
            bInfo.size = static_cast<Uint32>(allocBytes);
            tileInstanceBuffer_ = SDL_CreateGPUBuffer(device_, &bInfo);
            SDL_GPUTransferBufferCreateInfo tbInfo{};
            tbInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
            tbInfo.size = static_cast<Uint32>(allocBytes);
            tileInstanceTransfer_ = SDL_CreateGPUTransferBuffer(device_, &tbInfo);
            tileInstanceCapacity_ = (tileInstanceBuffer_ && tileInstanceTransfer_) ? allocBytes : 0;
        }
        if (tileInstanceBuffer_ && tileInstanceTransfer_ && tileInstanceCapacity_ >= bytes) {
            void* mapped = SDL_MapGPUTransferBuffer(device_, tileInstanceTransfer_, true);
            if (mapped) {
                std::memcpy(mapped, instances.data(), bytes);
                SDL_UnmapGPUTransferBuffer(device_, tileInstanceTransfer_);
                SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(cmdBuf);
                SDL_GPUTransferBufferLocation src{};
                src.transfer_buffer = tileInstanceTransfer_;
                src.offset = 0;
                SDL_GPUBufferRegion dst{};
                dst.buffer = tileInstanceBuffer_;
                dst.offset = 0;
                dst.size = static_cast<Uint32>(bytes);
                SDL_UploadToGPUBuffer(copyPass, &src, &dst, true);
                SDL_EndGPUCopyPass(copyPass);
                instancesReady = true;
            }
        }
    }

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
    if (instancesReady && !layerRanges.empty()) {
        SDL_GPUBufferBinding vbBinds[2]{};
        vbBinds[0].buffer = quadVertexBuffer_;
        vbBinds[0].offset = 0;
        vbBinds[1].buffer = tileInstanceBuffer_;
        vbBinds[1].offset = 0;

        TileVertUniforms vu{};
        vu.viewportSize[0] = vpW;
        vu.viewportSize[1] = vpH;
        vu.camPos[0] = cam.x;
        vu.camPos[1] = cam.y;
        vu.zoom = zoom;
        vu.cosRot = cosR;
        vu.sinRot = sinR;
        vu.flipX = flipX;
        vu.flipY = flipY;
        SDL_PushGPUVertexUniformData(cmdBuf, 0, &vu, sizeof(vu));

        for (const auto& range : layerRanges) {
            SDL_BindGPUGraphicsPipeline(pass, tilePipelines_[range.blendMode]);
            SDL_BindGPUVertexBuffers(pass, 0, vbBinds, 2);

            TileFragUniforms fu{};
            fu.opacity = range.opacity;
            fu.exposure = 1.0f;
            SDL_PushGPUFragmentUniformData(cmdBuf, 0, &fu, sizeof(fu));

            for (uint32_t idx = range.start; idx < range.start + range.count; ++idx) {
                SDL_GPUTextureSamplerBinding tsBind{};
                tsBind.texture = instanceTextures[idx];
                tsBind.sampler = tileSampler_;
                SDL_BindGPUFragmentSamplers(pass, 0, &tsBind, 1);

                SDL_DrawGPUPrimitives(pass, 6, 1, 0, idx);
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
