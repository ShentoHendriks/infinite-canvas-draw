#include "core/blend_modes.hpp"
#include <algorithm>
#include <cmath>

namespace canvas {

const char* blendModeName(BlendMode m) noexcept {
    switch (m) {
        case BlendMode::Normal:       return "Normal";
        case BlendMode::Multiply:     return "Multiply";
        case BlendMode::Screen:       return "Screen";
        case BlendMode::Overlay:      return "Overlay";
        case BlendMode::Add:          return "Add";
        case BlendMode::Darken:       return "Darken";
        case BlendMode::Lighten:      return "Lighten";
        case BlendMode::ColorBurn:    return "Color Burn";
        case BlendMode::LinearBurn:   return "Linear Burn";
        case BlendMode::ColorDodge:   return "Color Dodge";
        case BlendMode::SoftLight:    return "Soft Light";
        case BlendMode::HardLight:    return "Hard Light";
        case BlendMode::VividLight:   return "Vivid Light";
        case BlendMode::LinearLight:  return "Linear Light";
        case BlendMode::PinLight:     return "Pin Light";
        case BlendMode::HardMix:      return "Hard Mix";
        case BlendMode::Difference:   return "Difference";
        case BlendMode::Exclusion:    return "Exclusion";
        case BlendMode::Hue:          return "Hue";
        case BlendMode::Saturation:   return "Saturation";
        case BlendMode::Color:        return "Color";
        case BlendMode::Luminosity:   return "Luminosity";
        case BlendMode::DarkerColor:  return "Darker Color";
        case BlendMode::LighterColor: return "Lighter Color";
        case BlendMode::Dissolve:     return "Dissolve";
    }
    return "Normal";
}

// Modes the fixed-function GPU pipelines can express exactly (premultiplied
// tile textures + hardware blend ops). Everything else uses the CPU
// compositor, which is the single source of truth for display, export and
// the eyedropper.
bool blendModeIsGpuFast(BlendMode m) noexcept {
    return m == BlendMode::Normal || m == BlendMode::Multiply ||
           m == BlendMode::Screen || m == BlendMode::Add;
}

float blendChannel(float base, float src, BlendMode mode) noexcept {
    const float b = std::clamp(base, 0.0f, 1.0f);
    const float s = std::clamp(src, 0.0f, 1.0f);
    auto colorBurn = [](float bb, float ss) noexcept {
        return (ss <= 0.0001f) ? 0.0f : 1.0f - std::min(1.0f, (1.0f - bb) / ss);
    };
    auto colorDodge = [](float bb, float ss) noexcept {
        return (ss >= 0.9999f) ? 1.0f : std::min(1.0f, bb / (1.0f - ss));
    };
    auto softD = [](float bb) noexcept {
        return (bb <= 0.25f) ? (((16.0f * bb - 12.0f) * bb + 4.0f) * bb) : std::sqrt(bb);
    };
    switch (mode) {
        case BlendMode::Normal:    return src;
        case BlendMode::Multiply:  return b * s;
        case BlendMode::Screen:    return 1.0f - (1.0f - b) * (1.0f - s);
        case BlendMode::Darken:    return std::min(b, s);
        case BlendMode::Lighten:   return std::max(b, s);
        case BlendMode::ColorBurn: return colorBurn(b, s);
        case BlendMode::LinearBurn:  return std::max(0.0f, b + s - 1.0f);
        case BlendMode::ColorDodge:  return colorDodge(b, s);
        case BlendMode::Overlay:
            return (b < 0.5f) ? (2.0f * b * s) : (1.0f - 2.0f * (1.0f - b) * (1.0f - s));
        case BlendMode::SoftLight:
            return (s <= 0.5f) ? (b - (1.0f - 2.0f * s) * b * (1.0f - b))
                               : (b + (2.0f * s - 1.0f) * (softD(b) - b));
        case BlendMode::HardLight:
            return (s < 0.5f) ? (2.0f * b * s) : (1.0f - 2.0f * (1.0f - s) * (1.0f - b));
        case BlendMode::VividLight:
            return (s < 0.5f) ? colorBurn(b, 2.0f * s) : colorDodge(b, 2.0f * (s - 0.5f));
        case BlendMode::LinearLight:
            return (s < 0.5f) ? std::max(0.0f, b + 2.0f * s - 1.0f)
                              : std::min(1.0f, b + 2.0f * (s - 0.5f));
        case BlendMode::PinLight:
            return (s < 0.5f) ? std::min(b, 2.0f * s) : std::max(b, 2.0f * (s - 0.5f));
        case BlendMode::HardMix: {
            // Vivid Light posterized to two levels (Photoshop's definition).
            const float v = (s < 0.5f) ? colorBurn(b, 2.0f * s) : colorDodge(b, 2.0f * (s - 0.5f));
            return (v >= 0.5f) ? 1.0f : 0.0f;
        }
        case BlendMode::Difference: return std::abs(b - s);
        case BlendMode::Exclusion:  return b + s - 2.0f * b * s;
        case BlendMode::Add:        return base + src; // HDR: intentionally unclamped
        default:
            // Non-separable modes handled in blendRGB; Dissolve handled per-pixel.
            return src;
    }
}

namespace detail {
float blendLum(float r, float g, float b) noexcept {
    return 0.3f * r + 0.59f * g + 0.11f * b; // W3C/Photoshop blend-mode weights
}
float blendSat(float r, float g, float b) noexcept {
    return std::max({r, g, b}) - std::min({r, g, b});
}
void clipBlendColor(float& r, float& g, float& b) noexcept {
    const float l = blendLum(r, g, b);
    const float n = std::min({r, g, b});
    const float x = std::max({r, g, b});
    if (n < 0.0f && l != n) {
        const float f = l / (l - n);
        r = l + (r - l) * f; g = l + (g - l) * f; b = l + (b - l) * f;
    }
    if (x > 1.0f && x != l) {
        const float f = (1.0f - l) / (x - l);
        r = l + (r - l) * f; g = l + (g - l) * f; b = l + (b - l) * f;
    }
}
void setBlendLum(float& r, float& g, float& b, float lum) noexcept {
    const float d = lum - blendLum(r, g, b);
    r += d; g += d; b += d;
    clipBlendColor(r, g, b);
}
void setBlendSat(float& r, float& g, float& b, float sat) noexcept {
    float mn = std::min({r, g, b});
    float mx = std::max({r, g, b});
    if (mx > mn) {
        float mid;
        float* midPtr = nullptr;
        float* maxPtr = nullptr;
        float* minPtr = nullptr;
        if (r == mn) { minPtr = &r; } else if (g == mn) { minPtr = &g; } else { minPtr = &b; }
        if (r == mx) { maxPtr = &r; } else if (g == mx) { maxPtr = &g; } else { maxPtr = &b; }
        midPtr = (&r == minPtr || &r == maxPtr) ? nullptr : &r;
        if (!midPtr) midPtr = (&g == minPtr || &g == maxPtr) ? &b : &g;
        mid = *midPtr;
        *midPtr = ((mid - mn) * sat) / (mx - mn);
        *maxPtr = sat;
        *minPtr = 0.0f;
    } else {
        r = g = b = 0.0f;
    }
}
} // namespace detail

// Full-RGB blend (separable modes delegate per channel; Hue/Saturation/Color/
// Luminosity and Darker/Lighter Color operate on the whole pixel).
void blendRGB(float br, float bg, float bb, float sr, float sg, float sb,
                     BlendMode mode, float& outR, float& outG, float& outB) noexcept {
    switch (mode) {
        case BlendMode::Hue: {
            float r = sr, g = sg, b = sb;
            detail::setBlendSat(r, g, b, detail::blendSat(br, bg, bb));
            detail::setBlendLum(r, g, b, detail::blendLum(br, bg, bb));
            outR = r; outG = g; outB = b;
            return;
        }
        case BlendMode::Saturation: {
            float r = br, g = bg, b = bb;
            detail::setBlendSat(r, g, b, detail::blendSat(sr, sg, sb));
            detail::setBlendLum(r, g, b, detail::blendLum(br, bg, bb));
            outR = r; outG = g; outB = b;
            return;
        }
        case BlendMode::Color: {
            float r = sr, g = sg, b = sb;
            detail::setBlendLum(r, g, b, detail::blendLum(br, bg, bb));
            outR = r; outG = g; outB = b;
            return;
        }
        case BlendMode::Luminosity: {
            float r = br, g = bg, b = bb;
            detail::setBlendLum(r, g, b, detail::blendLum(sr, sg, sb));
            outR = r; outG = g; outB = b;
            return;
        }
        case BlendMode::DarkerColor: {
            const bool pickSrc = detail::blendLum(sr, sg, sb) < detail::blendLum(br, bg, bb);
            outR = pickSrc ? sr : br; outG = pickSrc ? sg : bg; outB = pickSrc ? sb : bb;
            return;
        }
        case BlendMode::LighterColor: {
            const bool pickSrc = detail::blendLum(sr, sg, sb) > detail::blendLum(br, bg, bb);
            outR = pickSrc ? sr : br; outG = pickSrc ? sg : bg; outB = pickSrc ? sb : bb;
            return;
        }
        default:
            outR = blendChannel(br, sr, mode);
            outG = blendChannel(bg, sg, mode);
            outB = blendChannel(bb, sb, mode);
            return;
    }
}

// Composite straight linear src (with layerOpacity & blendMode) over straight linear dst
void compositePixelLinear(float& dr, float& dg, float& db, float& da,
                                 float sr, float sg, float sb, float sa,
                                 float layerOpacity, BlendMode mode) noexcept {
    float effSa = std::clamp(sa * layerOpacity, 0.0f, 1.0f);
    if (effSa <= 0.0001f) return;

    if (mode == BlendMode::Add) {
        // Additive glow in linear space
        float outA = std::clamp(effSa + da * (1.0f - effSa), 0.0f, 1.0f);
        if (outA > 0.0001f) {
            dr = (dr * da + sr * effSa) / outA;
            dg = (dg * da + sg * effSa) / outA;
            db = (db * da + sb * effSa) / outA;
            da = outA;
        }
        return;
    }

    float br = sr, bg = sg, bb = sb;
    if (da > 0.0001f) blendRGB(dr, dg, db, sr, sg, sb, mode, br, bg, bb);

    // Porter-Duff SrcOver with blended RGB where both src & dst overlap
    float outA = effSa + da * (1.0f - effSa);
    if (outA > 0.0001f) {
        float srcWeight = effSa * (1.0f - da);
        float overlapWeight = effSa * da;
        float dstWeight = da * (1.0f - effSa);
        dr = (sr * srcWeight + br * overlapWeight + dr * dstWeight) / outA;
        dg = (sg * srcWeight + bg * overlapWeight + dg * dstWeight) / outA;
        db = (sb * srcWeight + bb * overlapWeight + db * dstWeight) / outA;
        da = outA;
    }
}

} // namespace canvas
