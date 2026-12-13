#include "core/document.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace canvas {

namespace detail {

// Separable box blur (zero padding) repeated 3x: a cheap Gaussian approximation.
void boxBlurPassInPlace(std::vector<float>& a, int w, int h, int radius) {
    if (radius <= 0 || w <= 0 || h <= 0) return;
    std::vector<float> tmp(a.size(), 0.0f);
    const float denom = static_cast<float>(2 * radius + 1);
    // Horizontal
    for (int y = 0; y < h; ++y) {
        const float* row = &a[static_cast<size_t>(y) * w];
        float* outRow = &tmp[static_cast<size_t>(y) * w];
        float window = 0.0f;
        for (int x = -radius; x <= radius; ++x)
            if (x >= 0 && x < w) window += row[x];
        for (int x = 0; x < w; ++x) {
            outRow[x] = window / denom;
            const int leave = x - radius;
            const int enter = x + radius + 1;
            if (leave >= 0 && leave < w) window -= row[leave];
            if (enter >= 0 && enter < w) window += row[enter];
        }
    }
    // Vertical, writing back into a
    std::fill(a.begin(), a.end(), 0.0f);
    for (int x = 0; x < w; ++x) {
        float window = 0.0f;
        for (int y = -radius; y <= radius; ++y)
            if (y >= 0 && y < h) window += tmp[static_cast<size_t>(y) * w + x];
        for (int y = 0; y < h; ++y) {
            a[static_cast<size_t>(y) * w + x] = window / denom;
            const int leave = y - radius;
            const int enter = y + radius + 1;
            if (leave >= 0 && leave < h) window -= tmp[static_cast<size_t>(leave) * w + x];
            if (enter >= 0 && enter < h) window += tmp[static_cast<size_t>(enter) * w + x];
        }
    }
}

std::vector<float> blurAlpha3(const std::vector<float>& src, int w, int h, float blur) {
    std::vector<float> out = src;
    if (blur < 0.5f || w <= 0 || h <= 0) return out;
    const int rb = std::max(1, static_cast<int>(std::lround(blur * 0.5f)));
    for (int i = 0; i < 3; ++i) boxBlurPassInPlace(out, w, h, rb);
    return out;
}

// Separable sliding-window maximum (dilation) with a deque, O(W*H).
std::vector<float> dilateAlpha(const std::vector<float>& src, int w, int h, int radius) {
    if (radius <= 0 || w <= 0 || h <= 0) return src;
    std::vector<float> tmp(src.size(), 0.0f), out(src.size(), 0.0f);
    std::deque<int> dq;
    for (int y = 0; y < h; ++y) {
        dq.clear();
        const float* row = &src[static_cast<size_t>(y) * w];
        float* outRow = &tmp[static_cast<size_t>(y) * w];
        for (int x = 0; x < w; ++x) {
            while (!dq.empty() && row[dq.back()] <= row[x]) dq.pop_back();
            dq.push_back(x);
            const int lo = x - radius;
            while (!dq.empty() && dq.front() < lo) dq.pop_front();
            // Window is [x-radius, x+radius]; near the left edge x-radius<0
            // clamps to 0, which the deque already covers. Max over the part
            // seen so far is final only once the right edge is included, so
            // fill via a second sweep below using the same trick shifted:
            outRow[x] = row[dq.front()];
            (void)outRow;
        }
        // Correct the right-edge truncation: recompute with reversed scan and
        // take the max of both directional dilations.
        std::deque<int> rq;
        float* outRow2 = outRow;
        std::vector<float> rev(static_cast<size_t>(w), 0.0f);
        for (int x = w - 1; x >= 0; --x) {
            while (!rq.empty() && row[rq.back()] <= row[x]) rq.pop_back();
            rq.push_back(x);
            const int hi = x + radius;
            while (!rq.empty() && rq.front() > hi) rq.pop_front();
            rev[static_cast<size_t>(x)] = row[rq.front()];
        }
        for (int x = 0; x < w; ++x) outRow2[x] = std::max(outRow2[x], rev[static_cast<size_t>(x)]);
    }
    // Vertical dilation of tmp into out.
    for (int x = 0; x < w; ++x) {
        std::deque<int> dq2;
        for (int y = 0; y < h; ++y) {
            const float v = tmp[static_cast<size_t>(y) * w + x];
            while (!dq2.empty() && tmp[static_cast<size_t>(dq2.back()) * w + x] <= v) dq2.pop_back();
            dq2.push_back(y);
            while (!dq2.empty() && dq2.front() < y - radius) dq2.pop_front();
            out[static_cast<size_t>(y) * w + x] = tmp[static_cast<size_t>(dq2.front()) * w + x];
            (void)v;
        }
        std::deque<int> rq;
        std::vector<float> rev(static_cast<size_t>(h), 0.0f);
        for (int y = h - 1; y >= 0; --y) {
            const float v = tmp[static_cast<size_t>(y) * w + x];
            while (!rq.empty() && tmp[static_cast<size_t>(rq.back()) * w + x] <= v) rq.pop_back();
            rq.push_back(y);
            while (!rq.empty() && rq.front() > y + radius) rq.pop_front();
            rev[static_cast<size_t>(y)] = tmp[static_cast<size_t>(rq.front()) * w + x];
        }
        for (int y = 0; y < h; ++y)
            out[static_cast<size_t>(y) * w + x] = std::max(out[static_cast<size_t>(y) * w + x], rev[static_cast<size_t>(y)]);
    }
    return out;
}

float spreadRemap(float a, float spread) noexcept {
    const float s = std::clamp(spread, 0.0f, 1.0f);
    const float t = (1.0f - s) * 0.4f; // threshold: higher spread keeps more of the blur
    return std::clamp((a - t) / std::max(0.05f, 1.0f - t), 0.0f, 1.0f);
}

// Gather a tile expanded by pad px on every side (zeros where no tile exists),
// tile-by-tile row copies so cold tiles are handled without per-pixel lookups.
void gatherExpandedTile(const SparseTileGrid& grid, const TileKey& tk, int pad,
                               std::vector<RGBA16F>& out, int& outW, int& outH) {
    outW = kTileSize + 2 * pad;
    outH = outW;
    out.assign(static_cast<size_t>(outW) * static_cast<size_t>(outH), RGBA16F{});
    const int32_t ox = tk.tx * kTileSize - pad;
    const int32_t oy = tk.ty * kTileSize - pad;
    const int32_t tx0 = floorDivTile(ox);
    const int32_t tx1 = floorDivTile(ox + outW - 1);
    const int32_t ty0 = floorDivTile(oy);
    const int32_t ty1 = floorDivTile(oy + outH - 1);
    for (int32_t ty = ty0; ty <= ty1; ++ty) {
        for (int32_t tx = tx0; tx <= tx1; ++tx) {
            const auto* px = grid.getTilePixelsAny(TileKey{tx, ty});
            if (!px) continue;
            const int32_t sx0 = std::max(ox, tx * kTileSize);
            const int32_t sx1 = std::min(ox + outW, tx * kTileSize + kTileSize);
            const int32_t sy0 = std::max(oy, ty * kTileSize);
            const int32_t sy1 = std::min(oy + outH, ty * kTileSize + kTileSize);
            if (sx1 <= sx0 || sy1 <= sy0) continue;
            for (int32_t gy = sy0; gy < sy1; ++gy) {
                const RGBA16F* srcRow = &(*px)[static_cast<size_t>(gy - ty * kTileSize) * kTileSize +
                                               static_cast<size_t>(sx0 - tx * kTileSize)];
                RGBA16F* dstRow = &out[static_cast<size_t>(gy - oy) * outW +
                                       static_cast<size_t>(sx0 - ox)];
                std::memcpy(dstRow, srcRow, static_cast<size_t>(sx1 - sx0) * sizeof(RGBA16F));
            }
        }
    }
}

float dissolveHash(int32_t wx, int32_t wy, uint64_t layerId) noexcept {
    uint64_t h = static_cast<uint64_t>(static_cast<uint32_t>(wx)) * 374761393ULL +
                 static_cast<uint64_t>(static_cast<uint32_t>(wy)) * 668265263ULL +
                 layerId * 1442695040888963407ULL;
    h ^= h >> 30; h *= 0xbf58476d1ce4e5b9ULL;
    h ^= h >> 27; h *= 0x94d049bb133111ebULL;
    h ^= h >> 31;
    return static_cast<float>(h >> 40) / static_cast<float>(1u << 24);
}

void srgbColorToLinear(const float c[3], float& r, float& g, float& b) noexcept {
    r = srgbToLinear(std::clamp(c[0], 0.0f, 1.0f));
    g = srgbToLinear(std::clamp(c[1], 0.0f, 1.0f));
    b = srgbToLinear(std::clamp(c[2], 0.0f, 1.0f));
}


} // namespace detail


