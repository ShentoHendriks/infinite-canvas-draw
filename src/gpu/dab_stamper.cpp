#include "gpu/dab_stamper.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>

namespace canvas {

namespace {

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

uint32_t fullMipLevels(int32_t w, int32_t h) {
    uint32_t levels = 1;
    for (int32_t m = std::max(w, h); m > 1; m >>= 1) ++levels;
    return levels;
}

SDL_GPUTexture* makeDummyTexture(SDL_GPUDevice* device, SDL_GPUTextureFormat format, SDL_GPUTextureUsageFlags usage) {
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = format;
    info.usage = usage;
    info.width = 1;
    info.height = 1;
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    return SDL_CreateGPUTexture(device, &info);
}

} // namespace

bool DabStamper::init(SDL_GPUDevice* device, const std::string& shaderDir) {
    const SDL_GPUShaderFormat supported = SDL_GetGPUShaderFormats(device);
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
        return false;
    }
    const std::string path = shaderDir + "/dab_stamp.comp" + ext;
    const std::vector<uint8_t> code = readBinaryFile(path);
    if (code.empty()) {
        std::fprintf(stderr, "Missing dab stamp shader: %s (GPU dab stamping disabled)\n", path.c_str());
        return false;
    }

    SDL_GPUComputePipelineCreateInfo info{};
    info.code_size = code.size();
    info.code = code.data();
    info.entrypoint = entry;
    info.format = fmt;
    info.num_samplers = 2;
    info.num_readonly_storage_textures = 0;
    info.num_readonly_storage_buffers = 1;
    info.num_readwrite_storage_textures = 1;
    info.num_uniform_buffers = 1;
    info.threadcount_x = 16;
    info.threadcount_y = 16;
    info.threadcount_z = 1;
    pipeline_ = SDL_CreateGPUComputePipeline(device, &info);
    if (!pipeline_) {
        std::fprintf(stderr, "SDL_CreateGPUComputePipeline (dab_stamp) failed: %s\n", SDL_GetError());
        return false;
    }

    SDL_GPUSamplerCreateInfo tipSamp{};
    tipSamp.min_filter = SDL_GPU_FILTER_LINEAR;
    tipSamp.mag_filter = SDL_GPU_FILTER_LINEAR;
    tipSamp.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
    tipSamp.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    tipSamp.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    tipSamp.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    tipSampler_ = SDL_CreateGPUSampler(device, &tipSamp);

    SDL_GPUSamplerCreateInfo patSamp = tipSamp;
    patSamp.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
    patSamp.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
    patSamp.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
    patternSampler_ = SDL_CreateGPUSampler(device, &patSamp);

    dummyTip_ = makeDummyTexture(device, SDL_GPU_TEXTUREFORMAT_R8_UNORM,
                                 SDL_GPU_TEXTUREUSAGE_SAMPLER);
    dummyPattern_ = makeDummyTexture(device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                     SDL_GPU_TEXTUREUSAGE_SAMPLER);
    if (!tipSampler_ || !patternSampler_ || !dummyTip_ || !dummyPattern_) {
        std::fprintf(stderr, "DabStamper resource creation failed: %s\n", SDL_GetError());
        shutdown(device);
        return false;
    }
    return true;
}

void DabStamper::releaseCache(SDL_GPUDevice* device,
                              std::unordered_map<const void*, TextureEntry>& cache) {
    for (auto& [key, entry] : cache) {
        (void)key;
        if (entry.texture) SDL_ReleaseGPUTexture(device, entry.texture);
    }
    cache.clear();
}

void DabStamper::shutdown(SDL_GPUDevice* device) {
    if (!device) return;
    releaseCache(device, tipCache_);
    releaseCache(device, patternCache_);
    if (dummyTip_) { SDL_ReleaseGPUTexture(device, dummyTip_); dummyTip_ = nullptr; }
    if (dummyPattern_) { SDL_ReleaseGPUTexture(device, dummyPattern_); dummyPattern_ = nullptr; }
    if (dabBuffer_) { SDL_ReleaseGPUBuffer(device, dabBuffer_); dabBuffer_ = nullptr; }
    if (dabTransfer_) { SDL_ReleaseGPUTransferBuffer(device, dabTransfer_); dabTransfer_ = nullptr; }
    dabBufferCapacity_ = 0;
    if (tipSampler_) { SDL_ReleaseGPUSampler(device, tipSampler_); tipSampler_ = nullptr; }
    if (patternSampler_) { SDL_ReleaseGPUSampler(device, patternSampler_); patternSampler_ = nullptr; }
    if (pipeline_) { SDL_ReleaseGPUComputePipeline(device, pipeline_); pipeline_ = nullptr; }
}

