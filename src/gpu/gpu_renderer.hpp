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

// One dab of the live (uncommitted) stroke preview. Display-only: the CPU
// brush engine still produces the pixels that are saved, exported and picked.
struct StrokePreviewDab {
    float x = 0.0f, y = 0.0f; // canvas-space centre
    float radius = 1.0f;
    float cosA = 1.0f, sinA = 0.0f; // brush angle (cos(-a), sin(-a))
    float roundness = 1.0f;
    float hardness = 0.0f;
    float alpha = 1.0f;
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

    // Live stroke preview: dabs are drawn by the GPU immediately after the
    // owning layer's tiles, so painting never waits for CPU stamping. Set once
    // per frame while the pointer is down; clear when the stroke commits.
    void setStrokePreview(std::vector<StrokePreviewDab> dabs, uint64_t layerId, bool eraser,
                          float r, float g, float b);
    void clearStrokePreview();
    bool strokePreviewDrewLastFrame() const noexcept { return previewDrewLastFrame_; }
    // False when the dab shaders/pipelines are unavailable; callers then fall
    // back to immediate CPU stamping.
    bool strokePreviewSupported() const noexcept { return dabPipeline_ != nullptr; }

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
    void uploadStrokePreview(SDL_GPUCommandBuffer* cmdBuf);
    bool createDabPipelines(SDL_GPUShader* vs, SDL_GPUShader* fs);
    void releaseStrokePreviewResources();
    bool saveTextureToBMP(SDL_GPUTexture* tex, uint32_t w, uint32_t h, const std::string& path);

    SDL_Window* window_ = nullptr;
    SDL_GPUDevice* device_ = nullptr;
    bool imguiInitialized_ = false;
    bool supportsTileMipmaps_ = false;
    SDL_GPUTextureFormat swapchainFormat_ = SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;
    std::string driverName_;
    std::string shaderDir_;

    SDL_GPUGraphicsPipeline* tilePipelines_[5] = {};
    SDL_GPUGraphicsPipeline* dabPipeline_ = nullptr;       // premultiplied source-over
    SDL_GPUGraphicsPipeline* dabErasePipeline_ = nullptr;  // destination-out
    SDL_GPUBuffer* dabInstanceBuffer_ = nullptr;
    SDL_GPUTransferBuffer* dabInstanceTransfer_ = nullptr;
    uint32_t dabInstanceCapacity_ = 0; // instances the buffer can hold
    std::vector<StrokePreviewDab> previewDabs_;
    uint64_t previewLayerId_ = 0;
    bool previewEraser_ = false;
    float previewColor_[3] = {0.0f, 0.0f, 0.0f};
    bool previewDrewLastFrame_ = false;
    SDL_GPUBuffer* quadVertexBuffer_ = nullptr;
    SDL_GPUSampler* tileSampler_ = nullptr;
    SDL_GPUTransferBuffer* tileUploadTransfer_ = nullptr;
    // Per-frame upload budget in bytes. Dirty sub-rects are packed until this
    // is reached; anything left stays dirty for the next frame. 32MB carries
    // the changed rim + newly swept band of several maximum-size brush dabs.
    static constexpr size_t kUploadBudgetBytes = 64u * 1024u * 1024u; // 128 whole tiles
    SDL_GPUTexture* previewTex_ = nullptr;
    int32_t previewTexW_ = 0;
    int32_t previewTexH_ = 0;

    std::unordered_map<GPUTileKey, GPUTileEntry, GPUTileKeyHash> tileTextures_;
};

} // namespace canvas
