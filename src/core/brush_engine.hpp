#pragma once
#include "half_float.hpp"
#include "sparse_tile_grid.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <array>
#include <memory>
#include <unordered_map>
#include <vector>

namespace canvas {

enum class BrushTipKind : int {
    SoftRound = 0,
    HardRound = 1,
    Charcoal = 2,
    FlatCalligraphy = 3,
    SpeckleGrain = 4,
    GraphitePencil = 5, // HB Sketch: CSP-style rocky organic nib + speckled graphite grit
    Graphite6B = 6,     // 6B Soft: broad chiseled/crumbly nib + coarse cold-press valleys
    GraphiteMech = 7    // 0.5 Mech: tight micro-faceted nib + ultra-fine dense drafting tooth
};

inline constexpr bool isGraphiteTip(BrushTipKind tip) noexcept {
    return tip == BrushTipKind::GraphitePencil ||
           tip == BrushTipKind::Graphite6B ||
           tip == BrushTipKind::GraphiteMech;
}

// 8-bit alpha mask for imported Photoshop/CSP brush tips.
struct BrushTipBitmap {
    int32_t width = 0;
    int32_t height = 0;
    std::vector<uint8_t> alpha;

    bool valid() const noexcept {
        return width > 0 && height > 0 &&
               alpha.size() == static_cast<size_t>(width) * static_cast<size_t>(height);
    }
};

// RGB pattern tile for Photoshop brush textures (ABR "patt" section). The bitmap may be
// pre-downscaled to its authored display scale; tileW/tileH give the on-canvas period
// (original pattern size * texture scale) at which the tile repeats.
struct BrushTextureBitmap {
    int32_t width = 0;
    int32_t height = 0;
    std::vector<uint8_t> rgb; // width * height * 3, chunky RGB
    float tileW = 0.0f;       // canvas pixels per tile repetition
    float tileH = 0.0f;

    bool valid() const noexcept {
        return width > 0 && height > 0 && tileW > 0.0f && tileH > 0.0f &&
               rgb.size() == static_cast<size_t>(width) * static_cast<size_t>(height) * 3u;
    }
};

// Photoshop texture modes: blend-modes applied to the dab's alpha mask (not ink color),
// with depth scaling the texture values toward white -- except Height/LinearHeight, where
// depth scales the dab itself (see textureCombine). Codes follow the ABR BlnM enum.
enum class BrushTextureBlend : int {
    Normal = 0,       // Nrml
    Multiply = 1,     // Mltp
    Screen = 2,       // Scrn
    Darken = 3,       // Drkn
    Lighten = 4,      // Lghn
    Overlay = 5,      // Ovrl
    ColorDodge = 6,   // CDdg
    ColorBurn = 7,    // CBrn
    LinearDodge = 8,  // linearDodge
    LinearBurn = 9,   // linearBurn
    HardMix = 10,     // hardMix
    Subtract = 11,    // Sbtr / blendSubtraction
    Height = 12,      // Hght (ABR-only)
    LinearHeight = 13, // linearHeight (ABR-only)
    SoftLight = 14,   // SftL
    HardLight = 15,   // HrdL
    Dissolve = 16,    // Dslv
};

struct BrushSettings {
    float size = 10.0f;          // Diameter in canvas pixels (HB Sketch default at 300 DPI / 35% zoom)
    float hardness = 0.55f;      // 0..1
    float opacity = 0.96f;       // 0..1
    float flow = 0.88f;          // 0..1 per dab
    float spacing = 0.08f;       // Fraction of diameter
    float scatter = 0.0f;        // 0..2 fraction of radius
    float angleDeg = 0.0f;       // Tip rotation in degrees
    float roundness = 1.0f;      // 0.1..1.0 (for flat calligraphy / tilted pencil)
    float stabilizer = 0.16f;    // 0..0.95 lazy mouse smoothing
    float pressureGamma = 1.05f; // 0.35..3.0 (<1 softer touch, >1 firmer control)
    // Optional per-brush stylus sensitivity curve (input pressure -> effective pressure),
    // piecewise-linear through 5 control points with x in [0,1] ascending. When active it
    // replaces the gamma curve in curvedPressure().
    bool pressureCurveActive = false;
    std::array<std::array<float, 2>, 5> pressureCurve = {{
        {0.0f, 0.0f}, {0.25f, 0.25f}, {0.5f, 0.5f}, {0.75f, 0.75f}, {1.0f, 1.0f}}};
    bool pressureSize = true;
    bool pressureOpacity = true;
    bool tiltAngle = false;
    bool eraser = false;
    BrushTipKind tip = BrushTipKind::GraphitePencil;
    std::shared_ptr<const BrushTipBitmap> customTip;

    // CSP "brush pattern image" support.
    // Random per-dab rotation as a fraction of a full turn (BrushRotationRandomScale / 100).
    float randomRotation = 0.0f;
    // Random per-dab size variation as a fraction of the diameter.
    float sizeJitter = 0.0f;
    // Multiple pattern tips; when present, one is picked at random for each dab.
    std::vector<std::shared_ptr<const BrushTipBitmap>> customTips;
    // Pressure response ranges from the CSP effectors (defaults match the old curve).
    float pressureSizeMin = 0.18f;
    float pressureSizeMax = 1.0f;
    float pressureOpacityMin = 0.08f;
    float pressureOpacityMax = 1.0f;
    // CSP "Blend brush tips with Darken": overlapping tips do not multiply opacity.
    bool blendByDarken = false;

    // Photoshop brush texture (ABR pattern): the pattern is blended with the dab's alpha
    // mask per mode (see textureCombine). Sampling is canvas-anchored; Texture Each Tip
    // applies the blend per dab (with depth dynamics), otherwise per stroke. Depth is a
    // percentage; per-dab effective depth = Depth% * scalar, where the scalar lerps from
    // MinimumDepth% to 1 by the depth control (Pen Pressure / Fade) with Depth Jitter.
    std::shared_ptr<const BrushTextureBitmap> texture;
    float textureDepthPct = 0.0f;
    float textureMinDepthPct = 0.0f;
    int textureDepthControl = 0; // Photoshop dynamics control (1 = Fade, 2 = Pen Pressure)
    float textureDepthJitterPct = 0.0f;
    int textureFadeSteps = 25;
    int textureBlendMode = static_cast<int>(BrushTextureBlend::Normal);
    float textureBrightness = 0.0f; // authored slider (-150..150)
    float textureContrast = 0.0f;   // authored slider (-50..100)
    bool textureInvert = false;
    bool textureEachTip = false; // TxtC

