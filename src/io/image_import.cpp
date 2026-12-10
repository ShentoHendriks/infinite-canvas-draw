#include "io/project_io.hpp"
#include <cctype>
#include "io/project_io_internal.hpp"
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#include <webp/decode.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace canvas {

namespace fs = std::filesystem;

void rasterizeImageLayer(Layer& layer, bool fastPreview, bool forceNearest)
{
    const auto& img = layer.imageData;
    if (!img.isImageLayer || img.srcW <= 0 || img.srcH <= 0 ||
        img.srcRGBA.size() != static_cast<size_t>(img.srcW) * static_cast<size_t>(img.srcH) * 4u) {
        return;
    }
    const int32_t dstX = static_cast<int32_t>(std::floor(img.x));
    const int32_t dstY = static_cast<int32_t>(std::floor(img.y));
    const int32_t dstW = std::max(1, static_cast<int32_t>(std::round(img.width)));
    const int32_t dstH = std::max(1, static_cast<int32_t>(std::round(img.height)));

    layer.grid.clear();
    const float sxScale = static_cast<float>(img.srcW) / static_cast<float>(dstW);
    const float syScale = static_cast<float>(img.srcH) / static_cast<float>(dstH);
    const bool useNearest = forceNearest || (fastPreview && (static_cast<int64_t>(dstW) * dstH > 600000));
    const bool exactCopy = (dstW == img.srcW && dstH == img.srcH);

    // Precompute horizontal sampling so the inner loop is a straight memory walk per tile.
    std::vector<int32_t> nearestX(static_cast<size_t>(dstW));
    std::vector<int32_t> sampleX0(static_cast<size_t>(dstW));
    std::vector<int32_t> sampleX1(static_cast<size_t>(dstW));
    std::vector<float> sampleTX(static_cast<size_t>(dstW));
    for (int32_t px = 0; px < dstW; ++px) {
        const size_t i = static_cast<size_t>(px);
        const float fx = std::clamp((static_cast<float>(px) + 0.5f) * sxScale - 0.5f,
                                    0.0f, static_cast<float>(img.srcW - 1));
        const int32_t x0 = static_cast<int32_t>(std::floor(fx));
        sampleX0[i] = x0;
        sampleX1[i] = std::min(img.srcW - 1, x0 + 1);
        sampleTX[i] = fx - static_cast<float>(x0);
        nearestX[i] = std::clamp(static_cast<int32_t>((static_cast<float>(px) + 0.5f) * sxScale),
                                 0, img.srcW - 1);
    }

    const int32_t firstTx = static_cast<int32_t>(std::floor(static_cast<double>(dstX) / kTileSize));
    const int32_t firstTy = static_cast<int32_t>(std::floor(static_cast<double>(dstY) / kTileSize));
    const int32_t lastTx = static_cast<int32_t>(std::floor(static_cast<double>(dstX + dstW - 1) / kTileSize));
    const int32_t lastTy = static_cast<int32_t>(std::floor(static_cast<double>(dstY + dstH - 1) / kTileSize));

    for (int32_t ty = firstTy; ty <= lastTy; ++ty) {
        for (int32_t tx = firstTx; tx <= lastTx; ++tx) {
            auto tile = std::make_unique<Tile>();
            const int32_t baseX = tx * kTileSize;
            const int32_t baseY = ty * kTileSize;

            for (int32_t ly = 0; ly < kTileSize; ++ly) {
                const int32_t gy = baseY + ly;
                const int32_t py = gy - dstY;
                if (py < 0 || py >= dstH) continue;
                const size_t rowBase = static_cast<size_t>(ly) * kTileSize;

                if (exactCopy) {
                    const size_t srcRow = static_cast<size_t>(py) * static_cast<size_t>(img.srcW);
                    for (int32_t lx = 0; lx < kTileSize; ++lx) {
                        const int32_t px = baseX + lx - dstX;
                        if (px < 0 || px >= dstW) continue;
                        const size_t i = (srcRow + static_cast<size_t>(px)) * 4u;
                        const uint8_t a8 = img.srcRGBA[i + 3];
                        if (a8 == 0) continue;
                        tile->pixels[rowBase + static_cast<size_t>(lx)] =
                            RGBA16F::fromSRGB(img.srcRGBA[i + 0] / 255.0f,
                                              img.srcRGBA[i + 1] / 255.0f,
                                              img.srcRGBA[i + 2] / 255.0f,
                                              a8 / 255.0f);
                    }
                    continue;
                }

                if (useNearest) {
                    const int32_t sy = std::clamp(static_cast<int32_t>((static_cast<float>(py) + 0.5f) * syScale),
                                                  0, img.srcH - 1);
                    const size_t srcRow = static_cast<size_t>(sy) * static_cast<size_t>(img.srcW);
                    for (int32_t lx = 0; lx < kTileSize; ++lx) {
                        const int32_t px = baseX + lx - dstX;
                        if (px < 0 || px >= dstW) continue;
                        const size_t i = (srcRow + static_cast<size_t>(nearestX[static_cast<size_t>(px)])) * 4u;
                        const uint8_t a8 = img.srcRGBA[i + 3];
                        if (a8 == 0) continue;
                        tile->pixels[rowBase + static_cast<size_t>(lx)] =
                            RGBA16F::fromSRGB(img.srcRGBA[i + 0] / 255.0f,
                                              img.srcRGBA[i + 1] / 255.0f,
                                              img.srcRGBA[i + 2] / 255.0f,
                                              a8 / 255.0f);
                    }
                    continue;
                }

                const float fy = std::clamp((static_cast<float>(py) + 0.5f) * syScale - 0.5f,
                                            0.0f, static_cast<float>(img.srcH - 1));
                const int32_t y0 = static_cast<int32_t>(std::floor(fy));
                const int32_t y1 = std::min(img.srcH - 1, y0 + 1);
                const float tyW = fy - static_cast<float>(y0);
                const size_t row0 = static_cast<size_t>(y0) * static_cast<size_t>(img.srcW);
                const size_t row1 = static_cast<size_t>(y1) * static_cast<size_t>(img.srcW);
                const float w0y = 1.0f - tyW;
                const float w1y = tyW;

                for (int32_t lx = 0; lx < kTileSize; ++lx) {
                    const int32_t px = baseX + lx - dstX;
                    if (px < 0 || px >= dstW) continue;
                    const size_t xi = static_cast<size_t>(px);
                    const int32_t x0 = sampleX0[xi];
                    const int32_t x1 = sampleX1[xi];
                    const float txW = sampleTX[xi];

                    const size_t i00 = (row0 + static_cast<size_t>(x0)) * 4u;
                    const size_t i10 = (row0 + static_cast<size_t>(x1)) * 4u;
                    const size_t i01 = (row1 + static_cast<size_t>(x0)) * 4u;
                    const size_t i11 = (row1 + static_cast<size_t>(x1)) * 4u;

                    const float a00 = static_cast<float>(img.srcRGBA[i00 + 3]) / 255.0f;
                    const float a10 = static_cast<float>(img.srcRGBA[i10 + 3]) / 255.0f;
                    const float a01 = static_cast<float>(img.srcRGBA[i01 + 3]) / 255.0f;
                    const float a11 = static_cast<float>(img.srcRGBA[i11 + 3]) / 255.0f;

                    const float w00 = (1.0f - txW) * w0y;
                    const float w10 = txW * w0y;
                    const float w01 = (1.0f - txW) * w1y;
                    const float w11 = txW * w1y;

                    const float a = a00 * w00 + a10 * w10 + a01 * w01 + a11 * w11;
                    if (a <= 0.002f) continue;

                    const float r = (static_cast<float>(img.srcRGBA[i00 + 0]) / 255.0f * a00 * w00 +
                                     static_cast<float>(img.srcRGBA[i10 + 0]) / 255.0f * a10 * w10 +
                                     static_cast<float>(img.srcRGBA[i01 + 0]) / 255.0f * a01 * w01 +
                                     static_cast<float>(img.srcRGBA[i11 + 0]) / 255.0f * a11 * w11) / a;
                    const float g = (static_cast<float>(img.srcRGBA[i00 + 1]) / 255.0f * a00 * w00 +
                                     static_cast<float>(img.srcRGBA[i10 + 1]) / 255.0f * a10 * w10 +
                                     static_cast<float>(img.srcRGBA[i01 + 1]) / 255.0f * a01 * w01 +
                                     static_cast<float>(img.srcRGBA[i11 + 1]) / 255.0f * a11 * w11) / a;
                    const float b = (static_cast<float>(img.srcRGBA[i00 + 2]) / 255.0f * a00 * w00 +
                                     static_cast<float>(img.srcRGBA[i10 + 2]) / 255.0f * a10 * w10 +
                                     static_cast<float>(img.srcRGBA[i01 + 2]) / 255.0f * a01 * w01 +
                                     static_cast<float>(img.srcRGBA[i11 + 2]) / 255.0f * a11 * w11) / a;

                    tile->pixels[rowBase + static_cast<size_t>(lx)] =
                        RGBA16F::fromSRGB(std::clamp(r, 0.0f, 1.0f),
                                          std::clamp(g, 0.0f, 1.0f),
                                          std::clamp(b, 0.0f, 1.0f), a);
                }
            }

            layer.grid.setTile({tx, ty}, std::move(tile));
        }
    }
}

