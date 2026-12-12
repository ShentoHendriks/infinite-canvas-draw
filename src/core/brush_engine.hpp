#pragma once
#include "brush_settings.hpp"
#include "sparse_tile_grid.hpp"
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>

namespace canvas {


class BrushEngine {
public:
    using TileTouchCallback = std::function<void(const TileKey&)>;

    void beginStroke(const StrokeSample& s);

    void endStroke();

    static float evalPressureCurve(const std::array<std::array<float, 2>, 5>& points,
    float p) noexcept;

    static float curvedPressure(const BrushSettings& b, float clampedPressure) noexcept;

    static float effectiveBrushSize(const BrushSettings& b, float clampedPressure) noexcept;

    static float tiltMagnitude(float tiltX, float tiltY) noexcept;

    // Dab diameter for one stamp at this pressure/tilt: pressure response plus the
    // graphite tilt widening. Per-dab size jitter is random and excluded (callers
    // that stamp add it themselves). Single source for stampDab and the cursor.
    static float effectiveDabSize(const BrushSettings& b, float pressure,
    float tiltX, float tiltY) noexcept;

    // Roundness after the per-tip clamps stampDab applies (tilt squashes graphite
    // nibs and flat calligraphy further). Single source for stamping and cursor.
    static float effectiveRoundness(const BrushSettings& b, float tiltX, float tiltY) noexcept;

    // Nominal dab angle (radians, canvas space). Controller precedence mirrors
    // the source apps (exactly one is authored per brush): pen-tilt azimuth
    // (PS Pen Tilt / CSP direction of pen / Procreate azimuth, which overrides
    // stroke following) > pen barrel rotation > stroke-direction following
    // (PS Direction / CSP direction of line / Procreate shapeRotation, scaled
    // by directionRotation) > initial stroke direction (PS Initial Direction).
    // Per-dab random rotation (graphite nib jitter, PS/CSP/Procreate random
    // angle) and angle Fade are excluded by design (see stampDab).
    static float effectiveAngleRad(const BrushSettings& b, float tiltX, float tiltY,
    float dirRad = 0.0f, float initDirRad = 0.0f,
    float barrelRad = 0.0f, bool hasBarrel = false) noexcept;

    // Silhouette radius of a procedural tip at tip-space angle theta, in units of
    // the dab radius (before the roundness squash). 1.0 for round/soft/hard tips;
    // the graphite lobes exceed 1 where the rocky nib bulges. Used by evalTipMask
    // and by dabOutline so the cursor traces the same edge the stamp paints.
    static float tipLobe(BrushTipKind tip, float theta) noexcept;

    // Catmull-Rom bicubic tip alpha at tip-space coordinates (rx, ry in [-1, 1]);
    // the exact sampling stampDab uses for enlarged tips when no area-average
    // integral is needed. Bicubic (not bilinear) so a tip bitmap blown up past
    // its native resolution -- cloud/pattern brushes stamped at 120-300px from
    // ~128px thumbnails -- keeps its silhouette detail instead of melting into
    // soft blobs. Still interpolating (exact at texel centres), clamped to
    // [0,1] so the negative lobes cannot overshoot alpha.
    static float sampleCustomTipAlpha(const BrushTipBitmap& tip, float rx, float ry) noexcept;

    struct DabOutline {
        float diameter = 0.0f;   // canvas px, at the given pressure/tilt
        float angleRad = 0.0f;   // nominal dab angle, canvas space
        float roundness = 1.0f;
    };

    // Silhouette of one dab as canvas-space points relative to the dab center, so
    // the on-canvas cursor shows what the next stamp will paint: pressure-sized
    // diameter, tilt-driven angle/squash/widening, per-tip roundness clamps, the
    // graphite lobe edge, and for custom tips the traced alpha edge (union over
    // all pattern tips) instead of the stamp rectangle. Random per-dab terms
    // (size jitter, scatter, random rotation) cannot be outlined and are omitted.
    static DabOutline dabOutline(const BrushSettings& b, float pressure,
    float tiltX, float tiltY, int segments,
    std::vector<std::array<float, 2>>& outPoints,
    float dirRad = 0.0f, float initDirRad = 0.0f,
    float barrelRad = 0.0f, bool hasBarrel = false);

