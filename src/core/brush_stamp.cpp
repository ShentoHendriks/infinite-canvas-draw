// Dab rasterisation: per-dab parameter resolution (resolveDab) split from
// the CPU pixel loop (stampResolvedDab) so the identical parameters can be
// emitted to a DabSink and stamped by the GPU compute path instead. The
// resolution order (counters, RNG draws, texture-fade increments) is
// load-bearing: sink-collected dabs replay bit-identically through
// stampResolvedDab, which the brush_sink suite pins.
#include "core/brush_engine.hpp"
#include <algorithm>
#include <cmath>

namespace canvas {

void BrushEngine::stampDualTip(SparseTileGrid& grid, const BrushSettings& b,
                                 float cx, float cy, float pressure, float tiltX, float tiltY,
                                 bool alphaLock, const ClipRect& clip,
                                 const TileTouchCallback& onTileTouch)
{
    // Dual brush: stamp the second tip at the same centre. Sequential SrcOver
    // is the exact combined-alpha result for Normal mode with a shared ink
    // colour; other authored blend modes are approximated by the sequence.
    if (b.dualTip && b.dualTip->valid()) {
        BrushSettings ds = b;
        ds.dualTip.reset();
        ds.customTip = b.dualTip;
        ds.customTips.clear();
        ds.tip = BrushTipKind::SoftRound;
        if (b.dualSize > 0.0f) ds.size = b.dualSize;
        ds.angleDeg = b.dualAngleDeg;
        ds.roundness = std::clamp(b.dualRoundness, 0.1f, 1.0f);
        ds.texture.reset();
        ds.randomRotation = 0.0f;
        ds.sizeJitter = 0.0f;
        ds.scatter = 0.0f;
        ds.taperInPx = 0.0f;
        ds.taperOutPx = 0.0f;
        ds.taperOutRatio = 1.0f;
        ds.directionRotation = 0.0f;
        ds.initialDirection = false;
        ds.barrelAngle = false;
        ds.tiltAngle = false;
        ds.angleSweep = 0;
        ds.angleFadeSteps = 0;
        ds.patternSequential = false;
        stampDab(grid, ds, cx, cy, pressure, tiltX, tiltY, alphaLock, clip, onTileTouch);
    }
}

bool BrushEngine::resolveDab(const BrushSettings& b, float cx, float cy, float pressure,
                             float tiltX, float tiltY, bool alphaLock, const ClipRect& clip,
                             float barrelRad, bool hasBarrel, float wheel, bool hasWheel,
                             float sizeScale, ResolvedDab& out)
{
    float clampedPressure = std::clamp(pressure, 0.0f, 1.0f);
    float pCurved = curvedPressure(b, clampedPressure);
    float effSize = effectiveDabSize(b, clampedPressure, tiltX, tiltY);
    if (b.sizeJitter > 0.0001f) {
        effSize *= std::max(0.25f, 1.0f + (nextRand01() * 2.0f - 1.0f) * b.sizeJitter);
    }
    if (b.taperInPx > 0.001f) {
        // Stroke-start taper: size ramps taperRatio -> 1 over taperInPx of travel.
        const float t = std::clamp(curDist_ / b.taperInPx, 0.0f, 1.0f);
        const float ratio = std::clamp(b.taperRatio, 0.05f, 1.0f);
        effSize *= ratio + (1.0f - ratio) * t;
    }
    effSize *= std::clamp(sizeScale, 0.05f, 4.0f); // stroke-end taper (queued dabs)
    const uint32_t thisDab = dabCounter_++;
    std::shared_ptr<const BrushTipBitmap> dabTipHolder;
    const BrushTipBitmap* dabTip = nullptr;
    resolveDabTip(b, thisDab, dabTipHolder, dabTip);
    const bool hasCustomTip = dabTip != nullptr && dabTip->valid();
    float radius = std::max(0.5f, effSize * 0.5f);
    float effAlpha = computeEffAlpha(b, pCurved, effSize);
    if (effAlpha <= 0.0005f) return false;

    // Apply optional scatter
    if (b.scatter > 0.001f) {
        float rx = (nextRand01() * 2.0f - 1.0f) * radius * b.scatter;
        float ry = (nextRand01() * 2.0f - 1.0f) * radius * b.scatter;
        cx += rx;
        cy += ry;
    }

    float angleRad = resolveAngleRad(b, tiltX, tiltY, barrelRad, hasBarrel, wheel, hasWheel, pCurved, thisDab);
    float cosA = std::cos(-angleRad);
    float sinA = std::sin(-angleRad);
    float roundness = effectiveRoundness(b, tiltX, tiltY);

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
    // (textureDepthForDab also advances the fade counter when a texture is present;
    // that side effect must stay at this exact point in the dab sequence.)
    const bool hasTexture = b.texture && b.texture->valid();
    const float texDepth01 = textureDepthForDab(b, pCurved);
    const bool texLegacyTip = hasCustomTip || b.tip == BrushTipKind::HardRound ||
                              b.hardness >= 1.0f;

    // Custom tips stamp aspect-preserved: the tip's long side spans the dab
    // diameter and the short side scales proportionally (a 2655x1747 cloud
    // tip must not be squashed into the square dab). tipAspectX/Y map dab
    // tip-space [-1,1] into the tip's [0,1] uv longer-axis-first.
    float tipAspectX = 1.0f, tipAspectY = 1.0f;
    float footX = 0.0f, footY = 0.0f;
    if (hasCustomTip) {
        const float maxDim = static_cast<float>(std::max(dabTip->width, dabTip->height));
        tipAspectX = maxDim / std::max(1, dabTip->width);
        tipAspectY = maxDim / std::max(1, dabTip->height);
        footX = maxDim / std::max(effSize, 0.001f);
        footY = maxDim / std::max(effSize * roundness, 0.001f);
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
        if (minX > maxX || minY > maxY) return false;
    }

    out = ResolvedDab{};
    out.cx = cx;
    out.cy = cy;
    out.radius = radius;
    out.effSize = effSize;
    out.cosA = cosA;
    out.sinA = sinA;
    out.roundness = roundness;
    out.maxDist = maxDist;
    out.boundR = boundR;
    out.hardness = std::clamp(b.hardness, 0.0f, 0.99f);
    out.effAlpha = effAlpha;
    out.pressureCurved = pCurved;
    out.colorR = b.colorR;
    out.colorG = b.colorG;
    out.colorB = b.colorB;
    out.eraser = b.eraser;
    out.alphaLock = alphaLock;
    out.tip = b.tip;
    out.hasCustomTip = hasCustomTip;
    if (hasCustomTip) out.tipHolder = dabTipHolder;
    out.tipAspectX = tipAspectX;
    out.tipAspectY = tipAspectY;
    out.footX = footX;
    out.footY = footY;
    out.hasTexture = hasTexture;
    if (hasTexture) {
        out.texture = b.texture;
        out.texBlendMode = b.textureBlendMode;
        out.texBrightness = b.textureBrightness;
        out.texContrast = b.textureContrast;
        out.texInvert = b.textureInvert;
    }
    out.texDepth01 = texDepth01;
    out.texLegacyTip = texLegacyTip;
    out.clip = clip;
    out.minX = minX;
    out.maxX = maxX;
    out.minY = minY;
    out.maxY = maxY;
    out.minTx = floorDivTile(minX);
    out.maxTx = floorDivTile(maxX);
    out.minTy = floorDivTile(minY);
    out.maxTy = floorDivTile(maxY);
    return true;
}

void BrushEngine::stampResolvedDab(SparseTileGrid& grid, const ResolvedDab& rd,
                                   const TileTouchCallback& onTileTouch)
{
    const bool hasCustomTip = rd.hasCustomTip;
    const BrushTipBitmap* dabTip = hasCustomTip ? rd.tipHolder.get() : nullptr;
    float invR = 1.0f / rd.radius;

    // Downscale filtering for custom tips: when one canvas pixel covers many tip
    // pixels (small brush sizes), point sampling aliases the tip grain into broken
    // strands. Area-average instead via a cached summed-area table. Photoshop
    // resamples the stamp bitmap the same way, so small sizes stay continuous.
    const TipIntegralEntry* tipIntegral = nullptr;
    float tipFootHalfX = 0.0f, tipFootHalfY = 0.0f;
    if (hasCustomTip && (rd.footX > 1.0f || rd.footY > 1.0f)) {
        tipIntegral = integralFor(rd.tipHolder);
        tipFootHalfX = rd.footX * 0.5f;
        tipFootHalfY = rd.footY * 0.5f;
    }

    // Area-integrated dab masks: average S×S subpixel samples per canvas
    // pixel instead of one centre point-sample, so edges carry true
    // coverage (clean anti-aliased falloffs at any brush size/zoom/export
    // scale) rather than staircase aliasing. Small dabs need it most
    // (edge is a large fraction of the dab); huge smooth dabs gain
    // nothing. Custom tips already area-average on MINIFICATION via the
    // summed-area table; on magnification they get S=2 coverage too.
    int32_t ss = 1;
    if (hasCustomTip) {
        ss = tipIntegral ? 1 : 2;
    } else if (rd.effSize <= 20.0f) {
        ss = 4;
    } else if (rd.effSize <= 64.0f) {
        ss = 2;
    }
    float ssOff[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (ss == 2) { ssOff[0] = -0.25f; ssOff[1] = 0.25f; }
    if (ss == 4) { ssOff[0] = -0.375f; ssOff[1] = -0.125f; ssOff[2] = 0.125f; ssOff[3] = 0.375f; }
    const float ssInv = 1.0f / static_cast<float>(ss * ss);

    for (int32_t ty = rd.minTy; ty <= rd.maxTy; ++ty) {
        for (int32_t tx = rd.minTx; tx <= rd.maxTx; ++tx) {
            TileKey tk{tx, ty};
            if (onTileTouch) onTileTouch(tk);
            Tile& tile = grid.getOrCreateTile(tk);

            int32_t tileX0 = tx * kTileSize;
            int32_t tileY0 = ty * kTileSize;
            int32_t xStart = std::max(rd.minX, tileX0);
            int32_t xEnd   = std::min(rd.maxX, tileX0 + kTileSize - 1);
            int32_t yStart = std::max(rd.minY, tileY0);
            int32_t yEnd   = std::min(rd.maxY, tileY0 + kTileSize - 1);

            bool modified = false;
            for (int32_t py = yStart; py <= yEnd; ++py) {
                int32_t ly = py - tileY0;
                RGBA16F* row = &tile.pixels[static_cast<size_t>(ly * kTileSize)];
                for (int32_t px = xStart; px <= xEnd; ++px) {
                    float sa = 0.0f;
                    for (int32_t sj = 0; sj < ss; ++sj) {
                        const float dy = (static_cast<float>(py) + 0.5f + ssOff[sj]) - rd.cy;
                        for (int32_t si = 0; si < ss; ++si) {
                            const float dx = (static_cast<float>(px) + 0.5f + ssOff[si]) - rd.cx;
                            const float rx = (dx * rd.cosA - dy * rd.sinA) * invR;
                            const float ry = ((dx * rd.sinA + dy * rd.cosA) / rd.roundness) * invR;
                            const float dist = std::sqrt(rx * rx + ry * ry);
                            float mask;
                            if (hasCustomTip) {
                                // Aspect-preserved tip mapping: valid only inside the
                                // tip rectangle in uv space (the short axis band is
                                // narrower than the dab circle).
                                const float u = 0.5f + rx * 0.5f * rd.tipAspectX;
                                const float v = 0.5f + ry * 0.5f * rd.tipAspectY;
                                if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f) continue;
                                const auto& tip = *dabTip;
                                const float fx = u * static_cast<float>(tip.width - 1);
                                const float fy = v * static_cast<float>(tip.height - 1);
                                if (tipIntegral) {
                                    mask = sampleTipBox(*tipIntegral, fx, fy,
                                                        tipFootHalfX / ss, tipFootHalfY / ss);
                                } else {
                                    mask = sampleCustomTipAlpha(tip, rx * rd.tipAspectX, ry * rd.tipAspectY);
                                }
                            } else {
                                if (dist >= rd.maxDist) continue;
                                mask = evalTipMask(rd.tip, rx, ry, dist, rd.hardness, rd.pressureCurved, px, py,
                                                   ssOff[si], ssOff[sj]);
                            }
                            float saI = mask * rd.effAlpha;
                            if (saI <= 0.0f) continue;
                            if (rd.hasTexture) {
                                // Photoshop blends the pattern with the dab mask first, then
                                // applies opacity/flow. The pattern is canvas-anchored in both
                                // Texture-Each-Tip and per-stroke modes, so overlapping dabs
                                // sample the same texel and grain holes survive buildup. The
                                // texture field itself is canvas-pixel resolution by design
                                // (1 texel ~ 1 canvas px), so it is sampled once at the pixel
                                // centre for every subpixel -- supersampling it would only
                                // blur the authored grain.
                                const float tex = textureValue(*rd.texture, rd.texBrightness, rd.texContrast,
                                                               rd.texInvert,
                                                               static_cast<float>(px) + 0.5f,
                                                               static_cast<float>(py) + 0.5f);
                                saI = textureCombine(rd.texBlendMode, mask, tex, rd.texDepth01,
                                                     rd.texLegacyTip) * rd.effAlpha;
                            }
                            sa += saI;
                        }
                    }
                    sa *= ssInv;
                    if (sa <= 0.0005f) continue;

                    int32_t lx = px - tileX0;
                    float dr, dg, db, da;
                    row[lx].toLinear(dr, dg, db, da);

                    if (rd.eraser) {
                        if (rd.alphaLock) continue; // Alpha lock prevents erasing alpha
                        float newA = da * (1.0f - sa);
                        row[lx] = RGBA16F::fromLinear(dr, dg, db, newA);
                    } else if (rd.alphaLock) {
                        if (da <= 0.0001f) continue;
                        float outR = rd.colorR * sa + dr * (1.0f - sa);
                        float outG = rd.colorG * sa + dg * (1.0f - sa);
                        float outB = rd.colorB * sa + db * (1.0f - sa);
                        row[lx] = RGBA16F::fromLinear(outR, outG, outB, da);
                    } else {
                        // Porter-Duff SrcOver in linear space
                        float outA = sa + da * (1.0f - sa);
                        if (outA > 0.0001f) {
                            float outR = (rd.colorR * sa + dr * da * (1.0f - sa)) / outA;
                            float outG = (rd.colorG * sa + dg * da * (1.0f - sa)) / outA;
                            float outB = (rd.colorB * sa + db * da * (1.0f - sa)) / outA;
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

void BrushEngine::stampDab(SparseTileGrid& grid,
                  const BrushSettings& b,
                  float cx, float cy,
                  float pressure,
                  float tiltX, float tiltY,
                  bool alphaLock,
                  const ClipRect& clip,
                  const TileTouchCallback& onTileTouch ,
                  float barrelRad , bool hasBarrel ,
                  float wheel , bool hasWheel ,
                  float sizeScale )
{
    ResolvedDab rd;
    if (!resolveDab(b, cx, cy, pressure, tiltX, tiltY, alphaLock, clip,
                    barrelRad, hasBarrel, wheel, hasWheel, sizeScale, rd)) {
        return;
    }
    if (dabSink_) {
        dabSink_(rd);
    } else {
        stampResolvedDab(grid, rd, onTileTouch);
    }
    stampDualTip(grid, b, rd.cx, rd.cy, pressure, tiltX, tiltY, alphaLock, clip, onTileTouch);
}

} // namespace canvas
