#include "io/project_io_internal.hpp"
#include "core/text_renderer.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace canvas {

static float lanczos2(float t) noexcept
{
    if (t == 0.0f) return 1.0f;
    if (t <= -2.0f || t >= 2.0f) return 0.0f;
    const float x = 3.141592653589793f * t;
    const float sincX = std::sin(x) / x;
    const float sincX2 = std::sin(x / 2.0f) / (x / 2.0f);
    return sincX * sincX2;
}

bool prepareScaledExportSources(const Document& doc, float textScale, ScaledExportSources& out,
                                uint64_t onlyFrameId)
{
    out.textLayers.resize(doc.layers().size());
    out.textScale = std::max(1.0f, textScale);
    bool any = false;
    for (size_t i = 0; i < doc.layers().size(); ++i) {
        if (!doc.layerShownInComposite(i, onlyFrameId)) continue;
        const Layer& layer = *doc.layers()[i];
        const auto& img = layer.imageData;
        if (img.isImageLayer && img.srcW > 0 && img.srcH > 0 &&
            img.srcRGBA.size() == static_cast<size_t>(img.srcW) * static_cast<size_t>(img.srcH) * 4u &&
            img.width > 0.0f && img.height > 0.0f) {
            any = true;
        }
        if (layer.textData.isTextLayer) {
            any = true;
            if (out.textScale > 1.0f) {
                auto clone = cloneLayerDeep(layer);
                clone->textData.x *= out.textScale;
                clone->textData.y *= out.textScale;
                clone->textData.fontSize *= out.textScale;
                if (rasterizeTextLayer(*clone)) out.textLayers[i] = std::move(clone);
            }
        }
    }
    return any;
}

static void premultToStraight(float pr, float pg, float pb, float pa,
                              float& r, float& g, float& b, float& a) noexcept
{
    a = std::clamp(pa, 0.0f, 1.0f);
    if (a > 1e-5f) {
        r = std::clamp(pr / a, 0.0f, 1.0f);
        g = std::clamp(pg / a, 0.0f, 1.0f);
        b = std::clamp(pb / a, 0.0f, 1.0f);
    } else {
        r = g = b = 0.0f;
    }
}

// Matches GPU fast-path blending (tile_quad.frag.glsl + UNORM swapchain):
// each layer's straight linear color is converted to sRGB first, then
// premultiplied-blended onto the sRGB destination.
static void compositeLayerSrgbPremult(float& dR, float& dG, float& dB, float& dA,
                                      float srLin, float sgLin, float sbLin, float sa,
                                      float opacity, BlendMode mode) noexcept
{
    const float a = std::clamp(sa * opacity, 0.0f, 1.0f);
    if (a <= 1e-5f) return;
    const float sR = linearToSrgb(srLin) * a;
    const float sG = linearToSrgb(sgLin) * a;
    const float sB = linearToSrgb(sbLin) * a;
    const float invA = 1.0f - a;
    const float invDA = 1.0f - dA;
    switch (mode) {
        case BlendMode::Multiply:
            dR = sR * dR + sR * invDA + dR * invA;
            dG = sG * dG + sG * invDA + dG * invA;
            dB = sB * dB + sB * invDA + dB * invA;
            dA = a + dA * invA;
            break;
        case BlendMode::Screen:
            dR = sR + dR * (1.0f - sR);
            dG = sG + dG * (1.0f - sG);
            dB = sB + dB * (1.0f - sB);
            dA = a + dA * invA;
            break;
        case BlendMode::Add:
            dR = std::clamp(sR + dR, 0.0f, 1.0f);
            dG = std::clamp(sG + dG, 0.0f, 1.0f);
            dB = std::clamp(sB + dB, 0.0f, 1.0f);
            dA = std::clamp(a + dA, 0.0f, 1.0f);
            break;
        default: // Normal
            dR = sR + dR * invA;
            dG = sG + dG * invA;
            dB = sB + dB * invA;
            dA = a + dA * invA;
            break;
    }
}

static void sampleGridNearest(const SparseTileGrid& grid, float fx, float fy,
                              float& r, float& g, float& b, float& a)
{
    const int32_t sx = static_cast<int32_t>(std::floor(fx));
    const int32_t sy = static_cast<int32_t>(std::floor(fy));
    grid.getPixel(sx, sy).toLinear(r, g, b, a);
}