bool importImageFromMemoryAsLayer(Document& doc, const uint8_t* rgba, int32_t w, int32_t h,
                                  int32_t originX, int32_t originY, const std::string& layerName)
{
    if (!rgba || w <= 0 || h <= 0) return false;
    Layer& layer = doc.addLayer(layerName);
    layer.imageData.isImageLayer = true;
    layer.imageData.x = static_cast<float>(originX);
    layer.imageData.y = static_cast<float>(originY);
    layer.imageData.width = static_cast<float>(w);
    layer.imageData.height = static_cast<float>(h);
    layer.imageData.srcW = w;
    layer.imageData.srcH = h;
    layer.imageData.srcRGBA.assign(rgba, rgba + static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
    rasterizeImageLayer(layer);
    doc.markAllCompositeDirty();
    doc.markModified();
    return true;
}

bool importImageAsLayer(Document& doc, const std::string& path, int32_t originX, int32_t originY)
{
    int w = 0, h = 0, comp = 0;
    std::vector<uint8_t> rgba;

    std::string ext = fs::path(path).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    if (ext == ".webp") {
        std::ifstream f(path, std::ios::binary | std::ios::ate);
        if (!f) return false;
        auto sz = f.tellg();
        if (sz <= 0) return false;
        std::vector<uint8_t> bytes(static_cast<size_t>(sz));
        f.seekg(0, std::ios::beg);
        f.read(reinterpret_cast<char*>(bytes.data()), sz);
        uint8_t* decoded = WebPDecodeRGBA(bytes.data(), bytes.size(), &w, &h);
        if (!decoded) return false;
        rgba.assign(decoded, decoded + static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
        WebPFree(decoded);
    } else {
        uint8_t* decoded = stbi_load(path.c_str(), &w, &h, &comp, 4);
        if (!decoded) return false;
        rgba.assign(decoded, decoded + static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
        stbi_image_free(decoded);
    }

    if (w <= 0 || h <= 0) return false;
    return importImageFromMemoryAsLayer(doc, rgba.data(), w, h, originX, originY,
                                        "Image: " + fs::path(path).filename().string());
}

} // namespace canvas
