// GPURenderer tile upload: fast parallel straight->premultiplied RGBA16F
// conversion and double-buffered ping-pong staging so large project opens
// never allocate unbounded D3D12 upload heaps or silently wrap a cycled
// transfer buffer inside one command buffer.
#include "gpu/gpu_renderer.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <thread>
#include <vector>

namespace canvas {

namespace {

const std::array<float, 65536>& halfToFloatLut() noexcept {
    static const std::array<float, 65536> kLut = []() {
        std::array<float, 65536> lut{};
        for (uint32_t h = 0; h < 65536u; ++h) {
            lut[h] = halfToFloat(static_cast<uint16_t>(h));
        }
        return lut;
    }();
    return kLut;
}

} // namespace

void GPURenderer::premultiplyTilePixels(RGBA16F* dstPx, const RGBA16F* srcPx) noexcept {
    const auto& h2f = halfToFloatLut();
    constexpr uint16_t kHalfOne = 0x3C00u;
    for (size_t i = 0; i < static_cast<size_t>(kTilePixelCount); ++i) {
        const RGBA16F p = srcPx[i];
        if (p.a == 0) {
            dstPx[i] = RGBA16F{};
        } else if (p.a == kHalfOne) {
            dstPx[i] = p;
        } else {
            const float a = h2f[p.a];
            dstPx[i] = RGBA16F{
                floatToHalf(h2f[p.r] * a),
                floatToHalf(h2f[p.g] * a),
                floatToHalf(h2f[p.b] * a),
                p.a
            };
        }
    }
}

void GPURenderer::premultiplyTileBatch(RGBA16F* mappedBase, const std::vector<const RGBA16F*>& srcTiles) {
    const size_t count = srcTiles.size();
    if (count == 0) return;
    // Ensure the static LUT is initialized on one thread before spawning workers.
    (void)halfToFloatLut();

    const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
    const size_t numThreads = (count >= 4) ? std::min<size_t>(hw, count) : 1u;
    if (numThreads <= 1) {
        for (size_t t = 0; t < count; ++t) {
            if (!srcTiles[t]) continue;
            premultiplyTilePixels(mappedBase + t * static_cast<size_t>(kTilePixelCount), srcTiles[t]);
        }
        return;
    }

    std::atomic<size_t> nextIdx{0};
    std::vector<std::thread> workers;
    workers.reserve(numThreads - 1);
    auto runWorker = [&]() {
        for (;;) {
            const size_t t = nextIdx.fetch_add(1, std::memory_order_relaxed);
            if (t >= count) break;
            if (!srcTiles[t]) continue;
            premultiplyTilePixels(mappedBase + t * static_cast<size_t>(kTilePixelCount), srcTiles[t]);
        }
    };
    for (size_t w = 1; w < numThreads; ++w) workers.emplace_back(runWorker);
    runWorker();
    for (auto& th : workers) th.join();
}

bool GPURenderer::ensureTileTexture(GPUTileEntry& entry) {
    if (entry.texture) return true;
    SDL_GPUTextureCreateInfo texInfo{};
    texInfo.type = SDL_GPU_TEXTURETYPE_2D;
    texInfo.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
    texInfo.usage = (supportsTileMipmaps_
                         ? (SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET)
                         : SDL_GPU_TEXTUREUSAGE_SAMPLER) |
                    (tileStorageSupported_
                         ? SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_SIMULTANEOUS_READ_WRITE
                         : SDL_GPUTextureUsageFlags(0));
    texInfo.width = static_cast<Uint32>(kTileSize);
    texInfo.height = static_cast<Uint32>(kTileSize);
    texInfo.layer_count_or_depth = 1;
    entry.hasMips = supportsTileMipmaps_ && (!tileStorageSupported_ || tileStorageMips_);
    texInfo.num_levels = entry.hasMips ? 5u : 1u;
    entry.texture = SDL_CreateGPUTexture(device_, &texInfo);
    entry.uploadedVersion = 0;
    return entry.texture != nullptr;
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

    struct DirtyTile {
        GPUTileKey key;
        Tile* tile;
    };
    std::vector<DirtyTile> dirty;
    for (const auto& lv : layers) {
        if (!lv.visible || !lv.grid) continue;
        for (const auto& [tk, tilePtr] : lv.grid->tiles()) {
            if (!tilePtr) continue;
            GPUTileKey gk{lv.layerId, tk.tx, tk.ty};
            auto it = tileTextures_.find(gk);
            if (it != tileTextures_.end()) {
                GPUTileEntry& entry = it->second;
                // GPU-stamped tile whose CPU version is unchanged: the texture is
                // already current (newer than the CPU pixels). A version bump
                // means the CPU edited the tile since the stamp; reclaim it below.
                if (entry.validStamp && entry.stampBaseVersion == tilePtr->version) continue;
                if (entry.validStamp) entry.validStamp = false;
                if (entry.texture && entry.uploadedVersion == tilePtr->version && !tilePtr->dirtyGPU) {
                    continue;
                }
            }
            dirty.push_back({gk, tilePtr.get()});
        }
    }
    if (dirty.empty() || !tileUploadTransfer_[0] || tileUploadCapacityTiles_ == 0) return;

    const size_t tileBytes = static_cast<size_t>(kTilePixelCount) * sizeof(RGBA16F);
    const size_t chunkCap = tileUploadCapacityTiles_;

    // Small single-chunk update (normal interactive painting): upload inline into the
    // frame's command buffer with a single transfer-buffer map (zero extra submits).
    if (dirty.size() <= chunkCap) {
        const size_t count = dirty.size();
        auto* mapped = static_cast<RGBA16F*>(SDL_MapGPUTransferBuffer(device_, tileUploadTransfer_[0], true));
        if (!mapped) return;

        std::vector<GPUTileEntry*> entries(count, nullptr);
        std::vector<const RGBA16F*> srcTiles(count, nullptr);
        for (size_t t = 0; t < count; ++t) {
            GPUTileEntry& entry = tileTextures_[dirty[t].key];
            if (!ensureTileTexture(entry)) continue;
            entries[t] = &entry;
            srcTiles[t] = dirty[t].tile->pixels.data();
        }
        premultiplyTileBatch(mapped, srcTiles);
        SDL_UnmapGPUTransferBuffer(device_, tileUploadTransfer_[0]);

        SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(cmdBuf);
        for (size_t t = 0; t < count; ++t) {
            if (!entries[t] || !entries[t]->texture) continue;
            SDL_GPUTextureTransferInfo src{};
            src.transfer_buffer = tileUploadTransfer_[0];
            src.offset = static_cast<Uint32>(t * tileBytes);
            src.pixels_per_row = static_cast<Uint32>(kTileSize);
            src.rows_per_layer = static_cast<Uint32>(kTileSize);

            SDL_GPUTextureRegion dst{};
            dst.texture = entries[t]->texture;
            dst.w = static_cast<Uint32>(kTileSize);
            dst.h = static_cast<Uint32>(kTileSize);
            dst.d = 1;
            SDL_UploadToGPUTexture(copyPass, &src, &dst, true);
        }
        SDL_EndGPUCopyPass(copyPass);

        for (size_t t = 0; t < count; ++t) {
            if (!entries[t] || !entries[t]->texture) continue;
            if (entries[t]->hasMips) {
                SDL_GenerateMipmapsForGPUTexture(cmdBuf, entries[t]->texture);
            }
            entries[t]->uploadedVersion = dirty[t].tile->version;
            dirty[t].tile->dirtyGPU = false;
        }
        return;
    }

    // Large bulk upload (project open): ping-pong across kUploadSlots fixed staging
    // buffers on dedicated submitted command buffers. CPU premultiplies chunk k+1
    // in parallel while GPU uploads & mipmaps chunk k, keeping peak staging at 32 MB
    // and never cycling one transfer buffer repeatedly inside one command buffer.
    SDL_GPUFence* slotFences[kUploadSlots] = {};
    const size_t numSlots = (tileUploadTransfer_[1] != nullptr) ? kUploadSlots : 1u;

    for (size_t chunkIdx = 0, offset = 0; offset < dirty.size(); offset += chunkCap, ++chunkIdx) {
        const size_t slot = chunkIdx % numSlots;
        if (slotFences[slot]) {
            SDL_WaitForGPUFences(device_, true, &slotFences[slot], 1);
            SDL_ReleaseGPUFence(device_, slotFences[slot]);
            slotFences[slot] = nullptr;
        }

        const size_t count = std::min(chunkCap, dirty.size() - offset);
        // Fence wait above guarantees the GPU is finished with this slot; cycle=false
        // reuses the exact staging allocation without growing D3D12's internal pool.
        const bool needCycle = (chunkIdx < numSlots);
        auto* mapped = static_cast<RGBA16F*>(SDL_MapGPUTransferBuffer(device_, tileUploadTransfer_[slot], needCycle));
        if (!mapped) break;

        std::vector<GPUTileEntry*> entries(count, nullptr);
        std::vector<const RGBA16F*> srcTiles(count, nullptr);
        for (size_t t = 0; t < count; ++t) {
            GPUTileEntry& entry = tileTextures_[dirty[offset + t].key];
            if (!ensureTileTexture(entry)) continue;
            entries[t] = &entry;
            srcTiles[t] = dirty[offset + t].tile->pixels.data();
        }
        premultiplyTileBatch(mapped, srcTiles);
        SDL_UnmapGPUTransferBuffer(device_, tileUploadTransfer_[slot]);

        SDL_GPUCommandBuffer* uploadCmd = SDL_AcquireGPUCommandBuffer(device_);
        if (!uploadCmd) break;

        SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(uploadCmd);
        for (size_t t = 0; t < count; ++t) {
            if (!entries[t] || !entries[t]->texture) continue;
            SDL_GPUTextureTransferInfo src{};
            src.transfer_buffer = tileUploadTransfer_[slot];
            src.offset = static_cast<Uint32>(t * tileBytes);
            src.pixels_per_row = static_cast<Uint32>(kTileSize);
            src.rows_per_layer = static_cast<Uint32>(kTileSize);

            SDL_GPUTextureRegion dst{};
            dst.texture = entries[t]->texture;
            dst.w = static_cast<Uint32>(kTileSize);
            dst.h = static_cast<Uint32>(kTileSize);
            dst.d = 1;
            SDL_UploadToGPUTexture(copyPass, &src, &dst, true);
        }
        SDL_EndGPUCopyPass(copyPass);

        for (size_t t = 0; t < count; ++t) {
            if (!entries[t] || !entries[t]->texture) continue;
            if (entries[t]->hasMips) {
                SDL_GenerateMipmapsForGPUTexture(uploadCmd, entries[t]->texture);
            }
            entries[t]->uploadedVersion = dirty[offset + t].tile->version;
            dirty[offset + t].tile->dirtyGPU = false;
        }

        slotFences[slot] = SDL_SubmitGPUCommandBufferAndAcquireFence(uploadCmd);
    }

    for (size_t s = 0; s < numSlots; ++s) {
        if (slotFences[s]) {
            SDL_WaitForGPUFences(device_, true, &slotFences[s], 1);
            SDL_ReleaseGPUFence(device_, slotFences[s]);
            slotFences[s] = nullptr;
        }
    }
}

} // namespace canvas
