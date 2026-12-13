#pragma once
#include "brush_engine.hpp"
#include "camera.hpp"
#include "document.hpp"
#include <functional>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <queue>
#include <vector>

namespace canvas {

// --- Symmetry Guides ---
enum class SymmetryMode : int {
    None = 0,
    Vertical = 1,
    Horizontal = 2,
    Quad = 3,
    Radial = 4
};

struct SymmetryGuide {
    SymmetryMode mode = SymmetryMode::None;
    float pivotX = 0.0f;
    float pivotY = 0.0f;
    int radialSlices = 6; // 3..16

    std::vector<Vec2> mirrorPoints(float x, float y) const {
        std::vector<Vec2> pts;
        pts.push_back({x, y});
        if (mode == SymmetryMode::None) return pts;

        float dx = x - pivotX;
        float dy = y - pivotY;
        if (mode == SymmetryMode::Vertical) {
            pts.push_back({pivotX - dx, y});
        } else if (mode == SymmetryMode::Horizontal) {
            pts.push_back({x, pivotY - dy});
        } else if (mode == SymmetryMode::Quad) {
            pts.push_back({pivotX - dx, y});
            pts.push_back({x, pivotY - dy});
            pts.push_back({pivotX - dx, pivotY - dy});
        } else if (mode == SymmetryMode::Radial) {
            int n = std::clamp(radialSlices, 3, 16);
            for (int i = 1; i < n; ++i) {
                float a = (2.0f * 3.14159265358979323846f * static_cast<float>(i)) / static_cast<float>(n);
                float c = std::cos(a);
                float s = std::sin(a);
                pts.push_back({pivotX + dx * c - dy * s, pivotY + dx * s + dy * c});
            }
        }
        return pts;
    }
};

// --- Selection Mask & Transform ---
struct SelectionMask {
    bool active = false;
    int32_t x = 0;
    int32_t y = 0;
    int32_t w = 0;
    int32_t h = 0;
    std::vector<uint8_t> mask; // 0 or 255, size = w*h
    std::vector<Vec2> lassoPoints;

    void clear() {
        active = false;
        w = h = 0;
        mask.clear();
        lassoPoints.clear();
    }

    void setRect(int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
        x = std::min(x0, x1);
        y = std::min(y0, y1);
        w = std::max(1, std::abs(x1 - x0));
        h = std::max(1, std::abs(y1 - y0));
        w = std::min(w, 8192);
        h = std::min(h, 8192);
        mask.assign(static_cast<size_t>(w) * static_cast<size_t>(h), 255u);
        lassoPoints.clear();
        active = true;
    }

    void setLasso(const std::vector<Vec2>& poly) {
        if (poly.size() < 3) { clear(); return; }
        lassoPoints = poly;
        float minX = poly[0].x, maxX = poly[0].x;
        float minY = poly[0].y, maxY = poly[0].y;
        for (const auto& p : poly) {
            minX = std::min(minX, p.x); maxX = std::max(maxX, p.x);
            minY = std::min(minY, p.y); maxY = std::max(maxY, p.y);
        }
        x = static_cast<int32_t>(std::floor(minX));
        y = static_cast<int32_t>(std::floor(minY));
        w = std::clamp(static_cast<int32_t>(std::ceil(maxX - minX)) + 1, 1, 8192);
        h = std::clamp(static_cast<int32_t>(std::ceil(maxY - minY)) + 1, 1, 8192);
        mask.assign(static_cast<size_t>(w) * static_cast<size_t>(h), 0u);

        // Scanline even-odd polygon fill
        std::vector<float> nodes;
        for (int32_t row = 0; row < h; ++row) {
            float py = static_cast<float>(y + row) + 0.5f;
            nodes.clear();
            size_t j = poly.size() - 1;
            for (size_t i = 0; i < poly.size(); ++i) {
                if ((poly[i].y < py && poly[j].y >= py) || (poly[j].y < py && poly[i].y >= py)) {
                    float ix = poly[i].x + (py - poly[i].y) / (poly[j].y - poly[i].y) * (poly[j].x - poly[i].x);
                    nodes.push_back(ix);
                }
                j = i;
            }
            std::sort(nodes.begin(), nodes.end());
            for (size_t k = 0; k + 1 < nodes.size(); k += 2) {
                int32_t sx = std::max(0, static_cast<int32_t>(std::floor(nodes[k])) - x);
                int32_t ex = std::min(w - 1, static_cast<int32_t>(std::ceil(nodes[k + 1])) - x);
                for (int32_t col = sx; col <= ex; ++col) {
                    mask[static_cast<size_t>(row) * static_cast<size_t>(w) + static_cast<size_t>(col)] = 255u;
                }
            }
        }
        active = true;
    }

