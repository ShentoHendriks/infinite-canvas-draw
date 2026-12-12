// Fast raster tile decoders for .icdraw project files:
//   - v11: parallel chunked sparse non-empty tiles (RGBA8 straight sRGB + zstd)
//   - v9/v10: streaming zstd decompression in double-buffered horizontal tile
//     strips overlapped with parallel worker-thread tile extraction
//   - v3/v6/v7/v8: legacy dense WebP raster blobs
#include "io/project_io_internal.hpp"
#include <webp/decode.h>
#include <zstd.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace canvas {

namespace {

struct LoadByteLut {
    uint16_t srgb[256];
    uint16_t alpha[256];
};

const LoadByteLut& loadByteLut() noexcept {
    static const LoadByteLut kLut = []() {
        LoadByteLut lut{};
        for (int v = 0; v < 256; ++v) {
            const float f = static_cast<float>(v) / 255.0f;
            lut.srgb[v] = floatToHalf(srgbToLinear(f));
            lut.alpha[v] = floatToHalf(f);
        }
        return lut;
    }();
    return kLut;
}

bool stripTileHasAnyAlpha(const uint8_t* stripBase, uint32_t w,
                          uint32_t yStart, uint32_t yEnd,
                          uint32_t xStart, uint32_t xEnd) noexcept {
    const uint32_t cols = xEnd - xStart;
    for (uint32_t y = yStart; y < yEnd; ++y) {
        const uint8_t* row = stripBase + (static_cast<size_t>(y) * w + xStart) * 4u;
        uint32_t x = 0;
        // Scan 2 RGBA8 pixels (8 bytes) per iteration checking both alpha bytes.
        for (; x + 2u <= cols; x += 2u) {
            uint64_t pair = 0;
            std::memcpy(&pair, row + static_cast<size_t>(x) * 4u, 8);
            if ((pair & 0xFF000000FF000000ULL) != 0ULL) return true;
        }
        for (; x < cols; ++x) {
            if (row[static_cast<size_t>(x) * 4u + 3u] != 0) return true;
        }
    }
    return false;
}

void fillTileStraightRGBA8(Tile& tile, const uint8_t* stripBase, uint32_t w,
                           int32_t minX, int32_t minY,
                           int32_t tileX0, int32_t tileY0,
                           uint32_t stripY0, uint32_t yStart, uint32_t yEnd,
                           uint32_t xStart, uint32_t xEnd,
                           const LoadByteLut& lut) noexcept {
    for (uint32_t y = yStart; y < yEnd; ++y) {
        const int32_t ly = (minY + static_cast<int32_t>(stripY0 + y)) - tileY0;
        RGBA16F* dst = tile.pixels.data() + static_cast<size_t>(ly) * kTileSize +
                       ((minX + static_cast<int32_t>(xStart)) - tileX0);
        const uint8_t* sp = stripBase + (static_cast<size_t>(y) * w + xStart) * 4u;
        for (uint32_t x = xStart; x < xEnd; ++x, sp += 4, ++dst) {
            const uint8_t a = sp[3];
            if (a == 0) continue;
            *dst = RGBA16F{lut.srgb[sp[0]], lut.srgb[sp[1]], lut.srgb[sp[2]], lut.alpha[a]};
        }
    }
}

} // namespace

