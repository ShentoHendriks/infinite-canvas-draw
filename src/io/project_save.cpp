#include "io/project_io.hpp"
#include "io/project_io_internal.hpp"
#include <nlohmann/json.hpp>
#include <zstd.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

namespace canvas {

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

struct SaveHalfLut {
    std::array<uint8_t, 65536> srgb;
    std::array<uint8_t, 65536> alpha;
};

const SaveHalfLut& saveHalfLut() noexcept {
    static const SaveHalfLut kLut = []() {
        SaveHalfLut lut{};
        for (uint32_t h = 0; h < 65536u; ++h) {
            const float f = halfToFloat(static_cast<uint16_t>(h));
            const float lin = std::isfinite(f) ? f : 0.0f;
            const float s = linearToSrgb(lin);
            const float a = std::clamp(lin, 0.0f, 1.0f);
            lut.srgb[h] = static_cast<uint8_t>(std::round(std::clamp(s, 0.0f, 1.0f) * 255.0f));
            lut.alpha[h] = static_cast<uint8_t>(std::round(a * 255.0f));
        }
        return lut;
    }();
    return kLut;
}

} // namespace

bool saveProjectICDraw(const Document& doc, const Camera& cam, const std::string& path,
                       const ProjectToolState* toolState)
{
    json manifest;
    manifest["version"] = kFormatVersion;
    manifest["camera"] = {
        {"x", cam.x}, {"y", cam.y}, {"zoom", cam.zoom},
        {"rotation", cam.rotation}, {"flipX", cam.flipX}, {"flipY", cam.flipY}
    };
    manifest["activeLayerIndex"] = doc.hasActiveLayer()
        ? static_cast<int64_t>(doc.activeLayerIndex())
        : int64_t{-1}; // -1: no layer selected (Background row selected)
    manifest["activeArtboardIndex"] = doc.activeArtboardIndex();

    json layersJson = json::array();
    for (const auto& l : doc.layers()) {
        json lj;
        lj["id"] = l->id;
        lj["frameId"] = l->frameId;
        lj["frameBg"] = l->isFrameBackground;
        lj["name"] = l->name;
        lj["visible"] = l->visible;
        lj["opacity"] = l->opacity;
        lj["fillOpacity"] = l->fillOpacity;
        lj["alphaLock"] = l->alphaLock;
        lj["clipped"] = l->clipped;
        lj["blendMode"] = static_cast<int>(l->blendMode);
        {
            const auto& fx = l->effects;
            auto colJson = [](const float c[3]) { return json{c[0], c[1], c[2]}; };
            lj["effects"] = json{
                {"dropShadow", json{
                    {"enabled", fx.dropShadow.enabled}, {"opacity", fx.dropShadow.opacity},
                    {"offsetX", fx.dropShadow.offsetX}, {"offsetY", fx.dropShadow.offsetY},
                    {"blur", fx.dropShadow.blur}, {"spread", fx.dropShadow.spread},
                    {"color", colJson(fx.dropShadow.colorSRGB)}}},
                {"innerShadow", json{
                    {"enabled", fx.innerShadow.enabled}, {"opacity", fx.innerShadow.opacity},
                    {"offsetX", fx.innerShadow.offsetX}, {"offsetY", fx.innerShadow.offsetY},
                    {"blur", fx.innerShadow.blur},
                    {"color", colJson(fx.innerShadow.colorSRGB)}}},
                {"outerGlow", json{
                    {"enabled", fx.outerGlow.enabled}, {"opacity", fx.outerGlow.opacity},
                    {"blur", fx.outerGlow.blur}, {"spread", fx.outerGlow.spread},
                    {"color", colJson(fx.outerGlow.colorSRGB)}}},
                {"innerGlow", json{
                    {"enabled", fx.innerGlow.enabled}, {"opacity", fx.innerGlow.opacity},
                    {"blur", fx.innerGlow.blur}, {"spread", fx.innerGlow.spread},
                    {"color", colJson(fx.innerGlow.colorSRGB)}}},
                {"stroke", json{
                    {"enabled", fx.stroke.enabled},
                    {"position", static_cast<int>(fx.stroke.position)},
                    {"width", fx.stroke.width}, {"opacity", fx.stroke.opacity},
                    {"color", colJson(fx.stroke.colorSRGB)}}},
                {"colorOverlay", json{
                    {"enabled", fx.colorOverlay.enabled}, {"opacity", fx.colorOverlay.opacity},
                    {"color", colJson(fx.colorOverlay.colorSRGB)}}},
                {"gradientOverlay", json{
                    {"enabled", fx.gradientOverlay.enabled}, {"opacity", fx.gradientOverlay.opacity},
                    {"angleDeg", fx.gradientOverlay.angleDeg},
                    {"color1", colJson(fx.gradientOverlay.color1SRGB)},
                    {"color2", colJson(fx.gradientOverlay.color2SRGB)}}},
                {"bevel", json{
                    {"enabled", fx.bevel.enabled}, {"opacity", fx.bevel.opacity},
                    {"size", fx.bevel.size}, {"strength", fx.bevel.strength},
                    {"angleDeg", fx.bevel.angleDeg},
                    {"highlight", colJson(fx.bevel.highlightSRGB)},
                    {"shadow", colJson(fx.bevel.shadowSRGB)}}}
            };
        }
        lj["isTextLayer"] = l->textData.isTextLayer;
        if (l->textData.isTextLayer) {
            lj["text"] = l->textData.text;
            lj["textX"] = l->textData.x;
            lj["textY"] = l->textData.y;
            lj["fontSize"] = l->textData.fontSize;
            lj["textColor"] = {l->textData.colorSRGB[0], l->textData.colorSRGB[1], l->textData.colorSRGB[2]};
            lj["fontPath"] = l->textData.fontPath;
        }
        lj["isImageLayer"] = l->imageData.isImageLayer;
        if (l->imageData.isImageLayer) {
            lj["imageX"] = l->imageData.x;
            lj["imageY"] = l->imageData.y;
            lj["imageWidth"] = l->imageData.width;
            lj["imageHeight"] = l->imageData.height;
            lj["imageSrcW"] = l->imageData.srcW;
            lj["imageSrcH"] = l->imageData.srcH;
        }
        layersJson.push_back(lj);
    }
    manifest["layers"] = layersJson;

    json artboardsJson = json::array();
    for (const auto& ab : doc.artboards()) {
        artboardsJson.push_back({
            {"id", ab.id}, {"name", ab.name},
            {"x", ab.x}, {"y", ab.y}, {"width", ab.width}, {"height", ab.height},
            {"clipToArtboard", ab.clipToArtboard}
        });
    }
    manifest["artboards"] = artboardsJson;

    if (toolState) {
        json ts;
        ts["activeTool"] = toolState->activeTool;
        ts["activePresetIdx"] = toolState->activePresetIdx;
        ts["subToolCategory"] = toolState->subToolCategory;
        ts["lastPencilPresetIdx"] = toolState->lastPencilPresetIdx;
        ts["lastPenPresetIdx"] = toolState->lastPenPresetIdx;
        ts["lastBrushPresetIdx"] = toolState->lastBrushPresetIdx;
        ts["lastEraserPresetIdx"] = toolState->lastEraserPresetIdx;
        ts["colorSRGB"] = {toolState->colorSRGB[0], toolState->colorSRGB[1], toolState->colorSRGB[2]};
        ts["secondaryColorSRGB"] = {toolState->secondaryColorSRGB[0], toolState->secondaryColorSRGB[1], toolState->secondaryColorSRGB[2]};
        ts["canvasBgSRGB"] = {toolState->canvasBgSRGB[0], toolState->canvasBgSRGB[1], toolState->canvasBgSRGB[2]};
        ts["showCanvasBg"] = toolState->showCanvasBg;
        ts["colorHue"] = toolState->colorHue;
        ts["colorSat"] = toolState->colorSat;
        ts["colorVal"] = toolState->colorVal;

        json presetsJson = json::array();
        for (const auto& b : toolState->customPresetBrushes) {
            json curveJson = json::array();
            for (const auto& pt : b.pressureCurve) curveJson.push_back({pt[0], pt[1]});
            presetsJson.push_back({
                {"size", b.size}, {"hardness", b.hardness}, {"opacity", b.opacity},
                {"flow", b.flow}, {"spacing", b.spacing}, {"scatter", b.scatter},
                {"angleDeg", b.angleDeg}, {"roundness", b.roundness}, {"stabilizer", b.stabilizer},
                {"pressureGamma", b.pressureGamma}, {"pressureSize", b.pressureSize},
                {"pressureOpacity", b.pressureOpacity}, {"tiltAngle", b.tiltAngle},
                {"eraser", b.eraser}, {"tip", static_cast<int>(b.tip)},
                {"pressureCurveActive", b.pressureCurveActive},
                {"pressureCurve", curveJson},
                {"barrelAngle", b.barrelAngle}, {"initialDirection", b.initialDirection},
                {"directionRotation", b.directionRotation}, {"angleFadeSteps", b.angleFadeSteps},
                {"angleSweep", b.angleSweep}, {"angleSweepMin", b.angleSweepMin},
                {"dualSize", b.dualSize}, {"dualAngleDeg", b.dualAngleDeg},
                {"dualRoundness", b.dualRoundness}, {"dualBlendMode", b.dualBlendMode},
                {"tiltSize", b.tiltSize}, {"tiltRoundness", b.tiltRoundness},
                {"roundnessMin", b.roundnessMin}, {"taperInPx", b.taperInPx},
                {"taperRatio", b.taperRatio}, {"taperOutPx", b.taperOutPx},
                {"taperOutRatio", b.taperOutRatio}, {"patternSequential", b.patternSequential}
            });
        }
        ts["customPresetBrushes"] = presetsJson;

        json histJson = json::array();
        for (const auto& c : toolState->colorHistory) {
            histJson.push_back({c[0], c[1], c[2]});
        }
        ts["colorHistory"] = histJson;
        manifest["toolState"] = ts;
    }

    std::string manifestStr = manifest.dump();
    auto compressedManifest = zstdCompress(manifestStr.data(), manifestStr.size(), 3);
    if (compressedManifest.empty()) return false;

    // v11: collect only non-empty sparse tiles across raster layers, convert via a
    // 65536-entry half->sRGB8 LUT, and compress in parallel 16-tile zstd chunks.
    // Avoids dense bounding-box blowup (GBs of empty padding on infinite canvases)
    // and eliminates hundreds of millions of std::pow calls during save.
    struct PendingTile {
        uint64_t layerId = 0;
        int32_t tx = 0;
        int32_t ty = 0;
        const std::vector<RGBA16F>* pixels = nullptr;
    };
    std::vector<PendingTile> tilesToSave;
    for (const auto& l : doc.layers()) {
        const auto& img = l->imageData;
        if (img.isImageLayer && img.srcW > 0 && img.srcH > 0 &&
            img.srcRGBA.size() == static_cast<size_t>(img.srcW) * static_cast<size_t>(img.srcH) * 4u) {
            continue;
        }
        l->grid.forEachAllTiles([&](const TileKey& tk, const std::vector<RGBA16F>& pixels) {
            if (isTileAllZero(pixels)) return;
            bool anyAlpha = false;
            for (const auto& p : pixels) {
                if (p.a != 0) { anyAlpha = true; break; }
            }
            if (!anyAlpha) return;
            tilesToSave.push_back({l->id, tk.tx, tk.ty, &pixels});
        });
    }

    std::sort(tilesToSave.begin(), tilesToSave.end(), [](const PendingTile& a, const PendingTile& b) {
        if (a.layerId != b.layerId) return a.layerId < b.layerId;
        if (a.ty != b.ty) return a.ty < b.ty;
        return a.tx < b.tx;
    });

    constexpr size_t kTilesPerChunk = 16;
    const size_t chunkCount = (tilesToSave.size() + kTilesPerChunk - 1) / kTilesPerChunk;
    struct CompressedChunk {
        size_t startTile = 0;
        size_t tileCount = 0;
        std::vector<uint8_t> comp;
    };
    std::vector<CompressedChunk> chunks(chunkCount);
    for (size_t c = 0; c < chunkCount; ++c) {
        chunks[c].startTile = c * kTilesPerChunk;
        chunks[c].tileCount = std::min(kTilesPerChunk, tilesToSave.size() - chunks[c].startTile);
    }

    if (chunkCount > 0) {
        const SaveHalfLut& lut = saveHalfLut();
        std::atomic<size_t> nextChunk{0};
        std::atomic<bool> failed{false};
        const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
        const size_t numThreads = std::min<size_t>(hw, chunkCount);

        auto worker = [&]() {
            ZSTD_CCtx* cctx = ZSTD_createCCtx();
            if (!cctx) {
                failed.store(true, std::memory_order_relaxed);
                return;
            }
            const size_t tileRawBytes = static_cast<size_t>(kTilePixelCount) * 4u;
            std::vector<uint8_t> rawBuf(kTilesPerChunk * tileRawBytes);
            for (;;) {
                if (failed.load(std::memory_order_relaxed)) break;
                const size_t ci = nextChunk.fetch_add(1, std::memory_order_relaxed);
                if (ci >= chunkCount) break;

                auto& ch = chunks[ci];
                const size_t rawSize = ch.tileCount * tileRawBytes;
                for (size_t ti = 0; ti < ch.tileCount; ++ti) {
                    const RGBA16F* src = tilesToSave[ch.startTile + ti].pixels->data();
                    uint8_t* dst = rawBuf.data() + ti * tileRawBytes;
                    for (size_t i = 0; i < static_cast<size_t>(kTilePixelCount); ++i, ++src, dst += 4) {
                        if (src->a == 0) {
                            dst[0] = 0; dst[1] = 0; dst[2] = 0; dst[3] = 0;
                        } else {
                            dst[0] = lut.srgb[src->r];
                            dst[1] = lut.srgb[src->g];
                            dst[2] = lut.srgb[src->b];
                            dst[3] = lut.alpha[src->a];
                        }
                    }
                }
                const size_t bound = ZSTD_compressBound(rawSize);
                ch.comp.resize(bound);
                const size_t written = ZSTD_compressCCtx(
                    cctx, ch.comp.data(), bound, rawBuf.data(), rawSize, 1);
                if (ZSTD_isError(written)) {
                    failed.store(true, std::memory_order_relaxed);
                    break;
                }
                ch.comp.resize(written);
            }
            ZSTD_freeCCtx(cctx);
        };

        std::vector<std::thread> threads;
        if (numThreads > 1) {
            threads.reserve(numThreads - 1);
            for (size_t i = 1; i < numThreads; ++i) threads.emplace_back(worker);
        }
        worker();
        for (auto& th : threads) th.join();
        if (failed.load(std::memory_order_relaxed)) return false;
    }

    // v7: keep the original RGBA source of image layers with fast zstd compression so
    // save/autosave/close stays instant even for large photos (lossless WebP was far too slow).
    struct ImageSourceBlob {
        uint64_t layerId = 0;
        uint32_t w = 0;
        uint32_t h = 0;
        std::vector<uint8_t> data;
    };
    std::vector<ImageSourceBlob> imageSources;
    for (const auto& l : doc.layers()) {
        const auto& img = l->imageData;
        if (!img.isImageLayer || img.srcW <= 0 || img.srcH <= 0 ||
            img.srcRGBA.size() != static_cast<size_t>(img.srcW) * static_cast<size_t>(img.srcH) * 4u) {
            continue;
        }
        auto comp = zstdCompress(img.srcRGBA.data(), img.srcRGBA.size(), 1);
        if (comp.empty()) continue;
        ImageSourceBlob is;
        is.layerId = l->id;
        is.w = static_cast<uint32_t>(img.srcW);
        is.h = static_cast<uint32_t>(img.srcH);
        is.data = std::move(comp);
        imageSources.push_back(std::move(is));
    }

    std::ofstream out(path, std::ios::binary);
    if (!out) return false;

    out.write(kMagic, 4);
    writeU32(out, kFormatVersion);
    writeU32(out, static_cast<uint32_t>(manifestStr.size()));
    writeU32(out, static_cast<uint32_t>(compressedManifest.size()));
    out.write(reinterpret_cast<const char*>(compressedManifest.data()),
              static_cast<std::streamsize>(compressedManifest.size()));

    writeU32(out, static_cast<uint32_t>(chunks.size()));
    for (const auto& ch : chunks) {
        writeU32(out, static_cast<uint32_t>(ch.tileCount));
        writeU32(out, static_cast<uint32_t>(ch.comp.size()));
        for (size_t ti = 0; ti < ch.tileCount; ++ti) {
            const PendingTile& pt = tilesToSave[ch.startTile + ti];
            writeU64(out, pt.layerId);
            writeI32(out, pt.tx);
            writeI32(out, pt.ty);
        }
        out.write(reinterpret_cast<const char*>(ch.comp.data()),
                  static_cast<std::streamsize>(ch.comp.size()));
    }

    writeU32(out, static_cast<uint32_t>(imageSources.size()));
    for (const auto& is : imageSources) {
        writeU64(out, is.layerId);
        writeU32(out, is.w);
        writeU32(out, is.h);
        writeU32(out, static_cast<uint32_t>(is.data.size()));
        out.write(reinterpret_cast<const char*>(is.data.data()),
                  static_cast<std::streamsize>(is.data.size()));
    }
    return static_cast<bool>(out);
}

bool atomicAutosaveICDraw(const Document& doc, const Camera& cam, const std::string& path,
                          const ProjectToolState* toolState)
{
    std::string tmpPath = path + ".tmp";
    if (!saveProjectICDraw(doc, cam, tmpPath, toolState)) return false;
    std::error_code ec;
    fs::rename(tmpPath, path, ec);
    if (ec) {
        fs::remove(path, ec);
        ec.clear();
        fs::rename(tmpPath, path, ec);
    }
    return !ec;
}

} // namespace canvas