bool DabStamper::uploadTexture(SDL_GPUDevice* device, SDL_GPUTexture* tex, const uint8_t* data,
                               size_t bytes, int32_t w, int32_t h, bool generateMips) {
    SDL_GPUTransferBufferCreateInfo tbInfo{};
    tbInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tbInfo.size = static_cast<Uint32>(bytes);
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(device, &tbInfo);
    if (!tb) return false;
    void* mapped = SDL_MapGPUTransferBuffer(device, tb, false);
    if (!mapped) {
        SDL_ReleaseGPUTransferBuffer(device, tb);
        return false;
    }
    std::memcpy(mapped, data, bytes);
    SDL_UnmapGPUTransferBuffer(device, tb);

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureTransferInfo src{};
    src.transfer_buffer = tb;
    src.pixels_per_row = static_cast<Uint32>(w);
    src.rows_per_layer = static_cast<Uint32>(h);
    SDL_GPUTextureRegion dst{};
    dst.texture = tex;
    dst.w = static_cast<Uint32>(w);
    dst.h = static_cast<Uint32>(h);
    dst.d = 1;
    SDL_UploadToGPUTexture(copy, &src, &dst, false);
    SDL_EndGPUCopyPass(copy);
    if (generateMips) SDL_GenerateMipmapsForGPUTexture(cmd, tex);
    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    if (fence) {
        SDL_WaitForGPUFences(device, true, &fence, 1);
        SDL_ReleaseGPUFence(device, fence);
    }
    SDL_ReleaseGPUTransferBuffer(device, tb);
    return true;
}

SDL_GPUTexture* DabStamper::tipTexture(SDL_GPUDevice* device,
                                       const std::shared_ptr<const BrushTipBitmap>& holder) {
    if (!holder || !holder->valid()) return nullptr;
    const void* key = holder.get();
    auto it = tipCache_.find(key);
    if (it != tipCache_.end() && it->second.w == holder->width && it->second.h == holder->height) {
        return it->second.texture;
    }
    if (it != tipCache_.end()) {
        if (it->second.texture) SDL_ReleaseGPUTexture(device, it->second.texture);
        tipCache_.erase(it);
    }
    if (tipCache_.size() >= 64) releaseCache(device, tipCache_);

    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
    info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    info.width = static_cast<Uint32>(holder->width);
    info.height = static_cast<Uint32>(holder->height);
    info.layer_count_or_depth = 1;
    info.num_levels = fullMipLevels(holder->width, holder->height);
    SDL_GPUTexture* tex = SDL_CreateGPUTexture(device, &info);
    if (!tex) return nullptr;
    if (!uploadTexture(device, tex, holder->alpha.data(), holder->alpha.size(),
                       holder->width, holder->height, info.num_levels > 1)) {
        SDL_ReleaseGPUTexture(device, tex);
        return nullptr;
    }
    TextureEntry entry;
    entry.holder = std::shared_ptr<const void>(holder);
    entry.texture = tex;
    entry.w = holder->width;
    entry.h = holder->height;
    tipCache_.emplace(key, std::move(entry));
    return tex;
}

