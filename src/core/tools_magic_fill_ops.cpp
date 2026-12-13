#include "core/tools_magic_fill_internal.hpp"
#include <algorithm>
#include <cmath>
#include <vector>

namespace canvas {

void MagicFillCacheDeleter::operator()(MagicFillCache* p) const noexcept
{
    delete p;
}

MagicFillCachePtr createMagicFillCache()
{
    return MagicFillCachePtr(new MagicFillCache());
}

void MagicFillCache::resetIfMismatch(uint64_t layerId, MagicFillReferMode mode)
{
    if (activeLayerId != layerId || referMode != mode) {
        tiles.clear();
        activeLayerId = layerId;
        referMode = mode;
    }
}

const float* MagicFillCache::sample(const Document& doc, const Layer& activeLayer,
                                    MagicFillReferMode mode, int32_t wx, int32_t wy,
                                    float fallback[4])
{
    TileKey tk;
    int32_t lx = 0, ly = 0;
    worldToTileLocal(wx, wy, tk, lx, ly);

    auto it = tiles.find(tk);
    if (it == tiles.end()) {
        std::vector<float> buf;
        if (mode == MagicFillReferMode::OtherLayers) {
            std::vector<float> lin = doc.compositeRegionLinear(
                tk.tx * kTileSize, tk.ty * kTileSize, kTileSize, kTileSize);
            bool anyNonZero = false;
            for (size_t i = 0; i < static_cast<size_t>(kTilePixelCount); ++i) {
                if (lin[i * 4u + 3u] > 0.0001f) { anyNonZero = true; break; }
            }
            if (anyNonZero) {
                buf.resize(static_cast<size_t>(kTilePixelCount) * 4u);
                for (size_t i = 0; i < static_cast<size_t>(kTilePixelCount); ++i) {
                    const float a = std::clamp(lin[i * 4u + 3u], 0.0f, 1.0f);
                    const float sr = std::clamp(linearToSrgb(lin[i * 4u + 0u]), 0.0f, 1.0f);
                    const float sg = std::clamp(linearToSrgb(lin[i * 4u + 1u]), 0.0f, 1.0f);
                    const float sb = std::clamp(linearToSrgb(lin[i * 4u + 2u]), 0.0f, 1.0f);
                    buf[i * 4u + 0u] = sr * a;
                    buf[i * 4u + 1u] = sg * a;
                    buf[i * 4u + 2u] = sb * a;
                    buf[i * 4u + 3u] = a;
                }
            }
        } else {
            const std::vector<RGBA16F>* src = activeLayer.grid.getTilePixelsAny(tk);
            if (src) {
                buf.resize(static_cast<size_t>(kTilePixelCount) * 4u);
                for (size_t i = 0; i < static_cast<size_t>(kTilePixelCount); ++i) {
                    float lr = 0.0f, lg = 0.0f, lb = 0.0f, la = 0.0f;
                    (*src)[i].toLinear(lr, lg, lb, la);
                    const float a = std::clamp(la, 0.0f, 1.0f);
                    const float sr = std::clamp(linearToSrgb(lr), 0.0f, 1.0f);
                    const float sg = std::clamp(linearToSrgb(lg), 0.0f, 1.0f);
                    const float sb = std::clamp(linearToSrgb(lb), 0.0f, 1.0f);
                    buf[i * 4u + 0u] = sr * a;
                    buf[i * 4u + 1u] = sg * a;
                    buf[i * 4u + 2u] = sb * a;
                    buf[i * 4u + 3u] = a;
                }
            }
        }
        it = tiles.emplace(tk, std::move(buf)).first;
    }

    if (it->second.empty()) {
        fallback[0] = fallback[1] = fallback[2] = fallback[3] = 0.0f;
        return fallback;
    }
    const size_t pIdx = (static_cast<size_t>(ly) * kTileSize + static_cast<size_t>(lx)) * 4u;
    return &it->second[pIdx];
}

void computeChamferWallDist(const std::vector<uint8_t>& wall,
                            int32_t w, int32_t h,
                            uint8_t maxDist3,
                            std::vector<uint8_t>& outDist3)
{
    const size_t total = static_cast<size_t>(w) * static_cast<size_t>(h);
    outDist3.resize(total);
    for (size_t i = 0; i < total; ++i) {
        outDist3[i] = wall[i] ? uint8_t{0} : maxDist3;
    }

    // Forward pass: top-left -> bottom-right
    for (int32_t y = 0; y < h; ++y) {
        const size_t row = static_cast<size_t>(y) * static_cast<size_t>(w);
        for (int32_t x = 0; x < w; ++x) {
            uint8_t d = outDist3[row + static_cast<size_t>(x)];
            if (d == 0) continue;
            if (x > 0) {
                const uint8_t cand = static_cast<uint8_t>(std::min<int>(maxDist3, outDist3[row + static_cast<size_t>(x - 1)] + 3));
                if (cand < d) d = cand;
            }
            if (y > 0) {
                const size_t up = row - static_cast<size_t>(w);
                const uint8_t candU = static_cast<uint8_t>(std::min<int>(maxDist3, outDist3[up + static_cast<size_t>(x)] + 3));
                if (candU < d) d = candU;
                if (x > 0) {
                    const uint8_t candUL = static_cast<uint8_t>(std::min<int>(maxDist3, outDist3[up + static_cast<size_t>(x - 1)] + 4));
                    if (candUL < d) d = candUL;
                }
                if (x + 1 < w) {
                    const uint8_t candUR = static_cast<uint8_t>(std::min<int>(maxDist3, outDist3[up + static_cast<size_t>(x + 1)] + 4));
                    if (candUR < d) d = candUR;
                }
            }
            outDist3[row + static_cast<size_t>(x)] = d;
        }
    }

    // Backward pass: bottom-right -> top-left
    for (int32_t y = h - 1; y >= 0; --y) {
        const size_t row = static_cast<size_t>(y) * static_cast<size_t>(w);
        for (int32_t x = w - 1; x >= 0; --x) {
            uint8_t d = outDist3[row + static_cast<size_t>(x)];
            if (d == 0) continue;
            if (x + 1 < w) {
                const uint8_t cand = static_cast<uint8_t>(std::min<int>(maxDist3, outDist3[row + static_cast<size_t>(x + 1)] + 3));
                if (cand < d) d = cand;
            }
            if (y + 1 < h) {
                const size_t dn = row + static_cast<size_t>(w);
                const uint8_t candD = static_cast<uint8_t>(std::min<int>(maxDist3, outDist3[dn + static_cast<size_t>(x)] + 3));
                if (candD < d) d = candD;
                if (x > 0) {
                    const uint8_t candDL = static_cast<uint8_t>(std::min<int>(maxDist3, outDist3[dn + static_cast<size_t>(x - 1)] + 4));
                    if (candDL < d) d = candDL;
                }
                if (x + 1 < w) {
                    const uint8_t candDR = static_cast<uint8_t>(std::min<int>(maxDist3, outDist3[dn + static_cast<size_t>(x + 1)] + 4));
                    if (candDR < d) d = candDR;
                }
            }
            outDist3[row + static_cast<size_t>(x)] = d;
        }
    }
}

void recoverGapBoundariesAndCorners(const std::vector<uint8_t>& wall,
                                    int32_t w, int32_t h,
                                    int radPx,
                                    std::vector<uint8_t>& fillMask)
{
    if (radPx <= 0 || w <= 0 || h <= 0) return;
    const size_t total = static_cast<size_t>(w) * static_cast<size_t>(h);
    const uint8_t maxDist3 = static_cast<uint8_t>(std::min(240, radPx * 3));

    // Stage 1: Geodesic Chamfer dilation of fillMask up to radPx strictly within non-wall pixels.
    std::vector<uint8_t> dist3(total, 255u);
    std::vector<std::vector<int32_t>> buckets(static_cast<size_t>(maxDist3) + 1u);

    const int32_t dirs8[8][3] = {
        {1, 0, 3}, {-1, 0, 3}, {0, 1, 3}, {0, -1, 3},
        {1, 1, 4}, {-1, 1, 4}, {1, -1, 4}, {-1, -1, 4}
    };

    for (int32_t y = 0; y < h; ++y) {
        const size_t row = static_cast<size_t>(y) * static_cast<size_t>(w);
        for (int32_t x = 0; x < w; ++x) {
            const size_t idx = row + static_cast<size_t>(x);
            if (!fillMask[idx]) continue;
            dist3[idx] = 0u;
            const bool onBorder =
                (x > 0 && !fillMask[idx - 1] && !wall[idx - 1]) ||
                (x + 1 < w && !fillMask[idx + 1] && !wall[idx + 1]) ||
                (y > 0 && !fillMask[idx - static_cast<size_t>(w)] && !wall[idx - static_cast<size_t>(w)]) ||
                (y + 1 < h && !fillMask[idx + static_cast<size_t>(w)] && !wall[idx + static_cast<size_t>(w)]);
            if (onBorder) {
                buckets[0].push_back(static_cast<int32_t>(idx));
            }
        }
    }

    for (size_t d = 0; d <= static_cast<size_t>(maxDist3); ++d) {
        for (size_t bi = 0; bi < buckets[d].size(); ++bi) {
            const int32_t cIdx = buckets[d][bi];
            if (dist3[static_cast<size_t>(cIdx)] != static_cast<uint8_t>(d)) continue;
            const int32_t cx = cIdx % w;
            const int32_t cy = cIdx / w;
            for (const auto& dir : dirs8) {
                const int32_t nx = cx + dir[0];
                const int32_t ny = cy + dir[1];
                if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
                const size_t ni = static_cast<size_t>(ny) * static_cast<size_t>(w) + static_cast<size_t>(nx);
                if (wall[ni]) continue;
                const int nd = static_cast<int>(d) + dir[2];
                if (nd > static_cast<int>(maxDist3)) continue;
                if (static_cast<uint8_t>(nd) < dist3[ni]) {
                    dist3[ni] = static_cast<uint8_t>(nd);
                    fillMask[ni] = 1u;
                    buckets[static_cast<size_t>(nd)].push_back(static_cast<int32_t>(ni));
                }
            }
        }
    }

    // Stage 2: Acute corner tip recovery.
    // Find unvisited non-wall pixels adjacent to the filled boundary and run a bounded
    // local BFS (max depth = 2*radPx + 4). Dead-end acute corners stay trapped by walls
    // and filled pixels -> fill them; gaps escape to the exterior -> leave unfilled.
    const int maxCornerDepth = std::min(36, radPx * 2 + 4);
    const size_t maxCornerPixels = static_cast<size_t>(maxCornerDepth * maxCornerDepth);
    std::vector<uint8_t> cornerSeen(total, 0u);
    std::vector<int32_t> comp;
    std::vector<std::pair<int32_t, int>> q;
    const int32_t dirs4[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};

    for (int32_t y = 0; y < h; ++y) {
        const size_t row = static_cast<size_t>(y) * static_cast<size_t>(w);
        for (int32_t x = 0; x < w; ++x) {
            const size_t idx = row + static_cast<size_t>(x);
            if (wall[idx] || fillMask[idx] || cornerSeen[idx]) continue;
            const bool touchesFill =
                (x > 0 && fillMask[idx - 1]) ||
                (x + 1 < w && fillMask[idx + 1]) ||
                (y > 0 && fillMask[idx - static_cast<size_t>(w)]) ||
                (y + 1 < h && fillMask[idx + static_cast<size_t>(w)]);
            if (!touchesFill) continue;

            comp.clear();
            q.clear();
            cornerSeen[idx] = 1u;
            q.emplace_back(static_cast<int32_t>(idx), 0);
            comp.push_back(static_cast<int32_t>(idx));
            bool escaped = false;
            size_t head = 0;
            while (head < q.size()) {
                const auto [ci, depth] = q[head++];
                if (depth >= maxCornerDepth || comp.size() > maxCornerPixels) {
                    escaped = true;
                    break;
                }
                const int32_t cx = ci % w;
                const int32_t cy = ci / w;
                if (cx == 0 || cy == 0 || cx == w - 1 || cy == h - 1) {
                    escaped = true;
                    break;
                }
                for (const auto& d : dirs4) {
                    const int32_t nx = cx + d[0];
                    const int32_t ny = cy + d[1];
                    const size_t ni = static_cast<size_t>(ny) * static_cast<size_t>(w) + static_cast<size_t>(nx);
                    if (wall[ni] || fillMask[ni] || cornerSeen[ni]) continue;
                    cornerSeen[ni] = 1u;
                    comp.push_back(static_cast<int32_t>(ni));
                    q.emplace_back(static_cast<int32_t>(ni), depth + 1);
                }
            }
            if (!escaped) {
                for (int32_t ci : comp) {
                    fillMask[static_cast<size_t>(ci)] = 1u;
                }
            }
        }
    }
}

void expandMaskSmart(const Document& doc,
                     const Layer& activeLayer,
                     MagicFillCache& cache,
                     const MagicFillOptions& opts,
                     int32_t bx, int32_t by, int32_t w, int32_t h,
                     int32_t& fMinX, int32_t& fMinY,
                     int32_t& fMaxX, int32_t& fMaxY,
                     std::vector<uint8_t>& fillMask)
{
    if (opts.expandPx == 0 || fMaxX < fMinX || fMaxY < fMinY) return;
    const int expR = std::clamp(std::abs(opts.expandPx), 1, 8);
    const int32_t eX0 = std::max<int32_t>(0, fMinX - expR);
    const int32_t eY0 = std::max<int32_t>(0, fMinY - expR);
    const int32_t eX1 = std::min<int32_t>(w - 1, fMaxX + expR);
    const int32_t eY1 = std::min<int32_t>(h - 1, fMaxY + expR);
    const int32_t ew = eX1 - eX0 + 1;
    const int32_t eh = eY1 - eY0 + 1;
    const size_t subTotal = static_cast<size_t>(ew) * static_cast<size_t>(eh);

    if (opts.expandPx < 0) {
        // Circular Chamfer erosion: remove pixels within circular radius expR of exterior.
        std::vector<uint8_t> invMask(subTotal, 1u);
        for (int32_t sy = 0; sy < eh; ++sy) {
            const size_t srcRow = static_cast<size_t>(eY0 + sy) * static_cast<size_t>(w) + static_cast<size_t>(eX0);
            const size_t dstRow = static_cast<size_t>(sy) * static_cast<size_t>(ew);
            for (int32_t sx = 0; sx < ew; ++sx) {
                invMask[dstRow + static_cast<size_t>(sx)] = fillMask[srcRow + static_cast<size_t>(sx)] ? 0u : 1u;
            }
        }
        std::vector<uint8_t> dist3;
        const uint8_t thresh3 = static_cast<uint8_t>(expR * 3);
        computeChamferWallDist(invMask, ew, eh, static_cast<uint8_t>(thresh3 + 3), dist3);
        for (int32_t sy = 0; sy < eh; ++sy) {
            const size_t dstRow = static_cast<size_t>(eY0 + sy) * static_cast<size_t>(w) + static_cast<size_t>(eX0);
            const size_t srcRow = static_cast<size_t>(sy) * static_cast<size_t>(ew);
            for (int32_t sx = 0; sx < ew; ++sx) {
                if (dist3[srcRow + static_cast<size_t>(sx)] <= thresh3) {
                    fillMask[dstRow + static_cast<size_t>(sx)] = 0u;
                }
            }
        }
        return;
    }

    // Circular Chamfer outward expansion with optional centerline stop.
    const uint8_t maxDist3 = static_cast<uint8_t>(expR * 3);
    std::vector<uint8_t> dist3(subTotal, 255u);
    std::vector<float> str(subTotal, -1.0f);
    std::vector<std::vector<int32_t>> buckets(static_cast<size_t>(maxDist3) + 1u);
    float tmp[4]{};

    auto getStrength = [&](int32_t sx, int32_t sy) -> float {
        const size_t i = static_cast<size_t>(sy) * static_cast<size_t>(ew) + static_cast<size_t>(sx);
        if (str[i] < 0.0f) {
            const float* p = cache.sample(doc, activeLayer, opts.referMode, bx + eX0 + sx, by + eY0 + sy, tmp);
            str[i] = lineartStrength(p);
        }
        return str[i];
    };

    for (int32_t sy = 0; sy < eh; ++sy) {
        const size_t srcRow = static_cast<size_t>(eY0 + sy) * static_cast<size_t>(w) + static_cast<size_t>(eX0);
        const size_t dstRow = static_cast<size_t>(sy) * static_cast<size_t>(ew);
        for (int32_t sx = 0; sx < ew; ++sx) {
            if (!fillMask[srcRow + static_cast<size_t>(sx)]) continue;
            const size_t si = dstRow + static_cast<size_t>(sx);
            dist3[si] = 0u;
            const bool onEdge =
                (sx > 0 && !fillMask[srcRow + static_cast<size_t>(sx - 1)]) ||
                (sx + 1 < ew && !fillMask[srcRow + static_cast<size_t>(sx + 1)]) ||
                (sy > 0 && !fillMask[srcRow - static_cast<size_t>(w) + static_cast<size_t>(sx)]) ||
                (sy + 1 < eh && !fillMask[srcRow + static_cast<size_t>(w) + static_cast<size_t>(sx)]);
            if (onEdge) {
                buckets[0].push_back(static_cast<int32_t>(si));
            }
        }
    }

    const bool sameLayer = (opts.referMode == MagicFillReferMode::EditingLayer);
    const int32_t dirs8[8][3] = {
        {1, 0, 3}, {-1, 0, 3}, {0, 1, 3}, {0, -1, 3},
        {1, 1, 4}, {-1, 1, 4}, {1, -1, 4}, {-1, -1, 4}
    };

    for (size_t d = 0; d <= static_cast<size_t>(maxDist3); ++d) {
        for (size_t bi = 0; bi < buckets[d].size(); ++bi) {
            const int32_t cIdx = buckets[d][bi];
            if (dist3[static_cast<size_t>(cIdx)] != static_cast<uint8_t>(d)) continue;
            const int32_t cx = cIdx % ew;
            const int32_t cy = cIdx / ew;
            const float curS = opts.stopAtLineCenter ? getStrength(cx, cy) : 0.0f;

            for (const auto& dir : dirs8) {
                const int32_t nx = cx + dir[0];
                const int32_t ny = cy + dir[1];
                if (nx < 0 || ny < 0 || nx >= ew || ny >= eh) continue;
                const int nd = static_cast<int>(d) + dir[2];
                if (nd > static_cast<int>(maxDist3)) continue;
                const size_t ni = static_cast<size_t>(ny) * static_cast<size_t>(ew) + static_cast<size_t>(nx);
                if (static_cast<uint8_t>(nd) >= dist3[ni]) continue;

                if (opts.stopAtLineCenter) {
                    const float nxtS = getStrength(nx, ny);
                    // Only step uphill toward the lineart centerline; stop before descending
                    // out the opposite side of a thin 1-2px line.
                    if (d > 0 && nxtS + 0.03f < curS) continue;
                    // On the editing layer itself, avoid overwriting solid dark ink cores.
                    if (sameLayer && nxtS >= 0.72f) continue;
                }

                dist3[ni] = static_cast<uint8_t>(nd);
                fillMask[static_cast<size_t>(eY0 + ny) * static_cast<size_t>(w) + static_cast<size_t>(eX0 + nx)] = 1u;
                buckets[static_cast<size_t>(nd)].push_back(static_cast<int32_t>(ni));
            }
        }
    }

    fMinX = eX0;
    fMinY = eY0;
    fMaxX = eX1;
    fMaxY = eY1;
}

void rasterizePolygonMask(const std::vector<Vec2>& poly,
                          int32_t bx, int32_t by, int32_t w, int32_t h,
                          std::vector<uint8_t>& outMask)
{
    outMask.assign(static_cast<size_t>(w) * static_cast<size_t>(h), 0u);
    if (poly.size() < 3) return;

    std::vector<float> nodes;
    for (int32_t row = 0; row < h; ++row) {
        const float py = static_cast<float>(by + row) + 0.5f;
        nodes.clear();
        size_t j = poly.size() - 1;
        for (size_t i = 0; i < poly.size(); ++i) {
            if ((poly[i].y < py && poly[j].y >= py) || (poly[j].y < py && poly[i].y >= py)) {
                const float ix = poly[i].x + (py - poly[i].y) / (poly[j].y - poly[i].y) * (poly[j].x - poly[i].x);
                nodes.push_back(ix);
            }
            j = i;
        }
        std::sort(nodes.begin(), nodes.end());
        for (size_t k = 0; k + 1 < nodes.size(); k += 2) {
            const int32_t sx = std::max<int32_t>(0, static_cast<int32_t>(std::floor(nodes[k])) - bx);
            const int32_t ex = std::min<int32_t>(w - 1, static_cast<int32_t>(std::ceil(nodes[k + 1])) - bx);
            const size_t rowOff = static_cast<size_t>(row) * static_cast<size_t>(w);
            for (int32_t col = sx; col <= ex; ++col) {
                outMask[rowOff + static_cast<size_t>(col)] = 1u;
            }
        }
    }
}

void collectPolylineSeeds(const std::vector<Vec2>& pts,
                          int32_t bx, int32_t by, int32_t w, int32_t h,
                          std::vector<std::pair<int32_t, int32_t>>& seeds)
{
    seeds.clear();
    auto pushPt = [&](int32_t lx, int32_t ly) {
        if (lx >= 0 && ly >= 0 && lx < w && ly < h) {
            seeds.emplace_back(lx, ly);
        }
    };
    if (pts.size() == 1) {
        pushPt(static_cast<int32_t>(std::floor(pts[0].x)) - bx,
               static_cast<int32_t>(std::floor(pts[0].y)) - by);
        return;
    }
    for (size_t i = 0; i + 1 < pts.size(); ++i) {
        int32_t x0 = static_cast<int32_t>(std::floor(pts[i].x)) - bx;
        int32_t y0 = static_cast<int32_t>(std::floor(pts[i].y)) - by;
        const int32_t x1 = static_cast<int32_t>(std::floor(pts[i + 1].x)) - bx;
        const int32_t y1 = static_cast<int32_t>(std::floor(pts[i + 1].y)) - by;
        const int32_t dx = std::abs(x1 - x0);
        const int32_t sx = (x0 < x1) ? 1 : -1;
        const int32_t dy = -std::abs(y1 - y0);
        const int32_t sy = (y0 < y1) ? 1 : -1;
        int32_t err = dx + dy;
        for (;;) {
            pushPt(x0, y0);
            if (x0 == x1 && y0 == y1) break;
            const int32_t e2 = 2 * err;
            if (e2 >= dy) { err += dy; x0 += sx; }
            if (e2 <= dx) { err += dx; y0 += sy; }
        }
    }
}

} // namespace canvas
