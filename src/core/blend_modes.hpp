#pragma once
#include <cstdint>

namespace canvas {

// Photoshop blend-mode set. Values 0-4 are the original modes and must never
// change: existing .icdraw files store them as ints. New modes append after 4.
enum class BlendMode : int {
    Normal = 0,
    Multiply = 1,
    Screen = 2,
    Overlay = 3,
    Add = 4, // Photoshop "Linear Dodge (Add)"
    Darken = 5,
    Lighten = 6,
    ColorBurn = 7,
    LinearBurn = 8,
    ColorDodge = 9,
    SoftLight = 10,
    HardLight = 11,
    VividLight = 12,
    LinearLight = 13,
    PinLight = 14,
    HardMix = 15,
    Difference = 16,
    Exclusion = 17,
    Hue = 18,
    Saturation = 19,
    Color = 20,
    Luminosity = 21,
    DarkerColor = 22,
    LighterColor = 23,
    Dissolve = 24
};

inline constexpr int kBlendModeCount = 25;

const char* blendModeName(BlendMode m) noexcept;

// Modes the fixed-function GPU pipelines can express exactly (premultiplied
// tile textures + hardware blend ops). Everything else uses the CPU
// compositor, which is the single source of truth for display, export and
// the eyedropper.
bool blendModeIsGpuFast(BlendMode m) noexcept;

float blendChannel(float base, float src, BlendMode mode) noexcept;

// Full-RGB blend (separable modes delegate per channel; Hue/Saturation/Color/
// Luminosity and Darker/Lighter Color operate on the whole pixel).
void blendRGB(float br, float bg, float bb, float sr, float sg, float sb,
              BlendMode mode, float& outR, float& outG, float& outB) noexcept;

// Composite straight linear src (with layerOpacity & blendMode) over straight linear dst
void compositePixelLinear(float& dr, float& dg, float& db, float& da,
                          float sr, float sg, float sb, float sa,
                          float layerOpacity, BlendMode mode) noexcept;

} // namespace canvas
