#include "core/brush_engine.hpp"
#include "core/parallel_for.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

namespace canvas {

namespace {
// Paint order shared by all engines on the UI thread; the GPU uploader reads
// it to prioritise fresh tiles when it cannot upload the whole backlog.
std::atomic<uint64_t> gTilePaintSeq{0};
} // namespace

void BrushEngine::beginStroke(const StrokeSample& s)
{
    if (!pendingDabs_.empty()) flushPendingDabs(true);
    active_ = true;
    smoothX_ = s.x;
    smoothY_ = s.y;
    dabIndex_ = 0;
    dabCounter_ = 0;
    dirRad_ = 0.0f;
    initDirRad_ = 0.0f;
    dirInit_ = false;
    strokeDist_ = 0.0f;
    curDist_ = 0.0f;
    lastSampleX_ = s.x;
    lastSampleY_ = s.y;
    lastPressure_ = std::clamp(s.pressure, 0.0f, 1.0f);
    carryDist_ = 0.0f;
    uint32_t hx = static_cast<uint32_t>(static_cast<int32_t>(std::floor(s.x)));
    uint32_t hy = static_cast<uint32_t>(static_cast<int32_t>(std::floor(s.y)));
    rngState_ = 0x9E3779B9u ^ (hx * 2654435761u) ^ ((hy * 2246822519u) << 1);
    if (rngState_ == 0) rngState_ = 1u;
}

void BrushEngine::endStroke()
{
    if (!pendingDabs_.empty()) flushPendingDabs(true);
    active_ = false;
}

float BrushEngine::evalPressureCurve(const std::array<std::array<float, 2>, 5>& points,
                                   float p) noexcept
{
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

float BrushEngine::curvedPressure(const BrushSettings& b, float clampedPressure) noexcept
{
    // Authored curves/gammas apply exactly as written (Photoshop dynamics,
    // CSP effector graphs, Procreate curves). Hand/tablet sensitivity is
    // tuned separately and globally by pen calibration (pen_calibration.hpp),
    // which maps raw pressure BEFORE this per-brush response.
    const float curved = b.pressureCurveActive
                             ? evalPressureCurve(b.pressureCurve, clampedPressure)
                             : std::pow(clampedPressure, std::clamp(b.pressureGamma, 0.35f, 3.0f));
    return std::clamp(curved, 0.0f, 1.0f);
}

float BrushEngine::effectiveBrushSize(const BrushSettings& b, float clampedPressure) noexcept
{
    if (!b.pressureSize) return b.size;
    float pCurved = curvedPressure(b, clampedPressure);
    if (isGraphiteTip(b.tip)) {
        // Light-press floor (30% size at a touch, dialed down from 38% so
        // the lightest strokes stay fine) without needing a hard press
        // for a usable line.
        return b.size * (0.30f + 0.70f * std::pow(pCurved, 0.85f));
    }
    const float lo = std::clamp(b.pressureSizeMin, 0.01f, 1.0f);
    const float hi = std::clamp(b.pressureSizeMax, lo, 1.0f);
    return b.size * (lo + (hi - lo) * std::pow(pCurved, 0.85f));
}

float BrushEngine::tiltMagnitude(float tiltX, float tiltY) noexcept
{
    return std::clamp(std::sqrt(tiltX * tiltX + tiltY * tiltY), 0.0f, 1.0f);
}

float BrushEngine::effectiveDabSize(const BrushSettings& b, float pressure,
                                  float tiltX, float tiltY) noexcept
{
    float effSize = effectiveBrushSize(b, std::clamp(pressure, 0.0f, 1.0f));
    const float tiltMag = tiltMagnitude(tiltX, tiltY);
    if (b.tiltSize) {
        // Photoshop size control = Pen Tilt: diameter ranges over the
        // authored minimum..maximum by tilt magnitude, not pressure.
        const float lo = std::clamp(b.pressureSizeMin, 0.01f, 1.0f);
        const float hi = std::clamp(b.pressureSizeMax, lo, 1.0f);
        effSize = b.size * (lo + (hi - lo) * tiltMag);
    } else if (isGraphiteTip(b.tip) && tiltMag > 0.15f) {
        effSize *= (1.0f + 1.4f * (tiltMag - 0.15f) / 0.85f);
    }
    return effSize;
}

float BrushEngine::effectiveRoundness(const BrushSettings& b, float tiltX, float tiltY) noexcept
{
    float roundness = std::clamp(b.roundness, 0.1f, 1.0f);
    const float tiltMag = tiltMagnitude(tiltX, tiltY);
    if (b.tiltRoundness) {
        const float lo = std::clamp(b.roundnessMin, 0.1f, 1.0f);
        roundness = lo + (roundness - lo) * tiltMag;
    }
    if (b.tip == BrushTipKind::FlatCalligraphy) {
        roundness = std::min(roundness, 0.35f);
    } else if (b.tip == BrushTipKind::Graphite6B) {
        roundness = std::min(roundness, std::max(0.28f, 0.68f - 0.28f * tiltMag));
    } else if (b.tip == BrushTipKind::GraphitePencil) {
        roundness = std::min(roundness, std::max(0.32f, 0.78f - 0.25f * tiltMag));
    } else if (b.tip == BrushTipKind::GraphiteMech) {
        roundness = std::min(roundness, std::max(0.50f, 0.92f - 0.20f * tiltMag));
    }
    return roundness;
}

float BrushEngine::effectiveAngleRad(const BrushSettings& b, float tiltX, float tiltY,
                                   float dirRad , float initDirRad ,
                                   float barrelRad , bool hasBarrel ) noexcept
{
    const float base = b.angleDeg * 3.14159265f / 180.0f;
    if ((b.tiltAngle || isGraphiteTip(b.tip)) &&
        (std::abs(tiltX) > 0.01f || std::abs(tiltY) > 0.01f)) {
        return std::atan2(tiltY, tiltX);
    }
    if (b.barrelAngle && hasBarrel) {
        return base + barrelRad;
    }
    if (std::abs(b.directionRotation) > 0.0001f) {
        return base + b.directionRotation * dirRad;
    }
    if (b.initialDirection) {
        return base + initDirRad;
    }
    return base;
}

BrushEngine::DabOutline BrushEngine::dabOutline(const BrushSettings& b, float pressure,
                                 float tiltX, float tiltY, int segments,
                                 std::vector<std::array<float, 2>>& outPoints,
                                 float dirRad , float initDirRad ,
                                 float barrelRad , bool hasBarrel )
{
    DabOutline out;
    out.diameter = effectiveDabSize(b, pressure, tiltX, tiltY);
    out.angleRad = effectiveAngleRad(b, tiltX, tiltY, dirRad, initDirRad, barrelRad, hasBarrel);
    out.roundness = effectiveRoundness(b, tiltX, tiltY);
    const float radius = std::max(0.5f, out.diameter * 0.5f);
    const float cosA = std::cos(out.angleRad);
    const float sinA = std::sin(out.angleRad);
    segments = std::clamp(segments, 8, 256);
    outPoints.clear();
    outPoints.reserve(static_cast<size_t>(segments));

    std::vector<const BrushTipBitmap*> tips;
    for (const auto& t : b.customTips) {
        if (t && t->valid()) tips.push_back(t.get());
    }
    if (tips.empty() && b.customTip && b.customTip->valid()) {
        tips.push_back(b.customTip.get());
    }

    constexpr float kAlphaEdge = 12.0f / 255.0f; // visible paint edge of the tip
    for (int i = 0; i < segments; ++i) {
        const float theta = 6.2831853f * static_cast<float>(i) / static_cast<float>(segments);
        const float ct = std::cos(theta);
        const float st = std::sin(theta);
        float rho;
        if (!tips.empty()) {
            rho = 0.0f;
            float fallbackRhoMax = 1.0f;
            for (const BrushTipBitmap* tip : tips) {
                // Aspect-preserved like stampDab: long side spans the dab.
                const float maxDim = static_cast<float>(std::max(tip->width, tip->height));
                const float aspX = maxDim / std::max(1, tip->width);
                const float aspY = maxDim / std::max(1, tip->height);
                const float rhoMax = 1.0f / std::max(std::abs(ct) * aspX, std::abs(st) * aspY);
                fallbackRhoMax = std::max(fallbackRhoMax, rhoMax);
                auto sampleAt = [&](float r) {
                    return sampleCustomTipAlpha(*tip, ct * r * aspX, st * r * aspY);
                };
                constexpr int kSteps = 64;
                float lastAbove = -1.0f;
                for (int k = 0; k <= kSteps; ++k) {
                    const float r = rhoMax * static_cast<float>(k) / static_cast<float>(kSteps);
                    if (sampleAt(r) > kAlphaEdge) lastAbove = r;
                }
                if (lastAbove >= 0.0f) {
                    const float step = rhoMax / static_cast<float>(kSteps);
                    float lo = lastAbove;
                    float hi = std::min(rhoMax, lastAbove + step);
                    for (int k = 0; k < 12; ++k) {
                        const float mid = 0.5f * (lo + hi);
                        if (sampleAt(mid) > kAlphaEdge) lo = mid; else hi = mid;
                    }
                    rho = std::max(rho, lo);
                }
            }
            if (rho <= 0.0f) rho = fallbackRhoMax; // blank tip: fall back to the stamp square
        } else {
            rho = tipLobe(b.tip, theta);
        }
        const float lx = ct * rho * radius;
        const float ly = st * rho * out.roundness * radius;
        outPoints.push_back({lx * cosA - ly * sinA, lx * sinA + ly * cosA});
    }
    return out;
}

void BrushEngine::resolveDabTip(const BrushSettings& b, uint32_t thisDab,
                                  std::shared_ptr<const BrushTipBitmap>& holder,
                                  const BrushTipBitmap*& tip)
{
    holder = nullptr;
    tip = nullptr;
if (b.customTips.size() > 1) {
    size_t idx;
    if (b.patternSequential) {
        idx = static_cast<size_t>(thisDab % b.customTips.size());
    } else {
        idx = static_cast<size_t>(nextRand01() * static_cast<float>(b.customTips.size()));
        if (idx >= b.customTips.size()) idx = b.customTips.size() - 1;
    }
    holder = b.customTips[idx];
    tip = holder.get();
} else if (!b.customTips.empty()) {
    holder = b.customTips[0];
    tip = holder.get();
}
if ((!tip || !tip->valid()) && b.customTip && b.customTip->valid()) {
    holder = b.customTip;
    tip = holder.get();
}
}

float BrushEngine::computeEffAlpha(const BrushSettings& b, float pCurved, float effSize)
{
    float effAlpha = 0.0f;
if (isGraphiteTip(b.tip)) {
    float pDark = b.pressureOpacity ? (0.14f + 0.86f * std::pow(pCurved, 0.95f)) : 0.92f;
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
    return effAlpha;
}

float BrushEngine::resolveAngleRad(const BrushSettings& b, float tiltX, float tiltY,
                                     float barrelRad, bool hasBarrel, float wheel, bool hasWheel,
                                     float pCurved, uint32_t thisDab)
{
float angleRad = effectiveAngleRad(b, tiltX, tiltY, dirRad_, initDirRad_,
                                   barrelRad, hasBarrel);
const bool tiltDrivesAngle =
    (b.tiltAngle || isGraphiteTip(b.tip)) &&
    (std::abs(tiltX) > 0.01f || std::abs(tiltY) > 0.01f);
const bool controllerDrivesAngle = tiltDrivesAngle ||
    (b.barrelAngle && hasBarrel) ||
    std::abs(b.directionRotation) > 0.0001f || b.initialDirection ||
    b.angleFadeSteps > 0 || b.angleSweep != 0;
if (!controllerDrivesAngle &&
    (b.tip == BrushTipKind::GraphitePencil || b.tip == BrushTipKind::Graphite6B)) {
    // Organic nib rotation jitter so the rocky silhouette never repeats uniformly
    angleRad += nextRand01() * 6.2831853f;
}
if (b.angleFadeSteps > 0) {
    // Photoshop angle Fade: one full turn across the fade steps, then holds.
    const float t = std::clamp(static_cast<float>(thisDab) /
                               static_cast<float>(b.angleFadeSteps), 0.0f, 1.0f);
    angleRad += t * 6.2831853f;
}
if (b.angleSweep == 1) {
    // Photoshop angle control = Pen Pressure: sweep a full turn by pressure.
    const float lo = std::clamp(b.angleSweepMin, 0.0f, 1.0f);
    angleRad += (lo + (1.0f - lo) * pCurved) * 6.2831853f;
} else if (b.angleSweep == 2 && hasWheel) {
    // Photoshop angle control = Stylus Wheel: sweep a full turn by the wheel.
    const float lo = std::clamp(b.angleSweepMin, 0.0f, 1.0f);
    angleRad += (lo + (1.0f - lo) * std::clamp(wheel, 0.0f, 1.0f)) * 6.2831853f;
}
if (b.randomRotation > 0.0001f) {
    // CSP "rotation: random" brushes rotate every dab so patterns never line up
    angleRad += nextRand01() * 6.2831853f * b.randomRotation;
}
    return angleRad;
}

float BrushEngine::textureDepthForDab(const BrushSettings& b, float pCurved)
{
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
    return texDepth01;
}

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
    if (effAlpha <= 0.0005f) return;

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
    const bool hasTexture = b.texture && b.texture->valid();
    const float texDepth01 = textureDepthForDab(b, pCurved);
    const bool texLegacyTip = hasCustomTip || b.tip == BrushTipKind::HardRound ||
                              b.hardness >= 1.0f;

    // Custom tips stamp aspect-preserved: the tip's long side spans the dab
    // diameter and the short side scales proportionally (a 2655x1747 cloud
    // tip must not be squashed into the square dab). tipAspectX/Y map dab
    // tip-space [-1,1] into the tip's [0,1] uv longer-axis-first.
    float tipAspectX = 1.0f, tipAspectY = 1.0f;
    // Downscale filtering for custom tips: when one canvas pixel covers many tip
    // pixels (small brush sizes), point sampling aliases the tip grain into broken
    // strands. Area-average instead via a cached summed-area table. Photoshop
    // resamples the stamp bitmap the same way, so small sizes stay continuous.
    const TipIntegralEntry* tipIntegral = nullptr;
    float tipFootHalfX = 0.0f, tipFootHalfY = 0.0f;
    if (hasCustomTip) {
        const float maxDim = static_cast<float>(std::max(dabTip->width, dabTip->height));
        tipAspectX = maxDim / std::max(1, dabTip->width);
        tipAspectY = maxDim / std::max(1, dabTip->height);
        const float footX = maxDim / std::max(effSize, 0.001f);
        const float footY = maxDim / std::max(effSize * roundness, 0.001f);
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

    // Deferred (preview) mode: record this dab and its analytic geometry and
    // stop before touching pixels. commitDeferredDabs replays it through this
    // same function with deferral off.
    if (deferDabs_) {
        deferredDabs_.push_back({cx, cy, pressure, tiltX, tiltY, barrelRad, wheel,
                                 sizeScale, curDist_, hasBarrel, hasWheel});
        PreviewDab pd;
        pd.x = cx;
        pd.y = cy;
        pd.radius = radius;
        pd.cosA = cosA;
        pd.sinA = sinA;
        pd.roundness = roundness;
        pd.hardness = std::clamp(b.hardness, 0.0f, 0.99f);
        pd.alpha = effAlpha;
        previewDabs_.push_back(pd);
        return;
    }

    float invR = 1.0f / radius;
    float hardness = std::clamp(b.hardness, 0.0f, 0.99f);

    // Area-integrated dab masks: average S×S subpixel samples per canvas
    // pixel instead of one centre point-sample, so edges carry true
    // coverage (clean anti-aliased falloffs at any brush size/zoom/export
    // scale) rather than staircase aliasing. Small dabs need it most
    // (edge is a large fraction of the dab); huge smooth dabs gain
    // nothing. Custom tips already area-average on MINIFICATION via the
    // summed-area table; on magnification they get S=2 coverage at small
    // sizes only -- at 2000px the bilinear tip sample is already smooth
    // across many canvas pixels, and 2x2 supersampling quadruples the
    // cost of the largest dabs (32M tip samples for one HB Sketch dab).
    int32_t ss = 1;
    if (hasCustomTip) {
        ss = (tipIntegral || effSize > 64.0f) ? 1 : 2;
    } else if (effSize <= 20.0f) {
        ss = 4;
    } else if (effSize <= 64.0f) {
        ss = 2;
    }
    float ssOff[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (ss == 2) { ssOff[0] = -0.25f; ssOff[1] = 0.25f; }
    if (ss == 4) { ssOff[0] = -0.375f; ssOff[1] = -0.125f; ssOff[2] = 0.125f; ssOff[3] = 0.375f; }
    const float ssInv = 1.0f / static_cast<float>(ss * ss);

    // A large dab's bounding box is mostly empty corners. Tiles the dab disk
    // cannot reach are skipped before allocation: each one otherwise costs a
    // 512KB pixel allocation plus a GPU tile texture and a full-tile upload,
    // which is what made huge brushes slow and stall the upload queue.
    struct TileJob {
        Tile* tile;
        int32_t tileX0;
        int32_t tileY0;
        int32_t xStart;
        int32_t xEnd;
        int32_t yStart;
        int32_t yEnd;
    };
    std::vector<TileJob> jobs;
    jobs.reserve(static_cast<size_t>((maxTx - minTx + 1) * (maxTy - minTy + 1)));
    const float reach = boundR + 1.0f;
    for (int32_t ty = minTy; ty <= maxTy; ++ty) {
        for (int32_t tx = minTx; tx <= maxTx; ++tx) {
            const int32_t tileX0 = tx * kTileSize;
            const int32_t tileY0 = ty * kTileSize;
            const float nx = std::clamp(cx, static_cast<float>(tileX0),
                                        static_cast<float>(tileX0 + kTileSize - 1));
            const float ny = std::clamp(cy, static_cast<float>(tileY0),
                                        static_cast<float>(tileY0 + kTileSize - 1));
            const float ddx = cx - nx;
            const float ddy = cy - ny;
            if (ddx * ddx + ddy * ddy > reach * reach) continue;

            TileKey tk{tx, ty};
            if (onTileTouch) onTileTouch(tk); // undo snapshot: serial, not thread-safe
            Tile& tile = grid.getOrCreateTile(tk);

            const int32_t xStart = std::max(minX, tileX0);
            const int32_t xEnd   = std::min(maxX, tileX0 + kTileSize - 1);
            const int32_t yStart = std::max(minY, tileY0);
            const int32_t yEnd   = std::min(maxY, tileY0 + kTileSize - 1);
            if (xStart > xEnd || yStart > yEnd) continue;
            jobs.push_back({&tile, tileX0, tileY0, xStart, xEnd, yStart, yEnd});
        }
    }

    // Tiles are independent (own pixels, per-dab randomness already resolved,
    // undo callbacks done above), so pixel loops run across hardware threads
    // for large dabs and serially for small ones.
    parallelForTiles(jobs.size(), [&](std::size_t jobIndex) {
            const TileJob& job = jobs[jobIndex];
            Tile& tile = *job.tile;
            const int32_t tileX0 = job.tileX0;
            const int32_t tileY0 = job.tileY0;
            const int32_t xStart = job.xStart;
            const int32_t xEnd = job.xEnd;
            const int32_t yStart = job.yStart;
            const int32_t yEnd = job.yEnd;

            bool modified = false;
            for (int32_t py = yStart; py <= yEnd; ++py) {
                int32_t ly = py - tileY0;
                RGBA16F* row = &tile.pixels[static_cast<size_t>(ly * kTileSize)];
                for (int32_t px = xStart; px <= xEnd; ++px) {
                    float sa = 0.0f;
                    for (int32_t sj = 0; sj < ss; ++sj) {
                        const float dy = (static_cast<float>(py) + 0.5f + ssOff[sj]) - cy;
                        for (int32_t si = 0; si < ss; ++si) {
                            const float dx = (static_cast<float>(px) + 0.5f + ssOff[si]) - cx;
                            const float rx = (dx * cosA - dy * sinA) * invR;
                            const float ry = ((dx * sinA + dy * cosA) / roundness) * invR;
                            float mask;
                            if (hasCustomTip) {
                                // Aspect-preserved tip mapping: valid only inside the
                                // tip rectangle in uv space (the short axis band is
                                // narrower than the dab circle).
                                const float u = 0.5f + rx * 0.5f * tipAspectX;
                                const float v = 0.5f + ry * 0.5f * tipAspectY;
                                if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f) continue;
                                const auto& tip = *dabTip;
                                const float fx = u * static_cast<float>(tip.width - 1);
                                const float fy = v * static_cast<float>(tip.height - 1);
                                if (tipIntegral) {
                                    mask = sampleTipBox(*tipIntegral, fx, fy,
                                                        tipFootHalfX / ss, tipFootHalfY / ss);
                                } else {
                                    mask = sampleCustomTipAlpha(tip, rx * tipAspectX, ry * tipAspectY);
                                }
                            } else {
                                // Only analytic tips need the radial distance;
                                // computing sqrt per sample on the custom-tip
                                // path was pure waste at large sizes.
                                const float dist = std::sqrt(rx * rx + ry * ry);
                                if (dist >= maxDist) continue;
                                mask = evalTipMask(b.tip, rx, ry, dist, hardness, pCurved, px, py,
                                                   ssOff[si], ssOff[sj]);
                            }
                            float saI = mask * effAlpha;
                            if (saI <= 0.0f) continue;
                            if (hasTexture) {
                                // Photoshop blends the pattern with the dab mask first, then
                                // applies opacity/flow. The pattern is canvas-anchored in both
                                // Texture-Each-Tip and per-stroke modes, so overlapping dabs
                                // sample the same texel and grain holes survive buildup. The
                                // texture field itself is canvas-pixel resolution by design
                                // (1 texel ~ 1 canvas px), so it is sampled once at the pixel
                                // centre for every subpixel -- supersampling it would only
                                // blur the authored grain.
                                const float tex = textureValue(b, static_cast<float>(px) + 0.5f,
                                                               static_cast<float>(py) + 0.5f);
                                saI = textureCombine(b.textureBlendMode, mask, tex, texDepth01,
                                                     texLegacyTip) * effAlpha;
                            }
                            sa += saI;
                        }
                    }
                    sa *= ssInv;
                    if (sa <= 0.0005f) continue;

                    int32_t lx = px - tileX0;
                    // Empty destination fast path: SrcOver over fully
                    // transparent pixels reduces to the source colour at
                    // coverage sa (outA = sa). Skipping the half->float
                    // unpack and the per-channel division is exact and is the
                    // common case while a stroke covers fresh canvas.
                    RGBA16F out = row[lx];
                    bool wrote = false;
                    if (!b.eraser && !alphaLock && row[lx].a == 0) {
                        out = RGBA16F::fromLinear(b.colorR, b.colorG, b.colorB, sa);
                        wrote = true;
                    } else {
                        float dr, dg, db, da;
                        row[lx].toLinear(dr, dg, db, da);

                        if (b.eraser) {
                            if (alphaLock) continue; // Alpha lock prevents erasing alpha
                            out = RGBA16F::fromLinear(dr, dg, db, da * (1.0f - sa));
                            wrote = true;
                        } else if (alphaLock) {
                            if (da <= 0.0001f) continue;
                            out = RGBA16F::fromLinear(b.colorR * sa + dr * (1.0f - sa),
                                                      b.colorG * sa + dg * (1.0f - sa),
                                                      b.colorB * sa + db * (1.0f - sa), da);
                            wrote = true;
                        } else {
                            // Porter-Duff SrcOver in linear space
                            float outA = sa + da * (1.0f - sa);
                            if (outA > 0.0001f) {
                                out = RGBA16F::fromLinear(
                                    (b.colorR * sa + dr * da * (1.0f - sa)) / outA,
                                    (b.colorG * sa + dg * da * (1.0f - sa)) / outA,
                                    (b.colorB * sa + db * da * (1.0f - sa)) / outA, outA);
                                wrote = true;
                            }
                        }
                    }
                    // Only a real change dirties the tile. An opaque stroke
                    // re-covers its whole disk on every dab, but the saturated
                    // interior evaluates to the identical half-float bits, so
                    // skipping the write keeps huge strokes from re-dirtying
                    // ~120 tiles per dab (the upload backlog that showed up as
                    // stale lighter rectangles on the canvas).
                    if (wrote && !(out == row[lx])) {
                        row[lx] = out;
                        modified = true;
                    }
                }
            }
            if (modified) {
                tile.dirtyGPU = true;
                tile.version++;
                tile.touchedSeq = ++gTilePaintSeq;
            }
    });

    stampDualTip(grid, b, cx, cy, pressure, tiltX, tiltY, alphaLock, clip, onTileTouch);
}

void BrushEngine::strokeTo(SparseTileGrid& grid,
                  const BrushSettings& b,
                  const StrokeSample& s,
                  bool alphaLock,
                  const ClipRect& clip,
                  const TileTouchCallback& onTileTouch )
{
    if (!active_) {
        beginStroke(s);
        stampDab(grid, b, s.x, s.y, s.pressure, s.tiltX, s.tiltY, alphaLock, clip,
                 onTileTouch, s.barrelRad, s.hasBarrel, s.wheel, s.hasWheel);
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

    // Stroke-direction tracking for direction-following rotation modes and
    // the start taper. Sub-pixel jitter never re-aims the brush.
    if (dist > 0.25f) {
        const float segAngle = std::atan2(dy, dx);
        if (!dirInit_) {
            initDirRad_ = segAngle;
            dirInit_ = true;
        }
        dirRad_ = segAngle;
    }

    if (dist + carryDist_ < step) {
        carryDist_ += dist;
        strokeDist_ += dist;
        flushPendingDabs(false);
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
        curDist_ = strokeDist_ + d;
        if (b.taperOutPx > 0.001f) {
            // Queue the dab; it is stamped once enough travel has passed that
            // its distance-to-end (and thus its end-taper scale) is known.
            pendingGrid_ = &grid;
            pendingBrush_ = b;
            pendingAlphaLock_ = alphaLock;
            pendingClip_ = clip;
            pendingTouch_ = onTileTouch;
            pendingDabs_.push_back({px, py, ip, s.tiltX, s.tiltY,
                                    s.barrelRad, s.wheel, s.hasBarrel, s.hasWheel,
                                    curDist_, dirRad_, initDirRad_});
        } else {
            stampDab(grid, b, px, py, ip, s.tiltX, s.tiltY, alphaLock, clip,
                     onTileTouch, s.barrelRad, s.hasBarrel, s.wheel, s.hasWheel);
        }
        d += step;
    }
    float consumed = d - step;
    carryDist_ = dist - consumed;
    strokeDist_ += dist;
    flushPendingDabs(false);
    lastSampleX_ = smoothX_;
    lastSampleY_ = smoothY_;
    lastPressure_ = clampedP;
}

void BrushEngine::beginDeferredStroke() {
    deferDabs_ = true;
    deferredDabs_.clear();
    previewDabs_.clear();
    commitCursor_ = 0;
}

size_t BrushEngine::commitDeferredDabs(SparseTileGrid& grid, const BrushSettings& b,
                                       bool alphaLock, const ClipRect& clip,
                                       const TileTouchCallback& onTileTouch, size_t maxDabs) {
    const bool saved = deferDabs_;
    deferDabs_ = false;
    size_t committed = 0;
    while (commitCursor_ < deferredDabs_.size() && committed < maxDabs) {
        const DabRecord& r = deferredDabs_[commitCursor_++];
        curDist_ = r.dist; // preserve stroke-start taper position
        stampDab(grid, b, r.x, r.y, r.pressure, r.tiltX, r.tiltY, alphaLock, clip, onTileTouch,
                 r.barrelRad, r.hasBarrel, r.wheel, r.hasWheel, r.sizeScale);
        ++committed;
    }
    deferDabs_ = saved;
    return committed;
}

void BrushEngine::endDeferredStroke() {
    deferDabs_ = false;
    deferredDabs_.clear();
    previewDabs_.clear();
    commitCursor_ = 0;
}

void BrushEngine::stampPendingDab(const PendingDab& pd, float sizeScale)
{
    dirRad_ = pd.dirRad;
    initDirRad_ = pd.initDirRad;
    curDist_ = pd.dist;
    stampDab(*pendingGrid_, pendingBrush_, pd.x, pd.y, pd.pressure, pd.tiltX, pd.tiltY,
             pendingAlphaLock_, pendingClip_, pendingTouch_,
             pd.barrelRad, pd.hasBarrel, pd.wheel, pd.hasWheel, sizeScale);
}

void BrushEngine::flushPendingDabs(bool final)
{
    if (pendingDabs_.empty() || !pendingGrid_) return;
    const float taperOut = std::max(pendingBrush_.taperOutPx, 0.001f);
    const float ratio = std::clamp(pendingBrush_.taperOutRatio, 0.05f, 1.0f);
    if (!final) {
        while (!pendingDabs_.empty() && (strokeDist_ - pendingDabs_.front().dist) > taperOut) {
            stampPendingDab(pendingDabs_.front(), 1.0f);
            pendingDabs_.erase(pendingDabs_.begin());
        }
        return;
    }
    const float total = strokeDist_;
    while (!pendingDabs_.empty()) {
        const PendingDab pd = pendingDabs_.front();
        pendingDabs_.erase(pendingDabs_.begin());
        const float remaining = std::max(0.0f, total - pd.dist);
        const float t = std::clamp(remaining / taperOut, 0.0f, 1.0f);
        stampPendingDab(pd, ratio + (1.0f - ratio) * t);
    }
}

float BrushEngine::nextRand01() noexcept
{
    rngState_ ^= rngState_ << 13;
    rngState_ ^= rngState_ >> 17;
    rngState_ ^= rngState_ << 5;
    return static_cast<float>(rngState_ & 0xFFFFu) / 65535.0f;
}

} // namespace canvas
