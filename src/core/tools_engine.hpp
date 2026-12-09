#pragma once
#include "brush_engine.hpp"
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
inline void translateLayerGrid(Layer& layer, int32_t dx, int32_t dy) {
    if (dx == 0 && dy == 0) return;
    SparseTileGrid shifted(layer.grid.maxResidentTiles());
    layer.grid.translateInto(shifted, dx, dy);
    layer.grid = std::move(shifted);
}

// Move / Scale / Rotate selected pixels on one layer. Callers own the undo transaction.
// Returns true when the layer actually contained selected pixels.
inline bool transformSelectionOnLayer(Document& doc,
                                      Layer& layer,
                                      const SelectionMask& sel,
                                      float translateX, float translateY,
                                      float scale, float angleRad) {
    if (!sel.active || sel.w <= 0 || sel.h <= 0) return false;

    // Extract source pixels and clear original selection
    std::vector<RGBA16F> src(static_cast<size_t>(sel.w) * static_cast<size_t>(sel.h), RGBA16F{});
    bool anySelected = false;
    for (int32_t row = 0; row < sel.h; ++row) {
        for (int32_t col = 0; col < sel.w; ++col) {
            size_t idx = static_cast<size_t>(row) * static_cast<size_t>(sel.w) + static_cast<size_t>(col);
            if (sel.mask[idx] == 0) continue;
            int32_t wx = sel.x + col;
            int32_t wy = sel.y + row;
            const RGBA16F px = layer.grid.getPixel(wx, wy);
            if (px.a == 0) continue;
            src[idx] = px;
            anySelected = true;
            TileKey tk; int32_t lx, ly;
            worldToTileLocal(wx, wy, tk, lx, ly);
            doc.snapshotTileBeforeEditOnLayer(layer.id, tk);
            layer.grid.setPixel(wx, wy, RGBA16F{});
        }
    }
    if (!anySelected) return false;

    float cx = static_cast<float>(sel.x) + static_cast<float>(sel.w) * 0.5f;
    float cy = static_cast<float>(sel.y) + static_cast<float>(sel.h) * 0.5f;
    float effScale = std::clamp(scale, 0.05f, 16.0f);
    float cosA = std::cos(-angleRad);
    float sinA = std::sin(-angleRad);

    float halfDiag = std::sqrt(static_cast<float>(sel.w * sel.w + sel.h * sel.h)) * 0.5f * effScale + 2.0f;
    int32_t minX = static_cast<int32_t>(std::floor(cx + translateX - halfDiag));
    int32_t maxX = static_cast<int32_t>(std::ceil(cx + translateX + halfDiag));
    int32_t minY = static_cast<int32_t>(std::floor(cy + translateY - halfDiag));
    int32_t maxY = static_cast<int32_t>(std::ceil(cy + translateY + halfDiag));

    auto sampleBilinear = [&](float fx, float fy, float& r, float& g, float& b, float& a) -> bool {
        float x0f = std::floor(fx - 0.5f);
        float y0f = std::floor(fy - 0.5f);
        float tx = (fx - 0.5f) - x0f;
        float ty = (fy - 0.5f) - y0f;
        int32_t x0 = static_cast<int32_t>(x0f);
        int32_t y0 = static_cast<int32_t>(y0f);

        float pmR = 0, pmG = 0, pmB = 0, pmA = 0;
        const float w[4] = {(1.0f - tx) * (1.0f - ty), tx * (1.0f - ty), (1.0f - tx) * ty, tx * ty};
        const int32_t ox[4] = {0, 1, 0, 1};
        const int32_t oy[4] = {0, 0, 1, 1};
        for (int k = 0; k < 4; ++k) {
            int32_t ix = x0 + ox[k];
            int32_t iy = y0 + oy[k];
            if (ix < 0 || iy < 0 || ix >= sel.w || iy >= sel.h) continue;
            size_t idx = static_cast<size_t>(iy) * static_cast<size_t>(sel.w) + static_cast<size_t>(ix);
            if (sel.mask[idx] == 0 || src[idx].a == 0) continue;
            float pr, pg, pb, pa;
            src[idx].toLinear(pr, pg, pb, pa);
            pmR += pr * pa * w[k];
            pmG += pg * pa * w[k];
            pmB += pb * pa * w[k];
            pmA += pa * w[k];
        }
        if (pmA <= 0.0005f) return false;
        r = pmR / pmA; g = pmG / pmA; b = pmB / pmA; a = pmA;
        return true;
    };

    for (int32_t wy = minY; wy <= maxY; ++wy) {
        for (int32_t wx = minX; wx <= maxX; ++wx) {
            float dx = (static_cast<float>(wx) + 0.5f - (cx + translateX)) / effScale;
            float dy = (static_cast<float>(wy) + 0.5f - (cy + translateY)) / effScale;
            float sx = (dx * cosA - dy * sinA) + static_cast<float>(sel.w) * 0.5f;
            float sy = (dx * sinA + dy * cosA) + static_cast<float>(sel.h) * 0.5f;
            float sr, sg, sb, sa;
            if (!sampleBilinear(sx, sy, sr, sg, sb, sa)) continue;

            TileKey tk; int32_t lx, ly;
            worldToTileLocal(wx, wy, tk, lx, ly);
            doc.snapshotTileBeforeEditOnLayer(layer.id, tk);
            float dr, dg, db, da;
            layer.grid.getPixel(wx, wy).toLinear(dr, dg, db, da);
            compositePixelLinear(dr, dg, db, da, sr, sg, sb, sa, 1.0f, BlendMode::Normal);
            layer.grid.setPixel(wx, wy, RGBA16F::fromLinear(dr, dg, db, da));
        }
    }
    return true;
}

