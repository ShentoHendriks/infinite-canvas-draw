// GPURenderer dab stamping: dispatch resolved dabs into tile textures with
// the compute shader (DabStamper) and keep CPU tile pixels in sync at the
// points the CPU reads them (undo snapshots/after-state, save/export,
// eyedropper, CPU composite). Per-entry sync state:
//   uploadedVersion  - CPU tile version last uploaded to the GPU texture
//   validStamp/stampBaseVersion - GPU texture holds CPU@stampBaseVersion
//     plus compute stamps; valid only while tile->version still equals the
//     base (any CPU edit bumps version and reclaims authority).
// Downloads (stamp -> CPU) unpremultiply and bump tile->version so the CPU
// copy becomes the uploaded one.
#include "gpu/gpu_renderer.hpp"
#include "gpu/dab_stamper.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>
#include <utility>
#include <vector>

namespace canvas {

namespace {

constexpr size_t kTileBytes = static_cast<size_t>(kTilePixelCount) * sizeof(RGBA16F);

} // namespace

bool GPURenderer::computeStampSupported() const {
    return dabStamper_ && dabStamper_->supported() && tileStorageSupported_;
}

bool GPURenderer::ensureStampTileTexture(const GPUTileKey& key, GPUTileEntry& entry) {
    (void)key;
    if (entry.texture) return true;
    SDL_GPUTextureCreateInfo texInfo{};
    texInfo.type = SDL_GPU_TEXTURETYPE_2D;
    texInfo.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
    texInfo.usage = (supportsTileMipmaps_
                         ? (SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET)
                         : SDL_GPU_TEXTUREUSAGE_SAMPLER) |
                    SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_SIMULTANEOUS_READ_WRITE;
    texInfo.width = static_cast<Uint32>(kTileSize);
    texInfo.height = static_cast<Uint32>(kTileSize);
    texInfo.layer_count_or_depth = 1;
    entry.hasMips = supportsTileMipmaps_ && tileStorageMips_;
    texInfo.num_levels = entry.hasMips ? 5u : 1u;
    entry.texture = SDL_CreateGPUTexture(device_, &texInfo);
    if (!entry.texture) return false;
    entry.uploadedVersion = 0;
    entry.validStamp = false;
    entry.stampBaseVersion = 0;
    return true;
}

bool GPURenderer::uploadStampBatch(const std::vector<std::pair<GPUTileEntry*, Tile*>>& tiles) {
    if (tiles.empty()) return true;
    const size_t chunkCap = std::min(tiles.size(), kUploadBatchTiles);
    const size_t capBytes = chunkCap * kTileBytes;
    if (!stampUploadTransfer_ || stampUploadCapacity_ < capBytes) {
        if (stampUploadTransfer_) SDL_ReleaseGPUTransferBuffer(device_, stampUploadTransfer_);
        SDL_GPUTransferBufferCreateInfo tbInfo{};
        tbInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        tbInfo.size = static_cast<Uint32>(capBytes);
        stampUploadTransfer_ = SDL_CreateGPUTransferBuffer(device_, &tbInfo);
        stampUploadCapacity_ = stampUploadTransfer_ ? capBytes : 0;
        if (!stampUploadTransfer_) return false;
    }

    const bool multiChunk = tiles.size() > kUploadBatchTiles;
    for (size_t offset = 0; offset < tiles.size(); offset += kUploadBatchTiles) {
        const size_t count = std::min(kUploadBatchTiles, tiles.size() - offset);
        const bool needCycle = !multiChunk || (offset == 0);
        auto* mapped = static_cast<RGBA16F*>(SDL_MapGPUTransferBuffer(device_, stampUploadTransfer_, needCycle));
        if (!mapped) return false;

        std::vector<const RGBA16F*> srcTiles(count, nullptr);
        for (size_t t = 0; t < count; ++t) {
            srcTiles[t] = tiles[offset + t].second->pixels.data();
        }
        premultiplyTileBatch(mapped, srcTiles);
        SDL_UnmapGPUTransferBuffer(device_, stampUploadTransfer_);

        SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
        if (!cmd) return false;
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        for (size_t t = 0; t < count; ++t) {
            SDL_GPUTextureTransferInfo src{};
            src.transfer_buffer = stampUploadTransfer_;
            src.offset = static_cast<Uint32>(t * kTileBytes);
            src.pixels_per_row = static_cast<Uint32>(kTileSize);
            src.rows_per_layer = static_cast<Uint32>(kTileSize);
            SDL_GPUTextureRegion dst{};
            dst.texture = tiles[offset + t].first->texture;
            dst.w = static_cast<Uint32>(kTileSize);
            dst.h = static_cast<Uint32>(kTileSize);
            dst.d = 1;
            SDL_UploadToGPUTexture(copy, &src, &dst, true);
        }
        SDL_EndGPUCopyPass(copy);
        if (multiChunk) {
            // Submit & wait per chunk so stampUploadTransfer_ is never cycled
            // multiple times inside one unsubmitted command buffer.
            SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
            if (fence) {
                SDL_WaitForGPUFences(device_, true, &fence, 1);
                SDL_ReleaseGPUFence(device_, fence);
            }
        } else {
            SDL_SubmitGPUCommandBuffer(cmd); // queue order puts this before the compute cmdbuf
        }
    }
    for (auto& [entry, tile] : tiles) {
        entry->uploadedVersion = tile->version;
        entry->validStamp = false;
        tile->dirtyGPU = false;
    }
    return true;
}

void GPURenderer::downloadStampBatch(const std::vector<std::pair<GPUTileEntry*, Tile*>>& tiles) {
    if (tiles.empty()) return;
    const size_t chunkCap = std::min(tiles.size(), kUploadBatchTiles);
    const size_t capBytes = chunkCap * kTileBytes;
    if (!stampDownloadTransfer_ || stampDownloadCapacity_ < capBytes) {
        if (stampDownloadTransfer_) SDL_ReleaseGPUTransferBuffer(device_, stampDownloadTransfer_);
        SDL_GPUTransferBufferCreateInfo tbInfo{};
        tbInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
        tbInfo.size = static_cast<Uint32>(capBytes);
        stampDownloadTransfer_ = SDL_CreateGPUTransferBuffer(device_, &tbInfo);
        stampDownloadCapacity_ = stampDownloadTransfer_ ? capBytes : 0;
        if (!stampDownloadTransfer_) return;
    }

    for (size_t offset = 0; offset < tiles.size(); offset += kUploadBatchTiles) {
        const size_t count = std::min(kUploadBatchTiles, tiles.size() - offset);
        SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
        if (!cmd) return;
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        for (size_t t = 0; t < count; ++t) {
            SDL_GPUTextureRegion src{};
            src.texture = tiles[offset + t].first->texture;
            src.w = static_cast<Uint32>(kTileSize);
            src.h = static_cast<Uint32>(kTileSize);
            src.d = 1;
            SDL_GPUTextureTransferInfo dst{};
            dst.transfer_buffer = stampDownloadTransfer_;
            dst.offset = static_cast<Uint32>(t * kTileBytes);
            dst.pixels_per_row = static_cast<Uint32>(kTileSize);
            dst.rows_per_layer = static_cast<Uint32>(kTileSize);
            SDL_DownloadFromGPUTexture(copy, &src, &dst);
        }
        SDL_EndGPUCopyPass(copy);
        SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
        if (fence) {
            SDL_WaitForGPUFences(device_, true, &fence, 1);
            SDL_ReleaseGPUFence(device_, fence);
        }

        const auto* mapped = static_cast<const RGBA16F*>(
            SDL_MapGPUTransferBuffer(device_, stampDownloadTransfer_, false));
        if (!mapped) return;
        for (size_t t = 0; t < count; ++t) {
            const RGBA16F* srcPx = mapped + t * static_cast<size_t>(kTilePixelCount);
            Tile* tile = tiles[offset + t].second;
            GPUTileEntry* entry = tiles[offset + t].first;
            for (size_t i = 0; i < static_cast<size_t>(kTilePixelCount); ++i) {
                float r, g, b, a;
                srcPx[i].toLinear(r, g, b, a); // premultiplied linear
                if (a <= 0.0f) {
                    tile->pixels[i] = RGBA16F{};
                } else {
                    tile->pixels[i] = RGBA16F::fromLinear(r / a, g / a, b / a, a);
                }
            }
            tile->version++;
            tile->dirtyGPU = false;
            entry->uploadedVersion = tile->version;
            entry->validStamp = false;
        }
        SDL_UnmapGPUTransferBuffer(device_, stampDownloadTransfer_);
    }
}

bool GPURenderer::stampDabsGPU(uint64_t layerId, SparseTileGrid& grid,
                               const std::vector<BrushEngine::ResolvedDab>& dabs,
                               const std::function<void(const TileKey&)>& onFirstTouch) {
    if (!computeStampSupported() || dabs.empty()) return false;
    static const bool kLogTiming = std::getenv("ATELIER_DAB_TIMING") != nullptr;
    const auto t0 = std::chrono::steady_clock::now();

    struct DabTextures {
        SDL_GPUTexture* tip = nullptr;
        SDL_GPUTexture* pattern = nullptr;
    };
    std::vector<DabTextures> dabTex(dabs.size());
    for (size_t i = 0; i < dabs.size(); ++i) {
        const auto& rd = dabs[i];
        if (rd.hasCustomTip) {
            dabTex[i].tip = dabStamper_->tipTexture(device_, rd.tipHolder);
            if (!dabTex[i].tip) return false; // nothing dispatched yet: caller replays on CPU
        }
        if (rd.hasTexture) {
            dabTex[i].pattern = dabStamper_->patternTexture(device_, rd.texture);
            if (!dabTex[i].pattern) return false;
        }
    }

    struct TileTouch {
        GPUTileEntry* entry;
        int32_t tx, ty;
    };
    struct Run {
        uint32_t dabStart;
        uint32_t dabCount;
        SDL_GPUTexture* tip;
        SDL_GPUTexture* pattern;
        std::vector<TileTouch> tiles;
    };
    std::vector<Run> runs;
    std::vector<GpuDabUniforms> packedDabs(dabs.size());
    std::vector<std::pair<GPUTileEntry*, Tile*>> uploadList;
    std::vector<std::pair<GPUTileEntry*, Tile*>> clearList;
    std::unordered_map<GPUTileKey, Tile*, GPUTileKeyHash> touched;
    std::vector<GPUTileKey> touchedOrder;

    for (size_t di = 0; di < dabs.size(); ++di) {
        const auto& rd = dabs[di];
        packedDabs[di] = DabStamper::packUniforms(rd, 0, 0);
        if (runs.empty() || runs.back().tip != dabTex[di].tip ||
            runs.back().pattern != dabTex[di].pattern) {
            runs.push_back({static_cast<uint32_t>(di), 0u, dabTex[di].tip, dabTex[di].pattern, {}});
        }
        runs.back().dabCount++;
    }

    for (auto& run : runs) {
        std::unordered_map<GPUTileKey, size_t, GPUTileKeyHash> runTileSeen;
        for (uint32_t offset = 0; offset < run.dabCount; ++offset) {
            const auto& rd = dabs[run.dabStart + offset];
            const float reach = rd.boundR + 1.0f;
            for (int32_t ty = rd.minTy; ty <= rd.maxTy; ++ty) {
                for (int32_t tx = rd.minTx; tx <= rd.maxTx; ++tx) {
                    const float tileX0 = static_cast<float>(tx * kTileSize);
                    const float tileY0 = static_cast<float>(ty * kTileSize);
                    const float nx = std::clamp(rd.cx, tileX0, tileX0 + static_cast<float>(kTileSize - 1));
                    const float ny = std::clamp(rd.cy, tileY0, tileY0 + static_cast<float>(kTileSize - 1));
                    const float ddx = rd.cx - nx;
                    const float ddy = rd.cy - ny;
                    if (ddx * ddx + ddy * ddy > reach * reach) continue;

                    const GPUTileKey gk{layerId, tx, ty};
                    Tile* tile = nullptr;
                    GPUTileEntry* entry = nullptr;
                    auto tit = touched.find(gk);
                    if (tit == touched.end()) {
                        if (onFirstTouch) onFirstTouch(TileKey{tx, ty});
                        // Check both resident and cold tiles so a rehydrated tile is never
                        // mistaken for newlyCreated and wiped to transparent via clearList.
                        const bool newlyCreated = !grid.hasAnyTile(TileKey{tx, ty});
                        tile = &grid.getOrCreateTile(TileKey{tx, ty});
                        entry = &tileTextures_[gk];
                        if (!entry->texture && !ensureStampTileTexture(gk, *entry)) return false;
                        touched.emplace(gk, tile);
                        touchedOrder.push_back(gk);
                        const bool cpuNewer = !entry->validStamp || entry->stampBaseVersion != tile->version;
                        if (cpuNewer) {
                            entry->validStamp = false;
                            if (entry->uploadedVersion != tile->version || tile->dirtyGPU) {
                                if (supportsTileMipmaps_ && (newlyCreated || tile->isEmpty())) {
                                    clearList.push_back({entry, tile});
                                } else {
                                    uploadList.push_back({entry, tile});
                                }
                            }
                        }
                    } else {
                        tile = tit->second;
                        entry = &tileTextures_[gk];
                    }
                    if (runTileSeen.emplace(gk, run.tiles.size()).second) {
                        run.tiles.push_back({entry, tx, ty});
                    }
                }
            }
        }
    }

    if (!uploadList.empty() && !uploadStampBatch(uploadList)) return false;

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
    if (!cmd) return false;
    if (!dabStamper_->uploadDabs(device_, cmd, packedDabs)) {
        SDL_CancelGPUCommandBuffer(cmd);
        return false;
    }
    for (auto& [entry, tile] : clearList) {
        SDL_GPUColorTargetInfo ct{};
        ct.texture = entry->texture;
        ct.clear_color = {0.0f, 0.0f, 0.0f, 0.0f};
        ct.load_op = SDL_GPU_LOADOP_CLEAR;
        ct.store_op = SDL_GPU_STOREOP_STORE;
        ct.cycle = true;
        SDL_GPURenderPass* clearPass = SDL_BeginGPURenderPass(cmd, &ct, 1, nullptr);
        SDL_EndGPURenderPass(clearPass);
        entry->uploadedVersion = tile->version;
        entry->validStamp = false;
        tile->dirtyGPU = false;
    }
    for (const auto& run : runs) {
        for (const auto& tt : run.tiles) {
            dabStamper_->dispatchTile(cmd, tt.entry->texture,
                                      tt.tx * kTileSize, tt.ty * kTileSize,
                                      run.dabStart, run.dabCount,
                                      run.tip, run.pattern);
        }
    }
    if (supportsTileMipmaps_) {
        for (const GPUTileKey& gk : touchedOrder) {
            GPUTileEntry& entry = tileTextures_[gk];
            if (entry.texture && entry.hasMips) SDL_GenerateMipmapsForGPUTexture(cmd, entry.texture);
        }
    }
    SDL_SubmitGPUCommandBuffer(cmd);

    for (const GPUTileKey& gk : touchedOrder) {
        GPUTileEntry& entry = tileTextures_[gk];
        entry.validStamp = true;
        entry.stampBaseVersion = touched[gk]->version;
    }

    if (kLogTiming) {
        const auto t1 = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        std::fprintf(stderr, "[gpu-dab] %zu dabs, %zu tiles: %.2f ms\n",
                     dabs.size(), touchedOrder.size(), ms);
    }
    return true;
}

void GPURenderer::syncLayerTiles(uint64_t layerId, SparseTileGrid& grid) {
    if (!device_) return;
    std::vector<std::pair<GPUTileEntry*, Tile*>> stale;
    for (auto& [key, entry] : tileTextures_) {
        if (key.layerId != layerId || !entry.validStamp) continue;
        auto it = grid.tiles().find(TileKey{key.tx, key.ty});
        if (it == grid.tiles().end()) {
            entry.validStamp = false;
            continue;
        }
        stale.push_back({&entry, it->second.get()});
    }
    downloadStampBatch(stale);
}

void GPURenderer::invalidateStamps() {
    for (auto& [key, entry] : tileTextures_) {
        (void)key;
        entry.validStamp = false;
    }
}

} // namespace canvas
