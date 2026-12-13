#include "core/tools_magic_fill_internal.hpp"
#include <algorithm>
#include <cmath>
#include <vector>

namespace canvas {
namespace {

constexpr int32_t kMaxMagicFillDim = 2048;

void runSingleSeedFlood(const Document& doc,
                        const Layer& activeLayer,
                        MagicFillCache& cache,
                        const MagicFillOptions& opts,
                        int32_t bx, int32_t by, int32_t w, int32_t h,
                        int32_t sx, int32_t sy,
                        std::vector<uint8_t>& fillMask,
                        bool& hitBorder)
{
    if (sx < 0 || sy < 0 || sx >= w || sy >= h) return;
    const size_t total = static_cast<size_t>(w) * static_cast<size_t>(h);
    const size_t sIdx = static_cast<size_t>(sy) * static_cast<size_t>(w) + static_cast<size_t>(sx);
    if (fillMask[sIdx]) return;

    float tmp[4]{};
    const float* sp = cache.sample(doc, activeLayer, opts.referMode, bx + sx, by + sy, tmp);
    const float tr = sp[0], tg = sp[1], tb = sp[2], ta = sp[3];
    const float tol = std::clamp(opts.tolerance, 0.0f, 1.0f);
    const int32_t dirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};

    // Fast path when gap closing is disabled: lazy-tiled 4-connected BFS.
    if (opts.closeGapPx <= 0) {
        std::vector<int32_t> q;
        q.reserve(4096);
        fillMask[sIdx] = 1u;
        q.push_back(static_cast<int32_t>(sIdx));
        size_t head = 0;
        while (head < q.size()) {
            const int32_t cIdx = q[head++];
            const int32_t cx = cIdx % w;
            const int32_t cy = cIdx / w;
            if (cx == 0 || cy == 0 || cx == w - 1 || cy == h - 1) hitBorder = true;
            for (const auto& d : dirs) {
                const int32_t nx = cx + d[0];
                const int32_t ny = cy + d[1];
                if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
                const size_t ni = static_cast<size_t>(ny) * static_cast<size_t>(w) + static_cast<size_t>(nx);
                if (fillMask[ni]) continue;
                const float* np = cache.sample(doc, activeLayer, opts.referMode, bx + nx, by + ny, tmp);
                if (!colorWithinTol(np, tr, tg, tb, ta, tol)) continue;
                fillMask[ni] = 1u;
                q.push_back(static_cast<int32_t>(ni));
            }
        }
        return;
    }

    // Gap-closing path: Chamfer (3-4) circular wall distance transform + core flood
    // + geodesic recovery + acute corner tip recovery.
    std::vector<uint8_t> wall(total, 0u);
    for (int32_t y = 0; y < h; ++y) {
        const size_t row = static_cast<size_t>(y) * static_cast<size_t>(w);
        for (int32_t x = 0; x < w; ++x) {
            const float* p = cache.sample(doc, activeLayer, opts.referMode, bx + x, by + y, tmp);
            if (!colorWithinTol(p, tr, tg, tb, ta, tol)) {
                wall[row + static_cast<size_t>(x)] = 1u;
            }
        }
    }
    if (wall[sIdx]) return;

    const int radPx = std::clamp((opts.closeGapPx + 1) / 2, 1, 16);
    const uint8_t coreThresh3 = static_cast<uint8_t>(radPx * 3);
    std::vector<uint8_t> dist3;
    computeChamferWallDist(wall, w, h, static_cast<uint8_t>(coreThresh3 + 3), dist3);

    std::vector<uint8_t> localMask(total, 0u);
    std::vector<int32_t> coreQ;
    coreQ.reserve(4096);