    // Linear RGB color (darker CSP-matched graphite #141519)
    float colorR = srgbToLinear(0.08f);
    float colorG = srgbToLinear(0.085f);
    float colorB = srgbToLinear(0.10f);
};

struct StrokeSample {
    float x = 0.0f;
    float y = 0.0f;
    float pressure = 1.0f; // 0..1
    float tiltX = 0.0f;    // -1..1
    float tiltY = 0.0f;    // -1..1
};

struct ClipRect {
    bool enabled = false;
    int32_t x = 0;
    int32_t y = 0;
    int32_t w = 0;
    int32_t h = 0;

    bool contains(int32_t px, int32_t py) const noexcept {
        if (!enabled) return true;
        return px >= x && py >= y && px < (x + w) && py < (y + h);
    }
};

class BrushEngine {
public:
    using TileTouchCallback = std::function<void(const TileKey&)>;

    void beginStroke(const StrokeSample& s) {
        active_ = true;
        smoothX_ = s.x;
        smoothY_ = s.y;
        dabIndex_ = 0;
        lastSampleX_ = s.x;
        lastSampleY_ = s.y;
        lastPressure_ = std::clamp(s.pressure, 0.0f, 1.0f);
        carryDist_ = 0.0f;
        uint32_t hx = static_cast<uint32_t>(static_cast<int32_t>(std::floor(s.x)));
        uint32_t hy = static_cast<uint32_t>(static_cast<int32_t>(std::floor(s.y)));
        rngState_ = 0x9E3779B9u ^ (hx * 2654435761u) ^ ((hy * 2246822519u) << 1);
        if (rngState_ == 0) rngState_ = 1u;
    }

    void endStroke() {
        active_ = false;
    }

    static float evalPressureCurve(const std::array<std::array<float, 2>, 5>& points,
                                   float p) noexcept {
        const float x = std::clamp(p, 0.0f, 1.0f);
        for (size_t i = 1; i < points.size(); ++i) {
            const float x1 = points[i][0];
            if (x <= x1) {
                const float x0 = points[i - 1][0];
                const float y0 = points[i - 1][1];
                const float y1 = points[i][1];
                const float span = x1 - x0;
                const float t = span > 1e-6f ? (x - x0) / span : 0.0f;
                return std::clamp(y0 + (y1 - y0) * t, 0.0f, 1.0f);
            }
        }
        return std::clamp(points.back()[1], 0.0f, 1.0f);
    }

    static float curvedPressure(const BrushSettings& b, float clampedPressure) noexcept {
        if (b.pressureCurveActive) return evalPressureCurve(b.pressureCurve, clampedPressure);
        return std::pow(clampedPressure, std::clamp(b.pressureGamma, 0.35f, 3.0f));
    }

    static float effectiveBrushSize(const BrushSettings& b, float clampedPressure) noexcept {
        if (!b.pressureSize) return b.size;
        float pCurved = curvedPressure(b, clampedPressure);
        if (isGraphiteTip(b.tip)) {
            return b.size * (0.28f + 0.72f * std::pow(pCurved, 0.85f));
        }
        const float lo = std::clamp(b.pressureSizeMin, 0.01f, 1.0f);
        const float hi = std::clamp(b.pressureSizeMax, lo, 1.0f);
        return b.size * (lo + (hi - lo) * std::pow(pCurved, 0.85f));
    }