bool loadV11SparseTiles(std::ifstream& in, const std::unordered_map<uint64_t, Layer*>& idMap) {
    uint32_t chunkCount = 0;
    if (!readU32(in, chunkCount) || chunkCount > 250000u) return false;
    if (chunkCount == 0) return true;

    struct TileRef {
        uint64_t layerId = 0;
        int32_t tx = 0;
        int32_t ty = 0;
    };
    struct ChunkIn {
        std::vector<TileRef> refs;
        std::vector<uint8_t> comp;
    };

    constexpr uint32_t kMaxTilesPerChunk = 64u;
    constexpr uint32_t kMaxCompChunkBytes = 32u * 1024u * 1024u;
    constexpr uint32_t kMaxTotalTilesV11 = 500000u;

    std::vector<ChunkIn> chunks(chunkCount);
    uint32_t totalTiles = 0;
    for (uint32_t c = 0; c < chunkCount; ++c) {
        uint32_t tileCount = 0;
        uint32_t compSz = 0;
        if (!readU32(in, tileCount) || !readU32(in, compSz)) return false;
        if (tileCount == 0 || tileCount > kMaxTilesPerChunk ||
            compSz == 0 || compSz > kMaxCompChunkBytes) {
            return false;
        }
        totalTiles += tileCount;
        if (totalTiles > kMaxTotalTilesV11) return false;

        chunks[c].refs.resize(tileCount);
        for (uint32_t t = 0; t < tileCount; ++t) {
            if (!readU64(in, chunks[c].refs[t].layerId) ||
                !readI32(in, chunks[c].refs[t].tx) ||
                !readI32(in, chunks[c].refs[t].ty)) {
                return false;
            }
        }
        chunks[c].comp.resize(compSz);
        if (!in.read(reinterpret_cast<char*>(chunks[c].comp.data()),
                     static_cast<std::streamsize>(compSz))) {
            return false;
        }
    }

    const LoadByteLut& lut = loadByteLut();
    struct DecodedTile {
        Layer* layer = nullptr;
        int32_t tx = 0;
        int32_t ty = 0;
        std::unique_ptr<Tile> tile;
    };
    std::vector<std::vector<DecodedTile>> chunkOutputs(chunkCount);
    std::atomic<uint32_t> nextChunk{0};
    std::atomic<bool> failed{false};

    const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
    const size_t numThreads = std::min<size_t>(hw, chunkCount);

    auto worker = [&]() {
        ZSTD_DCtx* dctx = ZSTD_createDCtx();
        if (!dctx) {
            failed.store(true, std::memory_order_relaxed);
            return;
        }
        std::vector<uint8_t> rawBuf;
        const size_t tileRawBytes = static_cast<size_t>(kTilePixelCount) * 4u;
        for (;;) {
            if (failed.load(std::memory_order_relaxed)) break;
            const uint32_t ci = nextChunk.fetch_add(1, std::memory_order_relaxed);
            if (ci >= chunkCount) break;

            const ChunkIn& ch = chunks[ci];
            const size_t expectedBytes = ch.refs.size() * tileRawBytes;
            if (rawBuf.size() < expectedBytes) rawBuf.resize(expectedBytes);
            const size_t res = ZSTD_decompressDCtx(
                dctx, rawBuf.data(), expectedBytes, ch.comp.data(), ch.comp.size());
            if (ZSTD_isError(res) || res != expectedBytes) {
                failed.store(true, std::memory_order_relaxed);
                break;
            }

            auto& out = chunkOutputs[ci];
            out.reserve(ch.refs.size());
            for (size_t ti = 0; ti < ch.refs.size(); ++ti) {
                auto it = idMap.find(ch.refs[ti].layerId);
                if (it == idMap.end() || !it->second) continue;
                auto tile = std::make_unique<Tile>();
                const uint8_t* sp = rawBuf.data() + ti * tileRawBytes;
                RGBA16F* dst = tile->pixels.data();
                for (size_t i = 0; i < static_cast<size_t>(kTilePixelCount); ++i, sp += 4, ++dst) {
                    const uint8_t a = sp[3];
                    if (a == 0) continue;
                    *dst = RGBA16F{lut.srgb[sp[0]], lut.srgb[sp[1]], lut.srgb[sp[2]], lut.alpha[a]};
                }
                out.push_back({it->second, ch.refs[ti].tx, ch.refs[ti].ty, std::move(tile)});
            }
        }
        ZSTD_freeDCtx(dctx);
    };

    std::vector<std::thread> threads;
    if (numThreads > 1) {
        threads.reserve(numThreads - 1);
        for (size_t i = 1; i < numThreads; ++i) threads.emplace_back(worker);
    }
    worker();
    for (auto& th : threads) th.join();

    if (failed.load(std::memory_order_relaxed)) return false;

    for (auto& out : chunkOutputs) {
        for (auto& dt : out) {
            dt.layer->grid.setTile({dt.tx, dt.ty}, std::move(dt.tile));
        }
    }
    return true;
}