    if (dist3[sIdx] > coreThresh3) {
        localMask[sIdx] = 1u;
        coreQ.push_back(static_cast<int32_t>(sIdx));
    } else {
        // Seed is inside a narrow pocket or close to a wall: walk locally up to radPx*3
        // steps to either fill a small enclosed pocket or bridge into a core interior.
        const int maxLocalDepth = radPx * 3 + 2;
        std::vector<std::pair<int32_t, int>> lq;
        lq.reserve(512);
        localMask[sIdx] = 1u;
        lq.emplace_back(static_cast<int32_t>(sIdx), 0);
        size_t lhead = 0;
        while (lhead < lq.size()) {
            const auto [ci, depth] = lq[lhead++];
            if (dist3[static_cast<size_t>(ci)] > coreThresh3) {
                coreQ.push_back(ci);
                continue;
            }
            if (depth >= maxLocalDepth) continue;
            const int32_t cx = ci % w;
            const int32_t cy = ci / w;
            for (const auto& d : dirs) {
                const int32_t nx = cx + d[0];
                const int32_t ny = cy + d[1];
                if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
                const size_t ni = static_cast<size_t>(ny) * static_cast<size_t>(w) + static_cast<size_t>(nx);
                if (wall[ni] || localMask[ni]) continue;
                localMask[ni] = 1u;
                lq.emplace_back(static_cast<int32_t>(ni), depth + 1);
            }
        }
    }

    size_t head = 0;
    while (head < coreQ.size()) {
        const int32_t cIdx = coreQ[head++];
        const int32_t cx = cIdx % w;
        const int32_t cy = cIdx / w;
        if (cx == 0 || cy == 0 || cx == w - 1 || cy == h - 1) hitBorder = true;
        for (const auto& d : dirs) {
            const int32_t nx = cx + d[0];
            const int32_t ny = cy + d[1];
            if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
            const size_t ni = static_cast<size_t>(ny) * static_cast<size_t>(w) + static_cast<size_t>(nx);
            if (localMask[ni] || dist3[ni] <= coreThresh3) continue;
            localMask[ni] = 1u;
            coreQ.push_back(static_cast<int32_t>(ni));
        }
    }

    recoverGapBoundariesAndCorners(wall, w, h, radPx, localMask);