    // Stamp a single dab at (cx, cy) onto grid
    void stampDab(SparseTileGrid& grid,
                  const BrushSettings& b,
                  float cx, float cy,
                  float pressure,
                  float tiltX, float tiltY,
                  bool alphaLock,
                  const ClipRect& clip,
                  const TileTouchCallback& onTileTouch = nullptr) {
        float clampedPressure = std::clamp(pressure, 0.0f, 1.0f);
        float pCurved = curvedPressure(b, clampedPressure);
        float tiltMag = std::clamp(std::sqrt(tiltX * tiltX + tiltY * tiltY), 0.0f, 1.0f);
        float effSize = effectiveBrushSize(b, clampedPressure);
        if (isGraphiteTip(b.tip) && tiltMag > 0.15f) {
            effSize *= (1.0f + 1.4f * (tiltMag - 0.15f) / 0.85f);
        }
        if (b.sizeJitter > 0.0001f) {
            effSize *= std::max(0.25f, 1.0f + (nextRand01() * 2.0f - 1.0f) * b.sizeJitter);
        }
        const BrushTipBitmap* dabTip = nullptr;
        std::shared_ptr<const BrushTipBitmap> dabTipHolder;
        if (b.customTips.size() > 1) {
            size_t idx = static_cast<size_t>(nextRand01() * static_cast<float>(b.customTips.size()));
            if (idx >= b.customTips.size()) idx = b.customTips.size() - 1;
            dabTipHolder = b.customTips[idx];
            dabTip = dabTipHolder.get();
        } else if (!b.customTips.empty()) {
            dabTipHolder = b.customTips[0];
            dabTip = dabTipHolder.get();
        }
        if ((!dabTip || !dabTip->valid()) && b.customTip && b.customTip->valid()) {
            dabTipHolder = b.customTip;
            dabTip = dabTipHolder.get();
        }
        const bool hasCustomTip = dabTip != nullptr && dabTip->valid();
        float radius = std::max(0.5f, effSize * 0.5f);
        float effAlpha = 0.0f;
        if (isGraphiteTip(b.tip)) {
            float pDark = b.pressureOpacity ? (0.16f + 0.84f * std::pow(pCurved, 0.95f)) : 0.92f;
            float targetPerceptual = std::clamp(b.opacity * b.flow * pDark, 0.0f, 0.97f);
            float targetLinear = 1.0f - std::pow(1.0f - targetPerceptual, 2.2f);
            float effStep = std::max(0.75f, effSize * std::clamp(b.spacing, 0.04f, 1.5f));
            float overlapCount = std::max(1.0f, (effSize * 0.75f) / effStep);
            effAlpha = 1.0f - std::pow(1.0f - std::clamp(targetLinear, 0.0f, 0.995f), 1.0f / overlapCount);
        } else {
            const float pAlpha = b.pressureOpacity
                ? (std::clamp(b.pressureOpacityMin, 0.0f, 1.0f) +
                   (std::clamp(b.pressureOpacityMax, b.pressureOpacityMin, 1.0f) -
                    std::clamp(b.pressureOpacityMin, 0.0f, 1.0f)) * pCurved)
                : 1.0f;
            const float target = std::clamp(b.opacity * b.flow * pAlpha, 0.0f, 0.995f);
            if (b.blendByDarken) {
                // CSP "Blend brush tips with Darken": overlapping dabs keep the strongest
                // tip alpha instead of multiplying, so a soft tip stays soft.
                const float effStep = std::max(0.75f, effSize * std::clamp(b.spacing, 0.04f, 1.5f));
                const float overlapCount = std::max(1.0f, (effSize * 0.75f) / effStep);
                effAlpha = 1.0f - std::pow(1.0f - target, 1.0f / overlapCount);
            } else {
                effAlpha = target;
            }
        }
        if (effAlpha <= 0.0005f) return;

        // Apply optional scatter
        if (b.scatter > 0.001f) {
            float rx = (nextRand01() * 2.0f - 1.0f) * radius * b.scatter;
            float ry = (nextRand01() * 2.0f - 1.0f) * radius * b.scatter;
            cx += rx;
            cy += ry;
        }

        float angleRad = b.angleDeg * 3.14159265f / 180.0f;
        if ((b.tiltAngle || isGraphiteTip(b.tip)) &&
            (std::abs(tiltX) > 0.01f || std::abs(tiltY) > 0.01f)) {
            angleRad = std::atan2(tiltY, tiltX);
        } else if (b.tip == BrushTipKind::GraphitePencil || b.tip == BrushTipKind::Graphite6B) {
            // Organic nib rotation jitter so the rocky silhouette never repeats uniformly
            angleRad += nextRand01() * 6.2831853f;
        }
        if (b.randomRotation > 0.0001f) {
            // CSP "rotation: random" brushes rotate every dab so patterns never line up
            angleRad += nextRand01() * 6.2831853f * b.randomRotation;
        }
        float cosA = std::cos(-angleRad);
        float sinA = std::sin(-angleRad);
        float roundness = std::clamp(b.roundness, 0.1f, 1.0f);
        if (b.tip == BrushTipKind::FlatCalligraphy) {
            roundness = std::min(roundness, 0.35f);
        } else if (b.tip == BrushTipKind::Graphite6B) {
            roundness = std::min(roundness, std::max(0.28f, 0.68f - 0.28f * tiltMag));
        } else if (b.tip == BrushTipKind::GraphitePencil) {
            roundness = std::min(roundness, std::max(0.32f, 0.78f - 0.25f * tiltMag));
        } else if (b.tip == BrushTipKind::GraphiteMech) {
            roundness = std::min(roundness, std::max(0.50f, 0.92f - 0.20f * tiltMag));
        }

        const bool graphite = isGraphiteTip(b.tip);
        const float maxDist = hasCustomTip ? 1.0f : (graphite ? 1.40f : 1.00f);
        // Custom tips stamp their full rectangle (CSP pattern behavior), so the loop
        // bounds must cover the rotated rectangle corners, not just the inscribed circle.
        const float boundR = hasCustomTip
            ? radius * std::sqrt(1.0f + roundness * roundness)
            : radius * maxDist;

        // Photoshop texture depth per dab (measured semantics): effective depth =
        // Depth% * scalar, where scalar lerps MinimumDepth% -> 1 by the depth control
        // (Pen Pressure curve, or Fade step growth from MinimumDepth to Depth), reduced
        // by Depth Jitter and floored at MinimumDepth%. Without Texture Each Tip: static.
        const bool hasTexture = b.texture && b.texture->valid();
        float texDepth01 = 0.0f;
        if (hasTexture) {
            float depthFrac = std::clamp(b.textureDepthPct / 100.0f, 0.0f, 1.0f);
            if (b.textureEachTip &&
                (b.textureDepthControl == 1 || b.textureDepthControl == 2 ||
                 b.textureDepthJitterPct > 0.0f)) {
                const float min01 = std::clamp(b.textureMinDepthPct / 100.0f, 0.0f, 1.0f);
                float cv = 1.0f; // Off
                if (b.textureDepthControl == 2) {
                    cv = pCurved;
                } else if (b.textureDepthControl == 1) { // Fade: grows min -> depth over steps
                    const float steps = static_cast<float>(std::max(b.textureFadeSteps, 1));
                    cv = std::clamp(static_cast<float>(dabIndex_) / steps, 0.0f, 1.0f);
                }
                float scalar = min01 + (1.0f - min01) * cv;
                if (b.textureDepthJitterPct > 0.0f) {
                    const float jit = std::clamp(b.textureDepthJitterPct / 100.0f, 0.0f, 1.0f);
                    scalar = std::max(min01, scalar * (1.0f - jit * nextRand01()));
                }
                depthFrac *= scalar;
            }
            texDepth01 = std::clamp(depthFrac, 0.0f, 1.0f);
            ++dabIndex_;
        }
        const bool texLegacyTip = hasCustomTip || b.tip == BrushTipKind::HardRound ||
                                  b.hardness >= 1.0f;

        // Downscale filtering for custom tips: when one canvas pixel covers many tip
        // pixels (small brush sizes), point sampling aliases the tip grain into broken
        // strands. Area-average instead via a cached summed-area table. Photoshop
        // resamples the stamp bitmap the same way, so small sizes stay continuous.
        const TipIntegralEntry* tipIntegral = nullptr;
        float tipFootHalfX = 0.0f, tipFootHalfY = 0.0f;
        if (hasCustomTip) {
            const float footX = static_cast<float>(dabTip->width) / std::max(effSize, 0.001f);
            const float footY = static_cast<float>(dabTip->height) /
                                std::max(effSize * roundness, 0.001f);
            if (footX > 1.0f || footY > 1.0f) {
                tipIntegral = integralFor(dabTipHolder);
                tipFootHalfX = footX * 0.5f;
                tipFootHalfY = footY * 0.5f;
            }
        }

        int32_t minX = static_cast<int32_t>(std::floor(cx - boundR - 1.0f));
        int32_t maxX = static_cast<int32_t>(std::ceil(cx + boundR + 1.0f));
        int32_t minY = static_cast<int32_t>(std::floor(cy - boundR - 1.0f));
        int32_t maxY = static_cast<int32_t>(std::ceil(cy + boundR + 1.0f));

        if (clip.enabled) {
            minX = std::max(minX, clip.x);
            minY = std::max(minY, clip.y);
            maxX = std::min(maxX, clip.x + clip.w - 1);
            maxY = std::min(maxY, clip.y + clip.h - 1);
            if (minX > maxX || minY > maxY) return;
        }

        int32_t minTx = floorDivTile(minX);
        int32_t maxTx = floorDivTile(maxX);
        int32_t minTy = floorDivTile(minY);
        int32_t maxTy = floorDivTile(maxY);

        float invR = 1.0f / radius;
        float hardness = std::clamp(b.hardness, 0.0f, 0.99f);

        for (int32_t ty = minTy; ty <= maxTy; ++ty) {
            for (int32_t tx = minTx; tx <= maxTx; ++tx) {
                TileKey tk{tx, ty};
                if (onTileTouch) onTileTouch(tk);
                Tile& tile = grid.getOrCreateTile(tk);

                int32_t tileX0 = tx * kTileSize;
                int32_t tileY0 = ty * kTileSize;
                int32_t xStart = std::max(minX, tileX0);
                int32_t xEnd   = std::min(maxX, tileX0 + kTileSize - 1);
                int32_t yStart = std::max(minY, tileY0);
                int32_t yEnd   = std::min(maxY, tileY0 + kTileSize - 1);

                bool modified = false;
                for (int32_t py = yStart; py <= yEnd; ++py) {
                    int32_t ly = py - tileY0;
                    RGBA16F* row = &tile.pixels[static_cast<size_t>(ly * kTileSize)];
                    float dy = (static_cast<float>(py) + 0.5f) - cy;
                    for (int32_t px = xStart; px <= xEnd; ++px) {
                        float dx = (static_cast<float>(px) + 0.5f) - cx;
                        float rx = (dx * cosA - dy * sinA) * invR;
                        float ry = ((dx * sinA + dy * cosA) / roundness) * invR;
                        float dist = std::sqrt(rx * rx + ry * ry);
                        if (hasCustomTip) {
                            // Rectangular tip image: clip to the square in tip space, not
                            // the inscribed circle (which would cut off the corners/edges).
                            if (rx < -1.0f || rx > 1.0f || ry < -1.0f || ry > 1.0f) continue;
                        } else if (dist >= maxDist) continue;

                        float mask;
                        if (hasCustomTip) {
                            const float u = std::clamp(rx * 0.5f + 0.5f, 0.0f, 1.0f);
                            const float v = std::clamp(ry * 0.5f + 0.5f, 0.0f, 1.0f);
                            const auto& tip = *dabTip;
                            const float fx = u * static_cast<float>(tip.width - 1);
                            const float fy = v * static_cast<float>(tip.height - 1);
                            if (tipIntegral) {
                                mask = sampleTipBox(*tipIntegral, fx, fy, tipFootHalfX, tipFootHalfY);
                            } else {
                                const int32_t x0 = static_cast<int32_t>(std::floor(fx));
                                const int32_t y0 = static_cast<int32_t>(std::floor(fy));
                                const int32_t x1 = std::min(tip.width - 1, x0 + 1);
                                const int32_t y1 = std::min(tip.height - 1, y0 + 1);
                                const float tx = fx - static_cast<float>(x0);
                                const float ty = fy - static_cast<float>(y0);
                                const float a00 = tip.alpha[static_cast<size_t>(y0) * tip.width + x0];
                                const float a10 = tip.alpha[static_cast<size_t>(y0) * tip.width + x1];
                                const float a01 = tip.alpha[static_cast<size_t>(y1) * tip.width + x0];
                                const float a11 = tip.alpha[static_cast<size_t>(y1) * tip.width + x1];
                                mask = ((a00 * (1.0f - tx) + a10 * tx) * (1.0f - ty) +
                                        (a01 * (1.0f - tx) + a11 * tx) * ty) / 255.0f;
                            }
                        } else {
                            mask = evalTipMask(b.tip, rx, ry, dist, hardness, pCurved, px, py);
                        }
                        float sa = mask * effAlpha;
                        if (sa <= 0.0005f) continue;
                        if (hasTexture) {
                            // Photoshop blends the pattern with the dab mask first, then
                            // applies opacity/flow. The pattern is canvas-anchored in both
                            // Texture-Each-Tip and per-stroke modes, so overlapping dabs
                            // sample the same texel and grain holes survive buildup.
                            const float tex = textureValue(b, static_cast<float>(px) + 0.5f,
                                                           static_cast<float>(py) + 0.5f);
                            const float texturedMask =
                                textureCombine(b.textureBlendMode, mask, tex, texDepth01, texLegacyTip);
                            sa = texturedMask * effAlpha;
                            if (sa <= 0.0005f) continue;
                        }

                        int32_t lx = px - tileX0;
                        float dr, dg, db, da;
                        row[lx].toLinear(dr, dg, db, da);

                        if (b.eraser) {
                            if (alphaLock) continue; // Alpha lock prevents erasing alpha
                            float newA = da * (1.0f - sa);
                            row[lx] = RGBA16F::fromLinear(dr, dg, db, newA);
                        } else if (alphaLock) {
                            if (da <= 0.0001f) continue;
                            float outR = b.colorR * sa + dr * (1.0f - sa);
                            float outG = b.colorG * sa + dg * (1.0f - sa);
                            float outB = b.colorB * sa + db * (1.0f - sa);
                            row[lx] = RGBA16F::fromLinear(outR, outG, outB, da);
                        } else {
                            // Porter-Duff SrcOver in linear space
                            float outA = sa + da * (1.0f - sa);
                            if (outA > 0.0001f) {
                                float outR = (b.colorR * sa + dr * da * (1.0f - sa)) / outA;
                                float outG = (b.colorG * sa + dg * da * (1.0f - sa)) / outA;
                                float outB = (b.colorB * sa + db * da * (1.0f - sa)) / outA;
                                row[lx] = RGBA16F::fromLinear(outR, outG, outB, outA);
                            }
                        }
                        modified = true;
                    }
                }
                if (modified) {
                    tile.dirtyGPU = true;
                    tile.version++;
                }
            }
        }
    }

