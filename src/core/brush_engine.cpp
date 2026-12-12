#include "core/brush_engine.hpp"
#include <algorithm>
#include <cmath>

namespace canvas {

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