    for (size_t i = 0; i < total; ++i) {
        if (localMask[i]) {
            fillMask[i] = 1u;
            const int32_t cx = static_cast<int32_t>(i % static_cast<size_t>(w));
            const int32_t cy = static_cast<int32_t>(i / static_cast<size_t>(w));
            if (cx == 0 || cy == 0 || cx == w - 1 || cy == h - 1) hitBorder = true;
        }
    }
}

void runScribbleFill(const Document& doc,
                     const Layer& activeLayer,
                     MagicFillCache& cache,
                     const std::vector<Vec2>& strokePoints,
                     const MagicFillOptions& opts,
                     int32_t bx, int32_t by, int32_t w, int32_t h,
                     std::vector<uint8_t>& fillMask,
                     bool& hitBorder)
{
    std::vector<std::pair<int32_t, int32_t>> seeds;
    collectPolylineSeeds(strokePoints, bx, by, w, h, seeds);
    if (seeds.empty()) return;

    float tmp[4]{};
    const float* startPx = cache.sample(doc, activeLayer, opts.referMode,
                                        bx + seeds[0].first, by + seeds[0].second, tmp);
    const float startA = startPx[3];
    const float startStrength = lineartStrength(startPx);
    const bool protectDarkLineart = (startStrength < 0.50f);
    const bool protectOpaqueLines = (startA < 0.15f);

    for (const auto& [sx, sy] : seeds) {
        const size_t sIdx = static_cast<size_t>(sy) * static_cast<size_t>(w) + static_cast<size_t>(sx);
        if (fillMask[sIdx]) continue;

        // Smart lineart protection: skip dark/opaque lineart crossings when the user
        // started scribbling in a light or transparent region.
        const float* sp = cache.sample(doc, activeLayer, opts.referMode, bx + sx, by + sy, tmp);
        if (protectOpaqueLines && sp[3] >= 0.45f) continue;
        if (protectDarkLineart) {
            const float sStr = lineartStrength(sp);
            if (sStr >= 0.52f && (sStr - startStrength) >= 0.25f) continue;
        }

        runSingleSeedFlood(doc, activeLayer, cache, opts, bx, by, w, h, sx, sy, fillMask, hitBorder);
    }
}

void runEncloseFill(const Document& doc,
                    const Layer& activeLayer,
                    MagicFillCache& cache,
                    const std::vector<Vec2>& strokePoints,
                    const MagicFillOptions& opts,
                    int32_t bx, int32_t by, int32_t w, int32_t h,
                    std::vector<uint8_t>& fillMask)
{
    const size_t total = static_cast<size_t>(w) * static_cast<size_t>(h);
    std::vector<uint8_t> enclosed;
    rasterizePolygonMask(strokePoints, bx, by, w, h, enclosed);

    // Collect rim pixels of the enclosed lasso and cluster distinct exterior colors.
    struct RimColor { float c[4]; };
    std::vector<RimColor> rimColors;
    std::vector<int32_t> rimPixels;
    rimPixels.reserve(static_cast<size_t>(w + h) * 4u);
    const float tol = std::clamp(opts.tolerance, 0.02f, 1.0f);
    float tmp[4]{};

    for (int32_t y = 0; y < h; ++y) {
        const size_t row = static_cast<size_t>(y) * static_cast<size_t>(w);
        for (int32_t x = 0; x < w; ++x) {
            const size_t idx = row + static_cast<size_t>(x);
            if (!enclosed[idx]) continue;
            const bool onRim = (x == 0 || y == 0 || x == w - 1 || y == h - 1 ||
                                !enclosed[idx - 1] || !enclosed[idx + 1] ||
                                !enclosed[idx - static_cast<size_t>(w)] ||
                                !enclosed[idx + static_cast<size_t>(w)]);
            if (!onRim) continue;
            rimPixels.push_back(static_cast<int32_t>(idx));
            const float* p = cache.sample(doc, activeLayer, opts.referMode, bx + x, by + y, tmp);
            bool matched = false;
            for (const auto& rc : rimColors) {
                if (colorWithinTol(p, rc.c[0], rc.c[1], rc.c[2], rc.c[3], tol)) {
                    matched = true;
                    break;
                }
            }
            if (!matched && rimColors.size() < 8) {
                rimColors.push_back({{p[0], p[1], p[2], p[3]}});
            }
        }
    }
    if (rimPixels.empty()) return;

    // 1. Mark barrier pixels (pixels not matching any exterior rim color).
    std::vector<uint8_t> barrier(total, 0u);
    for (int32_t y = 0; y < h; ++y) {
        const size_t row = static_cast<size_t>(y) * static_cast<size_t>(w);
        for (int32_t x = 0; x < w; ++x) {
            const size_t idx = row + static_cast<size_t>(x);
            if (!enclosed[idx]) continue;
            const float* p = cache.sample(doc, activeLayer, opts.referMode, bx + x, by + y, tmp);
            bool matchesRim = false;
            for (const auto& rc : rimColors) {
                if (colorWithinTol(p, rc.c[0], rc.c[1], rc.c[2], rc.c[3], tol)) {
                    matchesRim = true;
                    break;
                }
            }
            if (!matchesRim) barrier[idx] = 1u;
        }
    }

    // 2. Flood exterior inward from rim through non-barrier pixels (respecting closeGapPx).
    std::vector<uint8_t> exterior(total, 0u);
    const int32_t dirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    std::vector<int32_t> q;
    q.reserve(rimPixels.size() * 2u);

    if (opts.closeGapPx > 0) {
        const int radPx = std::clamp((opts.closeGapPx + 1) / 2, 1, 16);
        const uint8_t coreThresh3 = static_cast<uint8_t>(radPx * 3);
        std::vector<uint8_t> dist3;
        computeChamferWallDist(barrier, w, h, static_cast<uint8_t>(coreThresh3 + 3), dist3);
        for (int32_t rIdx : rimPixels) {
            if (!barrier[static_cast<size_t>(rIdx)] && dist3[static_cast<size_t>(rIdx)] > coreThresh3) {
                exterior[static_cast<size_t>(rIdx)] = 1u;
                q.push_back(rIdx);
            }
        }
        size_t head = 0;
        while (head < q.size()) {
            const int32_t cIdx = q[head++];
            const int32_t cx = cIdx % w;
            const int32_t cy = cIdx / w;
            for (const auto& d : dirs) {
                const int32_t nx = cx + d[0];
                const int32_t ny = cy + d[1];
                if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
                const size_t ni = static_cast<size_t>(ny) * static_cast<size_t>(w) + static_cast<size_t>(nx);
                if (!enclosed[ni] || exterior[ni] || dist3[ni] <= coreThresh3) continue;
                exterior[ni] = 1u;
                q.push_back(static_cast<int32_t>(ni));
            }
        }
        recoverGapBoundariesAndCorners(barrier, w, h, radPx, exterior);
    } else {
        for (int32_t rIdx : rimPixels) {
            if (!barrier[static_cast<size_t>(rIdx)]) {
                exterior[static_cast<size_t>(rIdx)] = 1u;
                q.push_back(rIdx);
            }
        }
        size_t head = 0;
        while (head < q.size()) {
            const int32_t cIdx = q[head++];
            const int32_t cx = cIdx % w;
            const int32_t cy = cIdx / w;
            for (const auto& d : dirs) {
                const int32_t nx = cx + d[0];
                const int32_t ny = cy + d[1];
                if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
                const size_t ni = static_cast<size_t>(ny) * static_cast<size_t>(w) + static_cast<size_t>(nx);
                if (!enclosed[ni] || exterior[ni] || barrier[ni]) continue;
                exterior[ni] = 1u;
                q.push_back(static_cast<int32_t>(ni));
            }
        }
    }

    // 3. Identify the enclosing outline (barrier pixels touching exterior + their
    // matching connected components) so interior colored shapes can still be filled
    // while the lineart outline itself stays untouched.
    std::vector<uint8_t> outline(total, 0u);
    q.clear();
    for (int32_t y = 0; y < h; ++y) {
        const size_t row = static_cast<size_t>(y) * static_cast<size_t>(w);
        for (int32_t x = 0; x < w; ++x) {
            const size_t idx = row + static_cast<size_t>(x);
            if (!enclosed[idx] || !barrier[idx]) continue;
            const bool touchesExt =
                (x > 0 && exterior[idx - 1]) ||
                (x + 1 < w && exterior[idx + 1]) ||
                (y > 0 && exterior[idx - static_cast<size_t>(w)]) ||
                (y + 1 < h && exterior[idx + static_cast<size_t>(w)]);
            if (touchesExt) {
                outline[idx] = 1u;
                q.push_back(static_cast<int32_t>(idx));
            }
        }
    }
    size_t head = 0;
    while (head < q.size()) {
        const int32_t cIdx = q[head++];
        const int32_t cx = cIdx % w;
        const int32_t cy = cIdx / w;
        float cTmp[4]{};
        const float* cp = cache.sample(doc, activeLayer, opts.referMode, bx + cx, by + cy, cTmp);
        const float cr = cp[0], cg = cp[1], cb = cp[2], ca = cp[3];
        for (const auto& d : dirs) {
            const int32_t nx = cx + d[0];
            const int32_t ny = cy + d[1];
            if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
            const size_t ni = static_cast<size_t>(ny) * static_cast<size_t>(w) + static_cast<size_t>(nx);
            if (!enclosed[ni] || !barrier[ni] || outline[ni]) continue;
            const float* np = cache.sample(doc, activeLayer, opts.referMode, bx + nx, by + ny, tmp);
            if (!colorWithinTol(np, cr, cg, cb, ca, tol)) continue;
            outline[ni] = 1u;
            q.push_back(static_cast<int32_t>(ni));
        }
    }

    for (size_t i = 0; i < total; ++i) {
        if (enclosed[i] && !exterior[i] && !outline[i]) {
            fillMask[i] = 1u;
        }
    }
}

} // namespace

