#include "io/project_io_internal.hpp"
#include "core/text_renderer.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace canvas {

bool prepareScaledExportSources(const Document& doc, float textScale, ScaledExportSources& out)
{
    out.textLayers.resize(doc.layers().size());
    out.textScale = std::max(1.0f, textScale);
    bool any = false;
    for (size_t i = 0; i < doc.layers().size(); ++i) {
        const Layer& layer = *doc.layers()[i];
        if (!layer.visible) continue;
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
                              float& r, float& g, float& b, float& a)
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

static void sampleGridPremult(const SparseTileGrid& grid, float fx, float fy, float fsx, float fsy,
                       float& pr, float& pg, float& pb, float& pa)
{
    const float scX = std::max(1.0f, fsx), scY = std::max(1.0f, fsy);
    const float radX = 2.0f * scX, radY = 2.0f * scY;
    const int32_t x0 = static_cast<int32_t>(std::floor(fx - 0.5f - radX));
    const int32_t x1 = static_cast<int32_t>(std::ceil(fx - 0.5f + radX));
    const int32_t y0 = static_cast<int32_t>(std::floor(fy - 0.5f - radY));
    const int32_t y1 = static_cast<int32_t>(std::ceil(fy - 0.5f + radY));
    pr = pg = pb = pa = 0.0f;
    float wSum = 0.0f;
    for (int32_t sy = y0; sy <= y1; ++sy) {
        const float wy = lanczos2(((static_cast<float>(sy) + 0.5f) - fy) / scY);
        if (wy == 0.0f) continue;
        for (int32_t sx = x0; sx <= x1; ++sx) {
            const float w = wy * lanczos2(((static_cast<float>(sx) + 0.5f) - fx) / scX);
            if (w == 0.0f) continue;
            float r, g, b, a;
            grid.getPixel(sx, sy).toLinear(r, g, b, a);
            // Weight counts even for transparent taps (their premultiplied
            // terms vanish): normalizing only over opaque taps would dilate
            // semi-transparent edges. The grid is infinite, so wSum is the
            // full kernel sum.
            wSum += w;
            pr += r * a * w;
            pg += g * a * w;
            pb += b * a * w;
            pa += a * w;
        }
    }
    if (wSum != 0.0f) {
        const float inv = 1.0f / wSum;
        pr *= inv; pg *= inv; pb *= inv; pa *= inv;
    }
}

static void sampleGridBilinearPremult(const SparseTileGrid& grid, float gx, float gy,
                               float& pr, float& pg, float& pb, float& pa)
{
    const float fx = gx - 0.5f, fy = gy - 0.5f;
    const int32_t x0 = static_cast<int32_t>(std::floor(fx));
    const int32_t y0 = static_cast<int32_t>(std::floor(fy));
    const float tx = fx - static_cast<float>(x0);
    const float ty = fy - static_cast<float>(y0);
    pr = pg = pb = pa = 0.0f;
    const int32_t xs[2] = {x0, x0 + 1};
    const int32_t ys[2] = {y0, y0 + 1};
    const float wx[2] = {1.0f - tx, tx};
    const float wy[2] = {1.0f - ty, ty};
    for (int j = 0; j < 2; ++j) {
        for (int i = 0; i < 2; ++i) {
            const float w = wx[i] * wy[j];
            if (w == 0.0f) continue;
            float r, g, b, a;
            grid.getPixel(xs[i], ys[j]).toLinear(r, g, b, a);
            pr += r * a * w;
            pg += g * a * w;
            pb += b * a * w;
            pa += a * w;
        }
    }
}

static void sampleImageLayerPremult(const ImageLayerData& img, float fx, float fy, float fsx, float fsy,
                             float& pr, float& pg, float& pb, float& pa)
{
    pr = pg = pb = pa = 0.0f;
    const float boxX = std::floor(img.x), boxY = std::floor(img.y);
    const float boxW = std::max(1.0f, std::round(img.width));
    const float boxH = std::max(1.0f, std::round(img.height));
    const float sx = (fx - boxX) * static_cast<float>(img.srcW) / boxW;
    const float sy = (fy - boxY) * static_cast<float>(img.srcH) / boxH;
    const float fsSrcX = std::abs(fsx) * static_cast<float>(img.srcW) / boxW;
    const float fsSrcY = std::abs(fsy) * static_cast<float>(img.srcH) / boxH;
    const float scX = std::max(1.0f, fsSrcX), scY = std::max(1.0f, fsSrcY);
    const float radX = 2.0f * scX, radY = 2.0f * scY;
    const int32_t x0 = std::max(0, static_cast<int32_t>(std::floor(sx - 0.5f - radX)));
    const int32_t x1 = std::min(img.srcW - 1, static_cast<int32_t>(std::ceil(sx - 0.5f + radX)));
    const int32_t y0 = std::max(0, static_cast<int32_t>(std::floor(sy - 0.5f - radY)));
    const int32_t y1 = std::min(img.srcH - 1, static_cast<int32_t>(std::ceil(sy - 0.5f + radY)));
    if (x1 < x0 || y1 < y0) return;
    float wSum = 0.0f;
    for (int32_t yy = y0; yy <= y1; ++yy) {
        const float wy = lanczos2(((static_cast<float>(yy) + 0.5f) - sy) / scY);
        if (wy == 0.0f) continue;
        const uint8_t* srcRow = &img.srcRGBA[static_cast<size_t>(yy) * static_cast<size_t>(img.srcW) * 4u];
        for (int32_t xx = x0; xx <= x1; ++xx) {
            const float w = wy * lanczos2(((static_cast<float>(xx) + 0.5f) - sx) / scX);
            if (w == 0.0f) continue;
            const size_t idx = static_cast<size_t>(xx) * 4u;
            const float a = static_cast<float>(srcRow[idx + 3]) / 255.0f;
            // In-bounds taps count toward normalization even when transparent
            // (hard box edge preserved by the in-bounds tap range itself);
            // their premultiplied terms are zero.
            wSum += w;
            pr += srgbToLinear(static_cast<float>(srcRow[idx + 0]) / 255.0f) * a * w;
            pg += srgbToLinear(static_cast<float>(srcRow[idx + 1]) / 255.0f) * a * w;
            pb += srgbToLinear(static_cast<float>(srcRow[idx + 2]) / 255.0f) * a * w;
            pa += a * w;
        }
    }
    if (wSum != 0.0f) {
        const float inv = 1.0f / wSum;
        pr *= inv; pg *= inv; pb *= inv; pa *= inv;
    }
}

void compositeExportPixel(const Document& doc, const ScaledExportSources& scaled,
                          float fx, float fy, float fsx, float fsy,
                          float& r, float& g, float& b, float& a)
{
    r = g = b = a = 0.0f;
    for (size_t i = 0; i < doc.layers().size(); ++i) {
        const Layer& layer = *doc.layers()[i];
        if (!layer.visible || layer.opacity <= 0.0001f) continue;
        float pr, pg, pb, pa;
        if (layer.imageData.isImageLayer && layer.imageData.srcW > 0 && layer.imageData.width > 0.0f &&
            layer.imageData.srcRGBA.size() ==
                static_cast<size_t>(layer.imageData.srcW) * static_cast<size_t>(layer.imageData.srcH) * 4u) {
            sampleImageLayerPremult(layer.imageData, fx, fy, fsx, fsy, pr, pg, pb, pa);
        } else if (scaled.textLayers[i]) {
            sampleGridBilinearPremult(scaled.textLayers[i]->grid, fx * scaled.textScale,
                                      fy * scaled.textScale, pr, pg, pb, pa);
        } else {
            sampleGridPremult(layer.grid, fx, fy, fsx, fsy, pr, pg, pb, pa);
        }
        float sr, sg, sb, sa;
        premultToStraight(pr, pg, pb, pa, sr, sg, sb, sa);
        compositePixelLinear(r, g, b, a, sr, sg, sb, sa, layer.opacity, layer.blendMode);
    }
}

} // namespace canvas