// Move / Scale / Rotate selected pixels on the active layer (inside an undo transaction)
inline void transformSelection(Document& doc,
                               const SelectionMask& sel,
                               float translateX, float translateY,
                               float scale, float angleRad) {
    if (!sel.active || sel.w <= 0 || sel.h <= 0) return;
    doc.beginTransaction("Transform Selection");
    transformSelectionOnLayer(doc, doc.activeLayer(), sel, translateX, translateY, scale, angleRad);
    doc.commitTransaction();
}

// Lift the active layer's selected pixels out of the document (one open undo transaction).
// The caller shows/pastes them, then commits or restores.
inline bool liftSelectionFromLayer(Document& doc,
                                   Layer& layer,
                                   const SelectionMask& sel,
                                   std::vector<RGBA16F>& lifted) {
    lifted.assign(static_cast<size_t>(sel.w) * static_cast<size_t>(sel.h), RGBA16F{});
    if (!sel.active || sel.w <= 0 || sel.h <= 0) return false;
    doc.beginTransaction("Move Selection");
    bool any = false;
    for (int32_t row = 0; row < sel.h; ++row) {
        for (int32_t col = 0; col < sel.w; ++col) {
            const size_t idx = static_cast<size_t>(row) * static_cast<size_t>(sel.w) + static_cast<size_t>(col);
            if (sel.mask[idx] == 0) continue;
            const int32_t wx = sel.x + col;
            const int32_t wy = sel.y + row;
            const RGBA16F px = layer.grid.getPixel(wx, wy);
            if (px.a == 0) continue;
            lifted[idx] = px;
            any = true;
            TileKey tk; int32_t lx, ly;
            worldToTileLocal(wx, wy, tk, lx, ly);
            doc.snapshotTileBeforeEditOnLayer(layer.id, tk);
            layer.grid.setPixel(wx, wy, RGBA16F{});
        }
    }
    if (!any) {
        doc.cancelTransaction();
        lifted.clear();
        return false;
    }
    return true;
}

