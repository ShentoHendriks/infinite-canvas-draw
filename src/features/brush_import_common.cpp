#include "features/brush_import_internal.hpp"
#include <cctype>
#include <stb_image.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <memory>

namespace canvas::features {

namespace brush_import_detail {

std::vector<uint8_t> readFile(const std::string& path)
{
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return {};
    const auto size = f.tellg();
    if (size <= 0) return {};
    std::vector<uint8_t> data(static_cast<size_t>(size));
    f.seekg(0, std::ios::beg);
    if (!f.read(reinterpret_cast<char*>(data.data()), size)) return {};
    return data;
}

void packBitsDecode(const uint8_t* src, size_t srcSize,
                           uint8_t* dst, size_t dstSize)
{
    size_t s = 0, d = 0;
    while (s < srcSize && d < dstSize) {
        const int8_t n = static_cast<int8_t>(src[s++]);
        if (n >= 0) {
            const size_t count = static_cast<size_t>(n) + 1;
            const size_t copy = std::min(count, srcSize - s);
            const size_t write = std::min(copy, dstSize - d);
            std::memcpy(dst + d, src + s, write);
            s += copy;
            d += write;
        } else if (n != -128) {
            const size_t count = static_cast<size_t>(-n) + 1;
            if (s >= srcSize) break;
            const uint8_t value = src[s++];
            const size_t write = std::min(count, dstSize - d);
            std::memset(dst + d, value, write);
            d += write;
        }
    }
}

std::shared_ptr<BrushTipBitmap> makeTip(int32_t width, int32_t height,
                                               const std::vector<uint8_t>& gray,
                                               bool invert)
{
    if (width <= 0 || height <= 0 ||
        gray.size() < static_cast<size_t>(width) * static_cast<size_t>(height)) {
        return nullptr;
    }
    auto tip = std::make_shared<BrushTipBitmap>();
    tip->width = width;
    tip->height = height;
    tip->alpha.resize(static_cast<size_t>(width) * static_cast<size_t>(height));
    for (size_t i = 0; i < tip->alpha.size(); ++i) {
        tip->alpha[i] = invert ? static_cast<uint8_t>(255u - gray[i]) : gray[i];
    }
    return tip;
}

std::shared_ptr<BrushTipBitmap> decodePngTip(const uint8_t* data, size_t size)
{
    int w = 0, h = 0, channels = 0;
    uint8_t* decoded = stbi_load_from_memory(data, static_cast<int>(size), &w, &h, &channels, 4);
    if (!decoded || w <= 0 || h <= 0) {
        if (decoded) stbi_image_free(decoded);
        return nullptr;
    }
    auto tip = std::make_shared<BrushTipBitmap>();
    tip->width = w;
    tip->height = h;
    tip->alpha.resize(static_cast<size_t>(w) * static_cast<size_t>(h));
    bool hasAlpha = false;
    for (size_t i = 0; i < tip->alpha.size(); ++i) {
        if (decoded[i * 4 + 3] != 0 && decoded[i * 4 + 3] != 255) hasAlpha = true;
    }
    for (size_t i = 0; i < tip->alpha.size(); ++i) {
        const uint8_t a = decoded[i * 4 + 3];
        if (hasAlpha) {
            tip->alpha[i] = a;
        } else {
            // White-on-black grayscale tips: use inverted luminance as opacity.
            const int luma = (decoded[i * 4 + 0] * 77 + decoded[i * 4 + 1] * 150 +
                              decoded[i * 4 + 2] * 29) >> 8;
            tip->alpha[i] = static_cast<uint8_t>(255 - luma);
        }
    }
    stbi_image_free(decoded);
    return tip;
}

std::shared_ptr<BrushTipBitmap> blurTipAlpha(
    const std::shared_ptr<BrushTipBitmap>& src, int radius)
{
    if (!src || !src->valid() || radius <= 0) return src;
    const int w = src->width;
    const int h = src->height;
    const float sigma = std::max(0.5f, static_cast<float>(radius) * 0.5f);
    // Kernel truncated at the authored radius (the old box blur's footprint):
    // same reach, smoother weights, solid cores far from edges stay solid.
    const int kr = std::max(1, radius);
    std::vector<float> kernel(static_cast<size_t>(2 * kr + 1));
    float kSum = 0.0f;
    for (int i = -kr; i <= kr; ++i) {
        const float v = std::exp(-static_cast<float>(i * i) / (2.0f * sigma * sigma));
        kernel[static_cast<size_t>(i + kr)] = v;
        kSum += v;
    }
    for (float& v : kernel) v /= kSum;

    auto out = std::make_shared<BrushTipBitmap>();
    out->width = w;
    out->height = h;
    out->alpha.resize(src->alpha.size());
    std::vector<float> tmp(src->alpha.size(), 0.0f);
    for (int y = 0; y < h; ++y) {
        const uint8_t* row = &src->alpha[static_cast<size_t>(y) * w];
        float* dstRow = &tmp[static_cast<size_t>(y) * w];
        for (int x = 0; x < w; ++x) {
            float acc = 0.0f;
            for (int t = -kr; t <= kr; ++t) {
                const int sx = std::clamp(x + t, 0, w - 1);
                acc += static_cast<float>(row[sx]) * kernel[static_cast<size_t>(t + kr)];
            }
            dstRow[x] = acc;
        }
    }
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            float acc = 0.0f;
            for (int t = -kr; t <= kr; ++t) {
                const int sy = std::clamp(y + t, 0, h - 1);
                acc += tmp[static_cast<size_t>(sy) * w + x] * kernel[static_cast<size_t>(t + kr)];
            }
            out->alpha[static_cast<size_t>(y) * w + x] =
                static_cast<uint8_t>(std::clamp(std::lround(acc), 0L, 255L));
        }
    }
    return out;
}