    // Stamp a single dab at (cx, cy) onto grid
    void stampDab(SparseTileGrid& grid,
    const BrushSettings& b,
    float cx, float cy,
    float pressure,
    float tiltX, float tiltY,
    bool alphaLock,
    const ClipRect& clip,
    const TileTouchCallback& onTileTouch = nullptr,
    float barrelRad = 0.0f, bool hasBarrel = false,
    float wheel = 0.0f, bool hasWheel = false,
    float sizeScale = 1.0f);

    // Continue stroke with stabilizer and spacing interpolation
    void strokeTo(SparseTileGrid& grid,
    const BrushSettings& b,
    const StrokeSample& s,
    bool alphaLock,
    const ClipRect& clip,
    const TileTouchCallback& onTileTouch = nullptr);

    // --- Live-stroke deferral (GPU preview) ---
    // While deferring, stampDab records the dab and its preview geometry
    // instead of touching the grid, so painting never blocks on CPU
    // rasterisation. commitDeferredDabs replays them through the normal
    // stamping path, which keeps the document authoritative for display,
    // export and the eyedropper.
    struct DabRecord {
        float x = 0.0f, y = 0.0f, pressure = 1.0f, tiltX = 0.0f, tiltY = 0.0f;
        float barrelRad = 0.0f, wheel = 0.0f, sizeScale = 1.0f, dist = 0.0f;
        bool hasBarrel = false, hasWheel = false;
    };
    // Analytic dab geometry for the renderer (radius in canvas px, cosA/sinA
    // encode the brush angle like stampDab does).
    struct PreviewDab {
        float x = 0.0f, y = 0.0f, radius = 1.0f;
        float cosA = 1.0f, sinA = 0.0f;
        float roundness = 1.0f, hardness = 0.0f, alpha = 1.0f;
    };

    void beginDeferredStroke();
    [[nodiscard]] bool deferringDabs() const noexcept { return deferDabs_; }
    [[nodiscard]] const std::vector<PreviewDab>& previewDabs() const noexcept { return previewDabs_; }
    [[nodiscard]] size_t pendingDeferredDabs() const noexcept {
        return deferredDabs_.size() - commitCursor_;
    }
    // Replays up to maxDabs queued dabs; returns how many were committed.
    size_t commitDeferredDabs(SparseTileGrid& grid, const BrushSettings& b, bool alphaLock,
                              const ClipRect& clip, const TileTouchCallback& onTileTouch,
                              size_t maxDabs);
    void endDeferredStroke();

private:
    // One queued dab for stroke-end taper: stamped once taperOutPx of travel has
    // passed it (full size guaranteed) or at endStroke with its true remaining
    // distance. Direction/counters are restored from the snapshot at stamp time.
    struct PendingDab {
        float x = 0.0f, y = 0.0f, pressure = 1.0f, tiltX = 0.0f, tiltY = 0.0f;
        float barrelRad = 0.0f, wheel = 0.0f;
        bool hasBarrel = false, hasWheel = false;
        float dist = 0.0f, dirRad = 0.0f, initDirRad = 0.0f;
    };
    std::vector<PendingDab> pendingDabs_;
    SparseTileGrid* pendingGrid_ = nullptr;
    BrushSettings pendingBrush_;
    bool pendingAlphaLock_ = false;
    ClipRect pendingClip_{};
    TileTouchCallback pendingTouch_;

    bool deferDabs_ = false;
    std::vector<DabRecord> deferredDabs_;
    std::vector<PreviewDab> previewDabs_;
    size_t commitCursor_ = 0;

    void stampPendingDab(const PendingDab& pd, float sizeScale);

    void flushPendingDabs(bool final);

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

