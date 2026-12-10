#include "io/project_io.hpp"
#include "io/project_io_internal.hpp"
#include <nlohmann/json.hpp>
#include <webp/encode.h>
#include <webp/decode.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace canvas {

namespace fs = std::filesystem;
using json = nlohmann::json;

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
    uint32_t totalTiles = 0;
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
        totalTiles += static_cast<uint32_t>(l->grid.tileCount());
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
    auto compressedManifest = zstdCompress(manifestStr.data(), manifestStr.size(), 19);
    if (compressedManifest.empty()) return false;

    struct LayerRasterBlob {
        uint64_t layerId = 0;
        int32_t minX = 0;
        int32_t minY = 0;
        uint32_t w = 0;
        uint32_t h = 0;
        std::vector<uint8_t> data;
    };
    std::vector<LayerRasterBlob> layerImages;
    for (const auto& l : doc.layers()) {
        // Image layers are stored once as their original source below; the raster tiles are
        // just a resampled cache and are rebuilt on load (keeps saving instant).
        const auto& img = l->imageData;
        if (img.isImageLayer && img.srcW > 0 && img.srcH > 0 &&
            img.srcRGBA.size() == static_cast<size_t>(img.srcW) * static_cast<size_t>(img.srcH) * 4u) {
            continue;
        }
        int32_t minX = INT32_MAX, minY = INT32_MAX;
        int32_t maxX = INT32_MIN, maxY = INT32_MIN;
        l->grid.forEachAllTiles([&](const TileKey& tk, const std::vector<RGBA16F>& pixels) {
            for (int32_t ly = 0; ly < kTileSize; ++ly) {
                for (int32_t lx = 0; lx < kTileSize; ++lx) {
                    if (pixels[static_cast<size_t>(ly) * kTileSize + lx].a != 0) {
                        int32_t gx = tk.tx * kTileSize + lx;
                        int32_t gy = tk.ty * kTileSize + ly;
                        minX = std::min(minX, gx);
                        minY = std::min(minY, gy);
                        maxX = std::max(maxX, gx);
                        maxY = std::max(maxY, gy);
                    }
                }
            }
        });
        if (maxX < minX || maxY < minY) continue;

        const uint32_t w = static_cast<uint32_t>(maxX - minX + 1);
        const uint32_t h = static_cast<uint32_t>(maxY - minY + 1);
        std::vector<uint8_t> rgba(static_cast<size_t>(w) * h * 4, 0);
        l->grid.forEachAllTiles([&](const TileKey& tk, const std::vector<RGBA16F>& pixels) {
            for (int32_t ly = 0; ly < kTileSize; ++ly) {
                for (int32_t lx = 0; lx < kTileSize; ++lx) {
                    const RGBA16F& p = pixels[static_cast<size_t>(ly) * kTileSize + lx];
                    if (p.a == 0) continue;
                    const int32_t gx = tk.tx * kTileSize + lx - minX;
                    const int32_t gy = tk.ty * kTileSize + ly - minY;
                    const size_t idx = (static_cast<size_t>(gy) * w + static_cast<size_t>(gx)) * 4;
                    float a = std::clamp(halfToFloat(p.a), 0.0f, 1.0f);
                    // Tiles store straight (non-premultiplied) linear RGB. Keep it straight in the
                    // WebP source too, otherwise bright channels clamp and blue edges turn teal.
                    float r = linearToSrgb(halfToFloat(p.r));
                    float g = linearToSrgb(halfToFloat(p.g));
                    float b = linearToSrgb(halfToFloat(p.b));
                    rgba[idx + 0] = static_cast<uint8_t>(std::round(std::clamp(r, 0.0f, 1.0f) * 255.0f));
                    rgba[idx + 1] = static_cast<uint8_t>(std::round(std::clamp(g, 0.0f, 1.0f) * 255.0f));
                    rgba[idx + 2] = static_cast<uint8_t>(std::round(std::clamp(b, 0.0f, 1.0f) * 255.0f));
                    rgba[idx + 3] = static_cast<uint8_t>(std::round(a * 255.0f));
                }
            }
        });

        // zstd is dramatically faster than lossless WebP for raster layers and stays lossless.
        auto compressed = zstdCompress(rgba.data(), rgba.size(), 3);
        if (compressed.empty()) return false;
        LayerRasterBlob lw;
        lw.layerId = l->id;
        lw.minX = minX;
        lw.minY = minY;
        lw.w = w;
        lw.h = h;
        lw.data = std::move(compressed);
        layerImages.push_back(std::move(lw));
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

    writeU32(out, static_cast<uint32_t>(layerImages.size()));
    for (const auto& lw : layerImages) {
        writeU64(out, lw.layerId);
        writeI32(out, lw.minX);
        writeI32(out, lw.minY);
        writeU32(out, lw.w);
        writeU32(out, lw.h);
        writeU32(out, static_cast<uint32_t>(lw.data.size()));
        out.write(reinterpret_cast<const char*>(lw.data.data()),
                  static_cast<std::streamsize>(lw.data.size()));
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