inline void restoreLiftedSelection(Document& doc,
                                   Layer& layer,
                                   const SelectionMask& sel,
                                   const std::vector<RGBA16F>& lifted) {
    if (lifted.size() != static_cast<size_t>(sel.w) * static_cast<size_t>(sel.h)) {
        doc.cancelTransaction();
        return;
    }
    for (int32_t row = 0; row < sel.h; ++row) {
        for (int32_t col = 0; col < sel.w; ++col) {
            const size_t idx = static_cast<size_t>(row) * static_cast<size_t>(sel.w) + static_cast<size_t>(col);
            if (sel.mask[idx] == 0 || lifted[idx].a == 0) continue;
            layer.grid.setPixel(sel.x + col, sel.y + row, lifted[idx]);
        }
    }
    doc.cancelTransaction();
}

inline void dropTransformedSelection(Document& doc,
                                     Layer& layer,
                                     const SelectionMask& sel,
                                     const std::vector<RGBA16F>& lifted,
                                     float translateX, float translateY,
                                     float scale, float angleRad,
                                     bool fastPreview = false,
                                     const std::function<void(const TileKey&)>& beforeTileWrite = {}) {
    if (lifted.size() != static_cast<size_t>(sel.w) * static_cast<size_t>(sel.h)) return;

    // Fast path: pure integer translation needs no bilinear resampling.
    if (std::abs(scale - 1.0f) < 0.0001f && std::abs(angleRad) < 0.0001f) {
        const int32_t shiftX = static_cast<int32_t>(std::lround(translateX));
        const int32_t shiftY = static_cast<int32_t>(std::lround(translateY));
        int32_t lastTx = INT32_MIN, lastTy = INT32_MIN;
        for (int32_t row = 0; row < sel.h; ++row) {
            for (int32_t col = 0; col < sel.w; ++col) {
                const size_t idx = static_cast<size_t>(row) * static_cast<size_t>(sel.w) + static_cast<size_t>(col);
                if (sel.mask[idx] == 0 || lifted[idx].a == 0) continue;
                const int32_t wx = sel.x + col + shiftX;
                const int32_t wy = sel.y + row + shiftY;
                TileKey tk; int32_t lx, ly;
                worldToTileLocal(wx, wy, tk, lx, ly);
                if (beforeTileWrite && (tk.tx != lastTx || tk.ty != lastTy)) {
                    beforeTileWrite(tk);
                    lastTx = tk.tx;
                    lastTy = tk.ty;
                }
                doc.snapshotTileBeforeEditOnLayer(layer.id, tk);
                float sr, sg, sb, sa;
                lifted[idx].toLinear(sr, sg, sb, sa);
                float dr, dg, db, da;
                layer.grid.getPixel(wx, wy).toLinear(dr, dg, db, da);
                compositePixelLinear(dr, dg, db, da, sr, sg, sb, sa, 1.0f, BlendMode::Normal);
                layer.grid.setPixel(wx, wy, RGBA16F::fromLinear(dr, dg, db, da));
            }
        }
        return;
    }

    const float cx = static_cast<float>(sel.x) + static_cast<float>(sel.w) * 0.5f;
    const float cy = static_cast<float>(sel.y) + static_cast<float>(sel.h) * 0.5f;
    const float effScale = std::clamp(scale, 0.05f, 16.0f);
    const float cosA = std::cos(-angleRad);
    const float sinA = std::sin(-angleRad);
    const float halfDiag = std::sqrt(static_cast<float>(sel.w * sel.w + sel.h * sel.h)) * 0.5f * effScale + 2.0f;
    const int32_t minX = static_cast<int32_t>(std::floor(cx + translateX - halfDiag));
    const int32_t maxX = static_cast<int32_t>(std::ceil(cx + translateX + halfDiag));
    const int32_t minY = static_cast<int32_t>(std::floor(cy + translateY - halfDiag));
    const int32_t maxY = static_cast<int32_t>(std::ceil(cy + translateY + halfDiag));
    int32_t lastWrittenTx = INT32_MIN;
    int32_t lastWrittenTy = INT32_MIN;

    if (fastPreview) {
        int32_t lastTx = INT32_MIN, lastTy = INT32_MIN;
        for (int32_t wy = minY; wy <= maxY; ++wy) {
            for (int32_t wx = minX; wx <= maxX; ++wx) {
                const float dx = (static_cast<float>(wx) + 0.5f - (cx + translateX)) / effScale;
                const float dy = (static_cast<float>(wy) + 0.5f - (cy + translateY)) / effScale;
                const float sx = (dx * cosA - dy * sinA) + static_cast<float>(sel.w) * 0.5f;
                const float sy = (dx * sinA + dy * cosA) + static_cast<float>(sel.h) * 0.5f;
                const int32_t ix = static_cast<int32_t>(std::round(sx - 0.5f));
                const int32_t iy = static_cast<int32_t>(std::round(sy - 0.5f));
                if (ix < 0 || iy < 0 || ix >= sel.w || iy >= sel.h) continue;
                const size_t idx = static_cast<size_t>(iy) * static_cast<size_t>(sel.w) + static_cast<size_t>(ix);
                if (sel.mask[idx] == 0 || lifted[idx].a == 0) continue;
                TileKey tk; int32_t lx, ly;
                worldToTileLocal(wx, wy, tk, lx, ly);
                if (beforeTileWrite && (tk.tx != lastTx || tk.ty != lastTy)) {
                    beforeTileWrite(tk);
                    lastTx = tk.tx;
                    lastTy = tk.ty;
                }
                doc.snapshotTileBeforeEditOnLayer(layer.id, tk);
                float sr, sg, sb, sa;
                lifted[idx].toLinear(sr, sg, sb, sa);
                float dr, dg, db, da;
                layer.grid.getPixel(wx, wy).toLinear(dr, dg, db, da);
                compositePixelLinear(dr, dg, db, da, sr, sg, sb, sa, 1.0f, BlendMode::Normal);
                layer.grid.setPixel(wx, wy, RGBA16F::fromLinear(dr, dg, db, da));
            }
        }
        return;
    }

    auto sampleBilinear = [&](float fx, float fy, float& r, float& g, float& b, float& a) -> bool {
        const float x0f = std::floor(fx - 0.5f);
        const float y0f = std::floor(fy - 0.5f);
        const float tx = (fx - 0.5f) - x0f;
        const float ty = (fy - 0.5f) - y0f;
        const int32_t x0 = static_cast<int32_t>(x0f);
        const int32_t y0 = static_cast<int32_t>(y0f);
        float pmR = 0, pmG = 0, pmB = 0, pmA = 0;
        const float w[4] = {(1.0f - tx) * (1.0f - ty), tx * (1.0f - ty), (1.0f - tx) * ty, tx * ty};
        const int32_t ox[4] = {0, 1, 0, 1};
        const int32_t oy[4] = {0, 0, 1, 1};
        for (int k = 0; k < 4; ++k) {
            const int32_t ix = x0 + ox[k];
            const int32_t iy = y0 + oy[k];
            if (ix < 0 || iy < 0 || ix >= sel.w || iy >= sel.h) continue;
            const size_t idx = static_cast<size_t>(iy) * static_cast<size_t>(sel.w) + static_cast<size_t>(ix);
            if (sel.mask[idx] == 0 || lifted[idx].a == 0) continue;
            float pr, pg, pb, pa;
            lifted[idx].toLinear(pr, pg, pb, pa);
            pmR += pr * pa * w[k];
            pmG += pg * pa * w[k];
            pmB += pb * pa * w[k];
            pmA += pa * w[k];
        }
        if (pmA <= 0.0005f) return false;
        r = pmR / pmA; g = pmG / pmA; b = pmB / pmA; a = pmA;
        return true;
    };

    for (int32_t wy = minY; wy <= maxY; ++wy) {
        for (int32_t wx = minX; wx <= maxX; ++wx) {
            const float dx = (static_cast<float>(wx) + 0.5f - (cx + translateX)) / effScale;
            const float dy = (static_cast<float>(wy) + 0.5f - (cy + translateY)) / effScale;
            const float sx = (dx * cosA - dy * sinA) + static_cast<float>(sel.w) * 0.5f;
            const float sy = (dx * sinA + dy * cosA) + static_cast<float>(sel.h) * 0.5f;
            float sr, sg, sb, sa;
            if (!sampleBilinear(sx, sy, sr, sg, sb, sa)) continue;
            TileKey tk; int32_t lx, ly;
            worldToTileLocal(wx, wy, tk, lx, ly);
            if (beforeTileWrite && (tk.tx != lastWrittenTx || tk.ty != lastWrittenTy)) {
                beforeTileWrite(tk);
                lastWrittenTx = tk.tx;
                lastWrittenTy = tk.ty;
            }
            doc.snapshotTileBeforeEditOnLayer(layer.id, tk);
            float dr, dg, db, da;
            layer.grid.getPixel(wx, wy).toLinear(dr, dg, db, da);
            compositePixelLinear(dr, dg, db, da, sr, sg, sb, sa, 1.0f, BlendMode::Normal);
            layer.grid.setPixel(wx, wy, RGBA16F::fromLinear(dr, dg, db, da));
        }
    }
}