static void sampleImageLayerLinear(const ImageLayerData& img, float fx, float fy, float fsx, float fsy,
                                   float& r, float& g, float& b, float& a)
{
    r = g = b = a = 0.0f;
    const float boxX = std::floor(img.x), boxY = std::floor(img.y);
    const float boxW = std::max(1.0f, std::round(img.width));
    const float boxH = std::max(1.0f, std::round(img.height));
    const float sx = (fx - boxX) * static_cast<float>(img.srcW) / boxW;
    const float sy = (fy - boxY) * static_cast<float>(img.srcH) / boxH;
    if (sx < 0.0f || sy < 0.0f ||
        sx >= static_cast<float>(img.srcW) || sy >= static_cast<float>(img.srcH)) {
        return;
    }

    const float fsSrcX = std::abs(fsx) * static_cast<float>(img.srcW) / boxW;
    const float fsSrcY = std::abs(fsy) * static_cast<float>(img.srcH) / boxH;

    // Magnifying or 1:1 against the native image source: exact nearest-neighbor
    // so native source pixels stay crisp with zero blur, ringing, or halos.
    if (fsSrcX <= 1.0f && fsSrcY <= 1.0f) {
        const int32_t ix = std::clamp(static_cast<int32_t>(std::floor(sx)), 0, img.srcW - 1);
        const int32_t iy = std::clamp(static_cast<int32_t>(std::floor(sy)), 0, img.srcH - 1);
        const size_t idx = (static_cast<size_t>(iy) * static_cast<size_t>(img.srcW) +
                            static_cast<size_t>(ix)) * 4u;
        r = srgbToLinear(static_cast<float>(img.srcRGBA[idx + 0]) / 255.0f);
        g = srgbToLinear(static_cast<float>(img.srcRGBA[idx + 1]) / 255.0f);
        b = srgbToLinear(static_cast<float>(img.srcRGBA[idx + 2]) / 255.0f);
        a = static_cast<float>(img.srcRGBA[idx + 3]) / 255.0f;
        return;
    }

    // Source image is higher resolution than the output grid: clean anti-aliased
    // Lanczos-2 downsampling (no sharpening).
    const float scX = std::max(1.0f, fsSrcX), scY = std::max(1.0f, fsSrcY);
    const float radX = 2.0f * scX, radY = 2.0f * scY;
    const int32_t x0 = std::max(0, static_cast<int32_t>(std::floor(sx - 0.5f - radX)));
    const int32_t x1 = std::min(img.srcW - 1, static_cast<int32_t>(std::ceil(sx - 0.5f + radX)));
    const int32_t y0 = std::max(0, static_cast<int32_t>(std::floor(sy - 0.5f - radY)));
    const int32_t y1 = std::min(img.srcH - 1, static_cast<int32_t>(std::ceil(sy - 0.5f + radY)));
    if (x1 < x0 || y1 < y0) return;
    float pr = 0.0f, pg = 0.0f, pb = 0.0f, pa = 0.0f, wSum = 0.0f;
    for (int32_t yy = y0; yy <= y1; ++yy) {
        const float wy = lanczos2(((static_cast<float>(yy) + 0.5f) - sy) / scY);
        if (wy == 0.0f) continue;
        const uint8_t* srcRow = &img.srcRGBA[static_cast<size_t>(yy) * static_cast<size_t>(img.srcW) * 4u];
        for (int32_t xx = x0; xx <= x1; ++xx) {
            const float w = wy * lanczos2(((static_cast<float>(xx) + 0.5f) - sx) / scX);
            if (w == 0.0f) continue;
            const size_t idx = static_cast<size_t>(xx) * 4u;
            const float sa = static_cast<float>(srcRow[idx + 3]) / 255.0f;
            wSum += w;
            pr += srgbToLinear(static_cast<float>(srcRow[idx + 0]) / 255.0f) * sa * w;
            pg += srgbToLinear(static_cast<float>(srcRow[idx + 1]) / 255.0f) * sa * w;
            pb += srgbToLinear(static_cast<float>(srcRow[idx + 2]) / 255.0f) * sa * w;
            pa += sa * w;
        }
    }
    if (wSum != 0.0f) {
        const float inv = 1.0f / wSum;
        premultToStraight(pr * inv, pg * inv, pb * inv, pa * inv, r, g, b, a);
    }
}

void compositeExportPixel(const Document& doc, const ScaledExportSources& scaled,
                          float fx, float fy, float fsx, float fsy,
                          float& r, float& g, float& b, float& a,
                          uint64_t onlyFrameId)
{
    r = g = b = a = 0.0f;
    for (size_t i = 0; i < doc.layers().size(); ++i) {
        if (!doc.layerShownInComposite(i, onlyFrameId)) continue;
        const Layer& layer = *doc.layers()[i];
        if (layer.opacity <= 0.0001f) continue;
        float sr = 0.0f, sg = 0.0f, sb = 0.0f, sa = 0.0f;
        if (layer.imageData.isImageLayer && layer.imageData.srcW > 0 && layer.imageData.width > 0.0f &&
            layer.imageData.srcRGBA.size() ==
                static_cast<size_t>(layer.imageData.srcW) * static_cast<size_t>(layer.imageData.srcH) * 4u) {
            sampleImageLayerLinear(layer.imageData, fx, fy, fsx, fsy, sr, sg, sb, sa);
        } else if (scaled.textLayers[i]) {
            sampleGridNearest(scaled.textLayers[i]->grid,
                              fx * scaled.textScale, fy * scaled.textScale, sr, sg, sb, sa);
        } else {
            sampleGridNearest(layer.grid, fx, fy, sr, sg, sb, sa);
        }
        compositePixelLinear(r, g, b, a, sr, sg, sb, sa, layer.opacity, layer.blendMode);
    }
}