bool loadDenseRasterBlobV9V10(std::ifstream& in, uint32_t compSz,
                              int32_t minX, int32_t minY, uint32_t w, uint32_t h,
                              Layer* layer) {
    if (!layer) {
        in.seekg(static_cast<std::streamoff>(compSz), std::ios::cur);
        return static_cast<bool>(in);
    }

    std::vector<uint8_t> payload(compSz);
    if (!in.read(reinterpret_cast<char*>(payload.data()), static_cast<std::streamsize>(compSz))) {
        return false;
    }

    ZSTD_DStream* dstream = ZSTD_createDStream();
    if (!dstream) return false;
    ZSTD_initDStream(dstream);

    const LoadByteLut& lut = loadByteLut();
    const int32_t maxX = minX + static_cast<int32_t>(w) - 1;
    const int32_t maxY = minY + static_cast<int32_t>(h) - 1;
    const int32_t ty0 = floorDivTile(minY);
    const int32_t ty1 = floorDivTile(maxY);
    const int32_t tx0 = floorDivTile(minX);
    const int32_t tx1 = floorDivTile(maxX);
    const size_t tilesPerRow = static_cast<size_t>(tx1 - tx0 + 1);
    const size_t rowBytes = static_cast<size_t>(w) * 4u;
    const size_t maxStripBytes = static_cast<size_t>(kTileSize) * rowBytes;

    // Double-buffered horizontal tile strips (~20 MB each instead of allocating
    // the entire dense bounding box up front) overlapped with a worker pool that
    // scans & extracts strip k while the main thread decompresses strip k+1.
    std::vector<uint8_t> stripBufs[2];
    stripBufs[0].resize(maxStripBytes);
    stripBufs[1].resize(maxStripBytes);

    struct ExtractedTile {
        int32_t tx = 0;
        int32_t ty = 0;
        std::unique_ptr<Tile> tile;
    };

    const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
    const size_t numWorkers = (hw > 1) ? std::min<size_t>(hw - 1u, std::max<size_t>(1u, tilesPerRow)) : 1u;

    std::mutex mtx;
    std::condition_variable cvStart;
    std::condition_variable cvDone;
    bool stopPool = false;
    uint64_t jobGen = 0;
    size_t workersBusy = 0;

    // Active strip job descriptor (read-only by workers once signaled).
    const uint8_t* activeStrip = nullptr;
    int32_t activeTy = 0;
    uint32_t activeYStart = 0;
    uint32_t activeStripRows = 0;
    std::atomic<size_t> nextCol{0};
    std::vector<ExtractedTile> activeOut;

    auto runStripExtraction = [&]() {
        const int32_t tileY0 = activeTy * kTileSize;
        for (;;) {
            const size_t col = nextCol.fetch_add(1, std::memory_order_relaxed);
            if (col >= tilesPerRow) break;
            const int32_t tx = tx0 + static_cast<int32_t>(col);
            const int32_t tileX0 = tx * kTileSize;
            const uint32_t xStart = static_cast<uint32_t>(std::max(minX, tileX0) - minX);
            const uint32_t xEnd = static_cast<uint32_t>(std::min(maxX + 1, tileX0 + kTileSize) - minX);
            if (!stripTileHasAnyAlpha(activeStrip, w, 0, activeStripRows, xStart, xEnd)) continue;
            auto tile = std::make_unique<Tile>();
            fillTileStraightRGBA8(*tile, activeStrip, w, minX, minY, tileX0, tileY0,
                                  activeYStart, 0, activeStripRows, xStart, xEnd, lut);
            activeOut[col] = {tx, activeTy, std::move(tile)};
        }
    };

    std::vector<std::thread> workers;
    workers.reserve(numWorkers);
    for (size_t wi = 0; wi < numWorkers; ++wi) {
        workers.emplace_back([&]() {
            uint64_t seenGen = 0;
            for (;;) {
                {
                    std::unique_lock<std::mutex> lk(mtx);
                    cvStart.wait(lk, [&]() { return stopPool || jobGen != seenGen; });
                    if (stopPool) return;
                    seenGen = jobGen;
                }
                runStripExtraction();
                {
                    std::lock_guard<std::mutex> lk(mtx);
                    if (--workersBusy == 0) cvDone.notify_one();
                }
            }
        });
    }

    auto waitAndCommitActive = [&]() {
        std::unique_lock<std::mutex> lk(mtx);
        cvDone.wait(lk, [&]() { return workersBusy == 0; });
        lk.unlock();
        for (auto& et : activeOut) {
            if (et.tile) {
                layer->grid.setTile({et.tx, et.ty}, std::move(et.tile));
            }
        }
        activeOut.clear();
    };

    ZSTD_inBuffer zin{payload.data(), payload.size(), 0};
    bool ok = true;
    size_t bufIdx = 0;
    size_t lastRet = 1;

    for (int32_t ty = ty0; ty <= ty1; ++ty) {
        const int32_t tileY0 = ty * kTileSize;
        const uint32_t yStart = static_cast<uint32_t>(std::max(minY, tileY0) - minY);
        const uint32_t yEnd = static_cast<uint32_t>(std::min(maxY + 1, tileY0 + kTileSize) - minY);
        const uint32_t stripRows = yEnd - yStart;
        const size_t needBytes = static_cast<size_t>(stripRows) * rowBytes;

        ZSTD_outBuffer zout{stripBufs[bufIdx].data(), needBytes, 0};
        while (zout.pos < needBytes) {
            const size_t prevIn = zin.pos;
            const size_t prevOut = zout.pos;
            lastRet = ZSTD_decompressStream(dstream, &zout, &zin);
            if (ZSTD_isError(lastRet)) {
                ok = false;
                break;
            }
            if (zout.pos == prevOut && zin.pos == prevIn) {
                ok = false; // truncated stream
                break;
            }
        }
        if (!ok) break;

        // Wait for the previous strip's extraction to finish before dispatching the new strip.
        waitAndCommitActive();

        activeStrip = stripBufs[bufIdx].data();
        activeTy = ty;
        activeYStart = yStart;
        activeStripRows = stripRows;
        activeOut.resize(tilesPerRow);
        nextCol.store(0, std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lk(mtx);
            workersBusy = numWorkers;
            ++jobGen;
        }
        cvStart.notify_all();
        bufIdx ^= 1u;
    }

    waitAndCommitActive();
    {
        std::lock_guard<std::mutex> lk(mtx);
        stopPool = true;
    }
    cvStart.notify_all();
    for (auto& th : workers) th.join();

    // Ensure the zstd frame terminated cleanly with no unread trailing pixels.
    if (ok && lastRet != 0) {
        uint8_t dummy = 0;
        ZSTD_outBuffer zout{&dummy, 1, 0};
        const size_t ret = ZSTD_decompressStream(dstream, &zout, &zin);
        if (ZSTD_isError(ret) || ret != 0 || zout.pos != 0) ok = false;
    }
    ZSTD_freeDStream(dstream);
    return ok;
}