    // Continue stroke with stabilizer and spacing interpolation
    void strokeTo(SparseTileGrid& grid,
                  const BrushSettings& b,
                  const StrokeSample& s,
                  bool alphaLock,
                  const ClipRect& clip,
                  const TileTouchCallback& onTileTouch = nullptr) {
        if (!active_) {
            beginStroke(s);
            stampDab(grid, b, s.x, s.y, s.pressure, s.tiltX, s.tiltY, alphaLock, clip, onTileTouch);
            return;
        }
        float alphaSmooth = 1.0f - std::clamp(b.stabilizer, 0.0f, 0.92f);
        smoothX_ += (s.x - smoothX_) * alphaSmooth;
        smoothY_ += (s.y - smoothY_) * alphaSmooth;

        float dx = smoothX_ - lastSampleX_;
        float dy = smoothY_ - lastSampleY_;
        float dist = std::sqrt(dx * dx + dy * dy);
        float clampedP = std::clamp(s.pressure, 0.0f, 1.0f);
        float effSize = effectiveBrushSize(b, clampedP);
        float step = std::max(0.75f, effSize * std::clamp(b.spacing, 0.04f, 1.5f));

        if (dist + carryDist_ < step) {
            carryDist_ += dist;
            lastSampleX_ = smoothX_;
            lastSampleY_ = smoothY_;
            lastPressure_ = clampedP;
            return;
        }

        float invDist = (dist > 0.0001f) ? (1.0f / dist) : 0.0f;
        float dirX = dx * invDist;
        float dirY = dy * invDist;
        float d = step - carryDist_;
        while (d <= dist) {
            float px = lastSampleX_ + dirX * d;
            float py = lastSampleY_ + dirY * d;
            float t = (dist > 0.0001f) ? std::clamp(d / dist, 0.0f, 1.0f) : 1.0f;
            float ip = lastPressure_ + (clampedP - lastPressure_) * t;
            stampDab(grid, b, px, py, ip, s.tiltX, s.tiltY, alphaLock, clip, onTileTouch);
            d += step;
        }
        float consumed = d - step;
        carryDist_ = dist - consumed;
        lastSampleX_ = smoothX_;
        lastSampleY_ = smoothY_;
        lastPressure_ = clampedP;
    }

private:
    // Summed-area table over a tip's alpha, cached per tip bitmap for area-averaged
    // downscale sampling. The holder keeps the bitmap alive while cached so its address
    // cannot be reused by a different tip.
    struct TipIntegralEntry {
        std::shared_ptr<const BrushTipBitmap> holder;
        int32_t width = 0;
        int32_t height = 0;
        std::vector<uint32_t> sat; // (width+1) x (height+1)
    };
    std::unordered_map<const BrushTipBitmap*, TipIntegralEntry> tipIntegralCache_;