    const TipIntegralEntry* integralFor(const std::shared_ptr<const BrushTipBitmap>& holder);

    // Photoshop texture modes applied to the dab alpha mask, measured against Photoshop
    // with single dabs over a grey ramp (PhotoCraft engine, render.rs texture_combine):
    //   Subtract: v - d*t        (white pattern removes the most paint)
    //   Height: paint reaches 12 * round255(depth) * v into the pattern height field;
    //           alpha = reach - t (low depth paints only dark valleys)
    //   LinearHeight: reach*(1-t) below the top, reach-t above it
    // Other modes fall back to maskCombine (depth lerps untextured -> full formula).
    // legacyTip (hard/sampled/aliased tips) keeps the plain ColorDodge/HardMix forms.
    static float textureMaskCombine(int blendMode, float v, float t, float d) noexcept;

    static float textureCombine(int blendMode, float v, float t, float d, bool legacyTip) noexcept;

    // Bilinear pattern sample (wrapping tile, canvas-anchored) -> brightness/contrast-
    // adjusted luminance in 0..1. The level curve follows Photoshop's texture panel
    // (PhotoCraft Texture::level): brightness slider -150..150 (offset /255), contrast
    // -50..100 mapped to -1..1 with a reciprocal curve above neutral.
    static float textureValue(const BrushSettings& b, float sampleX, float sampleY);

    static float sampleTipBox(const TipIntegralEntry& e, float fx, float fy,
    float halfW, float halfH);

    static float hashNoise(int32_t x, int32_t y) noexcept;

    static float smoothNoise2D(float x, float y) noexcept;

    // World-space cold-press paper tooth (coarse valleys + medium weave + micro-grain)
    static float paperTooth(int32_t px, int32_t py) noexcept;

    // subX/subY: subpixel sample offset from the pixel centre (supersampled
    // stamping). Smooth noise fields vary with the subpixel position; the
    // per-pixel hash grain stays anchored to (px, py) so the tooth character
    // is unchanged while edges gain true area coverage.
    static float evalTipMask(BrushTipKind tip, float rx, float ry, float dist, float hardness, float pressure, int32_t px, int32_t py, float subX = 0.0f, float subY = 0.0f) noexcept;

    void resolveDabTip(const BrushSettings& b, uint32_t thisDab,
                       std::shared_ptr<const BrushTipBitmap>& holder, const BrushTipBitmap*& tip);
    static float computeEffAlpha(const BrushSettings& b, float pCurved, float effSize);
    float resolveAngleRad(const BrushSettings& b, float tiltX, float tiltY,
                          float barrelRad, bool hasBarrel, float wheel, bool hasWheel,
                          float pCurved, uint32_t thisDab);
    float textureDepthForDab(const BrushSettings& b, float pCurved);
    void stampDualTip(SparseTileGrid& grid, const BrushSettings& b, float cx, float cy,
                      float pressure, float tiltX, float tiltY, bool alphaLock,
                      const ClipRect& clip, const TileTouchCallback& onTileTouch);

    float nextRand01() noexcept;

    bool active_ = false;
    float smoothX_ = 0.0f;
    float smoothY_ = 0.0f;
    uint32_t dabIndex_ = 0; // dabs stamped in the current stroke (texture Fade steps)
    float lastSampleX_ = 0.0f;
    float lastSampleY_ = 0.0f;
    float lastPressure_ = 1.0f;
    float carryDist_ = 0.0f;
    uint32_t dabCounter_ = 0; // dabs stamped this stroke (angle fade / sequential patterns)
    float dirRad_ = 0.0f;      // current smoothed stroke direction (radians, canvas space)
    float initDirRad_ = 0.0f;  // first movement direction of the stroke
    bool dirInit_ = false;
    float strokeDist_ = 0.0f;  // smoothed travel distance so far (taper envelope)
    float curDist_ = 0.0f;     // travel distance of the dab being stamped
    uint32_t rngState_ = 123456789u;
};

} // namespace canvas
