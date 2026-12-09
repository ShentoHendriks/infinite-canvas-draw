#pragma once
#include "core/camera.hpp"
#include "core/document.hpp"
#include <string>
#include <vector>

namespace canvas {

enum class ExportImageFormat : int {
    PNG8 = 0,
    PNG16 = 1,
    JPEG = 2,
    WebP = 3
};

// Custom fast binary project format (.icdraw):
// Magic "ICDR", version 1, zstd-compressed JSON manifest + zstd-compressed sparse RGBA16F tiles
bool saveProjectICDraw(const Document& doc, const Camera& cam, const std::string& path);
bool loadProjectICDraw(Document& doc, Camera& cam, const std::string& path, bool deferLargeReplay = false);

// Crash-safe atomic autosave (writes temp file then atomic rename)
bool atomicAutosaveICDraw(const Document& doc, const Camera& cam, const std::string& path);
bool stepPendingReplay(Document& doc, double budgetMs = 8.0);

struct AtelierSessionState {
    std::vector<std::string> recentFiles;
    std::string lastProjectPath = "Untitled.icdraw";
    bool hasNamedProject = false;
    bool wasUnsaved = false;
};

bool saveAtelierSession(const AtelierSessionState& session, const std::string& path);
bool loadAtelierSession(AtelierSessionState& session, const std::string& path);

// Export a region (artboard or full canvas bounds) to PNG (8/16-bit), JPEG, or WebP
bool exportRegionImage(const Document& doc,
                       int32_t x, int32_t y, int32_t w, int32_t h,
                       const std::string& path,
                       ExportImageFormat fmt,
                       int quality = 92);

// Convenience: export a single Artboard, all Artboards to a folder, or full canvas bounds
bool exportArtboardImage(const Document& doc, size_t artboardIdx, const std::string& path, ExportImageFormat fmt);
bool exportFullCanvasImage(const Document& doc, const std::string& path, ExportImageFormat fmt);

// Import PNG, JPEG, or WebP onto a new layer at (originX, originY)
bool importImageAsLayer(Document& doc, const std::string& path, int32_t originX = 0, int32_t originY = 0);

} // namespace canvas
