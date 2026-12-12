#pragma once
#include "core/brush_engine.hpp"
#include "core/camera.hpp"
#include "core/sparse_tile_grid.hpp"
#include <SDL3/SDL.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace canvas {

class DabStamper;

struct GPULayerView {
    uint64_t layerId = 0;
    const SparseTileGrid* grid = nullptr;
    float opacity = 1.0f;
    bool visible = true;
    // Optional live canvas-space transform used while dragging an image layer.
    float scaleX = 1.0f;
    float scaleY = 1.0f;
    float pivotX = 0.0f;
    float pivotY = 0.0f;
    float offsetX = 0.0f;
    float offsetY = 0.0f;
    int blendMode = 0; // canvas::BlendMode; fast path currently draws Normal layers
};

struct GPUTileKey {
    uint64_t layerId = 0;
    int32_t tx = 0;
    int32_t ty = 0;

    bool operator==(const GPUTileKey& o) const noexcept {
        return layerId == o.layerId && tx == o.tx && ty == o.ty;
    }
};

struct GPUTileKeyHash {
    size_t operator()(const GPUTileKey& k) const noexcept {
        size_t h = TileKeyHash{}(TileKey{k.tx, k.ty});
        h ^= std::hash<uint64_t>{}(k.layerId) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        return h;
    }
};

class GPURenderer {
public:
    GPURenderer();
    ~GPURenderer();

    bool init(SDL_Window* window, const std::string& shaderDir);
    void shutdown();

    SDL_GPUDevice* device() const noexcept { return device_; }
    SDL_GPUTextureFormat swapchainFormat() const noexcept { return swapchainFormat_; }
    const char* driverName() const noexcept { return driverName_.c_str(); }
    size_t uploadedTileCount() const noexcept { return tileTextures_.size(); }

    // Upload dirty tiles and render all visible layers + ImGui draw data.
    // If captureBMPPath is non-empty, renders to an offscreen texture and saves a 24-bit BMP.
    bool renderFrame(SDL_Window* window,
                     const Camera& cam,
                     const std::vector<GPULayerView>& layers,
                     const float bgRGBA[4],
                     const std::string& captureBMPPath = "",
                     const std::vector<GPULayerView>* uploadOnlyLayers = nullptr);

    void releaseLayerTiles(uint64_t layerId);
    void clearAllTileTextures();

    // GPU dab stamping (compute shader direct into tile textures). Stamps
    // resolved dabs accumulated by the caller; onFirstTouch fires once per
    // newly touched tile before any dispatch writes it (undo snapshot).
    // Returns false only when nothing was dispatched (unsupported backend or
    // allocation failure), in which case the caller replays on the CPU.
    bool stampDabsGPU(uint64_t layerId, SparseTileGrid& grid,
                      const std::vector<BrushEngine::ResolvedDab>& dabs,
                      const std::function<void(const TileKey&)>& onFirstTouch);
    bool computeStampSupported() const;
    // Download GPU-stamped tiles back to CPU pixels (unpremultiplied).
    // No-op for tiles that are not stamp-dirty.
    void syncLayerTiles(uint64_t layerId, SparseTileGrid& grid);
    // Drop stamp bookkeeping (after undo/redo/load rewrote CPU tiles).
    void invalidateStamps();

    SDL_GPUTexture* uploadPreviewRGBA8(const uint8_t* rgba, int32_t w, int32_t h);
    void releasePreviewTexture();

private:
    struct GPUTileEntry {
        SDL_GPUTexture* texture = nullptr;
        uint64_t uploadedVersion = 0;
        bool hasMips = false;
        // GPU-stamp sync state: texture holds CPU@stampBaseVersion plus
        // compute stamps while validStamp and tile.version == stampBaseVersion.
        bool validStamp = false;
        uint64_t stampBaseVersion = 0;
    };

    SDL_GPUShader* loadShader(const std::string& baseName,
                              SDL_GPUShaderStage stage,
                              uint32_t numSamplers,
                              uint32_t numUniformBuffers);

    void uploadDirtyTiles(SDL_GPUCommandBuffer* cmdBuf, const std::vector<GPULayerView>& layers);
    bool ensureTileTexture(GPUTileEntry& entry);
    static void premultiplyTilePixels(RGBA16F* dstPx, const RGBA16F* srcPx) noexcept;
    static void premultiplyTileBatch(RGBA16F* mappedBase, const std::vector<const RGBA16F*>& srcTiles);
    bool saveTextureToBMP(SDL_GPUTexture* tex, uint32_t w, uint32_t h, const std::string& path);
    bool ensureStampTileTexture(const GPUTileKey& key, GPUTileEntry& entry);
    bool uploadStampBatch(const std::vector<std::pair<GPUTileEntry*, Tile*>>& tiles);
    void downloadStampBatch(const std::vector<std::pair<GPUTileEntry*, Tile*>>& tiles);

    SDL_Window* window_ = nullptr;
    SDL_GPUDevice* device_ = nullptr;
    bool imguiInitialized_ = false;
    bool supportsTileMipmaps_ = false;
    SDL_GPUTextureFormat swapchainFormat_ = SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;
    std::string driverName_;
    std::string shaderDir_;

    SDL_GPUGraphicsPipeline* tilePipelines_[5] = {};
    SDL_GPUBuffer* quadVertexBuffer_ = nullptr;
    SDL_GPUBuffer* tileInstanceBuffer_ = nullptr;
    SDL_GPUTransferBuffer* tileInstanceTransfer_ = nullptr;
    size_t tileInstanceCapacity_ = 0; // bytes
    SDL_GPUSampler* tileSampler_ = nullptr;
    static constexpr size_t kUploadSlots = 2;
    static constexpr size_t kUploadBatchTiles = 32; // 16 MB per slot (32 MB total fixed cap)
    SDL_GPUTransferBuffer* tileUploadTransfer_[kUploadSlots] = {};
    size_t tileUploadCapacityTiles_ = 0; // tiles each staging slot can hold
    SDL_GPUTexture* previewTex_ = nullptr;
    int32_t previewTexW_ = 0;
    int32_t previewTexH_ = 0;

    // GPU dab stamping state (see gpu_dab_stamp.cpp / dab_stamper.hpp).
    std::unique_ptr<DabStamper> dabStamper_;
    bool tileStorageSupported_ = false; // tile textures accept compute storage writes
    bool tileStorageMips_ = false;      // ... including with a mip chain
    SDL_GPUTransferBuffer* stampUploadTransfer_ = nullptr;
    size_t stampUploadCapacity_ = 0;
    SDL_GPUTransferBuffer* stampDownloadTransfer_ = nullptr;
    size_t stampDownloadCapacity_ = 0;

    std::unordered_map<GPUTileKey, GPUTileEntry, GPUTileKeyHash> tileTextures_;
};

} // namespace canvas