SDL_GPUTexture* DabStamper::patternTexture(SDL_GPUDevice* device,
                                           const std::shared_ptr<const BrushTextureBitmap>& holder) {
    if (!holder || !holder->valid()) return nullptr;
    const void* key = holder.get();
    auto it = patternCache_.find(key);
    if (it != patternCache_.end() && it->second.w == holder->width && it->second.h == holder->height) {
        return it->second.texture;
    }
    if (it != patternCache_.end()) {
        if (it->second.texture) SDL_ReleaseGPUTexture(device, it->second.texture);
        patternCache_.erase(it);
    }
    if (patternCache_.size() >= 64) releaseCache(device, patternCache_);

    // Expand chunky RGB to RGBA8 for one texture format across backends.
    std::vector<uint8_t> rgba(static_cast<size_t>(holder->width) * holder->height * 4u);
    for (size_t i = 0, n = static_cast<size_t>(holder->width) * holder->height; i < n; ++i) {
        rgba[i * 4 + 0] = holder->rgb[i * 3 + 0];
        rgba[i * 4 + 1] = holder->rgb[i * 3 + 1];
        rgba[i * 4 + 2] = holder->rgb[i * 3 + 2];
        rgba[i * 4 + 3] = 255;
    }
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    info.width = static_cast<Uint32>(holder->width);
    info.height = static_cast<Uint32>(holder->height);
    info.layer_count_or_depth = 1;
    info.num_levels = fullMipLevels(holder->width, holder->height);
    SDL_GPUTexture* tex = SDL_CreateGPUTexture(device, &info);
    if (!tex) return nullptr;
    if (!uploadTexture(device, tex, rgba.data(), rgba.size(), holder->width, holder->height,
                       info.num_levels > 1)) {
        SDL_ReleaseGPUTexture(device, tex);
        return nullptr;
    }
    TextureEntry entry;
    entry.holder = std::shared_ptr<const void>(holder);
    entry.texture = tex;
    entry.w = holder->width;
    entry.h = holder->height;
    patternCache_.emplace(key, std::move(entry));
    return tex;
}

GpuDabUniforms DabStamper::packUniforms(const BrushEngine::ResolvedDab& rd,
                                        int32_t tileX0, int32_t tileY0) {
    GpuDabUniforms u{};
    auto set4 = [&](int slot, float x, float y, float z, float w) {
        u.v[slot * 4 + 0] = x;
        u.v[slot * 4 + 1] = y;
        u.v[slot * 4 + 2] = z;
        u.v[slot * 4 + 3] = w;
    };
    const float footMax = std::max(rd.footX, rd.footY);
    // Supersampling mirrors the CPU loop: analytic tips 4x/2x at small sizes,
    // custom tips 2x only when magnified (the summed-area path is 1x; the mip
    // box sample replaces it here).
    int ss = 1;
    if (rd.hasCustomTip) {
        ss = footMax > 1.0f ? 1 : 2;
    } else if (rd.effSize <= 20.0f) {
        ss = 4;
    } else if (rd.effSize <= 64.0f) {
        ss = 2;
    }
    int32_t tipW = 1, tipH = 1, mipLevel = 0, maxLevel = 0;
    if (rd.hasCustomTip && rd.tipHolder) {
        tipW = rd.tipHolder->width;
        tipH = rd.tipHolder->height;
        maxLevel = static_cast<int32_t>(fullMipLevels(tipW, tipH)) - 1;
        if (footMax > 2.0f) {
            const float lvl = std::floor(std::log2(footMax)) - 1.0f;
            mipLevel = std::clamp(static_cast<int32_t>(lvl), 0, maxLevel);
        }
    }
    float patLevel = 0.0f;
    if (rd.hasTexture && rd.texture) {
        const float dens = std::max(static_cast<float>(rd.texture->width) / rd.texture->tileW,
                                    static_cast<float>(rd.texture->height) / rd.texture->tileH);
        if (dens > 1.0f) {
            const int32_t patMax = static_cast<int32_t>(fullMipLevels(rd.texture->width, rd.texture->height)) - 1;
            patLevel = std::min(std::log2(dens), static_cast<float>(patMax));
        }
    }

    set4(0, rd.cx, rd.cy, rd.radius, 1.0f / rd.radius);
    set4(1, rd.cosA, rd.sinA, rd.roundness, rd.maxDist);
    set4(2, rd.effAlpha, rd.hardness, rd.pressureCurved, rd.effSize);
    set4(3, rd.colorR, rd.colorG, rd.colorB, static_cast<float>(static_cast<int>(rd.tip)));
    set4(4, rd.hasCustomTip ? 1.0f : 0.0f, rd.tipAspectX, rd.tipAspectY, footMax);
    set4(5, rd.hasTexture ? 1.0f : 0.0f, rd.texDepth01, static_cast<float>(rd.texBlendMode),
         rd.texLegacyTip ? 1.0f : 0.0f);
    set4(6, rd.texture ? rd.texture->tileW : 1.0f, rd.texture ? rd.texture->tileH : 1.0f,
         rd.texBrightness, rd.texContrast);
    set4(7, rd.texInvert ? 1.0f : 0.0f, rd.eraser ? 1.0f : 0.0f, rd.alphaLock ? 1.0f : 0.0f,
         static_cast<float>(ss));
    set4(8, static_cast<float>(tileX0), static_cast<float>(tileY0), static_cast<float>(tipW),
         static_cast<float>(tipH));
    set4(9, rd.clip.enabled ? static_cast<float>(rd.clip.x) : 0.0f,
         rd.clip.enabled ? static_cast<float>(rd.clip.y) : 0.0f,
         rd.clip.enabled ? static_cast<float>(rd.clip.w) : -1.0f,
         static_cast<float>(rd.clip.h));
    set4(10, static_cast<float>(rd.minX), static_cast<float>(rd.minY), static_cast<float>(rd.maxX),
         static_cast<float>(rd.maxY));
    set4(11, static_cast<float>(mipLevel), static_cast<float>(maxLevel), patLevel, 0.0f);
    return u;
}