void compositeExportPixelSrgb(const Document& doc, const ScaledExportSources& scaled,
                              float fx, float fy, float fsx, float fsy,
                              float& r, float& g, float& b, float& a,
                              uint64_t onlyFrameId)
{
    float dR = 0.0f, dG = 0.0f, dB = 0.0f, dA = 0.0f;
    for (size_t i = 0; i < doc.layers().size(); ++i) {
        if (!doc.layerShownInComposite(i, onlyFrameId)) continue;
        const Layer& layer = *doc.layers()[i];
        if (layer.opacity <= 0.0001f) continue;
        float sr = 0.0f, sg = 0.0f, sb = 0.0f, sa = 0.0f;
        if (layer.imageData.isImageLayer && layer.imageData.srcW > 0 && layer.imageData.width > 0.0f &&
            layer.imageData.srcRGBA.size() ==
                static_cast<size_t>(layer.imageData.srcW) * static_cast<size_t>(layer.imageData.srcH) * 4u) {
            sampleImageLayerLinear(layer.imageData, fx, fy, fsx, fsy, sr, sg, sb, sa);
        } else if (scaled.textLayers[i]) {
            sampleGridNearest(scaled.textLayers[i]->grid,
                              fx * scaled.textScale, fy * scaled.textScale, sr, sg, sb, sa);
        } else {
            sampleGridNearest(layer.grid, fx, fy, sr, sg, sb, sa);
        }
        compositeLayerSrgbPremult(dR, dG, dB, dA, sr, sg, sb, sa, layer.opacity, layer.blendMode);
    }
    premultToStraight(dR, dG, dB, dA, r, g, b, a);
}

std::vector<float> compositeRegionSrgb(const Document& doc, int32_t x, int32_t y, int32_t w, int32_t h,
                                       uint64_t onlyFrameId)
{
    std::vector<float> out(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u, 0.0f);
    if (w <= 0 || h <= 0) return out;

    const int32_t minTx = floorDivTile(x);
    const int32_t maxTx = floorDivTile(x + w - 1);
    const int32_t minTy = floorDivTile(y);
    const int32_t maxTy = floorDivTile(y + h - 1);

    for (size_t li = 0; li < doc.layers().size(); ++li) {
        if (!doc.layerShownInComposite(li, onlyFrameId)) continue;
        const Layer& layer = *doc.layers()[li];
        if (layer.opacity <= 0.0001f) continue;

        for (int32_t ty = minTy; ty <= maxTy; ++ty) {
            const int32_t tileY0 = ty * kTileSize;
            const int32_t yStart = std::max(y, tileY0);
            const int32_t yEnd = std::min(y + h - 1, tileY0 + kTileSize - 1);
            for (int32_t tx = minTx; tx <= maxTx; ++tx) {
                const auto* px = layer.grid.getTilePixelsAny(TileKey{tx, ty});
                if (!px) continue;
                const int32_t tileX0 = tx * kTileSize;
                const int32_t xStart = std::max(x, tileX0);
                const int32_t xEnd = std::min(x + w - 1, tileX0 + kTileSize - 1);
                for (int32_t wy = yStart; wy <= yEnd; ++wy) {
                    const size_t srcRow = static_cast<size_t>(wy - tileY0) * kTileSize;
                    const size_t dstRow = static_cast<size_t>(wy - y) * static_cast<size_t>(w);
                    for (int32_t wx = xStart; wx <= xEnd; ++wx) {
                        const RGBA16F& sp = (*px)[srcRow + static_cast<size_t>(wx - tileX0)];
                        if (sp.a == 0) continue;
                        float sr, sg, sb, sa;
                        sp.toLinear(sr, sg, sb, sa);
                        const size_t dIdx = (dstRow + static_cast<size_t>(wx - x)) * 4u;
                        compositeLayerSrgbPremult(out[dIdx + 0], out[dIdx + 1], out[dIdx + 2], out[dIdx + 3],
                                                  sr, sg, sb, sa, layer.opacity, layer.blendMode);
                    }
                }
            }
        }
    }

    for (size_t i = 0; i + 3 < out.size(); i += 4) {
        float r, g, b, a;
        premultToStraight(out[i + 0], out[i + 1], out[i + 2], out[i + 3], r, g, b, a);
        out[i + 0] = r;
        out[i + 1] = g;
        out[i + 2] = b;
        out[i + 3] = a;
    }
    return out;
}

} // namespace canvas
