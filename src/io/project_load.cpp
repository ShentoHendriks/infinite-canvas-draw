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

bool loadProjectICDraw(Document& doc, Camera& cam, const std::string& path,
                       ProjectToolState* toolState)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;

    char magic[4]{};
    if (!in.read(magic, 4) || std::memcmp(magic, kMagic, 4) != 0) return false;
    uint32_t version = 0, rawManifestSz = 0, compManifestSz = 0;
    if (!readU32(in, version) ||
        (version != kFormatVersionV1 && version != kFormatVersionV2 &&
         version != kFormatVersionV3 && version != kFormatVersionV4 &&
         version != kFormatVersionV5 && version != kFormatVersionV6 &&
         version != kFormatVersionV7 && version != kFormatVersionV8 &&
         version != kFormatVersionV9 && version != kFormatVersion)) {
        return false;
    }
    if (!readU32(in, rawManifestSz) || !readU32(in, compManifestSz)) return false;

    // Header size sanity caps (prevent OOM on malformed files)
    constexpr uint32_t kMaxManifestBytes = 64u * 1024u * 1024u;
    constexpr uint32_t kMaxTotalTiles = 100000u;
    constexpr uint32_t kMaxCompTileBytes = 4u * 1024u * 1024u;
    if (rawManifestSz == 0 || rawManifestSz > kMaxManifestBytes || compManifestSz == 0 || compManifestSz > kMaxManifestBytes) {
        return false;
    }

    std::vector<uint8_t> compManifest(compManifestSz);
    if (!in.read(reinterpret_cast<char*>(compManifest.data()), compManifestSz)) return false;
    auto rawManifest = zstdDecompress(compManifest.data(), compManifestSz, rawManifestSz);
    if (rawManifest.empty()) return false;

    json manifest = json::parse(rawManifest.begin(), rawManifest.end(), nullptr, false);
    if (manifest.is_discarded() || !manifest.is_object()) return false;

    // Deserialize into staging Document & Camera so corrupt files never wipe the open document
    Document stagedDoc;
    Camera stagedCam = cam;
    std::unordered_map<uint64_t, Layer*> idMap;

    try {
        if (manifest.contains("camera") && !manifest["camera"].is_object()) return false;
        if (manifest.contains("layers") && !manifest["layers"].is_array()) return false;
        if (manifest.contains("artboards") && !manifest["artboards"].is_array()) return false;

        if (manifest.contains("camera")) {
            const auto& c = manifest["camera"];
            stagedCam.x = c.value("x", 0.0f);
            stagedCam.y = c.value("y", 0.0f);
            stagedCam.zoom = c.value("zoom", 1.0f);
            // Pre-v10 files encoded zoom against the legacy 0.55 base scale
            // (100% showed 0.55 screen px per canvas px). Rescale so the
            // restored view is pixel-identical under the true 1:1 scale.
            if (version < kFormatVersion) stagedCam.zoom *= 0.55f;
            stagedCam.rotation = c.value("rotation", 0.0f);
            stagedCam.flipX = c.value("flipX", false);
            stagedCam.flipY = c.value("flipY", false);
        }

        stagedDoc.layers().clear();
        const bool hasLayersArray = manifest.contains("layers") && manifest["layers"].is_array();
        if (hasLayersArray) {
            for (const auto& lj : manifest["layers"]) {
                if (!lj.is_object()) return false;
                uint64_t id = lj.value("id", 1ULL);
                std::string name = lj.value("name", "Layer");
                auto layer = std::make_unique<Layer>(id, name);
                layer->frameId = lj.value("frameId", 0ULL);
                layer->isFrameBackground = lj.value("frameBg", false);
                layer->visible = lj.value("visible", true);
                layer->opacity = std::clamp(lj.value("opacity", 1.0f), 0.0f, 1.0f);
                layer->fillOpacity = std::clamp(lj.value("fillOpacity", 1.0f), 0.0f, 1.0f);
                layer->alphaLock = lj.value("alphaLock", false);
                layer->clipped = lj.value("clipped", false);
                {
                    const int bm = lj.value("blendMode", 0);
                    layer->blendMode = (bm >= 0 && bm < kBlendModeCount)
                        ? static_cast<BlendMode>(bm) : BlendMode::Normal;
                }
                if (lj.contains("effects") && lj["effects"].is_object()) {
                    const auto& ej = lj["effects"];
                    auto& fx = layer->effects;
                    auto readCol = [](const json& node, const char* key, float c[3]) {
                        if (node.is_object() && node.contains(key) && node[key].is_array() &&
                            node[key].size() == 3) {
                            for (int i = 0; i < 3; ++i)
                                c[i] = std::clamp(node[key][static_cast<size_t>(i)].get<float>(), 0.0f, 1.0f);
                        }
                    };
                    auto sub = [&ej](const char* key) -> json {
                        return (ej.contains(key) && ej[key].is_object()) ? ej[key] : json::object();
                    };
                    auto cl01 = [](float v) { return std::clamp(v, 0.0f, 1.0f); };
                    {
                        const json s = sub("dropShadow");
                        fx.dropShadow.enabled = s.value("enabled", false);
                        fx.dropShadow.opacity = cl01(s.value("opacity", fx.dropShadow.opacity));
                        fx.dropShadow.offsetX = std::clamp(s.value("offsetX", fx.dropShadow.offsetX), -1000.0f, 1000.0f);
                        fx.dropShadow.offsetY = std::clamp(s.value("offsetY", fx.dropShadow.offsetY), -1000.0f, 1000.0f);
                        fx.dropShadow.blur = std::clamp(s.value("blur", fx.dropShadow.blur), 0.0f, 250.0f);
                        fx.dropShadow.spread = cl01(s.value("spread", fx.dropShadow.spread));
                        readCol(s, "color", fx.dropShadow.colorSRGB);
                    }
                    {
                        const json s = sub("innerShadow");
                        fx.innerShadow.enabled = s.value("enabled", false);
                        fx.innerShadow.opacity = cl01(s.value("opacity", fx.innerShadow.opacity));
                        fx.innerShadow.offsetX = std::clamp(s.value("offsetX", fx.innerShadow.offsetX), -1000.0f, 1000.0f);
                        fx.innerShadow.offsetY = std::clamp(s.value("offsetY", fx.innerShadow.offsetY), -1000.0f, 1000.0f);
                        fx.innerShadow.blur = std::clamp(s.value("blur", fx.innerShadow.blur), 0.0f, 250.0f);
                        readCol(s, "color", fx.innerShadow.colorSRGB);
                    }
                    {
                        const json s = sub("outerGlow");
                        fx.outerGlow.enabled = s.value("enabled", false);
                        fx.outerGlow.opacity = cl01(s.value("opacity", fx.outerGlow.opacity));
                        fx.outerGlow.blur = std::clamp(s.value("blur", fx.outerGlow.blur), 0.0f, 250.0f);
                        fx.outerGlow.spread = cl01(s.value("spread", fx.outerGlow.spread));
                        readCol(s, "color", fx.outerGlow.colorSRGB);
                    }
                    {
                        const json s = sub("innerGlow");
                        fx.innerGlow.enabled = s.value("enabled", false);
                        fx.innerGlow.opacity = cl01(s.value("opacity", fx.innerGlow.opacity));
                        fx.innerGlow.blur = std::clamp(s.value("blur", fx.innerGlow.blur), 0.0f, 250.0f);
                        fx.innerGlow.spread = cl01(s.value("spread", fx.innerGlow.spread));
                        readCol(s, "color", fx.innerGlow.colorSRGB);
                    }
                    {
                        const json s = sub("stroke");
                        fx.stroke.enabled = s.value("enabled", false);
                        const int pos = s.value("position", 0);
                        fx.stroke.position = (pos >= 0 && pos <= 2)
                            ? static_cast<StrokeSettings::Position>(pos) : StrokeSettings::Position::Outside;
                        fx.stroke.width = std::clamp(s.value("width", fx.stroke.width), 0.0f, 500.0f);
                        fx.stroke.opacity = cl01(s.value("opacity", fx.stroke.opacity));
                        readCol(s, "color", fx.stroke.colorSRGB);
                    }
                    {
                        const json s = sub("colorOverlay");
                        fx.colorOverlay.enabled = s.value("enabled", false);
                        fx.colorOverlay.opacity = cl01(s.value("opacity", fx.colorOverlay.opacity));
                        readCol(s, "color", fx.colorOverlay.colorSRGB);
                    }
                    {
                        const json s = sub("gradientOverlay");
                        fx.gradientOverlay.enabled = s.value("enabled", false);
                        fx.gradientOverlay.opacity = cl01(s.value("opacity", fx.gradientOverlay.opacity));
                        fx.gradientOverlay.angleDeg = std::clamp(s.value("angleDeg", fx.gradientOverlay.angleDeg), -3600.0f, 3600.0f);
                        readCol(s, "color1", fx.gradientOverlay.color1SRGB);
                        readCol(s, "color2", fx.gradientOverlay.color2SRGB);
                    }
                    {
                        const json s = sub("bevel");
                        fx.bevel.enabled = s.value("enabled", false);
                        fx.bevel.opacity = cl01(s.value("opacity", fx.bevel.opacity));
                        fx.bevel.size = std::clamp(s.value("size", fx.bevel.size), 0.0f, 250.0f);
                        fx.bevel.strength = std::clamp(s.value("strength", fx.bevel.strength), 0.0f, 4.0f);
                        fx.bevel.angleDeg = std::clamp(s.value("angleDeg", fx.bevel.angleDeg), -3600.0f, 3600.0f);
                        readCol(s, "highlight", fx.bevel.highlightSRGB);
                        readCol(s, "shadow", fx.bevel.shadowSRGB);
                    }
                }
                layer->textData.isTextLayer = lj.value("isTextLayer", false);
                if (layer->textData.isTextLayer) {
                    layer->textData.text = lj.value("text", "");
                    layer->textData.x = lj.value("textX", 0.0f);
                    layer->textData.y = lj.value("textY", 0.0f);
                    layer->textData.fontSize = lj.value("fontSize", 48.0f);
                    if (lj.contains("textColor") && lj["textColor"].is_array() && lj["textColor"].size() == 3) {
                        layer->textData.colorSRGB[0] = lj["textColor"][0].get<float>();
                        layer->textData.colorSRGB[1] = lj["textColor"][1].get<float>();
                        layer->textData.colorSRGB[2] = lj["textColor"][2].get<float>();
                    }
                    layer->textData.fontPath = lj.value("fontPath", "");
                }
                layer->imageData.isImageLayer = lj.value("isImageLayer", false);
                if (layer->imageData.isImageLayer) {
                    layer->imageData.x = lj.value("imageX", 0.0f);
                    layer->imageData.y = lj.value("imageY", 0.0f);
                    layer->imageData.width = lj.value("imageWidth", 0.0f);
                    layer->imageData.height = lj.value("imageHeight", 0.0f);
                    layer->imageData.srcW = lj.value("imageSrcW", 0);
                    layer->imageData.srcH = lj.value("imageSrcH", 0);
                }
                idMap[id] = layer.get();
                stagedDoc.layers().push_back(std::move(layer));
            }
        }
        // An explicit empty layers array is a saved zero-layer document; only a
        // missing array (legacy/corrupt manifest) falls back to one fresh layer.
        if (stagedDoc.layers().empty() && !hasLayersArray) stagedDoc.addLayer("Layer 1");
        if (!stagedDoc.layers().empty()) {
            const int64_t savedActive = manifest.value("activeLayerIndex", int64_t{0});
            if (savedActive >= 0) {
                stagedDoc.setActiveLayerIndex(std::min<size_t>(static_cast<size_t>(savedActive), stagedDoc.layers().size() - 1));
            } else {
                stagedDoc.clearActiveLayer();
            }
        }

        stagedDoc.artboards().clear();
        if (manifest.contains("artboards") && manifest["artboards"].is_array()) {
            for (const auto& aj : manifest["artboards"]) {
                if (!aj.is_object()) return false;
                Artboard& ab = stagedDoc.addArtboard(aj.value("name", "Artboard"),
                                                     aj.value("x", 0), aj.value("y", 0),
                                                     aj.value("width", 1024), aj.value("height", 640));
                ab.id = aj.value("id", ab.id);
                ab.clipToArtboard = aj.value("clipToArtboard", false);
            }
        }
        stagedDoc.setActiveArtboardIndex(manifest.value("activeArtboardIndex", -1));
        stagedDoc.syncNextIds();

        if (toolState) {
            *toolState = ProjectToolState{};
            if (manifest.contains("toolState") && manifest["toolState"].is_object()) {
                const auto& ts = manifest["toolState"];
                toolState->valid = true;
                toolState->activeTool = ts.value("activeTool", 0);
                toolState->activePresetIdx = ts.value("activePresetIdx", 0);
                toolState->subToolCategory = ts.value("subToolCategory", 0);
                toolState->lastPencilPresetIdx = ts.value("lastPencilPresetIdx", 0);
                toolState->lastPenPresetIdx = ts.value("lastPenPresetIdx", 3);
                toolState->lastBrushPresetIdx = ts.value("lastBrushPresetIdx", 4);
                toolState->lastEraserPresetIdx = ts.value("lastEraserPresetIdx", 7);
                if (ts.contains("colorSRGB") && ts["colorSRGB"].is_array() && ts["colorSRGB"].size() == 3) {
                    for (int i = 0; i < 3; ++i) toolState->colorSRGB[i] = ts["colorSRGB"][i].get<float>();
                }
                if (ts.contains("secondaryColorSRGB") && ts["secondaryColorSRGB"].is_array() && ts["secondaryColorSRGB"].size() == 3) {
                    for (int i = 0; i < 3; ++i) toolState->secondaryColorSRGB[i] = ts["secondaryColorSRGB"][i].get<float>();
                }
                if (ts.contains("canvasBgSRGB") && ts["canvasBgSRGB"].is_array() && ts["canvasBgSRGB"].size() == 3) {
                    for (int i = 0; i < 3; ++i) toolState->canvasBgSRGB[i] = ts["canvasBgSRGB"][i].get<float>();
                }
                toolState->showCanvasBg = ts.value("showCanvasBg", true);
                toolState->colorHue = ts.value("colorHue", 225.0f);
                toolState->colorSat = ts.value("colorSat", 0.20f);
                toolState->colorVal = ts.value("colorVal", 0.10f);
                if (ts.contains("customPresetBrushes") && ts["customPresetBrushes"].is_array()) {
                    for (const auto& pj : ts["customPresetBrushes"]) {
                        if (!pj.is_object()) continue;
                        BrushSettings b;
                        b.size = pj.value("size", b.size);
                        b.hardness = pj.value("hardness", b.hardness);
                        b.opacity = pj.value("opacity", b.opacity);
                        b.flow = pj.value("flow", b.flow);
                        b.spacing = pj.value("spacing", b.spacing);
                        b.scatter = pj.value("scatter", b.scatter);
                        b.angleDeg = pj.value("angleDeg", b.angleDeg);
                        b.roundness = pj.value("roundness", b.roundness);
                        b.stabilizer = pj.value("stabilizer", b.stabilizer);
                        b.pressureGamma = pj.value("pressureGamma", b.pressureGamma);
                        b.pressureSize = pj.value("pressureSize", b.pressureSize);
                        b.pressureOpacity = pj.value("pressureOpacity", b.pressureOpacity);
                        b.tiltAngle = pj.value("tiltAngle", b.tiltAngle);
                        b.eraser = pj.value("eraser", b.eraser);
                        b.tip = static_cast<BrushTipKind>(pj.value("tip", static_cast<int>(b.tip)));
                        b.pressureCurveActive = pj.value("pressureCurveActive", b.pressureCurveActive);
                        b.barrelAngle = pj.value("barrelAngle", b.barrelAngle);
                        b.initialDirection = pj.value("initialDirection", b.initialDirection);
                        b.directionRotation = std::clamp(pj.value("directionRotation", b.directionRotation), -1.0f, 1.0f);
                        b.angleFadeSteps = pj.value("angleFadeSteps", b.angleFadeSteps);
                        b.angleSweep = pj.value("angleSweep", b.angleSweep);
                        b.angleSweepMin = std::clamp(pj.value("angleSweepMin", b.angleSweepMin), 0.0f, 1.0f);
                        b.dualSize = std::max(0.0f, pj.value("dualSize", b.dualSize));
                        b.dualAngleDeg = pj.value("dualAngleDeg", b.dualAngleDeg);
                        b.dualRoundness = std::clamp(pj.value("dualRoundness", b.dualRoundness), 0.1f, 1.0f);
                        b.dualBlendMode = pj.value("dualBlendMode", b.dualBlendMode);
                        b.tiltSize = pj.value("tiltSize", b.tiltSize);
                        b.tiltRoundness = pj.value("tiltRoundness", b.tiltRoundness);
                        b.roundnessMin = std::clamp(pj.value("roundnessMin", b.roundnessMin), 0.1f, 1.0f);
                        b.taperInPx = std::max(0.0f, pj.value("taperInPx", b.taperInPx));
                        b.taperRatio = std::clamp(pj.value("taperRatio", b.taperRatio), 0.05f, 1.0f);
                        b.taperOutPx = std::max(0.0f, pj.value("taperOutPx", b.taperOutPx));
                        b.taperOutRatio = std::clamp(pj.value("taperOutRatio", b.taperOutRatio), 0.05f, 1.0f);
                        b.patternSequential = pj.value("patternSequential", b.patternSequential);
                        if (pj.contains("pressureCurve") && pj["pressureCurve"].is_array() &&
                            pj["pressureCurve"].size() == 5) {
                            for (size_t ci = 0; ci < 5; ++ci) {
                                const auto& pt = pj["pressureCurve"][ci];
                                if (pt.is_array() && pt.size() == 2) {
                                    b.pressureCurve[ci][0] = std::clamp(pt[0].get<float>(), 0.0f, 1.0f);
                                    b.pressureCurve[ci][1] = std::clamp(pt[1].get<float>(), 0.0f, 1.0f);
                                }
                            }
                        }
                        toolState->customPresetBrushes.push_back(b);
                    }
                }
                if (ts.contains("colorHistory") && ts["colorHistory"].is_array()) {
                    for (const auto& cj : ts["colorHistory"]) {
                        if (cj.is_array() && cj.size() == 3) {
                            toolState->colorHistory.push_back({cj[0].get<float>(), cj[1].get<float>(), cj[2].get<float>()});
                        }
                    }
                }
            }
        }
    } catch (const json::exception&) {
        return false;
    }

    if (version == kFormatVersionV5 || version == kFormatVersionV4) {
        uint32_t payloadCount = 0;
        if (!readU32(in, payloadCount) || payloadCount > 4096u) return false;
        const ClipRect clip = stagedDoc.activeClipRect();
        for (uint32_t i = 0; i < payloadCount; ++i) {
            uint64_t layerId = 0;
            uint8_t mode = 0;
            if (!readU64(in, layerId) || !in.read(reinterpret_cast<char*>(&mode), 1)) return false;
            auto it = idMap.find(layerId);
            if (mode == 1) {
                uint32_t rawVecSz = 0, compVecSz = 0;
                if (!readU32(in, rawVecSz) || !readU32(in, compVecSz)) return false;
                if (rawVecSz == 0 || rawVecSz > 256u * 1024u * 1024u || compVecSz == 0 || compVecSz > 256u * 1024u * 1024u) {
                    return false;
                }
                std::vector<uint8_t> compVec(compVecSz);
                if (!in.read(reinterpret_cast<char*>(compVec.data()), compVecSz)) return false;
                auto rawVec = zstdDecompress(compVec.data(), compVecSz, rawVecSz);
                if (rawVec.size() != rawVecSz) return false;
                if (it != idMap.end()) {
                    std::vector<LegacyVectorStroke> strokes;
                    bool ok = (version == kFormatVersionV5)
                        ? deserializeVectorStrokesV5(rawVec.data(), rawVec.size(), strokes)
                        : deserializeVectorStrokes(rawVec.data(), rawVec.size(), strokes);
                    if (!ok) return false;
                    replayLegacyVectorStrokes(*it->second, strokes, clip);
                }
            } else {
                int32_t minX = 0, minY = 0;
                uint32_t w = 0, h = 0, webpSz = 0;
                if (!readI32(in, minX) || !readI32(in, minY) ||
                    !readU32(in, w) || !readU32(in, h) || !readU32(in, webpSz)) {
                    return false;
                }
                if (w == 0 || h == 0 || w > 32768u || h > 32768u || webpSz == 0 || webpSz > 64u * 1024u * 1024u) {
                    return false;
                }
                std::vector<uint8_t> webpBuf(webpSz);
                if (!in.read(reinterpret_cast<char*>(webpBuf.data()), webpSz)) return false;
                int decW = 0, decH = 0;
                uint8_t* decoded = WebPDecodeRGBA(webpBuf.data(), webpSz, &decW, &decH);
                if (!decoded || decW != static_cast<int>(w) || decH != static_cast<int>(h)) {
                    if (decoded) WebPFree(decoded);
                    return false;
                }
                if (it != idMap.end()) {
                    for (uint32_t y = 0; y < h; ++y) {
                        for (uint32_t x = 0; x < w; ++x) {
                            const uint8_t* sp = decoded + (static_cast<size_t>(y) * w + x) * 4;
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
                            RGBA16F px{floatToHalf(r), floatToHalf(g), floatToHalf(b), floatToHalf(a)};
                            it->second->grid.setPixel(minX + static_cast<int32_t>(x),
                                                      minY + static_cast<int32_t>(y), px);
                        }
                    }
                }
                WebPFree(decoded);
            }
        }
    } else if (version == kFormatVersion || version == kFormatVersionV9 ||
               version == kFormatVersionV8 ||
               version == kFormatVersionV7 || version == kFormatVersionV6 ||
               version == kFormatVersionV3) {
        uint32_t layerImgCount = 0;
        if (!readU32(in, layerImgCount) || layerImgCount > 4096u) return false;
        for (uint32_t i = 0; i < layerImgCount; ++i) {
            uint64_t layerId = 0;
            int32_t minX = 0, minY = 0;
            uint32_t w = 0, h = 0, compSz = 0;
            if (!readU64(in, layerId) || !readI32(in, minX) || !readI32(in, minY) ||
                !readU32(in, w) || !readU32(in, h) || !readU32(in, compSz)) {
                return false;
            }
            if (w == 0 || h == 0 || w > 32768u || h > 32768u || compSz == 0 || compSz > 64u * 1024u * 1024u) {
                return false;
            }
            std::vector<uint8_t> payload(compSz);
            if (!in.read(reinterpret_cast<char*>(payload.data()), compSz)) return false;
            std::vector<uint8_t> decoded;
            if (version == kFormatVersion || version == kFormatVersionV9) {
                decoded = zstdDecompress(payload.data(), payload.size(),
                                         static_cast<size_t>(w) * h * 4u);
                if (decoded.size() != static_cast<size_t>(w) * h * 4u) return false;
            } else {
                int decW = 0, decH = 0;
                uint8_t* webp = WebPDecodeRGBA(payload.data(), compSz, &decW, &decH);
                if (!webp || decW != static_cast<int>(w) || decH != static_cast<int>(h)) {
                    if (webp) WebPFree(webp);
                    return false;
                }
                decoded.assign(webp, webp + static_cast<size_t>(w) * h * 4u);
                WebPFree(webp);
            }
            const bool straightSource =
                (version == kFormatVersion || version == kFormatVersionV9 ||
                 version == kFormatVersionV8);
            auto it = idMap.find(layerId);
            if (it != idMap.end()) {
                for (uint32_t y = 0; y < h; ++y) {
                    for (uint32_t x = 0; x < w; ++x) {
                        const uint8_t* sp = decoded.data() + (static_cast<size_t>(y) * w + x) * 4;
                        if (sp[3] == 0) continue;
                        const float a = static_cast<float>(sp[3]) / 255.0f;
                        float r = srgbToLinear(static_cast<float>(sp[0]) / 255.0f);
                        float g = srgbToLinear(static_cast<float>(sp[1]) / 255.0f);
                        float b = srgbToLinear(static_cast<float>(sp[2]) / 255.0f);
                        if (!straightSource) {
                            // v7 and older divided color by alpha before storing. Undo that and
                            // repair bright channels that were clamped back to exactly alpha.
                            r *= a; g *= a; b *= a;
                            if (a > 0.02f && a < 0.995f) {
                                constexpr float kClampEps = 0.004f;
                                if (std::abs(r - a) < kClampEps) r = 1.0f;
                                if (std::abs(g - a) < kClampEps) g = 1.0f;
                                if (std::abs(b - a) < kClampEps) b = 1.0f;
                            }
                        }
                        RGBA16F px{floatToHalf(r), floatToHalf(g), floatToHalf(b), floatToHalf(a)};
                        it->second->grid.setPixel(minX + static_cast<int32_t>(x),
                                                  minY + static_cast<int32_t>(y), px);
                    }
                }
            }
        }

        // v7/v8/v9/v10: fast zstd image sources; raster tiles are rebuilt from them on open.
        if (version == kFormatVersion || version == kFormatVersionV9 ||
            version == kFormatVersionV8 || version == kFormatVersionV7) {
            uint32_t imageSourceCount = 0;
            if (!readU32(in, imageSourceCount) || imageSourceCount > 4096u) return false;
            for (uint32_t i = 0; i < imageSourceCount; ++i) {
                uint64_t layerId = 0;
                uint32_t w = 0, h = 0, compSz = 0;
                if (!readU64(in, layerId) || !readU32(in, w) || !readU32(in, h) || !readU32(in, compSz)) {
                    return false;
                }
                if (w == 0 || h == 0 || w > 32768u || h > 32768u || compSz == 0 || compSz > 512u * 1024u * 1024u) {
                    return false;
                }
                std::vector<uint8_t> comp(compSz);
                if (!in.read(reinterpret_cast<char*>(comp.data()), compSz)) return false;
                auto it = idMap.find(layerId);
                if (it == idMap.end()) continue;
                Layer* layer = it->second;
                if (!layer->imageData.isImageLayer) continue;

                const size_t expected = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
                auto raw = zstdDecompress(comp.data(), compSz, expected);
                if (raw.size() != expected) {
                    layer->imageData = ImageLayerData{};
                    continue;
                }
                layer->imageData.srcW = static_cast<int32_t>(w);
                layer->imageData.srcH = static_cast<int32_t>(h);
                layer->imageData.srcRGBA = std::move(raw);
                if (layer->imageData.width <= 0.0f || layer->imageData.height <= 0.0f) {
                    layer->imageData.width = static_cast<float>(w);
                    layer->imageData.height = static_cast<float>(h);
                }
            }

            for (auto& l : stagedDoc.layers()) {
                if (!l->imageData.isImageLayer) continue;
                if (l->imageData.srcW <= 0 || l->imageData.srcH <= 0 ||
                    l->imageData.srcRGBA.size() != static_cast<size_t>(l->imageData.srcW) * static_cast<size_t>(l->imageData.srcH) * 4u) {
                    l->imageData = ImageLayerData{};
                    continue;
                }
                rasterizeImageLayer(*l, false);
            }
        } else if (version == kFormatVersionV6) {
            // v6: original sources were stored as lossless WebP alongside the raster blob.
            uint32_t imageSourceCount = 0;
            if (!readU32(in, imageSourceCount) || imageSourceCount > 4096u) return false;
            for (uint32_t i = 0; i < imageSourceCount; ++i) {
                uint64_t layerId = 0;
                uint32_t w = 0, h = 0, webpSz = 0;
                if (!readU64(in, layerId) || !readU32(in, w) || !readU32(in, h) || !readU32(in, webpSz)) {
                    return false;
                }
                if (w == 0 || h == 0 || w > 32768u || h > 32768u || webpSz == 0 || webpSz > 256u * 1024u * 1024u) {
                    return false;
                }
                std::vector<uint8_t> webpBuf(webpSz);
                if (!in.read(reinterpret_cast<char*>(webpBuf.data()), webpSz)) return false;
                auto it = idMap.find(layerId);
                if (it == idMap.end()) continue;
                Layer* layer = it->second;
                if (!layer->imageData.isImageLayer) continue;

                int decW = 0, decH = 0;
                uint8_t* decoded = WebPDecodeRGBA(webpBuf.data(), webpSz, &decW, &decH);
                if (!decoded || decW != static_cast<int>(w) || decH != static_cast<int>(h)) {
                    if (decoded) WebPFree(decoded);
                    layer->imageData.isImageLayer = false;
                    layer->imageData.srcRGBA.clear();
                    continue;
                }
                layer->imageData.srcW = decW;
                layer->imageData.srcH = decH;
                layer->imageData.srcRGBA.assign(decoded, decoded + static_cast<size_t>(decW) * static_cast<size_t>(decH) * 4u);
                if (layer->imageData.width <= 0.0f || layer->imageData.height <= 0.0f) {
                    layer->imageData.width = static_cast<float>(decW);
                    layer->imageData.height = static_cast<float>(decH);
                }
                WebPFree(decoded);
            }

            // Any image layer whose payload was missing or invalid falls back to a plain raster layer.
            for (auto& l : stagedDoc.layers()) {
                if (!l->imageData.isImageLayer) continue;
                if (l->imageData.srcW <= 0 || l->imageData.srcH <= 0 ||
                    l->imageData.srcRGBA.size() != static_cast<size_t>(l->imageData.srcW) * static_cast<size_t>(l->imageData.srcH) * 4u) {
                    l->imageData = ImageLayerData{};
                }
            }
        }
    } else {
        uint32_t totalTiles = 0;
        if (!readU32(in, totalTiles) || totalTiles > kMaxTotalTiles) return false;
        const size_t expectedTileBytes = static_cast<size_t>(kTilePixelCount) * sizeof(RGBA16F);
        if (version == kFormatVersionV1) {
            for (uint32_t i = 0; i < totalTiles; ++i) {
                uint64_t layerId = 0;
                int32_t tx = 0, ty = 0;
                uint32_t compSz = 0;
                if (!readU64(in, layerId) || !readI32(in, tx) || !readI32(in, ty) || !readU32(in, compSz)) return false;
                if (compSz == 0 || compSz > kMaxCompTileBytes) return false;
                std::vector<uint8_t> comp(compSz);
                if (!in.read(reinterpret_cast<char*>(comp.data()), compSz)) return false;
                auto raw = zstdDecompress(comp.data(), compSz, expectedTileBytes);
                if (raw.size() != expectedTileBytes) return false;
                auto it = idMap.find(layerId);
                if (it != idMap.end()) {
                    auto tile = std::make_unique<Tile>();
                    std::memcpy(tile->pixels.data(), raw.data(), expectedTileBytes);
                    it->second->grid.setTile({tx, ty}, std::move(tile));
                }
            }
        } else if (totalTiles > 0) {
            uint64_t rawSolidSz = 0, compSolidSz = 0;
            if (!readU64(in, rawSolidSz) || !readU64(in, compSolidSz)) return false;
            const size_t entryBytes = 16 + expectedTileBytes;
            const uint64_t expectedSolidSz = static_cast<uint64_t>(totalTiles) * entryBytes;
            if (rawSolidSz != expectedSolidSz || compSolidSz == 0 || compSolidSz > expectedSolidSz + 1024ULL * 1024ULL) {
                return false;
            }
            std::vector<uint8_t> compSolid(static_cast<size_t>(compSolidSz));
            if (!in.read(reinterpret_cast<char*>(compSolid.data()), static_cast<std::streamsize>(compSolidSz))) return false;
            auto rawSolid = zstdDecompress(compSolid.data(), static_cast<size_t>(compSolidSz), static_cast<size_t>(rawSolidSz));
            if (rawSolid.size() != static_cast<size_t>(rawSolidSz)) return false;

            for (uint32_t i = 0; i < totalTiles; ++i) {
                const uint8_t* src = rawSolid.data() + static_cast<size_t>(i) * entryBytes;
                uint64_t layerId = 0;
                int32_t tx = 0, ty = 0;
                std::memcpy(&layerId, src, 8);
                std::memcpy(&tx, src + 8, 4);
                std::memcpy(&ty, src + 12, 4);
                auto it = idMap.find(layerId);
                if (it != idMap.end()) {
                    auto tile = std::make_unique<Tile>();
                    std::memcpy(tile->pixels.data(), src + 16, expectedTileBytes);
                    it->second->grid.setTile({tx, ty}, std::move(tile));
                }
            }
        }
    }

    stagedDoc.markAllCompositeDirty();
    stagedDoc.clearHistory();
    doc = std::move(stagedDoc);
    cam = stagedCam;
    return true;
}

} // namespace canvas
