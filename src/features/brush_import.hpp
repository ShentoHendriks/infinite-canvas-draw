#pragma once
#include "core/brush_engine.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <vector>
#include <stb_image.h>

namespace canvas::features {

struct ImportedBrush {
    std::string name;
    BrushSettings settings;
};

namespace brush_import_detail {

class BeReader {
public:
    explicit BeReader(const std::vector<uint8_t>& data) : data_(data) {}

    bool ok(size_t bytes) const { return pos_ + bytes <= data_.size(); }
    size_t pos() const { return pos_; }
    size_t size() const { return data_.size(); }
    void seek(size_t pos) { pos_ = std::min(pos, data_.size()); }
    void skip(size_t bytes) { pos_ = std::min(pos_ + bytes, data_.size()); }

    uint8_t u8() {
        if (!ok(1)) return 0;
        return data_[pos_++];
    }
    uint16_t u16() {
        if (!ok(2)) return 0;
        const uint16_t v = static_cast<uint16_t>((data_[pos_] << 8) | data_[pos_ + 1]);
        pos_ += 2;
        return v;
    }
    int16_t i16() { return static_cast<int16_t>(u16()); }
    uint32_t u32() {
        if (!ok(4)) return 0;
        const uint32_t v = (static_cast<uint32_t>(data_[pos_]) << 24) |
                           (static_cast<uint32_t>(data_[pos_ + 1]) << 16) |
                           (static_cast<uint32_t>(data_[pos_ + 2]) << 8) |
                           static_cast<uint32_t>(data_[pos_ + 3]);
        pos_ += 4;
        return v;
    }
    int32_t i32() { return static_cast<int32_t>(u32()); }
    const uint8_t* raw(size_t bytes) {
        if (!ok(bytes)) { pos_ = data_.size(); return nullptr; }
        const uint8_t* p = data_.data() + pos_;
        pos_ += bytes;
        return p;
    }

private:
    const std::vector<uint8_t>& data_;
    size_t pos_ = 0;
};

inline std::vector<uint8_t> readFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return {};
    const auto size = f.tellg();
    if (size <= 0) return {};
    std::vector<uint8_t> data(static_cast<size_t>(size));
    f.seekg(0, std::ios::beg);
    if (!f.read(reinterpret_cast<char*>(data.data()), size)) return {};
    return data;
}

inline void packBitsDecode(const uint8_t* src, size_t srcSize,
                           uint8_t* dst, size_t dstSize) {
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

inline std::shared_ptr<BrushTipBitmap> makeTip(int32_t width, int32_t height,
                                               const std::vector<uint8_t>& gray,
                                               bool invert) {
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

inline std::shared_ptr<BrushTipBitmap> decodePngTip(const uint8_t* data, size_t size) {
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

inline BrushSettings importedTipSettings(const std::shared_ptr<BrushTipBitmap>& tip) {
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

inline std::string ucs2Name(BeReader& r) {
    const uint32_t count = r.u32();
    std::string out;
    for (uint32_t i = 0; i < count && i < 512; ++i) {
        const uint16_t ch = r.u16();
        if (ch == 0) break;
        if (ch < 0x80) out.push_back(static_cast<char>(ch));
        else if (ch < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (ch >> 6)));
            out.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xE0 | (ch >> 12)));
            out.push_back(static_cast<char>(0x80 | ((ch >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
        }
    }
    return out;
}

inline bool readSampledBrush(BeReader& r, int32_t version, int32_t subversion,
                             size_t recordEnd, const std::string& baseName, int32_t index,
                             ImportedBrush& out) {
    if (version <= 2) {
        r.skip(6);
        std::string name;
        if (version == 2) name = ucs2Name(r);
        r.skip(9);
        if (name.empty()) name = baseName + " " + std::to_string(index);
    } else {
        r.skip(37);
        r.skip(subversion == 1 ? 10 : 264);
    }
    const int32_t top = r.i32();
    const int32_t left = r.i32();
    const int32_t bottom = r.i32();
    const int32_t right = r.i32();
    const int16_t depth = r.i16();
    const uint8_t compression = r.u8();
    const int32_t width = right - left;
    const int32_t height = bottom - top;
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384 ||
        (depth != 8 && depth != 16)) {
        return false;
    }

    const size_t pixels = static_cast<size_t>(width) * static_cast<size_t>(height);
    std::vector<uint8_t> gray(pixels, 0);
    const int32_t bytesPerPixel = depth / 8;
    if (bytesPerPixel != 1) {
        // 16-bit tips: keep the high byte as a quick 8-bit alpha source.
        if (compression != 0) return false;
        std::vector<uint8_t> raw(pixels * 2);
        const uint8_t* rawPtr16 = r.raw(raw.size());
        if (!rawPtr16) return false;
        std::memcpy(raw.data(), rawPtr16, raw.size());
        for (size_t i = 0; i < pixels; ++i) gray[i] = raw[i * 2];
    } else if (compression == 0) {
        const uint8_t* rawPtr = r.raw(pixels);
        if (!rawPtr) return false;
        std::memcpy(gray.data(), rawPtr, pixels);
    } else {
        std::vector<uint16_t> rowSizes(static_cast<size_t>(height), 0);
        size_t total = 0;
        for (int32_t y = 0; y < height; ++y) {
            rowSizes[static_cast<size_t>(y)] = r.u16();
            total += rowSizes[static_cast<size_t>(y)];
        }
        const uint8_t* compressed = r.raw(total);
        if (!compressed) return false;
        for (int32_t y = 0; y < height; ++y) {
            size_t off = 0;
            for (int32_t yy = 0; yy < y; ++yy) off += rowSizes[static_cast<size_t>(yy)];
            packBitsDecode(compressed + off, rowSizes[static_cast<size_t>(y)],
                           gray.data() + static_cast<size_t>(y) * width,
                           static_cast<size_t>(width));
        }
    }

    auto tip = makeTip(width, height, gray, true);
    if (!tip) return false;
    out.name = baseName + " " + std::to_string(index);
    out.settings = importedTipSettings(tip);
    r.seek(recordEnd);
    return true;
}

inline std::vector<ImportedBrush> importAbr(const std::string& path,
                                            const std::vector<uint8_t>& data) {
    std::vector<ImportedBrush> result;
    BeReader r(data);
    const uint8_t* sig = r.raw(4);
    if (!sig || std::memcmp(sig, "8BIM", 4) != 0) return result;
    const uint16_t version = r.u16();
    std::string baseName = path;
    const size_t slash = baseName.find_last_of("/\\");
    if (slash != std::string::npos) baseName = baseName.substr(slash + 1);
    const size_t dot = baseName.find_last_of('.');
    if (dot != std::string::npos) baseName = baseName.substr(0, dot);
    if (baseName.empty()) baseName = "Photoshop Brush";

    int32_t index = 1;
    if (version <= 2) {
        const uint16_t count = r.u16();
        for (uint16_t i = 0; i < count && r.ok(6); ++i) {
            const uint16_t type = r.u16();
            const int32_t recordSize = r.i32();
            if (recordSize <= 0) break;
            const size_t recordEnd = std::min(r.pos() + static_cast<size_t>(recordSize), r.size());
            if (type == 2) {
                ImportedBrush brush;
                if (readSampledBrush(r, version, 0, recordEnd, baseName, index, brush)) {
                    result.push_back(std::move(brush));
                    ++index;
                }
            }
            r.seek(recordEnd);
        }
        return result;
    }

    if (version < 6) return result;
    const uint16_t subversion = r.u16();

    // Scan 8BIM sections for sampled brushes.
    while (r.ok(12)) {
        const uint8_t* tag = r.raw(4);
        if (!tag || std::memcmp(tag, "8BIM", 4) != 0) break;
        const uint8_t* sectionTag = r.raw(4);
        if (!sectionTag) break;
        const uint32_t sectionSize = r.u32();
        const size_t sectionStart = r.pos();
        if (sectionStart + sectionSize > r.size()) break;
        if (std::memcmp(sectionTag, "samp", 4) == 0) {
            const size_t sectionEnd = sectionStart + sectionSize;
            while (r.pos() + 4 <= sectionEnd) {
                const int32_t recordSize = r.i32();
                if (recordSize <= 0) break;
                const size_t recordEnd = std::min(r.pos() + static_cast<size_t>(recordSize), sectionEnd);
                ImportedBrush brush;
                if (readSampledBrush(r, version, subversion, recordEnd, baseName, index, brush)) {
                    result.push_back(std::move(brush));
                    ++index;
                }
                size_t aligned = recordEnd;
                while (aligned % 4 != 0) ++aligned;
                r.seek(aligned);
            }
            break;
        }
        r.seek(sectionStart + sectionSize);
    }
    return result;
}

inline bool isPngAt(const std::vector<uint8_t>& data, size_t i) {
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    return i + 8 <= data.size() && std::memcmp(data.data() + i, sig, 8) == 0;
}

inline std::vector<ImportedBrush> importSut(const std::string& path,
                                            const std::vector<uint8_t>& data) {
    std::vector<ImportedBrush> result;
    std::string baseName = path;
    const size_t slash = baseName.find_last_of("/\\");
    if (slash != std::string::npos) baseName = baseName.substr(slash + 1);
    const size_t dot = baseName.find_last_of('.');
    if (dot != std::string::npos) baseName = baseName.substr(0, dot);
    if (baseName.empty()) baseName = "CSP Brush";

    std::shared_ptr<BrushTipBitmap> bestTip;
    size_t bestPixels = 0;
    int tipIndex = 0;
    for (size_t i = 0; i + 8 < data.size(); ++i) {
        if (!isPngAt(data, i)) continue;
        size_t end = i + 8;
        while (end + 8 <= data.size() &&
               !(data[end] == 'I' && data[end + 1] == 'E' && data[end + 2] == 'N' &&
                 data[end + 3] == 'D')) {
            ++end;
        }
        if (end + 8 > data.size()) break;
        end += 8;
        auto tip = decodePngTip(data.data() + i, end - i);
        if (tip) {
            const size_t pixels = static_cast<size_t>(tip->width) * static_cast<size_t>(tip->height);
            if (pixels > bestPixels) {
                bestPixels = pixels;
                bestTip = tip;
            }
            if (pixels > 4096) ++tipIndex;
        }
        i = end;
    }

    if (bestTip) {
        ImportedBrush brush;
        brush.name = baseName;
        brush.settings = importedTipSettings(bestTip);
        result.push_back(std::move(brush));
    }
    return result;
}

inline std::vector<ImportedBrush> importImageTip(const std::string& path) {
    std::vector<ImportedBrush> result;
    int w = 0, h = 0, channels = 0;
    uint8_t* decoded = stbi_load(path.c_str(), &w, &h, &channels, 4);
    if (!decoded || w <= 0 || h <= 0) {
        if (decoded) stbi_image_free(decoded);
        return result;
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
        if (hasAlpha) {
            tip->alpha[i] = decoded[i * 4 + 3];
        } else {
            const int luma = (decoded[i * 4 + 0] * 77 + decoded[i * 4 + 1] * 150 +
                              decoded[i * 4 + 2] * 29) >> 8;
            tip->alpha[i] = static_cast<uint8_t>(255 - luma);
        }
    }
    stbi_image_free(decoded);
    ImportedBrush brush;
    const size_t slash = path.find_last_of("/\\");
    brush.name = slash == std::string::npos ? path : path.substr(slash + 1);
    brush.settings = importedTipSettings(tip);
    result.push_back(std::move(brush));
    return result;
}

inline std::vector<ImportedBrush> importBrushFile(const std::string& path) {
    std::vector<uint8_t> data = readFile(path);
    if (data.empty()) return {};
    std::string lower = path;
    std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);

    if (lower.size() >= 4 && lower.substr(lower.size() - 4) == ".abr") {
        return importAbr(path, data);
    }
    if (lower.size() >= 4 && lower.substr(lower.size() - 4) == ".sut") {
        return importSut(path, data);
    }
    if (lower.size() >= 4 &&
        (lower.substr(lower.size() - 4) == ".png" || lower.substr(lower.size() - 4) == ".jpg" ||
         lower.substr(lower.size() - 4) == ".jpeg" || lower.substr(lower.size() - 5) == ".webp")) {
        return importImageTip(path);
    }
    // Sniff ABR magic and SQLite header for extensionless files.
    if (data.size() >= 4 && std::memcmp(data.data(), "8BIM", 4) == 0) {
        return importAbr(path, data);
    }
    return {};
}

} // namespace brush_import_detail

inline std::vector<ImportedBrush> importBrushFile(const std::string& path) {
    return brush_import_detail::importBrushFile(path);
}

} // namespace canvas::features
