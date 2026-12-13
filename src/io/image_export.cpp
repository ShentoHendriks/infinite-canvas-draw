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

static bool isExportSizeValid(int64_t w, int64_t h) noexcept
{
    if (w <= 0 || h <= 0) return false;
    if (w > kMaxExportDim || h > kMaxExportDim) return false;
    return static_cast<uint64_t>(w) * static_cast<uint64_t>(h) <= kMaxExportPixels;
}

// Pixel-exact integer enlargement (matches GPU mag_filter = NEAREST when zoomed > 100%).
static std::vector<float> upscaleNearestLinear(const std::vector<float>& src,
                                               int32_t w, int32_t h, int s)
{
    if (s <= 1) return src;
    const int32_t outW = w * s;
    const int32_t outH = h * s;
    std::vector<float> dst(static_cast<size_t>(outW) * static_cast<size_t>(outH) * 4u);
    const size_t outRowBytes = static_cast<size_t>(outW) * 4u * sizeof(float);
    for (int32_t y = 0; y < h; ++y) {
        const float* srcRow = &src[static_cast<size_t>(y) * static_cast<size_t>(w) * 4u];
        float* firstDstRow = &dst[static_cast<size_t>(y * s) * static_cast<size_t>(outW) * 4u];
        for (int32_t x = 0; x < w; ++x) {
            const float* px = srcRow + static_cast<size_t>(x) * 4u;
            for (int dx = 0; dx < s; ++dx) {
                float* dstPx = firstDstRow + static_cast<size_t>(x * s + dx) * 4u;
                dstPx[0] = px[0];
                dstPx[1] = px[1];
                dstPx[2] = px[2];
                dstPx[3] = px[3];
            }
        }
        for (int dy = 1; dy < s; ++dy) {
            float* copyRow = &dst[static_cast<size_t>(y * s + dy) * static_cast<size_t>(outW) * 4u];
            std::memcpy(copyRow, firstDstRow, outRowBytes);
        }
    }
    return dst;
}

// Renders a native-resolution canvas region at integer scale s (1..4) with zero sharpening.
// At 1x, always uses Document::compositeRegionLinear directly (exact 1:1 source of truth).
// At >1x, text and high-res image layers render from their native sources when no CPU-only
// effects/clipping are active; painted layers replicate native pixels via nearest-neighbor.
static std::vector<float> renderNativeRegionLinear(const Document& doc,
                                                   int32_t x, int32_t y, int32_t w, int32_t h,
                                                   int s, uint64_t onlyFrameId = 0)
{
    if (s > 1 && !doc.needsCpuComposite()) {
        ScaledExportSources scaled;
        if (prepareScaledExportSources(doc, static_cast<float>(s), scaled, onlyFrameId)) {
            const int32_t outW = w * s;
            const int32_t outH = h * s;
            const float invS = 1.0f / static_cast<float>(s);
            std::vector<float> linear(static_cast<size_t>(outW) * static_cast<size_t>(outH) * 4u, 0.0f);
            for (int32_t oy = 0; oy < outH; ++oy) {
                const float fy = static_cast<float>(y) + (static_cast<float>(oy) + 0.5f) * invS;
                for (int32_t ox = 0; ox < outW; ++ox) {
                    const float fx = static_cast<float>(x) + (static_cast<float>(ox) + 0.5f) * invS;
                    float r, g, b, a;
                    compositeExportPixel(doc, scaled, fx, fy, invS, invS, r, g, b, a, onlyFrameId);
                    const size_t idx = (static_cast<size_t>(oy) * static_cast<size_t>(outW) +
                                        static_cast<size_t>(ox)) * 4u;
                    linear[idx + 0] = r;
                    linear[idx + 1] = g;
                    linear[idx + 2] = b;
                    linear[idx + 3] = a;
                }
            }
            return linear;
        }
    }
    auto native = doc.compositeRegionLinear(x, y, w, h, onlyFrameId);
    if (s > 1) return upscaleNearestLinear(native, w, h, s);
    return native;
}

