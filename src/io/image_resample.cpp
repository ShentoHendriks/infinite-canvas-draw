#include "io/project_io_internal.hpp"
#include <algorithm>
#include <cmath>

namespace canvas {

float lanczos2(float t)
{
    if (t == 0.0f) return 1.0f;
    if (t <= -2.0f || t >= 2.0f) return 0.0f;
    const float x = 3.141592653589793f * t;
    const float sincX = std::sin(x) / x;
    const float sincX2 = std::sin(x / 2.0f) / (x / 2.0f);
    return sincX * sincX2;
}

static AxisKernel buildAxisKernel(float centre, float filterScale, int32_t srcCount)
{
    const float scale = std::max(1.0f, filterScale);
    const float radius = 2.0f * scale;
    const int32_t lo = std::max(0, static_cast<int32_t>(std::floor(centre - 0.5f - radius)));
    const int32_t hi = std::min(srcCount - 1, static_cast<int32_t>(std::ceil(centre - 0.5f + radius)));
    AxisKernel kernel;
    if (hi < lo) return kernel;
    kernel.first = lo;
    kernel.weights.reserve(static_cast<size_t>(hi - lo + 1));
    float sum = 0.0f;
    for (int32_t i = lo; i <= hi; ++i) {
        const float w = lanczos2(((static_cast<float>(i) + 0.5f) - centre) / scale);
        kernel.weights.push_back(w);
        sum += w;
    }
    if (sum != 0.0f) {
        const float inv = 1.0f / sum;
        for (float& w : kernel.weights) w *= inv;
    }
    return kernel;
}

std::vector<float> resamplePremultiplied(const std::vector<float>& src, int32_t srcW, int32_t srcH,
                                         int32_t dstW, int32_t dstH,
                                         const std::vector<float>& centreX, const std::vector<float>& centreY,
                                         float scaleX, float scaleY)
{
    std::vector<AxisKernel> kx(static_cast<size_t>(dstW)), ky(static_cast<size_t>(dstH));
    for (int32_t x = 0; x < dstW; ++x) kx[static_cast<size_t>(x)] = buildAxisKernel(centreX[static_cast<size_t>(x)], scaleX, srcW);
    for (int32_t y = 0; y < dstH; ++y) ky[static_cast<size_t>(y)] = buildAxisKernel(centreY[static_cast<size_t>(y)], scaleY, srcH);

    std::vector<float> tmp(static_cast<size_t>(dstW) * static_cast<size_t>(srcH) * 4u, 0.0f);
    for (int32_t y = 0; y < srcH; ++y) {
        const float* srcRow = &src[static_cast<size_t>(y) * static_cast<size_t>(srcW) * 4u];
        float* tmpRow = &tmp[static_cast<size_t>(y) * static_cast<size_t>(dstW) * 4u];
        for (int32_t x = 0; x < dstW; ++x) {
            const AxisKernel& k = kx[static_cast<size_t>(x)];
            float pr = 0.0f, pg = 0.0f, pb = 0.0f, pa = 0.0f;
            for (size_t t = 0; t < k.weights.size(); ++t) {
                const size_t idx = static_cast<size_t>(k.first + static_cast<int32_t>(t)) * 4u;
                const float a = std::clamp(srcRow[idx + 3], 0.0f, 1.0f);
                const float w = k.weights[t];
                pr += srcRow[idx + 0] * a * w;
                pg += srcRow[idx + 1] * a * w;
                pb += srcRow[idx + 2] * a * w;
                pa += a * w;
            }
            tmpRow[static_cast<size_t>(x) * 4u + 0] = pr;
            tmpRow[static_cast<size_t>(x) * 4u + 1] = pg;
            tmpRow[static_cast<size_t>(x) * 4u + 2] = pb;
            tmpRow[static_cast<size_t>(x) * 4u + 3] = pa;
        }
    }

    std::vector<float> dst(static_cast<size_t>(dstW) * static_cast<size_t>(dstH) * 4u, 0.0f);
    for (int32_t y = 0; y < dstH; ++y) {
        const AxisKernel& k = ky[static_cast<size_t>(y)];
        float* dstRow = &dst[static_cast<size_t>(y) * static_cast<size_t>(dstW) * 4u];
        for (size_t t = 0; t < k.weights.size(); ++t) {
            const float* tmpRow = &tmp[static_cast<size_t>(k.first + static_cast<int32_t>(t)) * static_cast<size_t>(dstW) * 4u];
            const float w = k.weights[t];
            for (size_t i = 0; i < static_cast<size_t>(dstW) * 4u; ++i) dstRow[i] += tmpRow[i] * w;
        }
    }
    return dst;
}

void sharpenPremultiplied(std::vector<float>& img, int32_t w, int32_t h, float magnification)
{
    float amount = 0.0f, sigma = 0.0f;
    if (magnification > 1.15f) {
        amount = 0.85f * (magnification - 1.0f) / magnification;
        sigma = std::clamp(0.55f * magnification, 0.9f, 6.0f);
    } else if (magnification > 0.45f) {
        amount = 0.30f;
        sigma = 1.0f;
    } else {
        return;
    }
    const int32_t radius = std::max(1, static_cast<int32_t>(std::ceil(3.0f * sigma)));
    std::vector<float> kernel(static_cast<size_t>(2 * radius + 1));
    float kSum = 0.0f;
    for (int32_t i = -radius; i <= radius; ++i) {
        const float v = std::exp(-static_cast<float>(i * i) / (2.0f * sigma * sigma));
        kernel[static_cast<size_t>(i + radius)] = v;
        kSum += v;
    }
    for (float& v : kernel) v /= kSum;

    const size_t rowPx = static_cast<size_t>(w) * 4u;
    std::vector<float> blur(img.size(), 0.0f), tmp(img.size(), 0.0f);
    for (int32_t y = 0; y < h; ++y) { // horizontal
        const float* srcRow = &img[static_cast<size_t>(y) * rowPx];
        float* tmpRow = &tmp[static_cast<size_t>(y) * rowPx];
        for (int32_t x = 0; x < w; ++x) {
            float acc[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            for (int32_t t = -radius; t <= radius; ++t) {
                const int32_t sx = std::clamp(x + t, 0, w - 1);
                const float kw = kernel[static_cast<size_t>(t + radius)];
                const float* px = srcRow + static_cast<size_t>(sx) * 4u;
                acc[0] += px[0] * kw; acc[1] += px[1] * kw; acc[2] += px[2] * kw; acc[3] += px[3] * kw;
            }
            float* dstPx = tmpRow + static_cast<size_t>(x) * 4u;
            dstPx[0] = acc[0]; dstPx[1] = acc[1]; dstPx[2] = acc[2]; dstPx[3] = acc[3];
        }
    }
    for (int32_t y = 0; y < h; ++y) { // vertical
        float* blurRow = &blur[static_cast<size_t>(y) * rowPx];
        for (int32_t x = 0; x < w; ++x) {
            float acc[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            for (int32_t t = -radius; t <= radius; ++t) {
                const int32_t sy = std::clamp(y + t, 0, h - 1);
                const float kw = kernel[static_cast<size_t>(t + radius)];
                const float* px = &tmp[static_cast<size_t>(sy) * rowPx + static_cast<size_t>(x) * 4u];
                acc[0] += px[0] * kw; acc[1] += px[1] * kw; acc[2] += px[2] * kw; acc[3] += px[3] * kw;
            }
            float* dstPx = blurRow + static_cast<size_t>(x) * 4u;
            dstPx[0] = acc[0]; dstPx[1] = acc[1]; dstPx[2] = acc[2]; dstPx[3] = acc[3];
        }
    }
    for (size_t i = 0; i < img.size(); ++i) {
        img[i] = std::clamp(img[i] + amount * (img[i] - blur[i]), 0.0f, 1.0f);
    }
}

void unpremultiplyInPlace(std::vector<float>& img)
{
    for (size_t i = 0; i + 3 < img.size(); i += 4) {
        const float a = std::clamp(img[i + 3], 0.0f, 1.0f);
        img[i + 3] = a;
        if (a > 1e-5f) {
            img[i + 0] = std::clamp(img[i + 0] / a, 0.0f, 1.0f);
            img[i + 1] = std::clamp(img[i + 1] / a, 0.0f, 1.0f);
            img[i + 2] = std::clamp(img[i + 2] / a, 0.0f, 1.0f);
        } else {
            img[i + 0] = img[i + 1] = img[i + 2] = 0.0f;
        }
    }
}

} // namespace canvas