bool DabStamper::uploadDabs(SDL_GPUDevice* device, SDL_GPUCommandBuffer* cmd,
                            const std::vector<GpuDabUniforms>& dabs) {
    if (dabs.empty()) return true;
    const size_t bytes = dabs.size() * sizeof(GpuDabUniforms);
    if (!dabBuffer_ || dabBufferCapacity_ < bytes) {
        const size_t allocBytes = std::max(bytes, size_t(64) * sizeof(GpuDabUniforms));
        if (dabBuffer_) SDL_ReleaseGPUBuffer(device, dabBuffer_);
        if (dabTransfer_) SDL_ReleaseGPUTransferBuffer(device, dabTransfer_);
        SDL_GPUBufferCreateInfo bInfo{};
        bInfo.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
        bInfo.size = static_cast<Uint32>(allocBytes);
        dabBuffer_ = SDL_CreateGPUBuffer(device, &bInfo);
        SDL_GPUTransferBufferCreateInfo tbInfo{};
        tbInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        tbInfo.size = static_cast<Uint32>(allocBytes);
        dabTransfer_ = SDL_CreateGPUTransferBuffer(device, &tbInfo);
        dabBufferCapacity_ = (dabBuffer_ && dabTransfer_) ? allocBytes : 0;
        if (!dabBuffer_ || !dabTransfer_) return false;
    }
    void* mapped = SDL_MapGPUTransferBuffer(device, dabTransfer_, true);
    if (!mapped) return false;
    std::memcpy(mapped, dabs.data(), bytes);
    SDL_UnmapGPUTransferBuffer(device, dabTransfer_);

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTransferBufferLocation src{};
    src.transfer_buffer = dabTransfer_;
    src.offset = 0;
    SDL_GPUBufferRegion dst{};
    dst.buffer = dabBuffer_;
    dst.offset = 0;
    dst.size = static_cast<Uint32>(bytes);
    SDL_UploadToGPUBuffer(copy, &src, &dst, true);
    SDL_EndGPUCopyPass(copy);
    return true;
}

void DabStamper::dispatchTile(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* tileTex,
                              int32_t tileX0, int32_t tileY0,
                              uint32_t dabStart, uint32_t dabCount,
                              SDL_GPUTexture* tipTex, SDL_GPUTexture* patternTex) {
    SDL_GPUStorageTextureReadWriteBinding rw{};
    rw.texture = tileTex;
    rw.mip_level = 0;
    rw.layer = 0;
    rw.cycle = false;
    SDL_GPUComputePass* pass = SDL_BeginGPUComputePass(cmd, &rw, 1, nullptr, 0);
    SDL_BindGPUComputePipeline(pass, pipeline_);
    SDL_GPUTextureSamplerBinding binds[2] = {
        {tipTex ? tipTex : dummyTip_, tipSampler_},
        {patternTex ? patternTex : dummyPattern_, patternSampler_},
    };
    SDL_BindGPUComputeSamplers(pass, 0, binds, 2);
    SDL_BindGPUComputeStorageBuffers(pass, 0, &dabBuffer_, 1);
    const float tileInfo[4] = {
        static_cast<float>(tileX0),
        static_cast<float>(tileY0),
        static_cast<float>(dabStart),
        static_cast<float>(dabCount),
    };
    SDL_PushGPUComputeUniformData(cmd, 0, tileInfo, sizeof(tileInfo));
    SDL_DispatchGPUCompute(pass, static_cast<Uint32>(kTileSize / 16),
                           static_cast<Uint32>(kTileSize / 16), 1);
    SDL_EndGPUComputePass(pass);
}

} // namespace canvas