    bool contains(int32_t wx, int32_t wy) const noexcept {
        if (!active) return true;
        int32_t lx = wx - x;
        int32_t ly = wy - y;
        if (lx < 0 || ly < 0 || lx >= w || ly >= h) return false;
        return mask[static_cast<size_t>(ly) * static_cast<size_t>(w) + static_cast<size_t>(lx)] > 0;
    }
};

// Fast integer translation of a layer's pixels (no resampling).
void translateLayerGrid(Layer& layer, int32_t dx, int32_t dy);

// Move / Scale / Rotate selected pixels on one layer. Callers own the undo transaction.
// Returns true when the layer actually contained selected pixels.
bool transformSelectionOnLayer(Document& doc,
                                      Layer& layer,
                                      const SelectionMask& sel,
                                      float translateX, float translateY,
                                      float scale, float angleRad);

// Move / Scale / Rotate selected pixels on the active layer (inside an undo transaction)
void transformSelection(Document& doc,
                               const SelectionMask& sel,
                               float translateX, float translateY,
                               float scale, float angleRad);

// Lift the active layer's selected pixels out of the document (one open undo transaction).
// The caller shows/pastes them, then commits or restores.
bool liftSelectionFromLayer(Document& doc,
                                   Layer& layer,
                                   const SelectionMask& sel,
                                   std::vector<RGBA16F>& lifted);

void restoreLiftedSelection(Document& doc,
                                   Layer& layer,
                                   const SelectionMask& sel,
                                   const std::vector<RGBA16F>& lifted);

void dropTransformedSelection(Document& doc,
                                     Layer& layer,
                                     const SelectionMask& sel,
                                     const std::vector<RGBA16F>& lifted,
                                     float translateX, float translateY,
                                     float scale, float angleRad,
                                     bool fastPreview = false,
                                     const std::function<void(const TileKey&)>& beforeTileWrite = {});

bool buildLiftedPreviewRGBA8(const std::vector<RGBA16F>& lifted,
                                    int32_t w, int32_t h,
                                    float layerOpacity,
                                    std::vector<uint8_t>& out);

bool buildFramePreviewRGBA8(const Document& doc,
                                   uint64_t frameId,
                                   int32_t x, int32_t y, int32_t w, int32_t h,
                                   std::vector<uint8_t>& out);

// --- Bounded Flood Fill (never hangs on infinite empty canvas or huge artboards) ---
size_t floodFill(Document& doc,
                        int32_t startX, int32_t startY,
                        float fillR, float fillG, float fillB, float fillA,
                        float tolerance = 0.08f,
                        int32_t maxRadius = 1024);

// --- Magic Fill (ColorDrop Tap & Tune, Lineart-Protected Scribble, Enclose & Fill) ---
enum class MagicFillMode : int {
    Tap = 0,
    Scribble = 1,
    Enclose = 2
};

enum class MagicFillReferMode : int {
    EditingLayer = 0,
    OtherLayers = 1
};

struct MagicFillOptions {
    MagicFillMode mode = MagicFillMode::Tap;
    MagicFillReferMode referMode = MagicFillReferMode::OtherLayers;
    float tolerance = 0.15f;
    int closeGapPx = 4;
    int expandPx = 1;
    bool stopAtLineCenter = true;
    int32_t maxRadius = 1024;
};

struct MagicFillMask {
    int32_t x0 = 0;
    int32_t y0 = 0;
    int32_t w = 0;
    int32_t h = 0;
    int32_t fMinX = 0;
    int32_t fMinY = 0;
    int32_t fMaxX = -1;
    int32_t fMaxY = -1;
    std::vector<uint8_t> mask;
    bool hitSearchLimit = false;
    size_t pixelCount = 0;

    bool empty() const noexcept { return pixelCount == 0 || fMaxX < fMinX || fMaxY < fMinY; }
};

// Opaque lazy tile cache so interactive threshold scrubbing reuses composited
// reference tiles across drag frames without re-compositing.
struct MagicFillCache;
struct MagicFillCacheDeleter {
    void operator()(MagicFillCache* p) const noexcept;
};
using MagicFillCachePtr = std::unique_ptr<MagicFillCache, MagicFillCacheDeleter>;

MagicFillCachePtr createMagicFillCache();

bool computeMagicFillMask(const Document& doc,
                          const std::vector<Vec2>& strokePoints,
                          const MagicFillOptions& opts,
                          MagicFillMask& out,
                          MagicFillCache* cache = nullptr);

void writeMagicFillPreview(const MagicFillMask& mask,
                           const Layer& activeLayer,
                           float fillR, float fillG, float fillB, float fillA,
                           SparseTileGrid& previewGrid);

size_t commitMagicFillMask(Document& doc,
                           const MagicFillMask& mask,
                           float fillR, float fillG, float fillB, float fillA);

size_t magicFill(Document& doc,
                 const std::vector<Vec2>& strokePoints,
                 float fillR, float fillG, float fillB, float fillA,
                 const MagicFillOptions& opts = {});

// --- Frame Background Layers ---
// Solid-fill an axis-aligned rect on a layer, tile-wise: tiles fully inside
// the rect are replaced wholesale, boundary tiles are written per pixel.
// Tiles are snapshotted for undo when a transaction is open; single-layer
// transactions only bind the active layer, so non-active targets should use
// a multi-layer transaction (see refillFrameBackground below).
void fillLayerRectWithColor(Document& doc, Layer& layer, int32_t x, int32_t y,
                                   int32_t w, int32_t h, RGBA16F color);

Layer* findFrameBackgroundLayer(Document& doc, uint64_t frameId);

const Layer* findFrameBackgroundLayer(const Document& doc, uint64_t frameId);

// Give a frame its own background (paper) layer: a solid layer owned by the
// frame, inserted below every other layer of the frame so content draws on
// top of it. Returns the existing background layer when the frame already
// has one. The caller records undo (recordFrameAdded at creation time, or
// recordLayerAdded when added later from the panel).
Layer* addFrameBackgroundLayer(Document& doc, const Artboard& ab, RGBA16F color);

// Re-cover the frame rect with the background layer's current color after a
// frame resize (contents do not scale with a frame resize, but its paper
// should always cover the whole frame). One undoable step.
void refillFrameBackground(Document& doc, const Artboard& ab);

// --- Shape Rasterizers (Line, Rect, Ellipse) ---
void rasterizeLine(Document& doc, BrushEngine& be, const BrushSettings& bs,
                          float x0, float y0, float x1, float y1);

void rasterizeRect(Document& doc, BrushEngine& be, const BrushSettings& bs,
                          float x0, float y0, float x1, float y1, bool filled);

void rasterizeEllipse(Document& doc, BrushEngine& be, const BrushSettings& bs,
                             float x0, float y0, float x1, float y1, bool filled);

} // namespace canvas
