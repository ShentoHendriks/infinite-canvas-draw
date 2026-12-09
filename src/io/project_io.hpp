#pragma once
#include "core/camera.hpp"
#include "core/document.hpp"
#include <array>
#include <string>
#include <vector>

namespace canvas {

struct ProjectToolState {
    bool valid = false;
    int activeTool = 0;
    int activePresetIdx = 0;
    int subToolCategory = 0;
    int lastPencilPresetIdx = 0;
    int lastPenPresetIdx = 3;
    int lastBrushPresetIdx = 4;
    int lastEraserPresetIdx = 7;
    float colorSRGB[3] = {0.08f, 0.085f, 0.10f};
    float secondaryColorSRGB[3] = {1.0f, 1.0f, 1.0f};
    float canvasBgSRGB[3] = {1.0f, 1.0f, 1.0f};
    float colorHue = 225.0f;
    float colorSat = 0.20f;
    float colorVal = 0.10f;
    std::vector<BrushSettings> customPresetBrushes;
    std::vector<std::array<float, 3>> colorHistory;
};

enum class ExportImageFormat : int {
    PNG8 = 0,
    PNG16 = 1,
    JPEG = 2,
    WebP = 3,
    PDF = 4
};

// Custom fast binary project format (.icdraw):
// Magic "ICDR", version 1, zstd-compressed JSON manifest + zstd-compressed sparse RGBA16F tiles
bool saveProjectICDraw(const Document& doc, const Camera& cam, const std::string& path,
                       const ProjectToolState* toolState = nullptr);
bool loadProjectICDraw(Document& doc, Camera& cam, const std::string& path,
                       ProjectToolState* toolState = nullptr);

// Crash-safe atomic autosave (writes temp file then atomic rename)
bool atomicAutosaveICDraw(const Document& doc, const Camera& cam, const std::string& path,
                          const ProjectToolState* toolState = nullptr);

struct AtelierSessionState {
    std::vector<std::string> recentFiles;
    std::string lastProjectPath = "Untitled.icdraw";
    bool hasNamedProject = false;
    bool wasUnsaved = false;
};

bool saveAtelierSession(const AtelierSessionState& session, const std::string& path);
bool loadAtelierSession(AtelierSessionState& session, const std::string& path);

// Export a region (artboard or full canvas bounds) to PNG (8/16-bit), JPEG, WebP, or PDF
bool exportRegionImage(const Document& doc,
                       int32_t x, int32_t y, int32_t w, int32_t h,
                       const std::string& path,
                       ExportImageFormat fmt,
                       int quality = 92,
                       const float bgSRGB[3] = nullptr,
                       int scale = 1);

// Convenience: export a single Artboard, full canvas bounds, or current viewport
bool exportArtboardImage(const Document& doc, size_t artboardIdx, const std::string& path,
                         ExportImageFormat fmt, int quality = 92,
                         const float bgSRGB[3] = nullptr, int scale = 1);
bool exportFullCanvasImage(const Document& doc, const std::string& path,
                           ExportImageFormat fmt, int quality = 92,
                           const float bgSRGB[3] = nullptr, int scale = 1);
bool exportViewportImage(const Document& doc, const Camera& cam,
                         int32_t vpW, int32_t vpH, const float bgSRGB[3],
                         const std::string& path, ExportImageFormat fmt,
                         int quality = 92, int scale = 1);

// Import PNG, JPEG, or WebP onto a new layer at (originX, originY), or paste raw RGBA pixels
bool importImageAsLayer(Document& doc, const std::string& path, int32_t originX = 0, int32_t originY = 0);
bool importImageFromMemoryAsLayer(Document& doc, const uint8_t* rgba, int32_t w, int32_t h,
                                  int32_t originX = 0, int32_t originY = 0,
                                  const std::string& layerName = "Pasted Image");
void rasterizeImageLayer(Layer& layer, bool fastPreview, bool forceNearest);
} // namespace canvas
