#include "io/project_io.hpp"
#include "io/project_io_internal.hpp"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#include <webp/encode.h>
#include <webp/decode.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>

namespace canvas {

namespace fs = std::filesystem;

static bool writePDFFromRGB8(const std::string& path, int32_t w, int32_t h, const std::vector<uint8_t>& rgb8)
{
    std::ofstream out(path, std::ios::binary);
    if (!out || w <= 0 || h <= 0 || rgb8.size() != static_cast<size_t>(w) * h * 3u) return false;

    std::vector<size_t> offsets;
    auto writeStr = [&](const std::string& s) { out.write(s.data(), static_cast<std::streamsize>(s.size())); };
    auto curPos = [&]() -> size_t { return static_cast<size_t>(out.tellp()); };

    writeStr("%PDF-1.4\n%\xE2\xE3\xCF\xD3\n");

    offsets.push_back(curPos());
    writeStr("1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");

    offsets.push_back(curPos());
    writeStr("2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n");

    char buf[256];
    offsets.push_back(curPos());
    std::snprintf(buf, sizeof(buf),
                  "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] "
                  "/Resources << /XObject << /Im0 4 0 R >> >> /Contents 5 0 R >>\nendobj\n",
                  w, h);
    writeStr(buf);

    offsets.push_back(curPos());
    std::snprintf(buf, sizeof(buf),
                  "4 0 obj\n<< /Type /XObject /Subtype /Image /Width %d /Height %d "
                  "/ColorSpace /DeviceRGB /BitsPerComponent 8 /Length %zu >>\nstream\n",
                  w, h, rgb8.size());
    writeStr(buf);
    out.write(reinterpret_cast<const char*>(rgb8.data()), static_cast<std::streamsize>(rgb8.size()));
    writeStr("\nendstream\nendobj\n");

    std::snprintf(buf, sizeof(buf), "q %d 0 0 %d 0 0 cm /Im0 Do Q\n", w, h);
    std::string contentStream(buf);
    offsets.push_back(curPos());
    std::snprintf(buf, sizeof(buf), "5 0 obj\n<< /Length %zu >>\nstream\n", contentStream.size());
    writeStr(buf);
    writeStr(contentStream);
    writeStr("endstream\nendobj\n");

    size_t xrefPos = curPos();
    std::snprintf(buf, sizeof(buf), "xref\n0 %zu\n0000000000 65535 f \n", offsets.size() + 1);
    writeStr(buf);
    for (size_t off : offsets) {
        std::snprintf(buf, sizeof(buf), "%010zu 00000 n \n", off);
        writeStr(buf);
    }
    std::snprintf(buf, sizeof(buf),
                  "trailer\n<< /Size %zu /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n",
                  offsets.size() + 1, xrefPos);
    writeStr(buf);
    return static_cast<bool>(out);
}

static bool writeRGBA8ToFile(const std::string& path,
                      int32_t w, int32_t h,
                      const std::vector<uint8_t>& rgba8,
                      const float bgSRGB[3],
                      ExportImageFormat fmt,
                      int quality)
{
    if (fmt == ExportImageFormat::PNG8) {
        return stbi_write_png(path.c_str(), w, h, 4, rgba8.data(), w * 4) != 0;
    }
    if (fmt == ExportImageFormat::JPEG || fmt == ExportImageFormat::PDF) {
        const float bgR = bgSRGB ? std::clamp(bgSRGB[0], 0.0f, 1.0f) * 255.0f : 255.0f;
        const float bgG = bgSRGB ? std::clamp(bgSRGB[1], 0.0f, 1.0f) * 255.0f : 255.0f;
        const float bgB = bgSRGB ? std::clamp(bgSRGB[2], 0.0f, 1.0f) * 255.0f : 255.0f;
        std::vector<uint8_t> rgb8(static_cast<size_t>(w) * static_cast<size_t>(h) * 3u);
        for (size_t i = 0; i < static_cast<size_t>(w) * static_cast<size_t>(h); ++i) {
            float a = static_cast<float>(rgba8[i * 4 + 3]) / 255.0f;
            rgb8[i * 3 + 0] = static_cast<uint8_t>(std::round(rgba8[i * 4 + 0] * a + bgR * (1.0f - a)));
            rgb8[i * 3 + 1] = static_cast<uint8_t>(std::round(rgba8[i * 4 + 1] * a + bgG * (1.0f - a)));
            rgb8[i * 3 + 2] = static_cast<uint8_t>(std::round(rgba8[i * 4 + 2] * a + bgB * (1.0f - a)));
        }
        if (fmt == ExportImageFormat::PDF) {
            return writePDFFromRGB8(path, w, h, rgb8);
        }
        return stbi_write_jpg(path.c_str(), w, h, 3, rgb8.data(), std::clamp(quality, 1, 100)) != 0;
    }
    if (fmt == ExportImageFormat::WebP) {
        uint8_t* output = nullptr;
        size_t outSize = WebPEncodeRGBA(rgba8.data(), w, h, w * 4, static_cast<float>(std::clamp(quality, 1, 100)), &output);
        if (!output || outSize == 0) return false;
        std::ofstream f(path, std::ios::binary);
        bool ok = false;
        if (f) {
            f.write(reinterpret_cast<const char*>(output), static_cast<std::streamsize>(outSize));
            ok = static_cast<bool>(f);
        }
        WebPFree(output);
        return ok;
    }
    return false;
}

bool exportRegionImage(const Document& doc,
                       int32_t x, int32_t y, int32_t w, int32_t h,
                       const std::string& path,
                       ExportImageFormat fmt,
                       int quality,
                       const float bgSRGB[3],
                       int scale)
{
    if (w <= 0 || h <= 0) return false;
    const int s = std::clamp(scale, 1, 4);
    const int32_t outW = w * s;
    const int32_t outH = h * s;
    std::vector<float> linear;
    {
        // Image/text layers re-render at output resolution from their sources;
        // painted layers Lanczos-sample at identity when s==1, so 1x stays exact.
        ScaledExportSources scaled;
        if (prepareScaledExportSources(doc, static_cast<float>(s), scaled)) {
            const float invS = 1.0f / static_cast<float>(s);
            std::vector<float> premult(static_cast<size_t>(outW) * static_cast<size_t>(outH) * 4u, 0.0f);
            for (int32_t oy = 0; oy < outH; ++oy) {
                const float fy = static_cast<float>(y) + (static_cast<float>(oy) + 0.5f) * invS;
                for (int32_t ox = 0; ox < outW; ++ox) {
                    const float fx = static_cast<float>(x) + (static_cast<float>(ox) + 0.5f) * invS;
                    float r, g, b, a;
                    compositeExportPixel(doc, scaled, fx, fy, invS, invS, r, g, b, a);
                    const size_t idx = (static_cast<size_t>(oy) * static_cast<size_t>(outW) + static_cast<size_t>(ox)) * 4u;
                    premult[idx + 0] = r * a;
                    premult[idx + 1] = g * a;
                    premult[idx + 2] = b * a;
                    premult[idx + 3] = a;
                }
            }
            if (s > 1) sharpenPremultiplied(premult, outW, outH, static_cast<float>(s));
            unpremultiplyInPlace(premult);
            linear = std::move(premult);
        }
    }
    if (linear.empty()) linear = doc.compositeRegionLinear(x, y, w, h);
    if (s > 1 && linear.size() == static_cast<size_t>(w) * static_cast<size_t>(h) * 4u) {
        // 1x stays an exact copy; >1x goes through the Lanczos resampler plus
        // magnification-scaled output sharpening so enlarged edges stay crisp.
        std::vector<float> centreX(static_cast<size_t>(outW)), centreY(static_cast<size_t>(outH));
        const float invS = 1.0f / static_cast<float>(s);
        for (int32_t i = 0; i < outW; ++i) centreX[static_cast<size_t>(i)] = (static_cast<float>(i) + 0.5f) * invS;
        for (int32_t i = 0; i < outH; ++i) centreY[static_cast<size_t>(i)] = (static_cast<float>(i) + 0.5f) * invS;
        auto premult = resamplePremultiplied(linear, w, h, outW, outH, centreX, centreY, invS, invS);
        sharpenPremultiplied(premult, outW, outH, static_cast<float>(s));
        unpremultiplyInPlace(premult);
        linear = std::move(premult);
    }

    if (fmt == ExportImageFormat::PNG16) {
        return writePNG16(path, outW, outH, linear);
    }

    // Convert linear RGBA -> 8-bit sRGB RGBA
    std::vector<uint8_t> rgba8(static_cast<size_t>(outW) * static_cast<size_t>(outH) * 4u);
    for (size_t i = 0; i < static_cast<size_t>(outW) * static_cast<size_t>(outH); ++i) {
        rgba8[i * 4 + 0] = static_cast<uint8_t>(std::round(linearToSrgb(linear[i * 4 + 0]) * 255.0f));
        rgba8[i * 4 + 1] = static_cast<uint8_t>(std::round(linearToSrgb(linear[i * 4 + 1]) * 255.0f));
        rgba8[i * 4 + 2] = static_cast<uint8_t>(std::round(linearToSrgb(linear[i * 4 + 2]) * 255.0f));
        rgba8[i * 4 + 3] = static_cast<uint8_t>(std::round(std::clamp(linear[i * 4 + 3], 0.0f, 1.0f) * 255.0f));
    }

    const float whiteBg[3] = {1.0f, 1.0f, 1.0f};
    return writeRGBA8ToFile(path, outW, outH, rgba8, bgSRGB ? bgSRGB : whiteBg, fmt, quality);
}

bool exportArtboardImage(const Document& doc, size_t artboardIdx, const std::string& path,
                         ExportImageFormat fmt, int quality,
                         const float bgSRGB[3], int scale)
{
    if (artboardIdx >= doc.artboards().size()) return false;
    const auto& ab = doc.artboards()[artboardIdx];
    return exportRegionImage(doc, ab.x, ab.y, ab.width, ab.height, path, fmt, quality, bgSRGB, scale);
}

bool exportFullCanvasImage(const Document& doc, const std::string& path,
                           ExportImageFormat fmt, int quality,
                           const float bgSRGB[3], int scale)
{
    int32_t minX = 0, minY = 0, maxX = 0, maxY = 0;
    if (!doc.computeDocumentBounds(minX, minY, maxX, maxY)) return false;
    return exportRegionImage(doc, minX, minY, maxX - minX, maxY - minY, path, fmt, quality, bgSRGB, scale);
}

bool exportViewportImage(const Document& doc, const Camera& cam,
                         int32_t vpW, int32_t vpH, const float bgSRGB[3],
                         const std::string& path, ExportImageFormat fmt,
                         int quality, int scale)
{
    if (vpW <= 0 || vpH <= 0) return false;
    const int s = std::clamp(scale, 1, 4);
    const int32_t outW = vpW * s;
    const int32_t outH = vpH * s;
    const Vec2 vp{static_cast<float>(vpW), static_cast<float>(vpH)};
    const float invS = 1.0f / static_cast<float>(s);

    // Canvas-space step per output pixel along each screen axis. Its extent
    // along each canvas axis is the resampling footprint: zoomed out, a 1x
    // viewport export covers several canvas px per output px, so the kernel
    // must widen by that much or it aliases; a 4x export magnifies instead
    // and needs output sharpening. The old fixed bicubic point sample did neither.
    Vec2 origin = cam.screenToCanvas({0.0f, 0.0f}, vp);
    Vec2 stepXv = cam.screenToCanvas({invS, 0.0f}, vp);
    Vec2 stepYv = cam.screenToCanvas({0.0f, invS}, vp);
    stepXv.x -= origin.x; stepXv.y -= origin.y;
    stepYv.x -= origin.x; stepYv.y -= origin.y;
    const float footX = std::abs(stepXv.x) + std::abs(stepYv.x);
    const float footY = std::abs(stepXv.y) + std::abs(stepYv.y);
    const float det = stepXv.x * stepYv.y - stepXv.y * stepYv.x;
    const float magnification = (std::abs(det) > 1e-12f) ? 1.0f / std::sqrt(std::abs(det)) : 1.0f;

    // Canvas bounding box of the viewport corners, margined by the kernel
    // footprint so edge output pixels average the pixels just outside the
    // visible area too (correct anti-aliasing at the border).
    const int32_t margin = static_cast<int32_t>(std::ceil(2.0f * std::max({1.0f, footX, footY}))) + 2;
    Vec2 c0 = cam.screenToCanvas({0.0f, 0.0f}, vp);
    Vec2 c1 = cam.screenToCanvas({vp.x, 0.0f}, vp);
    Vec2 c2 = cam.screenToCanvas({vp.x, vp.y}, vp);
    Vec2 c3 = cam.screenToCanvas({0.0f, vp.y}, vp);
    const int32_t minX = static_cast<int32_t>(std::floor(std::min({c0.x, c1.x, c2.x, c3.x}))) - margin;
    const int32_t minY = static_cast<int32_t>(std::floor(std::min({c0.y, c1.y, c2.y, c3.y}))) - margin;
    const int32_t maxX = static_cast<int32_t>(std::ceil(std::max({c0.x, c1.x, c2.x, c3.x}))) + margin;
    const int32_t maxY = static_cast<int32_t>(std::ceil(std::max({c0.y, c1.y, c2.y, c3.y}))) + margin;
    const int32_t srcW = std::max(1, maxX - minX);
    const int32_t srcH = std::max(1, maxY - minY);

    auto linearSrc = doc.compositeRegionLinear(minX, minY, srcW, srcH);

    std::vector<float> premult;
    ScaledExportSources scaled;
    const bool useScaled = prepareScaledExportSources(doc, std::clamp(magnification, 1.0f, 8.0f), scaled);
    if (useScaled) {
        // Image/text layers re-rendered at output resolution (see region export).
        premult.assign(static_cast<size_t>(outW) * static_cast<size_t>(outH) * 4u, 0.0f);
        for (int32_t py = 0; py < outH; ++py) {
            const float screenY = (static_cast<float>(py) + 0.5f) * invS;
            for (int32_t px = 0; px < outW; ++px) {
                const float screenX = (static_cast<float>(px) + 0.5f) * invS;
                Vec2 cp = cam.screenToCanvas({screenX, screenY}, vp);
                float r, g, b, a;
                compositeExportPixel(doc, scaled, cp.x, cp.y, footX, footY, r, g, b, a);
                const size_t idx = (static_cast<size_t>(py) * static_cast<size_t>(outW) + static_cast<size_t>(px)) * 4u;
                premult[idx + 0] = r * a;
                premult[idx + 1] = g * a;
                premult[idx + 2] = b * a;
                premult[idx + 3] = a;
            }
        }
    } else if (std::abs(std::sin(cam.rotation)) < 1e-4f) {
        // Axis-aligned view (flips included): separable resample. Canvas x
        // depends only on the output column and canvas y only on the row.
        std::vector<float> centreX(static_cast<size_t>(outW)), centreY(static_cast<size_t>(outH));
        for (int32_t px = 0; px < outW; ++px) {
            Vec2 cp = cam.screenToCanvas({(static_cast<float>(px) + 0.5f) * invS, 0.0f}, vp);
            centreX[static_cast<size_t>(px)] = cp.x - static_cast<float>(minX);
        }
        for (int32_t py = 0; py < outH; ++py) {
            Vec2 cp = cam.screenToCanvas({0.0f, (static_cast<float>(py) + 0.5f) * invS}, vp);
            centreY[static_cast<size_t>(py)] = cp.y - static_cast<float>(minY);
        }
        premult = resamplePremultiplied(linearSrc, srcW, srcH, outW, outH, centreX, centreY, footX, footY);
    } else {
        // Rotated view: 2D Lanczos-2 with the kernel widened to cover the
        // rotated footprint (separable-in-canvas-axes approximation).
        premult.assign(static_cast<size_t>(outW) * static_cast<size_t>(outH) * 4u, 0.0f);
        const float scX = std::max(1.0f, footX), scY = std::max(1.0f, footY);
        const float radX = 2.0f * scX, radY = 2.0f * scY;
        for (int32_t py = 0; py < outH; ++py) {
            const float screenY = (static_cast<float>(py) + 0.5f) * invS;
            for (int32_t px = 0; px < outW; ++px) {
                const float screenX = (static_cast<float>(px) + 0.5f) * invS;
                Vec2 cp = cam.screenToCanvas({screenX, screenY}, vp);
                const float fx = cp.x - static_cast<float>(minX);
                const float fy = cp.y - static_cast<float>(minY);
                const int32_t x0 = std::max(0, static_cast<int32_t>(std::floor(fx - 0.5f - radX)));
                const int32_t x1 = std::min(srcW - 1, static_cast<int32_t>(std::ceil(fx - 0.5f + radX)));
                const int32_t y0 = std::max(0, static_cast<int32_t>(std::floor(fy - 0.5f - radY)));
                const int32_t y1 = std::min(srcH - 1, static_cast<int32_t>(std::ceil(fy - 0.5f + radY)));
                float pr = 0.0f, pg = 0.0f, pb = 0.0f, pa = 0.0f, wSum = 0.0f;
                for (int32_t sy = y0; sy <= y1; ++sy) {
                    const float wy = lanczos2(((static_cast<float>(sy) + 0.5f) - fy) / scY);
                    const float* srcRow = &linearSrc[static_cast<size_t>(sy) * static_cast<size_t>(srcW) * 4u];
                    for (int32_t sx = x0; sx <= x1; ++sx) {
                        const float w = wy * lanczos2(((static_cast<float>(sx) + 0.5f) - fx) / scX);
                        const size_t idx = static_cast<size_t>(sx) * 4u;
                        const float a = std::clamp(srcRow[idx + 3], 0.0f, 1.0f);
                        pr += srcRow[idx + 0] * a * w;
                        pg += srcRow[idx + 1] * a * w;
                        pb += srcRow[idx + 2] * a * w;
                        pa += a * w;
                        wSum += w;
                    }
                }
                const size_t outIdx = (static_cast<size_t>(py) * static_cast<size_t>(outW) + static_cast<size_t>(px)) * 4u;
                if (wSum != 0.0f) {
                    const float inv = 1.0f / wSum;
                    premult[outIdx + 0] = pr * inv;
                    premult[outIdx + 1] = pg * inv;
                    premult[outIdx + 2] = pb * inv;
                    premult[outIdx + 3] = pa * inv;
                }
            }
        }
    }

    sharpenPremultiplied(premult, outW, outH, magnification);
    unpremultiplyInPlace(premult); // now straight linear RGBA

    const float bgR = bgSRGB ? std::clamp(bgSRGB[0], 0.0f, 1.0f) : 1.0f;
    const float bgG = bgSRGB ? std::clamp(bgSRGB[1], 0.0f, 1.0f) : 1.0f;
    const float bgB = bgSRGB ? std::clamp(bgSRGB[2], 0.0f, 1.0f) : 1.0f;
    const float bgLinR = srgbToLinear(bgR);
    const float bgLinG = srgbToLinear(bgG);
    const float bgLinB = srgbToLinear(bgB);

    if (fmt == ExportImageFormat::PNG16) { // viewport has always flattened onto the background
        for (size_t i = 0; i + 3 < premult.size(); i += 4) {
            const float a = premult[i + 3];
            premult[i + 0] = premult[i + 0] * a + bgLinR * (1.0f - a);
            premult[i + 1] = premult[i + 1] * a + bgLinG * (1.0f - a);
            premult[i + 2] = premult[i + 2] * a + bgLinB * (1.0f - a);
            premult[i + 3] = 1.0f;
        }
        return writePNG16(path, outW, outH, premult);
    }

    std::vector<uint8_t> rgba8(static_cast<size_t>(outW) * static_cast<size_t>(outH) * 4u);
    for (size_t i = 0; i + 3 < premult.size(); i += 4) {
        const float a = premult[i + 3];
        const float outR = premult[i + 0] * a + bgLinR * (1.0f - a);
        const float outG = premult[i + 1] * a + bgLinG * (1.0f - a);
        const float outB = premult[i + 2] * a + bgLinB * (1.0f - a);
        rgba8[i + 0] = static_cast<uint8_t>(std::round(linearToSrgb(outR) * 255.0f));
        rgba8[i + 1] = static_cast<uint8_t>(std::round(linearToSrgb(outG) * 255.0f));
        rgba8[i + 2] = static_cast<uint8_t>(std::round(linearToSrgb(outB) * 255.0f));
        rgba8[i + 3] = 255;
    }
    return writeRGBA8ToFile(path, outW, outH, rgba8, bgSRGB, fmt, quality);
}

} // namespace canvas