    const TipIntegralEntry* integralFor(const std::shared_ptr<const BrushTipBitmap>& holder) {
        if (!holder || !holder->valid()) return nullptr;
        const BrushTipBitmap* key = holder.get();
        auto it = tipIntegralCache_.find(key);
        if (it != tipIntegralCache_.end() && it->second.width == holder->width &&
            it->second.height == holder->height) {
            return &it->second;
        }
        const int64_t pixels = static_cast<int64_t>(holder->width) * holder->height;
        if (pixels <= 0 || pixels > 9000000) return nullptr; // huge tips: fall back to bilinear
        TipIntegralEntry entry;
        entry.holder = holder;
        entry.width = holder->width;
        entry.height = holder->height;
        const int32_t w = holder->width;
        const int32_t h = holder->height;
        entry.sat.assign(static_cast<size_t>(w + 1) * static_cast<size_t>(h + 1), 0);
        for (int32_t y = 0; y < h; ++y) {
            uint32_t rowSum = 0;
            const uint8_t* srcRow = &holder->alpha[static_cast<size_t>(y) * w];
            uint32_t* dstRow = &entry.sat[static_cast<size_t>(y + 1) * (w + 1)];
            const uint32_t* upRow = &entry.sat[static_cast<size_t>(y) * (w + 1)];
            for (int32_t x = 0; x < w; ++x) {
                rowSum += srcRow[x];
                dstRow[x + 1] = upRow[x + 1] + rowSum;
            }
        }
        auto [inserted, ok] = tipIntegralCache_.try_emplace(key, std::move(entry));
        (void)ok;
        return &inserted->second;
    }

