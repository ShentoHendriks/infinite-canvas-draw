#include "core/tools_engine.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace canvas {

void translateLayerGrid(Layer& layer, int32_t dx, int32_t dy)
{
    if (dx == 0 && dy == 0) return;
    SparseTileGrid shifted(layer.grid.maxResidentTiles());
    layer.grid.translateInto(shifted, dx, dy);
    layer.grid = std::move(shifted);
}

bool transformSelectionOnLayer(Document& doc,
                                      Layer& layer,
                                      const SelectionMask& sel,
                                      float translateX, float translateY,
                                      float scale, float angleRad)
{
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

void transformSelection(Document& doc,
                               const SelectionMask& sel,
                               float translateX, float translateY,
                               float scale, float angleRad)
{
    if (!sel.active || sel.w <= 0 || sel.h <= 0 || !doc.hasActiveLayer()) return;
    doc.beginTransaction("Transform Selection");
    transformSelectionOnLayer(doc, doc.activeLayer(), sel, translateX, translateY, scale, angleRad);
    doc.commitTransaction();
}

bool liftSelectionFromLayer(Document& doc,
                                   Layer& layer,
                                   const SelectionMask& sel,
                                   std::vector<RGBA16F>& lifted)
{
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

void restoreLiftedSelection(Document& doc,
                                   Layer& layer,
                                   const SelectionMask& sel,
                                   const std::vector<RGBA16F>& lifted)
{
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

void dropTransformedSelection(Document& doc,
                                     Layer& layer,
                                     const SelectionMask& sel,
                                     const std::vector<RGBA16F>& lifted,
                                     float translateX, float translateY,
                                     float scale, float angleRad,
                                     bool fastPreview ,
                                     const std::function<void(const TileKey&)>& beforeTileWrite )
{
    if (lifted.size() != static_cast<size_t>(sel.w) * static_cast<size_t>(sel.h)) return;
    const ClipRect clip = doc.activeClipRect();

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
                if (!clip.contains(wx, wy)) continue;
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
    int32_t minX = static_cast<int32_t>(std::floor(cx + translateX - halfDiag));
    int32_t maxX = static_cast<int32_t>(std::ceil(cx + translateX + halfDiag));
    int32_t minY = static_cast<int32_t>(std::floor(cy + translateY - halfDiag));
    int32_t maxY = static_cast<int32_t>(std::ceil(cy + translateY + halfDiag));
    if (clip.enabled) {
        minX = std::max(minX, clip.x);
        minY = std::max(minY, clip.y);
        maxX = std::min(maxX, clip.x + clip.w - 1);
        maxY = std::min(maxY, clip.y + clip.h - 1);
        if (minX > maxX || minY > maxY) return;
    }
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

bool buildLiftedPreviewRGBA8(const std::vector<RGBA16F>& lifted,
                                    int32_t w, int32_t h,
                                    float layerOpacity,
                                    std::vector<uint8_t>& out)
{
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

bool buildFramePreviewRGBA8(const Document& doc,
                                   uint64_t frameId,
                                   int32_t x, int32_t y, int32_t w, int32_t h,
                                   std::vector<uint8_t>& out)
{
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

} // namespace canvas