bool Document::needsCpuComposite() const
{
    if (soloLayerId != 0) return true;
    for (size_t i = 0; i < layers_.size(); ++i) {
        const Layer* l = layers_[i].get();
        if (!l || !l->visible || l->opacity <= 0.0001f) continue;
        if (!blendModeIsGpuFast(l->blendMode)) return true;
        if (l->fillOpacity < 0.999f) return true;
        if (l->effects.anyEnabled()) return true;
        if (l->clipped && i > 0) return true;
    }
    return false;
}

void Document::markTileDirty(const TileKey& tk)
{ dirtyExpanded(tk, documentMaxReach()); }

void Document::markAllCompositeDirty()
{
    allCompositeDirty_ = true;
}

const SparseTileGrid& Document::compositeGrid()
{
    if (allCompositeDirty_) {
        compositeGrid_.clear();
        dirtyCompositeTiles_.clear();
        for (size_t li = 0; li < layers_.size(); ++li) {
            const auto& l = layers_[li];
            if (!layerShownInComposite(li) || l->opacity <= 0.0001f) continue;
            const int reach = l->effects.maxReach();
            l->grid.forEachAllTiles([&](const TileKey& tk, const std::vector<RGBA16F>&) {
                dirtyExpanded(tk, reach);
            });
        }
        allCompositeDirty_ = false;
    }

    std::vector<float> tileBuf;
    for (const TileKey& tk : dirtyCompositeTiles_) {
        compositeTileStack(tk, tileBuf);
        bool anyAlpha = false;
        for (size_t i = 3; i < tileBuf.size(); i += 4) {
            if (tileBuf[i] > 0.0001f) { anyAlpha = true; break; }
        }
        if (!anyAlpha) {
            compositeGrid_.removeTile(tk);
            continue;
        }
        Tile& dst = compositeGrid_.getOrCreateTile(tk);
        for (size_t i = 0; i < static_cast<size_t>(kTilePixelCount); ++i) {
            dst.pixels[i] = RGBA16F::fromLinear(tileBuf[i * 4], tileBuf[i * 4 + 1],
                                                tileBuf[i * 4 + 2], tileBuf[i * 4 + 3]);
        }
        dst.dirtyGPU = true;
        dst.version = ++nextCompositeVersion_;
    }
    dirtyCompositeTiles_.clear();
    return compositeGrid_;
}