BrushSettings importedTipSettings(const std::shared_ptr<const BrushTipBitmap>& tip)
{
    BrushSettings settings;
    settings.tip = BrushTipKind::SoftRound;
    settings.customTip = tip;
    settings.hardness = 1.0f;
    settings.opacity = 1.0f;
    settings.flow = 1.0f;
    settings.spacing = 0.10f;
    settings.pressureSize = true;
    settings.pressureOpacity = true;
    settings.eraser = false;
    if (tip && tip->valid()) {
        settings.size = std::clamp(static_cast<float>(std::max(tip->width, tip->height)), 8.0f, 400.0f);
    }
    return settings;
}

bool isPngAt(const std::vector<uint8_t>& data, size_t i)
{
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    return i + 8 <= data.size() && std::memcmp(data.data() + i, sig, 8) == 0;
}

size_t pngEnd(const std::vector<uint8_t>& data, size_t start)
{
    size_t pos = start + 8;
    while (pos + 12 <= data.size()) {
        const uint32_t len = (static_cast<uint32_t>(data[pos]) << 24) |
                             (static_cast<uint32_t>(data[pos + 1]) << 16) |
                             (static_cast<uint32_t>(data[pos + 2]) << 8) |
                             static_cast<uint32_t>(data[pos + 3]);
        const size_t chunkEnd = pos + 12 + static_cast<size_t>(len);
        if (chunkEnd > data.size() || chunkEnd <= pos) return 0;
        if (data[pos + 4] == 'I' && data[pos + 5] == 'E' &&
            data[pos + 6] == 'N' && data[pos + 7] == 'D') {
            return chunkEnd;
        }
        pos = chunkEnd;
    }
    return 0;
}

bool tarLargestPng(const std::vector<uint8_t>& blob, std::vector<uint8_t>& outPng)
{
    size_t bestSize = 0;
    size_t pos = 0;
    while (pos + 512 <= blob.size()) {
        if (blob[pos] == 0) break;
        std::string name;
        for (size_t i = pos; i < pos + 100 && blob[i] != 0; ++i) name.push_back(static_cast<char>(blob[i]));
        if (name.empty()) break;
        size_t fileSize = 0;
        bool sizeOk = false;
        for (size_t i = pos + 124; i < pos + 136 && i < blob.size(); ++i) {
            const uint8_t c = blob[i];
            if (c == 0 || c == ' ') continue;
            if (c < '0' || c > '7') break;
            fileSize = fileSize * 8 + static_cast<size_t>(c - '0');
            sizeOk = true;
        }
        if (!sizeOk) break;
        const size_t dataStart = pos + 512;
        if (dataStart + fileSize > blob.size()) break;
        std::string lowerName = name;
        std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (lowerName.size() >= 4 && lowerName.substr(lowerName.size() - 4) == ".png" &&
            isPngAt(blob, dataStart)) {
            const size_t end = pngEnd(blob, dataStart);
            if (end > dataStart && end - dataStart > bestSize) {
                bestSize = end - dataStart;
                outPng.assign(blob.begin() + static_cast<ptrdiff_t>(dataStart),
                              blob.begin() + static_cast<ptrdiff_t>(end));
            }
        }
        pos = dataStart + ((fileSize + 511) / 512) * 512;
    }
    return bestSize > 0;
}

} // namespace brush_import_detail

} // namespace canvas::features