bool loadDenseRasterBlobLegacyWebP(std::ifstream& in, uint32_t compSz,
                                   int32_t minX, int32_t minY, uint32_t w, uint32_t h,
                                   bool straightSource, Layer* layer) {
    std::vector<uint8_t> payload(compSz);
    if (!in.read(reinterpret_cast<char*>(payload.data()), static_cast<std::streamsize>(compSz))) {
        return false;
    }
    int decW = 0, decH = 0;
    uint8_t* webp = WebPDecodeRGBA(payload.data(), compSz, &decW, &decH);
    if (!webp || decW != static_cast<int>(w) || decH != static_cast<int>(h)) {
        if (webp) WebPFree(webp);
        return false;
    }
    if (layer) {
        const LoadByteLut& lut = loadByteLut();
        SparseTileGrid& grid = layer->grid;
        const int32_t maxX = minX + static_cast<int32_t>(w) - 1;
        const int32_t maxY = minY + static_cast<int32_t>(h) - 1;
        const int32_t ty0 = floorDivTile(minY);
        const int32_t ty1 = floorDivTile(maxY);
        const int32_t tx0 = floorDivTile(minX);
        const int32_t tx1 = floorDivTile(maxX);

        for (int32_t ty = ty0; ty <= ty1; ++ty) {
            const int32_t tileY0 = ty * kTileSize;
            const uint32_t yStart = static_cast<uint32_t>(std::max(minY, tileY0) - minY);
            const uint32_t yEnd = static_cast<uint32_t>(std::min(maxY + 1, tileY0 + kTileSize) - minY);
            for (int32_t tx = tx0; tx <= tx1; ++tx) {
                const int32_t tileX0 = tx * kTileSize;
                const uint32_t xStart = static_cast<uint32_t>(std::max(minX, tileX0) - minX);
                const uint32_t xEnd = static_cast<uint32_t>(std::min(maxX + 1, tileX0 + kTileSize) - minX);
                if (!stripTileHasAnyAlpha(webp, w, yStart, yEnd, xStart, xEnd)) continue;

                Tile& tile = grid.getOrCreateTile(TileKey{tx, ty});
                tile.dirtyGPU = true;
                if (straightSource) {
                    fillTileStraightRGBA8(tile, webp, w, minX, minY, tileX0, tileY0,
                                          0, yStart, yEnd, xStart, xEnd, lut);
                } else {
                    for (uint32_t y = yStart; y < yEnd; ++y) {
                        const int32_t ly = (minY + static_cast<int32_t>(y)) - tileY0;
                        RGBA16F* dst = tile.pixels.data() + static_cast<size_t>(ly) * kTileSize +
                                       ((minX + static_cast<int32_t>(xStart)) - tileX0);
                        const uint8_t* sp = webp + (static_cast<size_t>(y) * w + xStart) * 4u;
                        for (uint32_t x = xStart; x < xEnd; ++x, sp += 4, ++dst) {
                            if (sp[3] == 0) continue;
                            const float a = static_cast<float>(sp[3]) / 255.0f;
                            float r = srgbToLinear(static_cast<float>(sp[0]) / 255.0f) * a;
                            float g = srgbToLinear(static_cast<float>(sp[1]) / 255.0f) * a;
                            float b = srgbToLinear(static_cast<float>(sp[2]) / 255.0f) * a;
                            if (a > 0.02f && a < 0.995f) {
                                constexpr float kClampEps = 0.004f;
                                if (std::abs(r - a) < kClampEps) r = 1.0f;
                                if (std::abs(g - a) < kClampEps) g = 1.0f;
                                if (std::abs(b - a) < kClampEps) b = 1.0f;
                            }
                            *dst = RGBA16F{floatToHalf(r), floatToHalf(g), floatToHalf(b), lut.alpha[sp[3]]};
                        }
                    }
                }
            }
        }
    }
    WebPFree(webp);
    return true;
}

} // namespace canvas