void Document::sampleCompositedLinear(int32_t wx, int32_t wy, float& r, float& g, float& b, float& a) const
{
    r = g = b = a = 0.0f;
    TileKey tk;
    int32_t lx = 0, ly = 0;
    worldToTileLocal(wx, wy, tk, lx, ly);
    std::vector<float> tileBuf;
    compositeTileStack(tk, tileBuf);
    const size_t i = (static_cast<size_t>(ly) * kTileSize + static_cast<size_t>(lx)) * 4u;
    r = tileBuf[i]; g = tileBuf[i + 1]; b = tileBuf[i + 2]; a = tileBuf[i + 3];
}

std::vector<float> Document::compositeRegionLinear(int32_t x, int32_t y, int32_t w, int32_t h,
                                                   uint64_t onlyFrameId) const
{
    std::vector<float> out(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u, 0.0f);
    if (w <= 0 || h <= 0) return out;

    const int32_t minTx = floorDivTile(x);
    const int32_t maxTx = floorDivTile(x + w - 1);
    const int32_t minTy = floorDivTile(y);
    const int32_t maxTy = floorDivTile(y + h - 1);

    std::vector<float> tileBuf;
    for (int32_t ty = minTy; ty <= maxTy; ++ty) {
        for (int32_t tx = minTx; tx <= maxTx; ++tx) {
            compositeTileStack(TileKey{tx, ty}, tileBuf, onlyFrameId);
            const int32_t tileX0 = tx * kTileSize;
            const int32_t tileY0 = ty * kTileSize;
            const int32_t xStart = std::max(x, tileX0);
            const int32_t xEnd = std::min(x + w - 1, tileX0 + kTileSize - 1);
            const int32_t yStart = std::max(y, tileY0);
            const int32_t yEnd = std::min(y + h - 1, tileY0 + kTileSize - 1);
            for (int32_t wy = yStart; wy <= yEnd; ++wy) {
                const size_t srcRow = static_cast<size_t>(wy - tileY0) * kTileSize;
                const size_t dstRow = static_cast<size_t>(wy - y) * static_cast<size_t>(w);
                for (int32_t wx = xStart; wx <= xEnd; ++wx) {
                    const size_t sIdx = (srcRow + static_cast<size_t>(wx - tileX0)) * 4u;
                    const size_t dIdx = (dstRow + static_cast<size_t>(wx - x)) * 4u;
                    out[dIdx] = tileBuf[sIdx];
                    out[dIdx + 1] = tileBuf[sIdx + 1];
                    out[dIdx + 2] = tileBuf[sIdx + 2];
                    out[dIdx + 3] = tileBuf[sIdx + 3];
                }
            }
        }
    }
    return out;
}