bool computeMagicFillMask(const Document& doc,
                          const std::vector<Vec2>& strokePoints,
                          const MagicFillOptions& opts,
                          MagicFillMask& out,
                          MagicFillCache* cache)
{
    out = MagicFillMask{};
    if (!doc.hasActiveLayer() || strokePoints.empty()) return false;
    const Layer& layer = doc.activeLayer();

    MagicFillCache localCache;
    MagicFillCache& refCache = cache ? *cache : localCache;
    refCache.resetIfMismatch(layer.id, opts.referMode);

    float minXf = strokePoints[0].x, maxXf = strokePoints[0].x;
    float minYf = strokePoints[0].y, maxYf = strokePoints[0].y;
    for (const auto& p : strokePoints) {
        minXf = std::min(minXf, p.x);
        maxXf = std::max(maxXf, p.x);
        minYf = std::min(minYf, p.y);
        maxYf = std::max(maxYf, p.y);
    }

    const ClipRect clip = doc.activeClipRect();
    int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    if (clip.enabled) {
        // Inside a frame, the frame edges are the exact walls (no artificial
        // maxRadius box inside the frame). Clicking outside the frame does nothing.
        if (opts.mode != MagicFillMode::Enclose) {
            bool anyInside = false;
            for (const auto& p : strokePoints) {
                const int32_t px = static_cast<int32_t>(std::floor(p.x));
                const int32_t py = static_cast<int32_t>(std::floor(p.y));
                if (clip.contains(px, py)) { anyInside = true; break; }
            }
            if (!anyInside) return false;
        }
        x0 = clip.x;
        y0 = clip.y;
        x1 = clip.x + clip.w;
        y1 = clip.y + clip.h;
        constexpr int32_t kMaxFrameMagicFillDim = 8192;
        if (x1 - x0 > kMaxFrameMagicFillDim) {
            const int32_t mid = static_cast<int32_t>(std::floor((minXf + maxXf) * 0.5f));
            x0 = std::clamp(mid - kMaxFrameMagicFillDim / 2, clip.x, clip.x + clip.w - kMaxFrameMagicFillDim);
            x1 = x0 + kMaxFrameMagicFillDim;
        }
        if (y1 - y0 > kMaxFrameMagicFillDim) {
            const int32_t mid = static_cast<int32_t>(std::floor((minYf + maxYf) * 0.5f));
            y0 = std::clamp(mid - kMaxFrameMagicFillDim / 2, clip.y, clip.y + clip.h - kMaxFrameMagicFillDim);
            y1 = y0 + kMaxFrameMagicFillDim;
        }
    } else {
        const int32_t pad = (opts.mode == MagicFillMode::Enclose)
            ? std::max<int32_t>(8, opts.closeGapPx + std::abs(opts.expandPx) + 4)
            : std::clamp(opts.maxRadius, 64, kMaxMagicFillDim / 2);

        x0 = static_cast<int32_t>(std::floor(minXf)) - pad;
        y0 = static_cast<int32_t>(std::floor(minYf)) - pad;
        x1 = static_cast<int32_t>(std::ceil(maxXf)) + pad;
        y1 = static_cast<int32_t>(std::ceil(maxYf)) + pad;

        if (x1 - x0 > kMaxMagicFillDim) {
            const int32_t mid = x0 + (x1 - x0) / 2;
            x0 = mid - kMaxMagicFillDim / 2;
            x1 = x0 + kMaxMagicFillDim;
        }
        if (y1 - y0 > kMaxMagicFillDim) {
            const int32_t mid = y0 + (y1 - y0) / 2;
            y0 = mid - kMaxMagicFillDim / 2;
            y1 = y0 + kMaxMagicFillDim;
        }
    }
    if (x1 <= x0 || y1 <= y0) return false;

    const int32_t w = x1 - x0;
    const int32_t h = y1 - y0;
    out.x0 = x0;
    out.y0 = y0;
    out.w = w;
    out.h = h;
    out.mask.assign(static_cast<size_t>(w) * static_cast<size_t>(h), 0u);

    bool hitBorder = false;
    if (opts.mode == MagicFillMode::Enclose) {
        runEncloseFill(doc, layer, refCache, strokePoints, opts, x0, y0, w, h, out.mask);
    } else if (opts.mode == MagicFillMode::Scribble && strokePoints.size() >= 2) {
        runScribbleFill(doc, layer, refCache, strokePoints, opts, x0, y0, w, h, out.mask, hitBorder);
    } else {
        const int32_t sx = static_cast<int32_t>(std::floor(strokePoints[0].x)) - x0;
        const int32_t sy = static_cast<int32_t>(std::floor(strokePoints[0].y)) - y0;
        runSingleSeedFlood(doc, layer, refCache, opts, x0, y0, w, h, sx, sy, out.mask, hitBorder);
    }
    out.hitSearchLimit = (!clip.enabled && hitBorder);

    int32_t fMinX = w, fMinY = h, fMaxX = -1, fMaxY = -1;
    for (int32_t ly = 0; ly < h; ++ly) {
        const size_t row = static_cast<size_t>(ly) * static_cast<size_t>(w);
        for (int32_t lx = 0; lx < w; ++lx) {
            if (out.mask[row + static_cast<size_t>(lx)]) {
                fMinX = std::min(fMinX, lx);
                fMinY = std::min(fMinY, ly);
                fMaxX = std::max(fMaxX, lx);
                fMaxY = std::max(fMaxY, ly);
            }
        }
    }
    if (fMaxX < fMinX || fMaxY < fMinY) return false;

    if (opts.expandPx != 0) {
        expandMaskSmart(doc, layer, refCache, opts, x0, y0, w, h,
                        fMinX, fMinY, fMaxX, fMaxY, out.mask);
    }

    size_t count = 0;
    int32_t tMinX = w, tMinY = h, tMaxX = -1, tMaxY = -1;
    for (int32_t ly = fMinY; ly <= fMaxY; ++ly) {
        const size_t row = static_cast<size_t>(ly) * static_cast<size_t>(w);
        for (int32_t lx = fMinX; lx <= fMaxX; ++lx) {
            if (out.mask[row + static_cast<size_t>(lx)]) {
                ++count;
                tMinX = std::min(tMinX, lx);
                tMinY = std::min(tMinY, ly);
                tMaxX = std::max(tMaxX, lx);
                tMaxY = std::max(tMaxY, ly);
            }
        }
    }
    out.fMinX = tMinX;
    out.fMinY = tMinY;
    out.fMaxX = tMaxX;
    out.fMaxY = tMaxY;
    out.pixelCount = count;
    return count > 0;
}