// Renders a native-resolution canvas region in straight sRGB (0..1) at integer scale s (1..4),
// matching the live GPU viewport: GPU-fast documents blend layers in sRGB (matching tile_quad.frag
// on the UNORM swapchain), while CPU-composited documents blend in linear and convert once to sRGB.
static std::vector<float> renderNativeRegionSrgb(const Document& doc,
                                                 int32_t x, int32_t y, int32_t w, int32_t h,
                                                 int s, uint64_t onlyFrameId = 0)
{
    if (!doc.needsCpuComposite()) {
        if (s > 1) {
            ScaledExportSources scaled;
            if (prepareScaledExportSources(doc, static_cast<float>(s), scaled, onlyFrameId)) {
                const int32_t outW = w * s;
                const int32_t outH = h * s;
                const float invS = 1.0f / static_cast<float>(s);
                std::vector<float> srgb(static_cast<size_t>(outW) * static_cast<size_t>(outH) * 4u, 0.0f);
                for (int32_t oy = 0; oy < outH; ++oy) {
                    const float fy = static_cast<float>(y) + (static_cast<float>(oy) + 0.5f) * invS;
                    for (int32_t ox = 0; ox < outW; ++ox) {
                        const float fx = static_cast<float>(x) + (static_cast<float>(ox) + 0.5f) * invS;
                        float r, g, b, a;
                        compositeExportPixelSrgb(doc, scaled, fx, fy, invS, invS, r, g, b, a, onlyFrameId);
                        const size_t idx = (static_cast<size_t>(oy) * static_cast<size_t>(outW) +
                                            static_cast<size_t>(ox)) * 4u;
                        srgb[idx + 0] = r;
                        srgb[idx + 1] = g;
                        srgb[idx + 2] = b;
                        srgb[idx + 3] = a;
                    }
                }
                return srgb;
            }
        }
        auto native = compositeRegionSrgb(doc, x, y, w, h, onlyFrameId);
        if (s > 1) return upscaleNearestLinear(native, w, h, s);
        return native;
    }

    auto linear = doc.compositeRegionLinear(x, y, w, h, onlyFrameId);
    for (size_t i = 0; i + 3 < linear.size(); i += 4) {
        linear[i + 0] = linearToSrgb(linear[i + 0]);
        linear[i + 1] = linearToSrgb(linear[i + 1]);
        linear[i + 2] = linearToSrgb(linear[i + 2]);
        linear[i + 3] = std::clamp(linear[i + 3], 0.0f, 1.0f);
    }
    if (s > 1) return upscaleNearestLinear(linear, w, h, s);
    return linear;
}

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

static bool exportRegionImageFiltered(const Document& doc,
                                      int32_t x, int32_t y, int32_t w, int32_t h,
                                      const std::string& path,
                                      ExportImageFormat fmt,
                                      int quality,
                                      const float bgSRGB[3],
                                      int scale,
                                      uint64_t onlyFrameId)
{
    if (w <= 0 || h <= 0) return false;
    const int s = std::clamp(scale, 1, 4);
    const int64_t outW64 = static_cast<int64_t>(w) * s;
    const int64_t outH64 = static_cast<int64_t>(h) * s;
    if (!isExportSizeValid(outW64, outH64)) return false;
    const int32_t outW = static_cast<int32_t>(outW64);
    const int32_t outH = static_cast<int32_t>(outH64);

    if (fmt == ExportImageFormat::PNG16) {
        std::vector<float> linear = renderNativeRegionLinear(doc, x, y, w, h, s, onlyFrameId);
        return writePNG16(path, outW, outH, linear);
    }

    std::vector<float> srgb = renderNativeRegionSrgb(doc, x, y, w, h, s, onlyFrameId);
    std::vector<uint8_t> rgba8(static_cast<size_t>(outW) * static_cast<size_t>(outH) * 4u);
    for (size_t i = 0; i < static_cast<size_t>(outW) * static_cast<size_t>(outH); ++i) {
        rgba8[i * 4 + 0] = static_cast<uint8_t>(std::round(std::clamp(srgb[i * 4 + 0], 0.0f, 1.0f) * 255.0f));
        rgba8[i * 4 + 1] = static_cast<uint8_t>(std::round(std::clamp(srgb[i * 4 + 1], 0.0f, 1.0f) * 255.0f));
        rgba8[i * 4 + 2] = static_cast<uint8_t>(std::round(std::clamp(srgb[i * 4 + 2], 0.0f, 1.0f) * 255.0f));
        rgba8[i * 4 + 3] = static_cast<uint8_t>(std::round(std::clamp(srgb[i * 4 + 3], 0.0f, 1.0f) * 255.0f));
    }

    const float whiteBg[3] = {1.0f, 1.0f, 1.0f};
    return writeRGBA8ToFile(path, outW, outH, rgba8, bgSRGB ? bgSRGB : whiteBg, fmt, quality);
}

bool exportRegionImage(const Document& doc,
                       int32_t x, int32_t y, int32_t w, int32_t h,
                       const std::string& path,
                       ExportImageFormat fmt,
                       int quality,
                       const float bgSRGB[3],
                       int scale)
{
    return exportRegionImageFiltered(doc, x, y, w, h, path, fmt, quality, bgSRGB, scale, 0);
}

