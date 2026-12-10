#pragma once
#include "half_float.hpp"
#include <array>
#include <cstdint>
#include <memory>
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
    float stabilizer = 0.50f;    // 0..0.95 lazy mouse smoothing (50% default for all brushes)
    float pressureGamma = 0.90f; // 0.35..3.0 (<1 lighter press needed, >1 firmer control)
    // Optional per-brush stylus sensitivity curve (input pressure -> effective pressure),
    // piecewise-linear through 5 control points with x in [0,1] ascending. When active it
    // replaces the gamma curve in curvedPressure().
    bool pressureCurveActive = false;
    std::array<std::array<float, 2>, 5> pressureCurve = {{
        {0.0f, 0.0f}, {0.25f, 0.25f}, {0.5f, 0.5f}, {0.75f, 0.75f}, {1.0f, 1.0f}}};
    bool pressureSize = true;
    bool pressureOpacity = true;
    bool tiltAngle = false; // angle follows pen-tilt azimuth (PS Pen Tilt / CSP direction of pen / Procreate azimuth)
    bool barrelAngle = false; // angle follows pen barrel rotation (PS Rotation / CSP pen axis)
    bool initialDirection = false; // angle follows the stroke's initial direction (PS Initial Direction)
    // Fraction of stroke-direction following (-1 inverse .. 0 static .. 1 follow):
    // Procreate shapeRotation, CSP stroke-direction controller, PS Direction (1).
    float directionRotation = 0.0f;
    // PS angle Fade control: rotate a full turn over this many dabs (0 = off).
    int angleFadeSteps = 0;
    // PS angle sweep controls: 1 = Pen Pressure, 2 = Stylus Wheel. The angle sweeps
    // one full turn from angleSweepMin..1 as the input goes 0..1.
    int angleSweep = 0;
    float angleSweepMin = 0.0f;
    // PS size control by pen tilt instead of pressure (uses pressureSizeMin/Max range).
    bool tiltSize = false;
    // Roundness driven by pen tilt between roundnessMin and roundness (PS roundness Pen Tilt).
    bool tiltRoundness = false;
    float roundnessMin = 1.0f;
    // Stroke-start taper (CSP "In" / Procreate taper): dab size ramps from
    // taperRatio to 1 over the first taperInPx of travel. 0 = off.
    float taperInPx = 0.0f;
    float taperRatio = 0.3f;
    // Stroke-end taper (CSP "Out" / Procreate end taper): size ramps down to
    // taperOutRatio over the last taperOutPx of travel. Dabs are delayed by that
    // much travel so the true distance-to-end is known when stamped. 0 = off.
    float taperOutPx = 0.0f;
    float taperOutRatio = 0.3f;
    // CSP pattern order "in order": cycle tips sequentially instead of random picks.
    bool patternSequential = false;
    // Photoshop dual brush: a second tip stamped at the same dab centre. Rendered
    // as a sequential second stamp pass (exact alpha combine for Normal mode;
    // other blend modes are approximated by sequential stamping). Null = none.
    std::shared_ptr<const BrushTipBitmap> dualTip;
    float dualSize = 0.0f;      // absolute px (0 = inherit primary size)
    float dualAngleDeg = 0.0f;
    float dualRoundness = 1.0f;
    int dualBlendMode = 0;      // BrushTextureBlend code (Normal = 0)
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
    float barrelRad = 0.0f; // pen barrel rotation, radians (-pi..pi), valid when hasBarrel
    bool hasBarrel = false;
    float wheel = 0.0f; // stylus finger wheel / slider, 0..1, valid when hasWheel
    bool hasWheel = false;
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

} // namespace canvas