void writeMagicFillPreview(const MagicFillMask& mask,
                           const Layer& activeLayer,
                           float fillR, float fillG, float fillB, float fillA,
                           SparseTileGrid& previewGrid)
{
    previewGrid.clear();
    if (mask.empty()) return;

    const RGBA16F solidPx = RGBA16F::fromLinear(fillR, fillG, fillB, fillA);
    for (int32_t ly = mask.fMinY; ly <= mask.fMaxY; ++ly) {
        const size_t rowOff = static_cast<size_t>(ly) * static_cast<size_t>(mask.w);
        const int32_t wy = mask.y0 + ly;
        for (int32_t lx = mask.fMinX; lx <= mask.fMaxX; ++lx) {
            if (!mask.mask[rowOff + static_cast<size_t>(lx)]) continue;
            const int32_t wx = mask.x0 + lx;
            if (activeLayer.alphaLock) {
                float dr, dg, db, da;
                activeLayer.grid.getPixel(wx, wy).toLinear(dr, dg, db, da);
                if (da <= 0.0001f) continue;
                previewGrid.setPixel(wx, wy, RGBA16F::fromLinear(fillR, fillG, fillB, fillA * da));
            } else {
                previewGrid.setPixel(wx, wy, solidPx);
            }
        }
    }
}