    // Photoshop texture modes applied to the dab alpha mask, measured against Photoshop
    // with single dabs over a grey ramp (PhotoCraft engine, render.rs texture_combine):
    //   Subtract: v - d*t        (white pattern removes the most paint)
    //   Height: paint reaches 12 * round255(depth) * v into the pattern height field;
    //           alpha = reach - t (low depth paints only dark valleys)
    //   LinearHeight: reach*(1-t) below the top, reach-t above it
    // Other modes fall back to maskCombine (depth lerps untextured -> full formula).
    // legacyTip (hard/sampled/aliased tips) keeps the plain ColorDodge/HardMix forms.
    static float textureMaskCombine(int blendMode, float v, float t, float d) noexcept {
        auto lerpTo = [](float a, float b, float f) { return a + (b - a) * f; };
        float r = v;
        switch (blendMode) {
            case static_cast<int>(BrushTextureBlend::Multiply):
                r = v * (1.0f - d + d * t);
                break;
            case static_cast<int>(BrushTextureBlend::Subtract):
                r = std::max(v - d * (1.0f - t), 0.0f);
                break;
            case static_cast<int>(BrushTextureBlend::Darken):
                r = std::min(v, 1.0f - d + d * t);
                break;
            case static_cast<int>(BrushTextureBlend::Overlay): {
                const float o = v < 0.5f ? 2.0f * v * t : 1.0f - 2.0f * (1.0f - v) * (1.0f - t);
                r = lerpTo(v, o, d);
                break;
            }
            case static_cast<int>(BrushTextureBlend::ColorDodge):
                r = lerpTo(v, std::min(v / std::max(1.0f - t, 1e-3f), 1.0f), d);
                break;
            case static_cast<int>(BrushTextureBlend::ColorBurn):
                r = lerpTo(v, 1.0f - std::min((1.0f - v) / std::max(t, 1e-3f), 1.0f), d);
                break;
            case static_cast<int>(BrushTextureBlend::LinearBurn):
                r = lerpTo(v, std::max(v + t - 1.0f, 0.0f), d);
                break;
            case static_cast<int>(BrushTextureBlend::HardMix):
                r = lerpTo(v, (v + t > 1.0f ? 1.0f : 0.0f), d);
                break;
            case static_cast<int>(BrushTextureBlend::Screen):
                r = lerpTo(v, 1.0f - (1.0f - v) * (1.0f - t), d);
                break;
            case static_cast<int>(BrushTextureBlend::Lighten):
                r = lerpTo(v, std::max(v, t), d);
                break;
            case static_cast<int>(BrushTextureBlend::LinearDodge):
                r = lerpTo(v, std::min(v + t, 1.0f), d);
                break;
            case static_cast<int>(BrushTextureBlend::SoftLight): {
                const float o = t <= 0.5f ? v - (1.0f - 2.0f * t) * v * (1.0f - v)
                                          : v + (2.0f * t - 1.0f) * (std::sqrt(std::max(v, 0.0f)) - v);
                r = lerpTo(v, o, d);
                break;
            }
            case static_cast<int>(BrushTextureBlend::HardLight): {
                const float o = t < 0.5f ? 2.0f * v * t : 1.0f - 2.0f * (1.0f - v) * (1.0f - t);
                r = lerpTo(v, o, d);
                break;
            }
            default: // Normal / Dissolve: multiply-like ramp toward white
                r = v * (1.0f - d + d * t);
                break;
        }
        return std::clamp(r, 0.0f, 1.0f);
    }

    static float textureCombine(int blendMode, float v, float t, float d, bool legacyTip) noexcept {
        if (v <= 0.0f) return 0.0f;
        float r = v;
        switch (blendMode) {
            case static_cast<int>(BrushTextureBlend::Subtract):
                r = v - d * t;
                break;
            case static_cast<int>(BrushTextureBlend::ColorDodge): {
                const float tex = legacyTip ? t : t * (1.0f - (1.0f - v) / 32.0f);
                r = v / std::max(1.0f - d * tex, 1e-3f);
                break;
            }
            case static_cast<int>(BrushTextureBlend::ColorBurn):
                r = 1.0f - (1.0f - v) / std::max(1.0f - d + d * t, 1e-3f);
                break;
            case static_cast<int>(BrushTextureBlend::Height): {
                // Photoshop steps depth in 1/255ths here.
                const float reach = 12.0f * (std::round(d * 255.0f) / 255.0f) * v;
                r = reach - t;
                break;
            }
            case static_cast<int>(BrushTextureBlend::LinearHeight): {
                const float reach = 12.0f * (std::round(d * 255.0f) / 255.0f) * v;
                r = reach < 1.0f ? reach * (1.0f - t) : reach - t;
                break;
            }
            case static_cast<int>(BrushTextureBlend::HardMix): {
                constexpr float kNearBlack = 1.0f / 255.0f;
                constexpr float kDarkest = 64.0f / 255.0f;
                if (legacyTip || v >= 1.0f || t <= kNearBlack) {
                    r = textureMaskCombine(blendMode, v, t, d);
                } else {
                    float mixed;
                    if (t < kDarkest) {
                        const float width = (t - kNearBlack) / (kDarkest - kNearBlack);
                        const float threshold = 1.0f - t;
                        mixed = width > 0.0f ? threshold + 4.0f * (v - threshold) / width : v;
                    } else {
                        mixed = 4.0f * v - 3.0f * (1.0f - t);
                    }
                    mixed = std::clamp(mixed, 0.0f, 1.0f);
                    r = v + (mixed - v) * d;
                }
                break;
            }
            default:
                r = textureMaskCombine(blendMode, v, t, d);
                break;
        }
        return std::isfinite(r) ? std::clamp(r, 0.0f, 1.0f) : 0.0f;
    }