bool exportArtboardImage(const Document& doc, size_t artboardIdx, const std::string& path,
                         ExportImageFormat fmt, int quality,
                         const float bgSRGB[3], int scale)
{
    if (artboardIdx >= doc.artboards().size()) return false;
    const auto& ab = doc.artboards()[artboardIdx];
    return exportRegionImageFiltered(doc, ab.x, ab.y, ab.width, ab.height, path, fmt, quality, bgSRGB, scale, ab.id);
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
    const double camScale = static_cast<double>(cam.physicalScale());
    if (camScale <= 1e-6) return false;

    // Always export at full native canvas resolution of the visible viewport
    // (1x = 1:1 canvas pixels regardless of zoom; 2x/4x = pixel-exact enlargement).
    const int64_t nativeW64 = std::max<int64_t>(1, static_cast<int64_t>(std::llround(static_cast<double>(vpW) / camScale)));
    const int64_t nativeH64 = std::max<int64_t>(1, static_cast<int64_t>(std::llround(static_cast<double>(vpH) / camScale)));
    const int64_t outW64 = nativeW64 * s;
    const int64_t outH64 = nativeH64 * s;
    if (!isExportSizeValid(outW64, outH64)) return false;

    const int32_t nativeW = static_cast<int32_t>(nativeW64);
    const int32_t nativeH = static_cast<int32_t>(nativeH64);
    const int32_t outW = static_cast<int32_t>(outW64);
    const int32_t outH = static_cast<int32_t>(outH64);
    const Vec2 vp{static_cast<float>(vpW), static_cast<float>(vpH)};

    std::vector<float> buf;
    const bool wantLinear = (fmt == ExportImageFormat::PNG16);
    const bool axisAlignedUnflipped =
        (std::abs(cam.rotation) < 1e-4f) && !cam.flipX && !cam.flipY;

    if (axisAlignedUnflipped) {
        const Vec2 topLeft = cam.screenToCanvas({0.0f, 0.0f}, vp);
        const int32_t minX = static_cast<int32_t>(std::floor(topLeft.x));
        const int32_t minY = static_cast<int32_t>(std::floor(topLeft.y));
        buf = wantLinear
            ? renderNativeRegionLinear(doc, minX, minY, nativeW, nativeH, s)
            : renderNativeRegionSrgb(doc, minX, minY, nativeW, nativeH, s);
    } else {
        const float invS = 1.0f / static_cast<float>(s);
        const float stepScreenX = vp.x / static_cast<float>(outW);
        const float stepScreenY = vp.y / static_cast<float>(outH);

        ScaledExportSources scaled;
        const bool useScaled = (s > 1) && !doc.needsCpuComposite() &&
                               prepareScaledExportSources(doc, static_cast<float>(s), scaled);

        buf.assign(static_cast<size_t>(outW) * static_cast<size_t>(outH) * 4u, 0.0f);
        if (useScaled) {
            for (int32_t py = 0; py < outH; ++py) {
                const float screenY = (static_cast<float>(py) + 0.5f) * stepScreenY;
                for (int32_t px = 0; px < outW; ++px) {
                    const float screenX = (static_cast<float>(px) + 0.5f) * stepScreenX;
                    const Vec2 cp = cam.screenToCanvas({screenX, screenY}, vp);
                    float r, g, b, a;
                    if (wantLinear) {
                        compositeExportPixel(doc, scaled, cp.x, cp.y, invS, invS, r, g, b, a);
                    } else {
                        compositeExportPixelSrgb(doc, scaled, cp.x, cp.y, invS, invS, r, g, b, a);
                    }
                    const size_t outIdx = (static_cast<size_t>(py) * static_cast<size_t>(outW) +
                                           static_cast<size_t>(px)) * 4u;
                    buf[outIdx + 0] = r;
                    buf[outIdx + 1] = g;
                    buf[outIdx + 2] = b;
                    buf[outIdx + 3] = a;
                }
            }
        } else {
            const Vec2 c0 = cam.screenToCanvas({0.0f, 0.0f}, vp);
            const Vec2 c1 = cam.screenToCanvas({vp.x, 0.0f}, vp);
            const Vec2 c2 = cam.screenToCanvas({vp.x, vp.y}, vp);
            const Vec2 c3 = cam.screenToCanvas({0.0f, vp.y}, vp);
            const int32_t minX = static_cast<int32_t>(std::floor(std::min({c0.x, c1.x, c2.x, c3.x}))) - 1;
            const int32_t minY = static_cast<int32_t>(std::floor(std::min({c0.y, c1.y, c2.y, c3.y}))) - 1;
            const int32_t maxX = static_cast<int32_t>(std::ceil(std::max({c0.x, c1.x, c2.x, c3.x}))) + 1;
            const int32_t maxY = static_cast<int32_t>(std::ceil(std::max({c0.y, c1.y, c2.y, c3.y}))) + 1;
            const int32_t srcW = std::max(1, maxX - minX);
            const int32_t srcH = std::max(1, maxY - minY);
            if (!isExportSizeValid(srcW, srcH)) return false;

            const auto srcBuf = wantLinear
                ? doc.compositeRegionLinear(minX, minY, srcW, srcH)
                : renderNativeRegionSrgb(doc, minX, minY, srcW, srcH, 1);
            for (int32_t py = 0; py < outH; ++py) {
                const float screenY = (static_cast<float>(py) + 0.5f) * stepScreenY;
                for (int32_t px = 0; px < outW; ++px) {
                    const float screenX = (static_cast<float>(px) + 0.5f) * stepScreenX;
                    const Vec2 cp = cam.screenToCanvas({screenX, screenY}, vp);
                    const int32_t sx = std::clamp(static_cast<int32_t>(std::floor(cp.x)) - minX, 0, srcW - 1);
                    const int32_t sy = std::clamp(static_cast<int32_t>(std::floor(cp.y)) - minY, 0, srcH - 1);
                    const size_t srcIdx = (static_cast<size_t>(sy) * static_cast<size_t>(srcW) +
                                           static_cast<size_t>(sx)) * 4u;
                    const size_t outIdx = (static_cast<size_t>(py) * static_cast<size_t>(outW) +
                                           static_cast<size_t>(px)) * 4u;
                    buf[outIdx + 0] = srcBuf[srcIdx + 0];
                    buf[outIdx + 1] = srcBuf[srcIdx + 1];
                    buf[outIdx + 2] = srcBuf[srcIdx + 2];
                    buf[outIdx + 3] = srcBuf[srcIdx + 3];
                }
            }
        }
    }

    const float bgR = bgSRGB ? std::clamp(bgSRGB[0], 0.0f, 1.0f) : 1.0f;
    const float bgG = bgSRGB ? std::clamp(bgSRGB[1], 0.0f, 1.0f) : 1.0f;
    const float bgB = bgSRGB ? std::clamp(bgSRGB[2], 0.0f, 1.0f) : 1.0f;

    if (wantLinear) { // viewport has always flattened onto the background
        const float bgLinR = srgbToLinear(bgR);
        const float bgLinG = srgbToLinear(bgG);
        const float bgLinB = srgbToLinear(bgB);
        for (size_t i = 0; i + 3 < buf.size(); i += 4) {
            const float a = std::clamp(buf[i + 3], 0.0f, 1.0f);
            buf[i + 0] = buf[i + 0] * a + bgLinR * (1.0f - a);
            buf[i + 1] = buf[i + 1] * a + bgLinG * (1.0f - a);
            buf[i + 2] = buf[i + 2] * a + bgLinB * (1.0f - a);
            buf[i + 3] = 1.0f;
        }
        return writePNG16(path, outW, outH, buf);
    }

    // Flatten onto the canvas background in sRGB space to match the live GPU
    // swapchain (tile_quad.frag.glsl blends sRGB onto the UNORM target).
    std::vector<uint8_t> rgba8(static_cast<size_t>(outW) * static_cast<size_t>(outH) * 4u);
    for (size_t i = 0; i + 3 < buf.size(); i += 4) {
        const float a = std::clamp(buf[i + 3], 0.0f, 1.0f);
        const float outR = buf[i + 0] * a + bgR * (1.0f - a);
        const float outG = buf[i + 1] * a + bgG * (1.0f - a);
        const float outB = buf[i + 2] * a + bgB * (1.0f - a);
        rgba8[i + 0] = static_cast<uint8_t>(std::round(std::clamp(outR, 0.0f, 1.0f) * 255.0f));
        rgba8[i + 1] = static_cast<uint8_t>(std::round(std::clamp(outG, 0.0f, 1.0f) * 255.0f));
        rgba8[i + 2] = static_cast<uint8_t>(std::round(std::clamp(outB, 0.0f, 1.0f) * 255.0f));
        rgba8[i + 3] = 255;
    }
    return writeRGBA8ToFile(path, outW, outH, rgba8, bgSRGB, fmt, quality);
}

} // namespace canvas