size_t commitMagicFillMask(Document& doc,
                           const MagicFillMask& mask,
                           float fillR, float fillG, float fillB, float fillA)
{
    if (!doc.hasActiveLayer() || mask.empty()) return 0;
    Layer& layer = doc.activeLayer();
    const ClipRect clip = doc.activeClipRect();

    size_t filledCount = 0;
    doc.beginTransaction("Magic Fill");
    const RGBA16F solidPx = RGBA16F::fromLinear(fillR, fillG, fillB, fillA);
    for (int32_t ly = mask.fMinY; ly <= mask.fMaxY; ++ly) {
        const size_t rowOff = static_cast<size_t>(ly) * static_cast<size_t>(mask.w);
        const int32_t wy = mask.y0 + ly;
        for (int32_t lx = mask.fMinX; lx <= mask.fMaxX; ++lx) {
            if (!mask.mask[rowOff + static_cast<size_t>(lx)]) continue;
            const int32_t wx = mask.x0 + lx;
            if (!clip.contains(wx, wy)) continue;

            if (layer.alphaLock) {
                float dr, dg, db, da;
                layer.grid.getPixel(wx, wy).toLinear(dr, dg, db, da);
                if (da <= 0.0001f) continue;
                TileKey tk; int32_t tlx, tly;
                worldToTileLocal(wx, wy, tk, tlx, tly);
                doc.snapshotTileBeforeEdit(tk);
                const float outR = fillR * fillA + dr * (1.0f - fillA);
                const float outG = fillG * fillA + dg * (1.0f - fillA);
                const float outB = fillB * fillA + db * (1.0f - fillA);
                layer.grid.setPixel(wx, wy, RGBA16F::fromLinear(outR, outG, outB, da));
            } else if (fillA >= 0.9999f) {
                TileKey tk; int32_t tlx, tly;
                worldToTileLocal(wx, wy, tk, tlx, tly);
                doc.snapshotTileBeforeEdit(tk);
                layer.grid.setPixel(wx, wy, solidPx);
            } else {
                float dr, dg, db, da;
                layer.grid.getPixel(wx, wy).toLinear(dr, dg, db, da);
                const float outA = fillA + da * (1.0f - fillA);
                float outR = 0.0f, outG = 0.0f, outB = 0.0f;
                if (outA > 0.0001f) {
                    outR = (fillR * fillA + dr * da * (1.0f - fillA)) / outA;
                    outG = (fillG * fillA + dg * da * (1.0f - fillA)) / outA;
                    outB = (fillB * fillA + db * da * (1.0f - fillA)) / outA;
                }
                TileKey tk; int32_t tlx, tly;
                worldToTileLocal(wx, wy, tk, tlx, tly);
                doc.snapshotTileBeforeEdit(tk);
                layer.grid.setPixel(wx, wy, RGBA16F::fromLinear(outR, outG, outB, outA));
            }
            ++filledCount;
        }
    }
    doc.commitTransaction();
    return filledCount;
}

size_t magicFill(Document& doc,
                 const std::vector<Vec2>& strokePoints,
                 float fillR, float fillG, float fillB, float fillA,
                 const MagicFillOptions& opts)
{
    MagicFillMask mask;
    if (!computeMagicFillMask(doc, strokePoints, opts, mask, nullptr)) return 0;
    return commitMagicFillMask(doc, mask, fillR, fillG, fillB, fillA);
}

} // namespace canvas
