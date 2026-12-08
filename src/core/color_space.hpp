#pragma once
#include "half_float.hpp"
#include <algorithm>
#include <array>
#include <cmath>

namespace canvas {

struct RGB {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
};

struct HSV {
    float h = 0.0f; // 0..360
    float s = 0.0f; // 0..1
    float v = 0.0f; // 0..1
};

struct OKLCH {
    float L = 0.7f; // 0..1
    float C = 0.15f; // 0..0.4
    float h = 60.0f; // 0..360 degrees
};

inline RGB hsvToSrgb(const HSV& hsv) noexcept {
    float h = std::fmod(hsv.h, 360.0f);
    if (h < 0.0f) h += 360.0f;
    float s = std::clamp(hsv.s, 0.0f, 1.0f);
    float v = std::clamp(hsv.v, 0.0f, 1.0f);

    float c = v * s;
    float x = c * (1.0f - std::abs(std::fmod(h / 60.0f, 2.0f) - 1.0f));
    float m = v - c;
    float r = 0, g = 0, b = 0;
    if (h < 60.0f)       { r = c; g = x; b = 0; }
    else if (h < 120.0f) { r = x; g = c; b = 0; }
    else if (h < 180.0f) { r = 0; g = c; b = x; }
    else if (h < 240.0f) { r = 0; g = x; b = c; }
    else if (h < 300.0f) { r = x; g = 0; b = c; }
    else                 { r = c; g = 0; b = x; }
    return {r + m, g + m, b + m};
}

inline HSV srgbToHsv(const RGB& rgb) noexcept {
    float r = std::clamp(rgb.r, 0.0f, 1.0f);
    float g = std::clamp(rgb.g, 0.0f, 1.0f);
    float b = std::clamp(rgb.b, 0.0f, 1.0f);
    float mx = std::max({r, g, b});
    float mn = std::min({r, g, b});
    float d = mx - mn;

    HSV out{};
    out.v = mx;
    out.s = (mx > 1e-6f) ? (d / mx) : 0.0f;
    if (d <= 1e-6f) {
        out.h = 0.0f;
    } else if (mx == r) {
        out.h = 60.0f * std::fmod(((g - b) / d), 6.0f);
    } else if (mx == g) {
        out.h = 60.0f * (((b - r) / d) + 2.0f);
    } else {
        out.h = 60.0f * (((r - g) / d) + 4.0f);
    }
    if (out.h < 0.0f) out.h += 360.0f;
    return out;
}

// Björn Ottosson's Oklab / OKLCH <-> Linear sRGB
inline RGB oklchToLinearRgb(const OKLCH& lch) noexcept {
    float rad = lch.h * 3.14159265358979323846f / 180.0f;
    float a = lch.C * std::cos(rad);
    float b = lch.C * std::sin(rad);

    float l_ = lch.L + 0.3963377774f * a + 0.2158037573f * b;
    float m_ = lch.L - 0.1055613458f * a - 0.0638541728f * b;
    float s_ = lch.L - 0.0894841775f * a - 1.2914855480f * b;

    float l = l_ * l_ * l_;
    float m = m_ * m_ * m_;
    float s = s_ * s_ * s_;

    float r = +4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s;
    float g = -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s;
    float bl = -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s;

    return {std::clamp(r, 0.0f, 1.0f), std::clamp(g, 0.0f, 1.0f), std::clamp(bl, 0.0f, 1.0f)};
}

inline OKLCH linearRgbToOklch(const RGB& rgb) noexcept {
    float r = std::max(0.0f, rgb.r);
    float g = std::max(0.0f, rgb.g);
    float b = std::max(0.0f, rgb.b);

    float l = 0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b;
    float m = 0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b;
    float s = 0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b;

    float l_ = std::cbrt(l);
    float m_ = std::cbrt(m);
    float s_ = std::cbrt(s);

    float L = 0.2104542553f * l_ + 0.7936177850f * m_ - 0.0040720468f * s_;
    float a = 1.9779984951f * l_ - 2.4285922050f * m_ + 0.4505937099f * s_;
    float ob = 0.0259040371f * l_ + 0.7827717662f * m_ - 0.8086757660f * s_;

    float C = std::sqrt(a * a + ob * ob);
    float h = std::atan2(ob, a) * 180.0f / 3.14159265358979323846f;
    if (h < 0.0f) h += 360.0f;
    return {L, C, h};
}

// Curated studio swatches (sRGB)
inline const std::array<RGB, 12>& defaultStudioSwatches() noexcept {
    static const std::array<RGB, 12> kSwatches = {{
        {0.96f, 0.62f, 0.04f}, // Drafting Amber
        {0.94f, 0.27f, 0.27f}, // Vermilion
        {0.98f, 0.80f, 0.28f}, // Ochre Gold
        {0.20f, 0.83f, 0.60f}, // Jade Mint
        {0.15f, 0.56f, 0.96f}, // Cobalt Blue
        {0.39f, 0.40f, 0.95f}, // Indigo Ink
        {0.85f, 0.35f, 0.78f}, // Magenta Chalk
        {0.95f, 0.96f, 0.98f}, // Titanium White
        {0.72f, 0.75f, 0.81f}, // Silver Lead
        {0.35f, 0.39f, 0.47f}, // Slate Mid
        {0.15f, 0.17f, 0.21f}, // Charcoal
        {0.05f, 0.06f, 0.08f}, // Obsidian Ink
    }};
    return kSwatches;
}

} // namespace canvas