inline bool buildLiftedPreviewRGBA8(const std::vector<RGBA16F>& lifted,
                                    int32_t w, int32_t h,
                                    float layerOpacity,
                                    std::vector<uint8_t>& out) {
    if (w <= 0 || h <= 0 || lifted.size() != static_cast<size_t>(w) * static_cast<size_t>(h)) return false;
    out.assign(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u, 0u);
    for (size_t i = 0; i < lifted.size(); ++i) {
        float r, g, b, a;
        lifted[i].toLinear(r, g, b, a);
        a = std::clamp(a * layerOpacity, 0.0f, 1.0f);
        if (a <= 0.0005f) continue;
        out[i * 4u + 0u] = static_cast<uint8_t>(std::round(std::clamp(linearToSrgb(r), 0.0f, 1.0f) * 255.0f));
        out[i * 4u + 1u] = static_cast<uint8_t>(std::round(std::clamp(linearToSrgb(g), 0.0f, 1.0f) * 255.0f));
        out[i * 4u + 2u] = static_cast<uint8_t>(std::round(std::clamp(linearToSrgb(b), 0.0f, 1.0f) * 255.0f));
        out[i * 4u + 3u] = static_cast<uint8_t>(std::round(a * 255.0f));
    }
    return true;
}

inline bool buildFramePreviewRGBA8(const Document& doc,
                                   uint64_t frameId,
                                   int32_t x, int32_t y, int32_t w, int32_t h,
                                   std::vector<uint8_t>& out) {
    out.clear();
    if (w <= 0 || h <= 0) return false;
    const size_t pixelCount = static_cast<size_t>(w) * static_cast<size_t>(h);
    std::vector<float> linear(pixelCount * 4u, 0.0f);
    bool any = false;

    for (const auto& layer : doc.layers()) {
        if (!layer || !layer->visible || layer->frameId != frameId ||
            layer->opacity <= 0.0001f) {
            continue;
        }
        for (int32_t row = 0; row < h; ++row) {
            for (int32_t col = 0; col < w; ++col) {
                const RGBA16F px = layer->grid.getPixel(x + col, y + row);
                if (px.a == 0) continue;
                any = true;
                const size_t idx = static_cast<size_t>(row) * static_cast<size_t>(w) + static_cast<size_t>(col);
                float sr, sg, sb, sa;
                px.toLinear(sr, sg, sb, sa);
                compositePixelLinear(linear[idx * 4u + 0u], linear[idx * 4u + 1u],
                                     linear[idx * 4u + 2u], linear[idx * 4u + 3u],
                                     sr, sg, sb, sa, layer->opacity, layer->blendMode);
            }
        }
    }
    if (!any) return false;

    out.resize(pixelCount * 4u);
    for (size_t i = 0; i < pixelCount; ++i) {
        const float a = std::clamp(linear[i * 4u + 3u], 0.0f, 1.0f);
        if (a <= 0.0005f) continue;
        out[i * 4u + 0u] = static_cast<uint8_t>(std::round(std::clamp(linearToSrgb(linear[i * 4u + 0u]), 0.0f, 1.0f) * 255.0f));
        out[i * 4u + 1u] = static_cast<uint8_t>(std::round(std::clamp(linearToSrgb(linear[i * 4u + 1u]), 0.0f, 1.0f) * 255.0f));
        out[i * 4u + 2u] = static_cast<uint8_t>(std::round(std::clamp(linearToSrgb(linear[i * 4u + 2u]), 0.0f, 1.0f) * 255.0f));
        out[i * 4u + 3u] = static_cast<uint8_t>(std::round(a * 255.0f));
    }
    return true;
}