    // Bilinear pattern sample (wrapping tile, canvas-anchored) -> brightness/contrast-
    // adjusted luminance in 0..1. The level curve follows Photoshop's texture panel
    // (PhotoCraft Texture::level): brightness slider -150..150 (offset /255), contrast
    // -50..100 mapped to -1..1 with a reciprocal curve above neutral.
    static float textureValue(const BrushSettings& b, float sampleX, float sampleY) {
        const BrushTextureBitmap& tex = *b.texture;
        auto wrapCoord = [](float v, float period) {
            float u = std::fmod(v, period);
            return u < 0.0f ? u + period : u;
        };
        const float u = wrapCoord(sampleX, tex.tileW);
        const float v = wrapCoord(sampleY, tex.tileH);
        const float fx = u / tex.tileW * static_cast<float>(tex.width) - 0.5f;
        const float fy = v / tex.tileH * static_cast<float>(tex.height) - 0.5f;
        const int32_t x0 = static_cast<int32_t>(std::floor(fx));
        const int32_t y0 = static_cast<int32_t>(std::floor(fy));
        const float tx = fx - static_cast<float>(x0);
        const float ty = fy - static_cast<float>(y0);
        auto texel = [&](int32_t x, int32_t y, int32_t c) {
            const int32_t wx = ((x % tex.width) + tex.width) % tex.width;
            const int32_t wy = ((y % tex.height) + tex.height) % tex.height;
            return static_cast<float>(tex.rgb[(static_cast<size_t>(wy) * tex.width + wx) * 3 + c]);
        };
        constexpr float kWeights[3] = {0.299f, 0.587f, 0.114f};
        float lum = 0.0f;
        for (int32_t c = 0; c < 3; ++c) {
            const float v00 = texel(x0, y0, c), v10 = texel(x0 + 1, y0, c);
            const float v01 = texel(x0, y0 + 1, c), v11 = texel(x0 + 1, y0 + 1, c);
            const float ch = ((v00 * (1.0f - tx) + v10 * tx) * (1.0f - ty) +
                              (v01 * (1.0f - tx) + v11 * tx) * ty) / 255.0f;
            lum += kWeights[c] * ch;
        }
        const float br = std::clamp(b.textureBrightness, -150.0f, 150.0f) / 255.0f;
        const float ct = b.textureContrast >= 0.0f
            ? std::clamp(b.textureContrast / 100.0f, -1.0f, 1.0f)
            : std::clamp(b.textureContrast / 50.0f, -1.0f, 1.0f);
        float x = ct >= 0.0f ? (lum + br - 0.5f) / std::max(1.0f - ct, 1e-4f) + 0.5f
                             : (lum - 0.5f) * (1.0f + ct * 0.5f) + 0.5f + br;
        x = std::isfinite(x) ? std::clamp(x, 0.0f, 1.0f) : 0.5f;
        return b.textureInvert ? 1.0f - x : x;
    }

    static float sampleTipBox(const TipIntegralEntry& e, float fx, float fy,
                              float halfW, float halfH) {
        const int32_t x0 = std::clamp(static_cast<int32_t>(std::floor(fx - halfW)), 0, e.width);
        const int32_t x1 = std::clamp(static_cast<int32_t>(std::ceil(fx + halfW)), 0, e.width);
        const int32_t y0 = std::clamp(static_cast<int32_t>(std::floor(fy - halfH)), 0, e.height);
        const int32_t y1 = std::clamp(static_cast<int32_t>(std::ceil(fy + halfH)), 0, e.height);
        if (x1 <= x0 || y1 <= y0) {
            const int32_t px = std::clamp(static_cast<int32_t>(std::lround(fx)), 0, e.width - 1);
            const int32_t py = std::clamp(static_cast<int32_t>(std::lround(fy)), 0, e.height - 1);
            return e.holder->alpha[static_cast<size_t>(py) * e.width + px] / 255.0f;
        }
        const int32_t stride = e.width + 1;
        const uint32_t sum = e.sat[static_cast<size_t>(y1) * stride + x1] -
                             e.sat[static_cast<size_t>(y0) * stride + x1] -
                             e.sat[static_cast<size_t>(y1) * stride + x0] +
                             e.sat[static_cast<size_t>(y0) * stride + x0];
        const float area = static_cast<float>(x1 - x0) * static_cast<float>(y1 - y0);
        return static_cast<float>(sum) / (area * 255.0f);
    }

    static float hashNoise(int32_t x, int32_t y) noexcept {
        uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u;
        h = (h ^ (h >> 13)) * 1274126177u;
        h ^= (h >> 16);
        return static_cast<float>(h & 0xFFFFu) / 65535.0f;
    }

    static float smoothNoise2D(float x, float y) noexcept {
        int32_t ix = static_cast<int32_t>(std::floor(x));
        int32_t iy = static_cast<int32_t>(std::floor(y));
        float fx = x - static_cast<float>(ix);
        float fy = y - static_cast<float>(iy);
        float u = fx * fx * (3.0f - 2.0f * fx);
        float v = fy * fy * (3.0f - 2.0f * fy);
        float a = hashNoise(ix, iy);
        float b = hashNoise(ix + 1, iy);
        float c = hashNoise(ix, iy + 1);
        float d = hashNoise(ix + 1, iy + 1);
        return (a * (1.0f - u) + b * u) * (1.0f - v) + (c * (1.0f - u) + d * u) * v;
    }

    // World-space cold-press paper tooth (coarse valleys + medium weave + micro-grain)
    static float paperTooth(int32_t px, int32_t py) noexcept {
        float fx = static_cast<float>(px);
        float fy = static_cast<float>(py);
        float coarse = smoothNoise2D(fx * 0.20f, fy * 0.20f); // ~5px cold-press tooth
        float medium = smoothNoise2D(fx * 0.45f + 17.3f, fy * 0.45f - 9.1f); // ~2.2px weave
        float micro  = hashNoise(px, py); // 1px fiber speckle
        return 0.50f * coarse + 0.32f * medium + 0.18f * micro;
    }

