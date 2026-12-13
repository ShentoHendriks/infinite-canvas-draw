#pragma once
#include "core/tools_engine.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace canvas {

// Persistent lazy 64x64 tile cache storing premultiplied sRGB + straight alpha
// [pr, pg, pb, a] so perceptual color comparisons are O(1) and repeated drags
// during ColorDrop threshold scrubbing never re-composite tiles.
struct MagicFillCache {
    uint64_t activeLayerId = 0;
    MagicFillReferMode referMode = MagicFillReferMode::OtherLayers;
    std::unordered_map<TileKey, std::vector<float>, TileKeyHash> tiles;

    void resetIfMismatch(uint64_t layerId, MagicFillReferMode mode);
    const float* sample(const Document& doc, const Layer& activeLayer,
                        MagicFillReferMode mode, int32_t wx, int32_t wy,
                        float fallback[4]);
};

// Normalized [0, 1] perceptual distance between two premultiplied sRGB + alpha
// pixels. Transparent pixels (a == 0) always have distance 0 regardless of RGB.
inline float perceptualColorDist(const float* p,
                                 float tr, float tg, float tb, float ta) noexcept
{
    const float dr = p[0] - tr;
    const float dg = p[1] - tg;
    const float db = p[2] - tb;
    const float da = std::abs(p[3] - ta);
    const float rgbDist = std::sqrt((dr * dr + dg * dg + db * db) * (1.0f / 3.0f));
    return std::max(rgbDist, da);
}

inline bool colorWithinTol(const float* p,
                           float tr, float tg, float tb, float ta,
                           float tol) noexcept
{
    return perceptualColorDist(p, tr, tg, tb, ta) <= tol;
}

// Measures how "lineart-like" a premultiplied sRGB+A pixel is in [0, 1]:
// opaque dark pixels score near 1.0; transparent or white pixels score near 0.0.
inline float lineartStrength(const float* p) noexcept
{
    const float a = std::clamp(p[3], 0.0f, 1.0f);
    if (a <= 0.001f) return 0.0f;
    const float invA = 1.0f / a;
    const float sr = std::clamp(p[0] * invA, 0.0f, 1.0f);
    const float sg = std::clamp(p[1] * invA, 0.0f, 1.0f);
    const float sb = std::clamp(p[2] * invA, 0.0f, 1.0f);
    const float luma = 0.299f * sr + 0.587f * sg + 0.114f * sb;
    return a * (1.0f - luma);
}

// 2-pass Chamfer (3-4) circular distance transform from wall pixels (wall[i] != 0).
// Values are in 1/3-pixel units (cardinal step = 3, diagonal step = 4), clamped to maxDist3.
void computeChamferWallDist(const std::vector<uint8_t>& wall,
                            int32_t w, int32_t h,
                            uint8_t maxDist3,
                            std::vector<uint8_t>& outDist3);

// Recovers narrow boundary band (geodesic dilation up to rad3) and dead-end acute
// corner tips (bounded local BFS up to 2*radPx steps that stay trapped by walls+fill).
void recoverGapBoundariesAndCorners(const std::vector<uint8_t>& wall,
                                    int32_t w, int32_t h,
                                    int radPx,
                                    std::vector<uint8_t>& fillMask);

// Circular smart edge expansion (expandPx > 0) or erosion (expandPx < 0) on a tight
// bounding box of fillMask. When stopAtLineCenter is true, outward steps only advance
// uphill toward the lineart centerline and never breach thin 1-2px lines.
void expandMaskSmart(const Document& doc,
                     const Layer& activeLayer,
                     MagicFillCache& cache,
                     const MagicFillOptions& opts,
                     int32_t bx, int32_t by, int32_t w, int32_t h,
                     int32_t& fMinX, int32_t& fMinY,
                     int32_t& fMaxX, int32_t& fMaxY,
                     std::vector<uint8_t>& fillMask);

void rasterizePolygonMask(const std::vector<Vec2>& poly,
                          int32_t bx, int32_t by, int32_t w, int32_t h,
                          std::vector<uint8_t>& outMask);

void collectPolylineSeeds(const std::vector<Vec2>& pts,
                          int32_t bx, int32_t by, int32_t w, int32_t h,
                          std::vector<std::pair<int32_t, int32_t>>& seeds);

} // namespace canvas
