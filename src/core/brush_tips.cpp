#include "core/brush_engine.hpp"
#include <algorithm>
#include <cmath>

namespace canvas {

float BrushEngine::tipLobe(BrushTipKind tip, float theta) noexcept
{
    switch (tip) {
        case BrushTipKind::GraphitePencil:
            return 1.0f + 0.16f * std::sin(theta * 3.0f + 0.7f)
                        + 0.11f * std::cos(theta * 5.0f - 1.3f)
                        + 0.08f * std::sin(theta * 7.0f + 2.1f);
        case BrushTipKind::Graphite6B:
            return 1.0f + 0.18f * std::cos(theta * 2.0f + 0.4f)
                        + 0.12f * std::sin(theta * 4.0f - 0.9f)
                        + 0.09f * std::cos(theta * 6.0f + 1.5f);
        case BrushTipKind::GraphiteMech:
            return 1.0f + 0.05f * std::sin(theta * 4.0f + 0.3f)
                        + 0.04f * std::cos(theta * 7.0f - 0.8f);
        default:
            return 1.0f;
    }
}

float BrushEngine::sampleCustomTipAlpha(const BrushTipBitmap& tip, float rx, float ry) noexcept
{
    const float u = std::clamp(rx * 0.5f + 0.5f, 0.0f, 1.0f);
    const float v = std::clamp(ry * 0.5f + 0.5f, 0.0f, 1.0f);
    const float fx = u * static_cast<float>(tip.width - 1);
    const float fy = v * static_cast<float>(tip.height - 1);
    const int32_t x0 = static_cast<int32_t>(std::floor(fx));
    const int32_t y0 = static_cast<int32_t>(std::floor(fy));
    const float tx = fx - static_cast<float>(x0);
    const float ty = fy - static_cast<float>(y0);
    auto texel = [&](int32_t x, int32_t y) {
        x = std::clamp(x, 0, tip.width - 1);
        y = std::clamp(y, 0, tip.height - 1);
        return static_cast<float>(tip.alpha[static_cast<size_t>(y) * tip.width + x]);
    };
    auto cubic = [](float p0, float p1, float p2, float p3, float t) {
        return 0.5f * ((2.0f * p1) + (-p0 + p2) * t +
                       (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t * t +
                       (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t * t * t);
    };
    float rows[4];
    for (int32_t j = -1; j <= 2; ++j) {
        rows[j + 1] = cubic(texel(x0 - 1, y0 + j), texel(x0, y0 + j),
                            texel(x0 + 1, y0 + j), texel(x0 + 2, y0 + j), tx);
    }
    const float value = cubic(rows[0], rows[1], rows[2], rows[3], ty);
    return std::clamp(value / 255.0f, 0.0f, 1.0f);
}

const BrushEngine::TipIntegralEntry* BrushEngine::integralFor(const std::shared_ptr<const BrushTipBitmap>& holder)
{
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

float BrushEngine::textureMaskCombine(int blendMode, float v, float t, float d) noexcept
{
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

float BrushEngine::textureCombine(int blendMode, float v, float t, float d, bool legacyTip) noexcept
{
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

float BrushEngine::textureValue(const BrushSettings& b, float sampleX, float sampleY)
{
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

float BrushEngine::sampleTipBox(const TipIntegralEntry& e, float fx, float fy,
                              float halfW, float halfH)
{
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

float BrushEngine::hashNoise(int32_t x, int32_t y) noexcept
{
    uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= (h >> 16);
    return static_cast<float>(h & 0xFFFFu) / 65535.0f;
}

float BrushEngine::smoothNoise2D(float x, float y) noexcept
{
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

float BrushEngine::paperTooth(int32_t px, int32_t py) noexcept
{
    float fx = static_cast<float>(px);
    float fy = static_cast<float>(py);
    float coarse = smoothNoise2D(fx * 0.20f, fy * 0.20f); // ~5px cold-press tooth
    float medium = smoothNoise2D(fx * 0.45f + 17.3f, fy * 0.45f - 9.1f); // ~2.2px weave
    float micro  = hashNoise(px, py); // 1px fiber speckle
    return 0.50f * coarse + 0.32f * medium + 0.18f * micro;
}

float BrushEngine::evalTipMask(BrushTipKind tip, float rx, float ry, float dist, float hardness, float pressure, int32_t px, int32_t py, float subX , float subY ) noexcept
{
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
            float lobe = tipLobe(tip, theta);
            float dEff = dist / lobe;
            if (dEff >= 1.0f) return 0.0f;

            float coreStart = hardness * 0.62f;
            float radial = (dEff <= coreStart) ? 1.0f : 1.0f - [&]() noexcept {
                float t = std::clamp((dEff - coreStart) / (1.0f - coreStart), 0.0f, 1.0f);
                return t * t * (3.0f - 2.0f * t);
            }();

            float fx = static_cast<float>(px) + subX;
            float fy = static_cast<float>(py) + subY;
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
            float lobe = tipLobe(tip, theta);
            float dEff = dist / lobe;
            if (dEff >= 1.0f) return 0.0f;

            float coreStart = hardness * 0.50f;
            float radial = (dEff <= coreStart) ? 1.0f : 1.0f - [&]() noexcept {
                float t = std::clamp((dEff - coreStart) / (1.0f - coreStart), 0.0f, 1.0f);
                return t * t * (3.0f - 2.0f * t);
            }();

            float fx = static_cast<float>(px) + subX;
            float fy = static_cast<float>(py) + subY;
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
            float lobe = tipLobe(tip, theta);
            float dEff = dist / lobe;
            if (dEff >= 1.0f) return 0.0f;

            float coreStart = hardness * 0.78f;
            float radial = (dEff <= coreStart) ? 1.0f : 1.0f - [&]() noexcept {
                float t = std::clamp((dEff - coreStart) / (1.0f - coreStart), 0.0f, 1.0f);
                return t * t * (3.0f - 2.0f * t);
            }();

            float fx = static_cast<float>(px) + subX;
            float fy = static_cast<float>(py) + subY;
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

} // namespace canvas