bool Document::computeDocumentBounds(int32_t& minX, int32_t& minY, int32_t& maxX, int32_t& maxY) const
{
    bool found = false;
    for (const auto& l : layers_) {
        if (!l->visible) continue;
        int32_t lx0, ly0, lx1, ly1;
        if (l->grid.computeBounds(lx0, ly0, lx1, ly1)) {
            const int32_t reach = l->effects.maxReach();
            lx0 -= reach; ly0 -= reach; lx1 += reach; ly1 += reach;
            if (!found) {
                minX = lx0; minY = ly0; maxX = lx1; maxY = ly1;
                found = true;
            } else {
                minX = std::min(minX, lx0);
                minY = std::min(minY, ly0);
                maxX = std::max(maxX, lx1);
                maxY = std::max(maxY, ly1);
            }
        }
    }
    return found;
}

int Document::layerReachById(uint64_t id) const
{
    for (const auto& l : layers_) {
        if (l && l->id == id) return l->effects.maxReach();
    }
    return 0;
}

int Document::documentMaxReach() const
{
    int reach = 0;
    for (const auto& l : layers_) {
        if (l) reach = std::max(reach, l->effects.maxReach());
    }
    return reach;
}

void Document::dirtyExpanded(const TileKey& tk, int reachPx)
{
    const int rings = (reachPx <= 0) ? 0 : std::min(3, (reachPx + kTileSize - 1) / kTileSize);
    for (int32_t dy = -rings; dy <= rings; ++dy) {
        for (int32_t dx = -rings; dx <= rings; ++dx) {
            dirtyCompositeTiles_.insert(TileKey{tk.tx + dx, tk.ty + dy});
        }
    }
}

