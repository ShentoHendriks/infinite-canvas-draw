#pragma once
#include "core/camera.hpp"
#include "core/sparse_tile_grid.hpp"
#include <SDL3/SDL.h>
#include <cstdint>
#include <string>
#include <unordered_map>

namespace canvas {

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
    GPURenderer() = default;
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

    SDL_GPUTexture* uploadPreviewRGBA8(const uint8_t* rgba, int32_t w, int32_t h);
    void releasePreviewTexture();

private:
    struct GPUTileEntry {
        SDL_GPUTexture* texture = nullptr;
        uint64_t uploadedVersion = 0;
    };

    SDL_GPUShader* loadShader(const std::string& baseName,
                              SDL_GPUShaderStage stage,
                              uint32_t numSamplers,
                              uint32_t numUniformBuffers);

    void uploadDirtyTiles(SDL_GPUCommandBuffer* cmdBuf, const std::vector<GPULayerView>& layers);
    bool saveTextureToBMP(SDL_GPUTexture* tex, uint32_t w, uint32_t h, const std::string& path);

    SDL_Window* window_ = nullptr;
    SDL_GPUDevice* device_ = nullptr;
    bool imguiInitialized_ = false;
    bool supportsTileMipmaps_ = false;
    SDL_GPUTextureFormat swapchainFormat_ = SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;
    std::string driverName_;
    std::string shaderDir_;

    SDL_GPUGraphicsPipeline* tilePipelines_[5] = {};
    SDL_GPUBuffer* quadVertexBuffer_ = nullptr;
    SDL_GPUSampler* tileSampler_ = nullptr;
    SDL_GPUTransferBuffer* tileUploadTransfer_ = nullptr;
    size_t tileUploadCapacityTiles_ = 0; // tiles the staging buffer can hold
    // Max tiles uploaded per frame. A 2000px graphite dab (the UI's largest
    // brush) now dirties ~95 tiles per frame; the old 64 cap left the rest
    // showing stale GPU content for several frames -- the blank square
    // patches users saw inside huge strokes. 128 covers the worst case
    // (64MB staging buffer, allocated once).
    static constexpr size_t kUploadBatchTiles = 128;
    SDL_GPUTexture* previewTex_ = nullptr;
    int32_t previewTexW_ = 0;
    int32_t previewTexH_ = 0;

    std::unordered_map<GPUTileKey, GPUTileEntry, GPUTileKeyHash> tileTextures_;
};

} // namespace canvas