// --- Bounded Flood Fill (never hangs on infinite empty canvas or huge artboards) ---
inline size_t floodFill(Document& doc,
                        int32_t startX, int32_t startY,
                        float fillR, float fillG, float fillB, float fillA,
                        float tolerance = 0.08f,
                        int32_t maxRadius = 1024) {
    Layer& layer = doc.activeLayer();
    ClipRect cap{true, startX - maxRadius, startY - maxRadius, maxRadius * 2, maxRadius * 2};
    ClipRect bounds = doc.activeClipRect();
    if (!bounds.enabled) {
        bounds = cap;
    } else {
        int32_t x0 = std::max(bounds.x, cap.x);
        int32_t y0 = std::max(bounds.y, cap.y);
        int32_t x1 = std::min(bounds.x + bounds.w, cap.x + cap.w);
        int32_t y1 = std::min(bounds.y + bounds.h, cap.y + cap.h);
        if (x1 <= x0 || y1 <= y0) return 0;
        bounds = {true, x0, y0, x1 - x0, y1 - y0};
    }
    if (!bounds.contains(startX, startY)) return 0;

    RGBA16F startPx = layer.grid.getPixel(startX, startY);
    float tr, tg, tb, ta;
    startPx.toLinear(tr, tg, tb, ta);
    if (layer.alphaLock && ta <= 0.0001f) return 0;

    RGBA16F fillPx = RGBA16F::fromLinear(fillR, fillG, fillB, layer.alphaLock ? ta : fillA);
    if (startPx == fillPx) return 0;

    auto colorMatches = [&](const RGBA16F& px) noexcept {
        float r, g, b, a;
        px.toLinear(r, g, b, a);
        if (layer.alphaLock && a <= 0.0001f) return false;
        return std::abs(r - tr) <= tolerance &&
               std::abs(g - tg) <= tolerance &&
               std::abs(b - tb) <= tolerance &&
               std::abs(a - ta) <= tolerance;
    };

    doc.beginTransaction("Flood Fill");
    std::vector<uint8_t> visited(static_cast<size_t>(bounds.w) * static_cast<size_t>(bounds.h), 0u);
    std::queue<std::pair<int32_t, int32_t>> q;
    q.push({startX, startY});
    visited[static_cast<size_t>(startY - bounds.y) * static_cast<size_t>(bounds.w) + static_cast<size_t>(startX - bounds.x)] = 1u;

    size_t filledCount = 0;
    while (!q.empty()) {
        auto [cx, cy] = q.front();
        q.pop();

        TileKey tk; int32_t lx, ly;
        worldToTileLocal(cx, cy, tk, lx, ly);
        doc.snapshotTileBeforeEdit(tk);
        if (layer.alphaLock) {
            float dr, dg, db, da;
            layer.grid.getPixel(cx, cy).toLinear(dr, dg, db, da);
            layer.grid.setPixel(cx, cy, RGBA16F::fromLinear(fillR, fillG, fillB, da));
        } else {
            layer.grid.setPixel(cx, cy, fillPx);
        }
        filledCount++;

        const int32_t dirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
        for (auto& d : dirs) {
            int32_t nx = cx + d[0];
            int32_t ny = cy + d[1];
            if (!bounds.contains(nx, ny)) continue;
            size_t vi = static_cast<size_t>(ny - bounds.y) * static_cast<size_t>(bounds.w) + static_cast<size_t>(nx - bounds.x);
            if (visited[vi]) continue;
            if (colorMatches(layer.grid.getPixel(nx, ny))) {
                visited[vi] = 1u;
                q.push({nx, ny});
            }
        }
    }
    doc.commitTransaction();
    return filledCount;
}