    static float evalTipMask(BrushTipKind tip, float rx, float ry, float dist, float hardness, float pressure, int32_t px, int32_t py) noexcept {
        float base = 1.0f;
        if (dist > hardness && dist < 1.0f) {
            float t = (dist - hardness) / (1.0f - hardness);
            base = 1.0f - (t * t * (3.0f - 2.0f * t));
        } else if (dist >= 1.0f) {
            base = 0.0f;
        }
        switch (tip) {
            case BrushTipKind::HardRound:
                return (dist < 0.92f) ? 1.0f : (1.0f - (dist - 0.92f) / 0.08f);
            case BrushTipKind::Charcoal: {
                float grain = 0.55f + 0.45f * hashNoise(px / 2, py / 2);
                float fine = 0.7f + 0.3f * hashNoise(px, py);
                return std::clamp(base * grain * fine * 1.15f, 0.0f, 1.0f);
            }
            case BrushTipKind::SpeckleGrain: {
                float n = hashNoise(px, py);
                return (n > (0.35f + dist * 0.55f)) ? base : 0.0f;
            }
            case BrushTipKind::GraphitePencil: {
                // HB Sketch (CSP-matched): irregular rocky organic nib + crisp 1px/2px speckled grit
                float theta = std::atan2(ry, rx);
                float lobe = 1.0f + 0.16f * std::sin(theta * 3.0f + 0.7f)
                                  + 0.11f * std::cos(theta * 5.0f - 1.3f)
                                  + 0.08f * std::sin(theta * 7.0f + 2.1f);
                float dEff = dist / lobe;
                if (dEff >= 1.0f) return 0.0f;

                float coreStart = hardness * 0.62f;
                float radial = (dEff <= coreStart) ? 1.0f : 1.0f - [&]() noexcept {
                    float t = std::clamp((dEff - coreStart) / (1.0f - coreStart), 0.0f, 1.0f);
                    return t * t * (3.0f - 2.0f * t);
                }();

                float fx = static_cast<float>(px);
                float fy = static_cast<float>(py);
                float micro = hashNoise(px, py);
                float fine = smoothNoise2D(fx * 0.62f + 3.1f, fy * 0.62f - 5.7f);
                float paper = smoothNoise2D(fx * 0.28f - 9.4f, fy * 0.28f + 4.2f);
                float grit = 0.52f * micro + 0.28f * fine + 0.20f * paper;

                float pBoost = std::pow(std::clamp(pressure, 0.02f, 1.0f), 0.75f);
                float threshold = 0.48f - 0.34f * pBoost + dEff * 0.30f;
                float toothCover = std::clamp((grit - threshold) * 3.8f + 0.32f + 0.46f * pBoost, 0.0f, 1.0f);
                if (dEff > 0.48f) {
                    float rimSpeckle = hashNoise(px * 3 + 7, py * 3 - 11);
                    toothCover *= std::clamp(0.35f + 0.65f * rimSpeckle, 0.0f, 1.0f);
                }
                return std::clamp(radial * toothCover, 0.0f, 1.0f);
            }
            case BrushTipKind::Graphite6B: {
                // 6B Soft: broad chiseled/crumbly nib + coarse cold-press paper valleys & soft ridge clumps
                float theta = std::atan2(ry, rx);
                float lobe = 1.0f + 0.18f * std::cos(theta * 2.0f + 0.4f)
                                  + 0.12f * std::sin(theta * 4.0f - 0.9f)
                                  + 0.09f * std::cos(theta * 6.0f + 1.5f);
                float dEff = dist / lobe;
                if (dEff >= 1.0f) return 0.0f;

                float coreStart = hardness * 0.50f;
                float radial = (dEff <= coreStart) ? 1.0f : 1.0f - [&]() noexcept {
                    float t = std::clamp((dEff - coreStart) / (1.0f - coreStart), 0.0f, 1.0f);
                    return t * t * (3.0f - 2.0f * t);
                }();

                float fx = static_cast<float>(px);
                float fy = static_cast<float>(py);
                float coarse = smoothNoise2D(fx * 0.16f + 11.7f, fy * 0.16f - 3.3f);
                float mid = smoothNoise2D(fx * 0.36f + 17.3f, fy * 0.36f - 9.1f);
                float crumb = hashNoise(px, py);
                float tooth = 0.48f * coarse + 0.28f * mid + 0.24f * crumb;

                float pBoost = std::pow(std::clamp(pressure, 0.02f, 1.0f), 0.70f);
                float threshold = 0.50f - 0.32f * pBoost + dEff * 0.30f;
                float toothCover = std::clamp((tooth - threshold) * 3.0f + 0.24f + 0.52f * pBoost, 0.0f, 1.0f);
                if (dEff > 0.52f) {
                    float rimCrumb = hashNoise(px / 2 * 5 - 3, py / 2 * 5 + 13);
                    toothCover *= std::clamp(0.40f + 0.60f * rimCrumb, 0.0f, 1.0f);
                }
                return std::clamp(radial * toothCover, 0.0f, 1.0f);
            }
            case BrushTipKind::GraphiteMech: {
                // 0.5 Mech: crisp micro-faceted drafting nib + ultra-fine tight 1px mineral tooth
                float theta = std::atan2(ry, rx);
                float lobe = 1.0f + 0.05f * std::sin(theta * 4.0f + 0.3f)
                                  + 0.04f * std::cos(theta * 7.0f - 0.8f);
                float dEff = dist / lobe;
                if (dEff >= 1.0f) return 0.0f;

                float coreStart = hardness * 0.78f;
                float radial = (dEff <= coreStart) ? 1.0f : 1.0f - [&]() noexcept {
                    float t = std::clamp((dEff - coreStart) / (1.0f - coreStart), 0.0f, 1.0f);
                    return t * t * (3.0f - 2.0f * t);
                }();

                float fx = static_cast<float>(px);
                float fy = static_cast<float>(py);
                float tightMicro = hashNoise(px * 2 + 13, py * 2 - 7);
                float fineTooth = smoothNoise2D(fx * 0.85f - 4.2f, fy * 0.85f + 8.6f);
                float grit = 0.68f * tightMicro + 0.32f * fineTooth;

                float pBoost = std::pow(std::clamp(pressure, 0.02f, 1.0f), 0.80f);
                float toothCover = std::clamp(0.38f + 0.36f * pBoost + (grit - 0.45f) * 1.15f - dEff * 0.18f, 0.0f, 1.0f);
                return std::clamp(radial * toothCover, 0.0f, 1.0f);
            }
            case BrushTipKind::FlatCalligraphy:
            case BrushTipKind::SoftRound:
            default:
                return base;
        }
    }

    float nextRand01() noexcept {
        rngState_ ^= rngState_ << 13;
        rngState_ ^= rngState_ >> 17;
        rngState_ ^= rngState_ << 5;
        return static_cast<float>(rngState_ & 0xFFFFu) / 65535.0f;
    }

    bool active_ = false;
    float smoothX_ = 0.0f;
    float smoothY_ = 0.0f;
    uint32_t dabIndex_ = 0; // dabs stamped in the current stroke (texture Fade steps)
    float lastSampleX_ = 0.0f;
    float lastSampleY_ = 0.0f;
    float lastPressure_ = 1.0f;
    float carryDist_ = 0.0f;
    uint32_t rngState_ = 123456789u;
};

} // namespace canvas