void Document::compositeTileStack(const TileKey& tk, std::vector<float>& out,
                                  uint64_t onlyFrameId) const
{
    const size_t nPix = static_cast<size_t>(kTilePixelCount);
    out.assign(nPix * 4u, 0.0f);
    const int32_t tileX0 = tk.tx * kTileSize;
    const int32_t tileY0 = tk.ty * kTileSize;

    std::vector<float> belowAlpha(nPix, 0.0f);
    std::vector<float> clipMask(nPix, 0.0f);
    bool clipActive = false;

    for (size_t idx = 0; idx < layers_.size(); ++idx) {
        const Layer& layer = *layers_[idx];
        if (!layerShownInComposite(idx, onlyFrameId)) {
            // A hidden clipped layer does not break the clipping group:
            // layers above it stay clipped to the same base. A hidden
            // non-clipped layer becomes the (empty) base for any clipped
            // layer above it, matching Photoshop's hidden-base behaviour.
            if (!layer.clipped) {
                clipActive = false;
                std::fill(belowAlpha.begin(), belowAlpha.end(), 0.0f);
            }
            continue;
        }
        const bool isClip = layer.clipped && idx > 0;
        if (isClip && !clipActive) {
            clipMask = belowAlpha;
            clipActive = true;
        }
        const float* maskPtr = isClip ? clipMask.data() : nullptr;

        const LayerEffects& fx = layer.effects;
        const bool hasFx = fx.anyEnabled();
        const int pad = hasFx ? std::min(288, fx.maxReach()) : 0;
        const auto* centerPx = layer.grid.getTilePixelsAny(tk);

        if (layer.opacity <= 0.0001f) {
            if (!isClip) {
                std::fill(belowAlpha.begin(), belowAlpha.end(), 0.0f);
                clipActive = false;
            }
            continue;
        }
        if (!centerPx && pad == 0) {
            if (!isClip) {
                std::fill(belowAlpha.begin(), belowAlpha.end(), 0.0f);
                clipActive = false;
            }
            continue;
        }

        // Expanded source (pad>0) or the plain centre tile.
        std::vector<RGBA16F> expPx;
        int ew = kTileSize, eh = kTileSize;
        if (pad > 0) {
            detail::gatherExpandedTile(layer.grid, tk, pad, expPx, ew, eh);
        } else if (centerPx) {
            expPx.assign(centerPx->begin(), centerPx->end());
        }
        std::vector<float> srcAexp(expPx.size(), 0.0f);
        for (size_t i = 0; i < expPx.size(); ++i) {
            srcAexp[i] = std::clamp(halfToFloat(expPx[i].a), 0.0f, 1.0f);
        }
        auto sampleExp = [&](const std::vector<float>& buf, int ex, int ey) -> float {
            if (ex < 0 || ey < 0 || ex >= ew || ey >= eh) return 0.0f;
            return buf[static_cast<size_t>(ey) * ew + ex];
        };
        const int cOff = pad; // centre pixel (x,y) lives at (x+pad, y+pad) in expanded space

        // ---- per-effect centre-tile alpha buffers ----
        std::vector<float> dropA, outerGlowA, innerShadowA, innerGlowA, strokeA, bevelE, bevelFringe;
        float dropCol[3] = {0, 0, 0}, innerCol[3] = {0, 0, 0}, outerCol[3] = {0, 0, 0};
        float innerGlowCol[3] = {0, 0, 0}, strokeCol[3] = {0, 0, 0}, colorOvCol[3] = {0, 0, 0};
        float gradC1[3] = {0, 0, 0}, gradC2[3] = {0, 0, 0}, bevelHi[3] = {0, 0, 0}, bevelSh[3] = {0, 0, 0};
        auto centreOf = [&](const std::vector<float>& buf, int x, int y) -> float {
            return sampleExp(buf, x + cOff, y + cOff);
        };

        if (fx.dropShadow.enabled) {
            detail::srgbColorToLinear(fx.dropShadow.colorSRGB, dropCol[0], dropCol[1], dropCol[2]);
            const auto blurred = detail::blurAlpha3(srcAexp, ew, eh, fx.dropShadow.blur);
            const int dx = static_cast<int>(std::lround(fx.dropShadow.offsetX));
            const int dy = static_cast<int>(std::lround(fx.dropShadow.offsetY));
            dropA.assign(nPix, 0.0f);
            for (int y = 0; y < kTileSize; ++y) {
                for (int x = 0; x < kTileSize; ++x) {
                    const float v = sampleExp(blurred, x + cOff - dx, y + cOff - dy);
                    dropA[static_cast<size_t>(y) * kTileSize + x] =
                        detail::spreadRemap(v, fx.dropShadow.spread) * fx.dropShadow.opacity;
                }
            }
        }
        if (fx.outerGlow.enabled) {
            detail::srgbColorToLinear(fx.outerGlow.colorSRGB, outerCol[0], outerCol[1], outerCol[2]);
            const auto blurred = detail::blurAlpha3(srcAexp, ew, eh, fx.outerGlow.blur);
            outerGlowA.assign(nPix, 0.0f);
            for (size_t i = 0; i < nPix; ++i) {
                outerGlowA[i] = detail::spreadRemap(centreOf(blurred, static_cast<int>(i % kTileSize),
                                                             static_cast<int>(i / kTileSize)),
                                                    fx.outerGlow.spread) * fx.outerGlow.opacity;
            }
        }
        if (fx.innerShadow.enabled) {
            detail::srgbColorToLinear(fx.innerShadow.colorSRGB, innerCol[0], innerCol[1], innerCol[2]);
            const auto blurred = detail::blurAlpha3(srcAexp, ew, eh, fx.innerShadow.blur);
            const int dx = static_cast<int>(std::lround(fx.innerShadow.offsetX));
            const int dy = static_cast<int>(std::lround(fx.innerShadow.offsetY));
            innerShadowA.assign(nPix, 0.0f);
            for (int y = 0; y < kTileSize; ++y) {
                for (int x = 0; x < kTileSize; ++x) {
                    const float sa = centreOf(srcAexp, x, y);
                    const float shifted = sampleExp(blurred, x + cOff - dx, y + cOff - dy);
                    innerShadowA[static_cast<size_t>(y) * kTileSize + x] =
                        std::clamp(sa - shifted, 0.0f, 1.0f) * fx.innerShadow.opacity;
                }
            }
        }
        if (fx.innerGlow.enabled) {
            detail::srgbColorToLinear(fx.innerGlow.colorSRGB, innerGlowCol[0], innerGlowCol[1], innerGlowCol[2]);
            const auto blurred = detail::blurAlpha3(srcAexp, ew, eh, fx.innerGlow.blur);
            innerGlowA.assign(nPix, 0.0f);
            for (size_t i = 0; i < nPix; ++i) {
                const int x = static_cast<int>(i % kTileSize);
                const int y = static_cast<int>(i / kTileSize);
                const float sa = centreOf(srcAexp, x, y);
                const float core = detail::spreadRemap(centreOf(blurred, x, y), fx.innerGlow.spread);
                innerGlowA[i] = sa * std::clamp(1.0f - core, 0.0f, 1.0f) * fx.innerGlow.opacity;
            }
        }
        if (fx.stroke.enabled) {
            detail::srgbColorToLinear(fx.stroke.colorSRGB, strokeCol[0], strokeCol[1], strokeCol[2]);
            strokeA.assign(nPix, 0.0f);
            const int wpx = static_cast<int>(std::ceil(std::max(0.0f, fx.stroke.width)));
            if (fx.stroke.position == StrokeSettings::Position::Outside && wpx > 0) {
                const auto dil = detail::dilateAlpha(srcAexp, ew, eh, wpx);
                for (size_t i = 0; i < nPix; ++i) {
                    const float sa = centreOf(srcAexp, static_cast<int>(i % kTileSize),
                                              static_cast<int>(i / kTileSize));
                    strokeA[i] = std::clamp(centreOf(dil, static_cast<int>(i % kTileSize),
                                                     static_cast<int>(i / kTileSize)) - sa, 0.0f, 1.0f);
                }
            } else if (fx.stroke.position == StrokeSettings::Position::Inside && wpx > 0) {
                std::vector<float> inv(srcAexp.size());
                for (size_t i = 0; i < srcAexp.size(); ++i) inv[i] = 1.0f - srcAexp[i];
                const auto dilInv = detail::dilateAlpha(inv, ew, eh, wpx);
                for (size_t i = 0; i < nPix; ++i) {
                    const int x = static_cast<int>(i % kTileSize);
                    const int y = static_cast<int>(i / kTileSize);
                    const float eroded = 1.0f - centreOf(dilInv, x, y);
                    strokeA[i] = std::clamp(centreOf(srcAexp, x, y) - eroded, 0.0f, 1.0f);
                }
            } else if (fx.stroke.position == StrokeSettings::Position::Center && wpx > 0) {
                const int hr = std::max(1, (wpx + 1) / 2);
                const auto dil = detail::dilateAlpha(srcAexp, ew, eh, hr);
                std::vector<float> inv(srcAexp.size());
                for (size_t i = 0; i < srcAexp.size(); ++i) inv[i] = 1.0f - srcAexp[i];
                const auto dilInv = detail::dilateAlpha(inv, ew, eh, hr);
                for (size_t i = 0; i < nPix; ++i) {
                    const int x = static_cast<int>(i % kTileSize);
                    const int y = static_cast<int>(i / kTileSize);
                    const float eroded = 1.0f - centreOf(dilInv, x, y);
                    strokeA[i] = std::clamp(centreOf(dil, x, y) - eroded, 0.0f, 1.0f);
                }
            }
        }
        if (fx.bevel.enabled) {
            detail::srgbColorToLinear(fx.bevel.highlightSRGB, bevelHi[0], bevelHi[1], bevelHi[2]);
            detail::srgbColorToLinear(fx.bevel.shadowSRGB, bevelSh[0], bevelSh[1], bevelSh[2]);
            const auto blurred = detail::blurAlpha3(srcAexp, ew, eh, fx.bevel.size);
            const float ang = fx.bevel.angleDeg * 0.0174532925f;
            const float lx = std::cos(ang), ly = std::sin(ang);
            const float scale = (fx.bevel.size + 2.0f) * std::max(0.0f, fx.bevel.strength);
            bevelE.assign(nPix, 0.0f);
            bevelFringe.assign(nPix, 0.0f);
            for (int y = 0; y < kTileSize; ++y) {
                for (int x = 0; x < kTileSize; ++x) {
                    const int ex = x + cOff, ey = y + cOff;
                    const float gx = sampleExp(blurred, ex + 1, ey) - sampleExp(blurred, ex - 1, ey);
                    const float gy = sampleExp(blurred, ex, ey + 1) - sampleExp(blurred, ex, ey - 1);
                    const size_t i = static_cast<size_t>(y) * kTileSize + x;
                    bevelE[i] = std::clamp((gx * lx + gy * ly) * scale, -1.0f, 1.0f);
                    bevelFringe[i] = std::clamp(centreOf(blurred, x, y) - centreOf(srcAexp, x, y), 0.0f, 1.0f);
                }
            }
        }
        if (fx.colorOverlay.enabled) {
            detail::srgbColorToLinear(fx.colorOverlay.colorSRGB, colorOvCol[0], colorOvCol[1], colorOvCol[2]);
        }
        // Gradient overlay geometry (tile-granular layer bounds).
        float gradCx = 0.0f, gradCy = 0.0f, gradDiag = 1.0f, gradDx = 0.0f, gradDy = 1.0f;
        if (fx.gradientOverlay.enabled) {
            detail::srgbColorToLinear(fx.gradientOverlay.color1SRGB, gradC1[0], gradC1[1], gradC1[2]);
            detail::srgbColorToLinear(fx.gradientOverlay.color2SRGB, gradC2[0], gradC2[1], gradC2[2]);
            int32_t bx0 = tileX0, by0 = tileY0, bx1 = tileX0 + kTileSize, by1 = tileY0 + kTileSize;
            layer.grid.computeBounds(bx0, by0, bx1, by1);
            gradCx = static_cast<float>(bx0 + bx1) * 0.5f;
            gradCy = static_cast<float>(by0 + by1) * 0.5f;
            gradDiag = std::max(1.0f, std::hypot(static_cast<float>(bx1 - bx0),
                                                 static_cast<float>(by1 - by0)));
            const float ang = fx.gradientOverlay.angleDeg * 0.0174532925f;
            gradDx = std::cos(ang);
            gradDy = std::sin(ang);
        }

        std::vector<float> srcACentre(nPix, 0.0f);
        const bool strokeFront = fx.stroke.enabled &&
            fx.stroke.position != StrokeSettings::Position::Outside;

        for (size_t i = 0; i < nPix; ++i) {
            const int x = static_cast<int>(i % static_cast<size_t>(kTileSize));
            const int y = static_cast<int>(i / static_cast<size_t>(kTileSize));
            float* dst = &out[i * 4];
            const float mask = maskPtr ? maskPtr[i] : 1.0f;

            float sr = 0.0f, sg = 0.0f, sb = 0.0f, sa = 0.0f;
            {
                const RGBA16F& px = expPx[static_cast<size_t>(y + cOff) * ew + (x + cOff)];
                if (px.a != 0) px.toLinear(sr, sg, sb, sa);
            }
            srcACentre[i] = sa;

            auto srcOver = [&](float cr, float cg, float cb, float ea) {
                ea = std::clamp(ea, 0.0f, 1.0f);
                if (ea <= 0.0001f) return;
                const float da = dst[3];
                const float oa = ea + da * (1.0f - ea);
                if (oa <= 0.0001f) return;
                const float dr = dst[0], dg = dst[1], db = dst[2];
                dst[0] = (cr * ea + dr * da * (1.0f - ea)) / oa;
                dst[1] = (cg * ea + dg * da * (1.0f - ea)) / oa;
                dst[2] = (cb * ea + db * da * (1.0f - ea)) / oa;
                dst[3] = oa;
            };
            const float grp = layer.opacity * mask;

            // Behind the content: drop shadow, outer glow, outside stroke, bevel fringe.
            if (fx.dropShadow.enabled)
                srcOver(dropCol[0], dropCol[1], dropCol[2], dropA[i] * grp);
            if (fx.outerGlow.enabled)
                srcOver(outerCol[0], outerCol[1], outerCol[2], outerGlowA[i] * grp);
            if (fx.stroke.enabled && !strokeFront)
                srcOver(strokeCol[0], strokeCol[1], strokeCol[2],
                        strokeA[i] * fx.stroke.opacity * grp);
            if (fx.bevel.enabled && bevelFringe[i] > 0.0001f) {
                const float e = bevelE[i];
                const float* col = (e >= 0.0f) ? bevelHi : bevelSh;
                srcOver(col[0], col[1], col[2],
                        bevelFringe[i] * fx.bevel.opacity * grp *
                            std::min(1.0f, std::abs(e) + 0.35f));
            }

            // Content (fill opacity applies here, opacity applies to the group).
            if (sa > 0.0001f) {
                float cr = sr, cg = sg, cb = sb;
                if (fx.colorOverlay.enabled) {
                    const float t = std::clamp(fx.colorOverlay.opacity, 0.0f, 1.0f);
                    cr += (colorOvCol[0] - cr) * t;
                    cg += (colorOvCol[1] - cg) * t;
                    cb += (colorOvCol[2] - cb) * t;
                }
                if (fx.gradientOverlay.enabled) {
                    const float t = std::clamp(fx.gradientOverlay.opacity, 0.0f, 1.0f);
                    const float proj = ((static_cast<float>(tileX0 + x) - gradCx) * gradDx +
                                        (static_cast<float>(tileY0 + y) - gradCy) * gradDy) / gradDiag;
                    const float gt = std::clamp(0.5f + proj, 0.0f, 1.0f);
                    cr += (gradC1[0] + (gradC2[0] - gradC1[0]) * gt - cr) * t;
                    cg += (gradC1[1] + (gradC2[1] - gradC1[1]) * gt - cg) * t;
                    cb += (gradC1[2] + (gradC2[2] - gradC1[2]) * gt - cb) * t;
                }
                if (fx.bevel.enabled) {
                    const float e = bevelE[i];
                    const float amt = std::clamp(std::abs(e) * fx.bevel.opacity, 0.0f, 1.0f);
                    const float* col = (e >= 0.0f) ? bevelHi : bevelSh;
                    cr += (col[0] - cr) * amt;
                    cg += (col[1] - cg) * amt;
                    cb += (col[2] - cb) * amt;
                }
                const float effSa = sa * layer.fillOpacity * mask;
                if (effSa > 0.0001f) {
                    if (layer.blendMode == BlendMode::Dissolve) {
                        const float h = detail::dissolveHash(tileX0 + x, tileY0 + y, layer.id);
                        if (h < std::clamp(effSa * layer.opacity, 0.0f, 1.0f))
                            srcOver(cr, cg, cb, std::clamp(effSa * layer.opacity, 0.0f, 1.0f));
                    } else {
                        compositePixelLinear(dst[0], dst[1], dst[2], dst[3],
                                             cr, cg, cb, effSa, layer.opacity, layer.blendMode);
                    }
                }
            }

            // In front of the content: inner shadow/glow, inside/centre stroke.
            if (strokeFront)
                srcOver(strokeCol[0], strokeCol[1], strokeCol[2],
                        strokeA[i] * fx.stroke.opacity * grp);
            if (fx.innerShadow.enabled)
                srcOver(innerCol[0], innerCol[1], innerCol[2], innerShadowA[i] * grp);
            if (fx.innerGlow.enabled)
                srcOver(innerGlowCol[0], innerGlowCol[1], innerGlowCol[2], innerGlowA[i] * grp);
        }

        if (!isClip) {
            for (size_t i = 0; i < nPix; ++i) belowAlpha[i] = srcACentre[i] * layer.opacity;
            clipActive = false;
        }
    }
}

} // namespace canvas
