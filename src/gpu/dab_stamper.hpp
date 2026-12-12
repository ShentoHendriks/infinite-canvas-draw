#pragma once
// GPU dab stamping: owns the dab_stamp compute pipeline and the uploaded
// tip/pattern textures it samples. GPURenderer (gpu_dab_stamp.cpp) owns the
// tile-texture sync state machine and calls dispatch() per dab per tile.
#include "core/brush_engine.hpp"
#include <SDL3/SDL.h>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>

namespace canvas {

// Uniform payload for dab_stamp.comp: 12 float4s, std140-packed by index.
// Layout is shared with the three shader twins; see packUniforms.
struct GpuDabUniforms {
    float v[48] = {};
};

class DabStamper {
public:
    bool init(SDL_GPUDevice* device, const std::string& shaderDir);
    void shutdown(SDL_GPUDevice* device);

    bool supported() const noexcept { return pipeline_ != nullptr; }

    // Cached GPU textures for a brush tip / pattern bitmap (uploaded with a
    // full mip chain on first use). The cache holds a shared_ptr to the
    // bitmap so its address cannot be recycled by a different tip while an
    // entry lives. Nullptr on allocation failure.
    SDL_GPUTexture* tipTexture(SDL_GPUDevice* device,
                               const std::shared_ptr<const BrushTipBitmap>& holder);
    SDL_GPUTexture* patternTexture(SDL_GPUDevice* device,
                                   const std::shared_ptr<const BrushTextureBitmap>& holder);

    static GpuDabUniforms packUniforms(const BrushEngine::ResolvedDab& rd,
                                       int32_t tileX0, int32_t tileY0);

    // Upload a batch of packed dabs to the compute storage buffer before
    // calling dispatchTile(). Returns false on allocation failure.
    bool uploadDabs(SDL_GPUDevice* device, SDL_GPUCommandBuffer* cmd,
                    const std::vector<GpuDabUniforms>& dabs);

    // Dispatch a contiguous range [dabStart, dabStart + dabCount) of uploaded
    // dabs into one tile texture (16x16 groups of 16x16 threads cover the
    // 256x256 tile). Opens and closes its own compute pass with the tile bound
    // as the read-write storage texture.
    void dispatchTile(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* tileTex,
                      int32_t tileX0, int32_t tileY0,
                      uint32_t dabStart, uint32_t dabCount,
                      SDL_GPUTexture* tipTex, SDL_GPUTexture* patternTex);

private:
    struct TextureEntry {
        std::shared_ptr<const void> holder; // keeps the bitmap (and its address) alive
        SDL_GPUTexture* texture = nullptr;
        int32_t w = 0, h = 0;
    };

    bool uploadTexture(SDL_GPUDevice* device, SDL_GPUTexture* tex, const uint8_t* data,
                       size_t bytes, int32_t w, int32_t h, bool generateMips);
    void releaseCache(SDL_GPUDevice* device,
                      std::unordered_map<const void*, TextureEntry>& cache);

    SDL_GPUComputePipeline* pipeline_ = nullptr;
    SDL_GPUSampler* tipSampler_ = nullptr;
    SDL_GPUSampler* patternSampler_ = nullptr;
    SDL_GPUTexture* dummyTip_ = nullptr;
    SDL_GPUTexture* dummyPattern_ = nullptr;
    SDL_GPUBuffer* dabBuffer_ = nullptr;
    SDL_GPUTransferBuffer* dabTransfer_ = nullptr;
    size_t dabBufferCapacity_ = 0;
    std::unordered_map<const void*, TextureEntry> tipCache_;
    std::unordered_map<const void*, TextureEntry> patternCache_;
};

} // namespace canvas