// --- Shape Rasterizers (Line, Rect, Ellipse) ---
inline void rasterizeLine(Document& doc, BrushEngine& be, const BrushSettings& bs,
                          float x0, float y0, float x1, float y1) {
    Layer& layer = doc.activeLayer();
    ClipRect clip = doc.activeClipRect();
    doc.beginTransaction("Draw Line");
    float dx = x1 - x0;
    float dy = y1 - y0;
    float dist = std::sqrt(dx * dx + dy * dy);
    float step = std::max(1.0f, bs.size * std::clamp(bs.spacing, 0.05f, 0.5f));
    int steps = std::max(1, static_cast<int>(std::ceil(dist / step)));
    for (int i = 0; i <= steps; ++i) {
        float t = static_cast<float>(i) / static_cast<float>(steps);
        be.stampDab(layer.grid, bs, x0 + dx * t, y0 + dy * t, 1.0f, 0.0f, 0.0f, layer.alphaLock, clip,
                    [&](const TileKey& tk) { doc.snapshotTileBeforeEdit(tk); });
    }
    doc.commitTransaction();
}

inline void rasterizeRect(Document& doc, BrushEngine& be, const BrushSettings& bs,
                          float x0, float y0, float x1, float y1, bool filled) {
    Layer& layer = doc.activeLayer();
    ClipRect clip = doc.activeClipRect();
    doc.beginTransaction("Draw Rect");
    float minX = std::min(x0, x1), maxX = std::max(x0, x1);
    float minY = std::min(y0, y1), maxY = std::max(y0, y1);
    if (filled) {
        int32_t ix0 = static_cast<int32_t>(std::floor(minX));
        int32_t ix1 = static_cast<int32_t>(std::ceil(maxX));
        int32_t iy0 = static_cast<int32_t>(std::floor(minY));
        int32_t iy1 = static_cast<int32_t>(std::ceil(maxY));
        for (int32_t py = iy0; py <= iy1; ++py) {
            for (int32_t pxCoord = ix0; pxCoord <= ix1; ++pxCoord) {
                if (!clip.contains(pxCoord, py)) continue;
                float dr, dg, db, da;
                layer.grid.getPixel(pxCoord, py).toLinear(dr, dg, db, da);
                if (layer.alphaLock && da <= 0.0001f) continue;
                TileKey tk; int32_t lx, ly;
                worldToTileLocal(pxCoord, py, tk, lx, ly);
                doc.snapshotTileBeforeEdit(tk);
                if (layer.alphaLock) {
                    float sa = bs.opacity;
                    layer.grid.setPixel(pxCoord, py, RGBA16F::fromLinear(
                        bs.colorR * sa + dr * (1.0f - sa),
                        bs.colorG * sa + dg * (1.0f - sa),
                        bs.colorB * sa + db * (1.0f - sa), da));
                } else {
                    compositePixelLinear(dr, dg, db, da, bs.colorR, bs.colorG, bs.colorB, bs.opacity, 1.0f, BlendMode::Normal);
                    layer.grid.setPixel(pxCoord, py, RGBA16F::fromLinear(dr, dg, db, da));
                }
            }
        }
    } else {
        auto seg = [&](float ax, float ay, float bx, float by) {
            float dx = bx - ax, dy = by - ay;
            float dist = std::sqrt(dx * dx + dy * dy);
            float step = std::max(1.0f, bs.size * 0.15f);
            int n = std::max(1, static_cast<int>(std::ceil(dist / step)));
            for (int i = 0; i <= n; ++i) {
                float t = static_cast<float>(i) / static_cast<float>(n);
                be.stampDab(layer.grid, bs, ax + dx * t, ay + dy * t, 1.0f, 0.0f, 0.0f, layer.alphaLock, clip,
                            [&](const TileKey& tk) { doc.snapshotTileBeforeEdit(tk); });
            }
        };
        seg(minX, minY, maxX, minY);
        seg(maxX, minY, maxX, maxY);
        seg(maxX, maxY, minX, maxY);
        seg(minX, maxY, minX, minY);
    }
    doc.commitTransaction();
}

