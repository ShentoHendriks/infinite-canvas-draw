#include "core/tools_engine.hpp"
#include <algorithm>
#include <cmath>
#include <queue>

namespace canvas {

size_t floodFill(Document& doc,
                        int32_t startX, int32_t startY,
                        float fillR, float fillG, float fillB, float fillA,
                        float tolerance ,
                        int32_t maxRadius )
{
    if (!doc.hasActiveLayer()) return 0;
    Layer& layer = doc.activeLayer();
    ClipRect bounds = doc.activeClipRect();
    if (!bounds.enabled) {
        bounds = ClipRect{true, startX - maxRadius, startY - maxRadius, maxRadius * 2, maxRadius * 2};
    } else {
        // Inside a frame, the frame walls are the exact fill boundary (never cut
        // off early at maxRadius). Guard only against extreme allocations.
        constexpr int64_t kMaxFrameFillPixels = 16384LL * 16384LL;
        if (bounds.w <= 0 || bounds.h <= 0 ||
            static_cast<int64_t>(bounds.w) * static_cast<int64_t>(bounds.h) > kMaxFrameFillPixels) {
            return 0;
        }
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

void fillLayerRectWithColor(Document& doc, Layer& layer, int32_t x, int32_t y,
                                   int32_t w, int32_t h, RGBA16F color)
{
    if (w <= 0 || h <= 0) return;
    const int32_t x1 = x + w - 1;
    const int32_t y1 = y + h - 1;
    TileKey tk0, tk1;
    int32_t lx = 0, ly = 0;
    worldToTileLocal(x, y, tk0, lx, ly);
    worldToTileLocal(x1, y1, tk1, lx, ly);
    for (int32_t ty = tk0.ty; ty <= tk1.ty; ++ty) {
        for (int32_t tx = tk0.tx; tx <= tk1.tx; ++tx) {
            const TileKey tk{tx, ty};
            const int32_t tileX0 = tx * kTileSize;
            const int32_t tileY0 = ty * kTileSize;
            const bool full = x <= tileX0 && y <= tileY0 &&
                              x1 >= tileX0 + kTileSize - 1 && y1 >= tileY0 + kTileSize - 1;
            doc.snapshotTileBeforeEditOnLayer(layer.id, tk);
            if (full) {
                auto tile = std::make_unique<Tile>();
                std::fill(tile->pixels.begin(), tile->pixels.end(), color);
                layer.grid.setTile(tk, std::move(tile));
            } else {
                const int32_t px0 = std::max(x, tileX0);
                const int32_t py0 = std::max(y, tileY0);
                const int32_t px1 = std::min(x1, tileX0 + kTileSize - 1);
                const int32_t py1 = std::min(y1, tileY0 + kTileSize - 1);
                for (int32_t py = py0; py <= py1; ++py) {
                    for (int32_t px = px0; px <= px1; ++px) {
                        layer.grid.setPixel(px, py, color);
                    }
                }
            }
        }
    }
}

Layer* findFrameBackgroundLayer(Document& doc, uint64_t frameId)
{
    for (auto& l : doc.layers()) {
        if (l && l->frameId == frameId && l->isFrameBackground) return l.get();
    }
    return nullptr;
}

const Layer* findFrameBackgroundLayer(const Document& doc, uint64_t frameId)
{
    for (const auto& l : doc.layers()) {
        if (l && l->frameId == frameId && l->isFrameBackground) return l.get();
    }
    return nullptr;
}

Layer* addFrameBackgroundLayer(Document& doc, const Artboard& ab, RGBA16F color)
{
    if (Layer* existing = findFrameBackgroundLayer(doc, ab.id)) return existing;
    Layer& layer = doc.addLayer("Background");
    layer.frameId = ab.id;
    layer.isFrameBackground = true;
    fillLayerRectWithColor(doc, layer, ab.x, ab.y, ab.width, ab.height, color);
    size_t bgIdx = doc.layers().size();
    for (size_t i = 0; i < doc.layers().size(); ++i) {
        if (doc.layers()[i] && doc.layers()[i]->id == layer.id) { bgIdx = i; break; }
    }
    size_t lowest = bgIdx;
    for (size_t i = 0; i < doc.layers().size(); ++i) {
        const auto& l = doc.layers()[i];
        if (l && i != bgIdx && l->frameId == ab.id && i < lowest) lowest = i;
    }
    if (bgIdx < doc.layers().size() && lowest < bgIdx) doc.moveLayer(bgIdx, lowest);
    doc.markAllCompositeDirty();
    return doc.findLayerById(layer.id);
}

void refillFrameBackground(Document& doc, const Artboard& ab)
{
    Layer* bg = findFrameBackgroundLayer(doc, ab.id);
    if (!bg) return;
    RGBA16F color = RGBA16F::fromLinear(1.0f, 1.0f, 1.0f, 1.0f);
    const float probes[5][2] = {{0.5f, 0.5f}, {0.25f, 0.25f}, {0.75f, 0.25f},
                                {0.25f, 0.75f}, {0.75f, 0.75f}};
    for (const auto& p : probes) {
        const int32_t px = ab.x + static_cast<int32_t>(p[0] * static_cast<float>(ab.width));
        const int32_t py = ab.y + static_cast<int32_t>(p[1] * static_cast<float>(ab.height));
        const RGBA16F sampled = bg->grid.getPixel(px, py);
        if (sampled.a > 0.0f) { color = sampled; break; }
    }
    doc.beginMultiLayerTransaction("Frame Background");
    fillLayerRectWithColor(doc, *bg, ab.x, ab.y, ab.width, ab.height, color);
    doc.commitMultiLayerTransaction();
    doc.markAllCompositeDirty();
}

void rasterizeLine(Document& doc, BrushEngine& be, const BrushSettings& bs,
                          float x0, float y0, float x1, float y1)
{
    if (!doc.hasActiveLayer()) return;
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

void rasterizeRect(Document& doc, BrushEngine& be, const BrushSettings& bs,
                          float x0, float y0, float x1, float y1, bool filled)
{
    if (!doc.hasActiveLayer()) return;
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

void rasterizeEllipse(Document& doc, BrushEngine& be, const BrushSettings& bs,
                             float x0, float y0, float x1, float y1, bool filled)
{
    if (!doc.hasActiveLayer()) return;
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