inline void rasterizeEllipse(Document& doc, BrushEngine& be, const BrushSettings& bs,
                             float x0, float y0, float x1, float y1, bool filled) {
    Layer& layer = doc.activeLayer();
    ClipRect clip = doc.activeClipRect();
    doc.beginTransaction("Draw Ellipse");
    float cx = (x0 + x1) * 0.5f;
    float cy = (y0 + y1) * 0.5f;
    float rx = std::max(1.0f, std::abs(x1 - x0) * 0.5f);
    float ry = std::max(1.0f, std::abs(y1 - y0) * 0.5f);

    if (filled) {
        int32_t ix0 = static_cast<int32_t>(std::floor(cx - rx));
        int32_t ix1 = static_cast<int32_t>(std::ceil(cx + rx));
        int32_t iy0 = static_cast<int32_t>(std::floor(cy - ry));
        int32_t iy1 = static_cast<int32_t>(std::ceil(cy + ry));
        for (int32_t py = iy0; py <= iy1; ++py) {
            float ny = (static_cast<float>(py) + 0.5f - cy) / ry;
            for (int32_t pxCoord = ix0; pxCoord <= ix1; ++pxCoord) {
                if (!clip.contains(pxCoord, py)) continue;
                float nx = (static_cast<float>(pxCoord) + 0.5f - cx) / rx;
                if (nx * nx + ny * ny <= 1.0f) {
                    float dr, dg, db, da;
                    layer.grid.getPixel(pxCoord, py).toLinear(dr, dg, db, da);
                    if (layer.alphaLock && da <= 0.0001f) continue;
                    TileKey tk; int32_t lx, ly;
                    worldToTileLocal(pxCoord, py, tk, lx, ly);
                    doc.snapshotTileBeforeEdit(tk);
                    if (layer.alphaLock) {
                        float sa = bs.opacity;
                        layer.grid.setPixel(pxCoord, py, RGBA16F::fromLinear(
                            bs.colorR * sa + dr * (1.0f - sa),
                            bs.colorG * sa + dg * (1.0f - sa),
                            bs.colorB * sa + db * (1.0f - sa), da));
                    } else {
                        compositePixelLinear(dr, dg, db, da, bs.colorR, bs.colorG, bs.colorB, bs.opacity, 1.0f, BlendMode::Normal);
                        layer.grid.setPixel(pxCoord, py, RGBA16F::fromLinear(dr, dg, db, da));
                    }
                }
            }
        }
    } else {
        float perim = 2.0f * 3.14159265f * std::sqrt((rx * rx + ry * ry) * 0.5f);
        float step = std::max(1.0f, bs.size * 0.15f);
        int n = std::max(24, static_cast<int>(std::ceil(perim / step)));
        for (int i = 0; i <= n; ++i) {
            float a = (2.0f * 3.14159265f * static_cast<float>(i)) / static_cast<float>(n);
            be.stampDab(layer.grid, bs, cx + std::cos(a) * rx, cy + std::sin(a) * ry, 1.0f, 0.0f, 0.0f, layer.alphaLock, clip,
                        [&](const TileKey& tk) { doc.snapshotTileBeforeEdit(tk); });
        }
    }
    doc.commitTransaction();
}

} // namespace canvas
