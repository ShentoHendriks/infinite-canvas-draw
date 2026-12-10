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
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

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

inline std::shared_ptr<BrushTipBitmap> blurTipAlpha(
    const std::shared_ptr<BrushTipBitmap>& src, int radius) {
    if (!src || !src->valid() || radius <= 0) return src;
    const int w = src->width;
    const int h = src->height;
    auto out = std::make_shared<BrushTipBitmap>();
    out->width = w;
    out->height = h;
    out->alpha.resize(src->alpha.size());
    std::vector<uint16_t> tmp(src->alpha.size(), 0);
    std::vector<uint32_t> prefix(static_cast<size_t>(std::max(w, h)) + 1, 0);
    for (int y = 0; y < h; ++y) {
        const uint8_t* row = &src->alpha[static_cast<size_t>(y) * w];
        for (int x = 0; x < w; ++x) prefix[static_cast<size_t>(x) + 1] = prefix[static_cast<size_t>(x)] + row[x];
        for (int x = 0; x < w; ++x) {
            const int lo = std::max(0, x - radius);
            const int hi = std::min(w - 1, x + radius);
            const uint32_t s = prefix[static_cast<size_t>(hi) + 1] - prefix[static_cast<size_t>(lo)];
            tmp[static_cast<size_t>(y) * w + x] = static_cast<uint16_t>(s / static_cast<uint32_t>(hi - lo + 1));
        }
    }
    for (int x = 0; x < w; ++x) {
        prefix[0] = 0;
        for (int y = 0; y < h; ++y) {
            prefix[static_cast<size_t>(y) + 1] = prefix[static_cast<size_t>(y)] + tmp[static_cast<size_t>(y) * w + x];
        }
        for (int y = 0; y < h; ++y) {
            const int lo = std::max(0, y - radius);
            const int hi = std::min(h - 1, y + radius);
            const uint32_t s = prefix[static_cast<size_t>(hi) + 1] - prefix[static_cast<size_t>(lo)];
            out->alpha[static_cast<size_t>(y) * w + x] = static_cast<uint8_t>(s / static_cast<uint32_t>(hi - lo + 1));
        }
    }
    return out;
}

inline BrushSettings importedTipSettings(const std::shared_ptr<const BrushTipBitmap>& tip) {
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

    auto tip = makeTip(width, height, gray, false);
    if (!tip) return false;
    out.name = baseName + " " + std::to_string(index);
    out.settings = importedTipSettings(tip);
    r.seek(recordEnd);
    return true;
}

inline bool abrDescriptorBool(const std::vector<uint8_t>& data, const char* key) {
    const std::string pattern = std::string(key) + "bool";
    auto it = std::search(data.begin(), data.end(), pattern.begin(), pattern.end());
    if (it == data.end()) return false;
    const size_t at = static_cast<size_t>(it - data.begin()) + pattern.size();
    return at < data.size() && data[at] != 0;
}

inline int abrDescriptorLong(const std::vector<uint8_t>& data, const char* key) {
    const std::string pattern = std::string(key) + "long";
    auto it = std::search(data.begin(), data.end(), pattern.begin(), pattern.end());
    if (it == data.end()) return -1;
    const size_t at = static_cast<size_t>(it - data.begin()) + pattern.size();
    if (at + 4 > data.size()) return -1;
    return static_cast<int>((static_cast<uint32_t>(data[at]) << 24) |
                            (static_cast<uint32_t>(data[at + 1]) << 16) |
                            (static_cast<uint32_t>(data[at + 2]) << 8) |
                            static_cast<uint32_t>(data[at + 3]));
}

inline double abrDescriptorUntF(const std::vector<uint8_t>& data, const char* key, const char* unit) {
    const std::string pattern = std::string(key) + "UntF" + unit;
    auto it = std::search(data.begin(), data.end(), pattern.begin(), pattern.end());
    if (it == data.end()) return 0.0;
    const size_t at = static_cast<size_t>(it - data.begin()) + pattern.size();
    if (at + 8 > data.size()) return 0.0;
    uint64_t bits = 0;
    for (int i = 0; i < 8; ++i) bits = (bits << 8) | data[at + static_cast<size_t>(i)];
    double value = 0.0;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

inline std::vector<double> abrDescriptorJitters(const std::vector<uint8_t>& data) {
    std::vector<double> values;
    const std::string pattern = "jitterUntF#Prc";
    auto it = data.begin();
    while (true) {
        it = std::search(it, data.end(), pattern.begin(), pattern.end());
        if (it == data.end()) break;
        const size_t at = static_cast<size_t>(it - data.begin()) + pattern.size();
        if (at + 8 > data.size()) break;
        uint64_t bits = 0;
        for (int i = 0; i < 8; ++i) bits = (bits << 8) | data[at + static_cast<size_t>(i)];
        double value = 0.0;
        std::memcpy(&value, &bits, sizeof(value));
        values.push_back(value);
        it = data.begin() + static_cast<ptrdiff_t>(at);
    }
    return values;
}

inline std::vector<ImportedBrush> importAbr(const std::string& path,
                                            const std::vector<uint8_t>& data) {
    std::vector<ImportedBrush> result;
    BeReader r(data);
    const uint8_t* sig = r.raw(4);
    if (!sig) return result;
    uint16_t version = 0;
    if (std::memcmp(sig, "8BIM", 4) == 0) {
        version = r.u16();
    } else {
        // Some exported ABRs omit the leading "8BIM" and start at version/subversion.
        r.seek(0);
        version = r.u16();
        if (version == 0 || version > 100) return result;
    }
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

    bool hasDescriptor = false;
    double descDiameter = 0.0, descSpacing = 0.0, descAngle = 0.0, descRoundness = 0.0;
    int descFlow = -1, descOpacity = -1;
    bool descUseScatter = false;
    bool descPressureSize = false, descPressureOpacity = false;
    double descAngleJitter = 0.0, descScatterJitter = 0.0;

    // Scan 8BIM sections for sampled brushes and the brush descriptor.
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
        } else if (std::memcmp(sectionTag, "desc", 4) == 0 && sectionSize > 0) {
            hasDescriptor = true;
            const std::vector<uint8_t> desc(data.begin() + static_cast<ptrdiff_t>(sectionStart),
                                            data.begin() + static_cast<ptrdiff_t>(sectionStart + sectionSize));
            descDiameter = abrDescriptorUntF(desc, "Dmtr", "#Pxl");
            descSpacing = abrDescriptorUntF(desc, "Spcn", "#Prc");
            descAngle = abrDescriptorUntF(desc, "Angl", "#Ang");
            descRoundness = abrDescriptorUntF(desc, "Rndn", "#Prc");
            descFlow = abrDescriptorLong(desc, "flow");
            descOpacity = abrDescriptorLong(desc, "Opct");
            descUseScatter = abrDescriptorBool(desc, "useScatter");
            descPressureSize = abrDescriptorBool(desc, "usePressureOverridesSize");
            descPressureOpacity = abrDescriptorBool(desc, "usePressureOverridesOpacity");
            const auto jitters = abrDescriptorJitters(desc);
            if (jitters.size() > 1) descAngleJitter = jitters[1];
            if (jitters.size() > 4) descScatterJitter = jitters[4];
        }
        r.seek(sectionStart + sectionSize);
    }

    if (hasDescriptor) {
        for (auto& brush : result) {
            auto& s = brush.settings;
            if (descDiameter >= 1.0 && descDiameter <= 400.0) {
                s.size = std::clamp(static_cast<float>(descDiameter), 1.0f, 400.0f);
            }
            if (descSpacing > 0.0) {
                s.spacing = std::clamp(static_cast<float>(descSpacing / 100.0), 0.02f, 1.0f);
            }
            s.angleDeg = static_cast<float>(descAngle);
            if (descRoundness > 0.0) {
                s.roundness = std::clamp(static_cast<float>(descRoundness / 100.0), 0.1f, 1.0f);
            }
            if (descFlow >= 0) s.flow = std::clamp(static_cast<float>(descFlow / 100.0), 0.05f, 1.0f);
            if (descOpacity >= 0) s.opacity = std::clamp(static_cast<float>(descOpacity / 100.0), 0.05f, 1.0f);
            s.pressureSize = descPressureSize;
            s.pressureOpacity = descPressureOpacity;
            s.randomRotation = std::clamp(static_cast<float>(descAngleJitter / 100.0), 0.0f, 1.0f);
            if (descUseScatter) {
                s.scatter = std::clamp(static_cast<float>(descScatterJitter / 100.0), 0.0f, 2.0f);
            }
        }
    }
    return result;
}

inline bool isPngAt(const std::vector<uint8_t>& data, size_t i) {
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    return i + 8 <= data.size() && std::memcmp(data.data() + i, sig, 8) == 0;
}

inline size_t pngEnd(const std::vector<uint8_t>& data, size_t start) {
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

inline bool tarLargestPng(const std::vector<uint8_t>& blob, std::vector<uint8_t>& outPng) {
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
        std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(), ::tolower);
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

inline uint32_t readBe32(const std::vector<uint8_t>& d, size_t off) {
    if (off + 4 > d.size()) return 0;
    return (static_cast<uint32_t>(d[off]) << 24) |
           (static_cast<uint32_t>(d[off + 1]) << 16) |
           (static_cast<uint32_t>(d[off + 2]) << 8) |
           static_cast<uint32_t>(d[off + 3]);
}

// BrushPatternImageArray layout: {u32 header, u32 count, repeated
// {u32 entryLen, u32 pathLen, UTF-16LE path, u32, u32 nameLen, UTF-16LE name,
//  u32, u32 path2Len, UTF-16LE path2, u32}}. Returns the material UUID (last 36 chars
// of path2) of every active pattern, in order, keeping duplicates (they act as weights).
inline std::vector<std::string> sutPatternUuids(const std::vector<uint8_t>& blob) {
    std::vector<std::string> uuids;
    if (blob.size() < 8) return uuids;
    const uint32_t count = readBe32(blob, 4);
    if (count == 0 || count > 128) return uuids;
    size_t off = 8;
    for (uint32_t e = 0; e < count; ++e) {
        const size_t entryStart = off;
        const uint32_t entryLen = readBe32(blob, off); off += 4;
        if (entryLen < 16 || entryStart + entryLen > blob.size()) break;
        const uint32_t pathLen = readBe32(blob, off); off += 4;
        off += pathLen;
        off += 4; // material type (2 = material_0.layer)
        const uint32_t nameLen = readBe32(blob, off); off += 4;
        off += nameLen;
        off += 4; // value
        const uint32_t path2Len = readBe32(blob, off); off += 4;
        const size_t textEnd = std::min(off + path2Len, blob.size());
        std::string path2;
        path2.reserve(path2Len / 2);
        for (size_t i = off; i + 1 < textEnd; i += 2) {
            const uint16_t ch = static_cast<uint16_t>(blob[i]) |
                                (static_cast<uint16_t>(blob[i + 1]) << 8);
            if (ch == 0) continue;
            if (ch < 0x80) path2.push_back(static_cast<char>(ch));
        }
        if (path2.size() >= 36) uuids.push_back(path2.substr(path2.size() - 36));
        const size_t next = entryStart + entryLen;
        if (next <= entryStart) break;
        off = next;
    }
    return uuids;
}

#ifdef _WIN32
inline std::vector<ImportedBrush> importSutWindows(const std::string& path) {
    std::vector<ImportedBrush> result;
    HMODULE lib = LoadLibraryA("winsqlite3.dll");
    if (!lib) lib = LoadLibraryA("sqlite3.dll");
    if (!lib) return result;

    using OpenFn = int(*)(const char*, void**, int, const char*);
    using PrepareFn = int(*)(void*, const char*, int, void**, const char**);
    using StepFn = int(*)(void*);
    using ColumnBlobFn = const void*(*)(void*, int);
    using ColumnBytesFn = int(*)(void*, int);
    using ColumnDoubleFn = double(*)(void*, int);
    using ColumnTextFn = const unsigned char*(*)(void*, int);
    using FinalizeFn = int(*)(void*);
    using CloseFn = int(*)(void*);

    auto openFn = reinterpret_cast<OpenFn>(reinterpret_cast<void*>(GetProcAddress(lib, "sqlite3_open_v2")));
    auto prepareFn = reinterpret_cast<PrepareFn>(reinterpret_cast<void*>(GetProcAddress(lib, "sqlite3_prepare_v2")));
    auto stepFn = reinterpret_cast<StepFn>(reinterpret_cast<void*>(GetProcAddress(lib, "sqlite3_step")));
    auto blobFn = reinterpret_cast<ColumnBlobFn>(reinterpret_cast<void*>(GetProcAddress(lib, "sqlite3_column_blob")));
    auto bytesFn = reinterpret_cast<ColumnBytesFn>(reinterpret_cast<void*>(GetProcAddress(lib, "sqlite3_column_bytes")));
    auto doubleFn = reinterpret_cast<ColumnDoubleFn>(reinterpret_cast<void*>(GetProcAddress(lib, "sqlite3_column_double")));
    auto textFn = reinterpret_cast<ColumnTextFn>(reinterpret_cast<void*>(GetProcAddress(lib, "sqlite3_column_text")));
    auto finalizeFn = reinterpret_cast<FinalizeFn>(reinterpret_cast<void*>(GetProcAddress(lib, "sqlite3_finalize")));
    auto closeFn = reinterpret_cast<CloseFn>(reinterpret_cast<void*>(GetProcAddress(lib, "sqlite3_close")));
    if (!openFn || !prepareFn || !stepFn || !blobFn || !bytesFn || !doubleFn || !textFn ||
        !finalizeFn || !closeFn) {
        FreeLibrary(lib);
        return result;
    }

    void* db = nullptr;
    if (openFn(path.c_str(), &db, 0x00000001, nullptr) != 0 || !db) {
        FreeLibrary(lib);
        return result;
    }

    std::string brushName;
    void* nodeStmt = nullptr;
    if (prepareFn(db, "SELECT NodeName FROM Node LIMIT 1;", -1, &nodeStmt, nullptr) == 0 && nodeStmt) {
        if (stepFn(nodeStmt) == 100) {
            const unsigned char* txt = textFn(nodeStmt, 0);
            if (txt) brushName = reinterpret_cast<const char*>(txt);
        }
        finalizeFn(nodeStmt);
    }
    if (brushName.empty()) {
        brushName = path;
        const size_t slash = brushName.find_last_of("/\\");
        if (slash != std::string::npos) brushName = brushName.substr(slash + 1);
        const size_t dot = brushName.find_last_of('.');
        if (dot != std::string::npos) brushName = brushName.substr(0, dot);
    }
    if (brushName.empty()) brushName = "Clip Studio Brush";

    double brushSize = 0.0, interval = 0.0, opacity = 1.0, flow = 1.0, hardness = 1.0;
    double rotation = 0.0, rotationRandom = 0.0, blur = 0.0, thickness = 100.0;
    int usePatternImage = 0, blendByDarken = 0;
    std::vector<uint8_t> patternArray;
    float pressureSizeMin = 0.18f, pressureSizeMax = 1.0f;
    float pressureOpacityMin = 0.08f, pressureOpacityMax = 1.0f;
    void* varStmt = nullptr;
    if (prepareFn(db, "SELECT BrushSize, BrushInterval, Opacity, BrushFlow, BrushHardness, "
                       "BrushRotation, BrushRotationRandomScale, BrushBlur, BrushThickness, "
                       "BrushUsePatternImage, BrushPatternImageArray, BrushBlendPatternByDarken, "
                       "BrushSizeEffector, BrushOpacityEffector "
                       "FROM Variant WHERE BrushSize IS NOT NULL ORDER BY _PW_ID LIMIT 1;",
                  -1, &varStmt, nullptr) == 0 && varStmt) {
        if (stepFn(varStmt) == 100) {
            brushSize = doubleFn(varStmt, 0);
            interval = doubleFn(varStmt, 1);
            opacity = doubleFn(varStmt, 2) / 100.0;
            flow = doubleFn(varStmt, 3) / 100.0;
            hardness = doubleFn(varStmt, 4) / 100.0;
            rotation = doubleFn(varStmt, 5);
            rotationRandom = doubleFn(varStmt, 6) / 100.0;
            blur = doubleFn(varStmt, 7);
            thickness = doubleFn(varStmt, 8);
            usePatternImage = static_cast<int>(doubleFn(varStmt, 9));
            if (const void* pa = blobFn(varStmt, 10)) {
                const int n = bytesFn(varStmt, 10);
                if (n > 0) {
                    patternArray.resize(static_cast<size_t>(n));
                    std::memcpy(patternArray.data(), pa, static_cast<size_t>(n));
                }
            }
            blendByDarken = static_cast<int>(doubleFn(varStmt, 11));
            // Effector blobs store the pressure min/max as two big-endian i32 after a
            // 4-byte length and 8-byte flag block.
            auto readRange = [&](int col, float& lo, float& hi) {
                const void* p = blobFn(varStmt, col);
                const int n = bytesFn(varStmt, col);
                if (!p || n < 20) return;
                const uint8_t* q = static_cast<const uint8_t*>(p);
                auto be = [&](int idx) -> int32_t {
                    const size_t o = 12 + static_cast<size_t>(idx) * 4;
                    if (o + 4 > static_cast<size_t>(n)) return -1;
                    const uint32_t v = (static_cast<uint32_t>(q[o]) << 24) |
                                       (static_cast<uint32_t>(q[o + 1]) << 16) |
                                       (static_cast<uint32_t>(q[o + 2]) << 8) |
                                       static_cast<uint32_t>(q[o + 3]);
                    return static_cast<int32_t>(v);
                };
                const int32_t a = be(0), b = be(1);
                if (a < 0 || b < 0 || a > 100 || b > 100 || b <= a) return;
                lo = std::clamp(static_cast<float>(a) / 100.0f, 0.01f, 1.0f);
                hi = std::clamp(static_cast<float>(b) / 100.0f, lo, 1.0f);
            };
            readRange(12, pressureSizeMin, pressureSizeMax);
            readRange(13, pressureOpacityMin, pressureOpacityMax);
        }
        finalizeFn(varStmt);
    }

    // Clip Studio pattern brushes store every pattern image as a separate MaterialFile row;
    // follow BrushPatternImageArray so duplicate entries weight patterns exactly like CSP.
    struct TipEntry {
        std::string uuid;
        std::shared_ptr<const BrushTipBitmap> tip;
    };
    std::vector<TipEntry> entries;
    void* fileStmt = nullptr;
    if (prepareFn(db, "SELECT FileData, CatalogPath FROM MaterialFile ORDER BY _PW_ID;",
                  -1, &fileStmt, nullptr) == 0 && fileStmt) {
        while (stepFn(fileStmt) == 100) {
            const void* blob = blobFn(fileStmt, 0);
            const int blobBytes = bytesFn(fileStmt, 0);
            if (!blob || blobBytes <= 0) continue;
            std::vector<uint8_t> tarBytes(static_cast<size_t>(blobBytes));
            std::memcpy(tarBytes.data(), blob, static_cast<size_t>(blobBytes));
            std::vector<uint8_t> pngBytes;
            if (!tarLargestPng(tarBytes, pngBytes)) continue;
            auto tip = decodePngTip(pngBytes.data(), pngBytes.size());
            if (!tip) continue;
            // CSP's "blur" softens the pattern edges; scale it into the tip's resolution.
            if (blur > 0.0) {
                const int maxDim = std::max(tip->width, tip->height);
                int radius = static_cast<int>(std::lround(blur * 0.01 * static_cast<double>(maxDim)));
                radius = std::clamp(radius, 0, 32);
                tip = blurTipAlpha(tip, radius);
            }
            std::string catalog;
            if (const unsigned char* txt = textFn(fileStmt, 1)) {
                catalog = reinterpret_cast<const char*>(txt);
            }
            const std::string uuid =
                catalog.size() >= 36 ? catalog.substr(catalog.size() - 36) : std::string();
            entries.push_back({uuid, std::shared_ptr<const BrushTipBitmap>(std::move(tip))});
        }
        finalizeFn(fileStmt);
    }

    std::vector<std::shared_ptr<const BrushTipBitmap>> patternSequence;
    for (const auto& uuid : sutPatternUuids(patternArray)) {
        for (const auto& entry : entries) {
            if (!uuid.empty() && entry.uuid == uuid) {
                patternSequence.push_back(entry.tip);
                break;
            }
        }
    }
    if (patternSequence.empty()) {
        for (const auto& entry : entries) patternSequence.push_back(entry.tip);
    }

    if (!patternSequence.empty()) {
        ImportedBrush brush;
        brush.name = brushName;
        brush.settings = importedTipSettings(patternSequence.front());
        brush.settings.customTip = patternSequence.front();
        brush.settings.customTips = patternSequence;
        if (patternSequence.size() > 1) brush.settings.customTip.reset();
        float defaultSize = static_cast<float>(brushSize);
        if (usePatternImage != 0) {
            // The authored size is in CSP display units and the embedded thumbnail is low
            // resolution, so scale it up into canvas pixels and keep a floor that preserves
            // the cloud silhouette (Spash/Tail are authored much smaller than Soft/Random).
            defaultSize = std::clamp(defaultSize * 4.0f, 120.0f, 300.0f);
        }
        if (defaultSize > 0.0f) {
            brush.settings.size = std::clamp(defaultSize, 4.0f, 400.0f);
        }
        if (interval > 0.0) {
            float spacing = static_cast<float>(interval / 100.0);
            if (usePatternImage != 0) {
                // CSP pattern tips are soft; the embedded thumbnail is a hard silhouette, so wider
                // spacing keeps the individual cloud puffs visible instead of merging into a line.
                spacing = std::max(spacing, 0.45f);
            }
            brush.settings.spacing = std::clamp(spacing, 0.02f, 1.0f);
        }
        brush.settings.opacity = std::clamp(static_cast<float>(opacity), 0.05f, 1.0f);
        brush.settings.flow = std::clamp(static_cast<float>(flow), 0.05f, 1.0f);
        brush.settings.hardness = std::clamp(static_cast<float>(hardness), 0.0f, 1.0f);
        brush.settings.angleDeg = static_cast<float>(rotation);
        brush.settings.randomRotation =
            std::clamp(static_cast<float>(rotationRandom), 0.0f, 1.0f);
        brush.settings.sizeJitter = std::min(0.30f, brush.settings.randomRotation * 0.30f);
        brush.settings.roundness = std::clamp(static_cast<float>(thickness / 100.0), 0.1f, 1.0f);
        brush.settings.pressureSizeMin = pressureSizeMin;
        brush.settings.pressureSizeMax = pressureSizeMax;
        brush.settings.pressureOpacityMin = pressureOpacityMin;
        brush.settings.pressureOpacityMax = pressureOpacityMax;
        brush.settings.blendByDarken = (blendByDarken != 0);
        result.push_back(std::move(brush));
    }

    closeFn(db);
    FreeLibrary(lib);
    return result;
}
#endif

inline std::vector<ImportedBrush> importSut(const std::string& path,
                                            const std::vector<uint8_t>& data) {
#ifdef _WIN32
    auto native = importSutWindows(path);
    if (!native.empty()) return native;
#endif
    std::vector<ImportedBrush> result;
    std::string baseName = path;
    const size_t slash = baseName.find_last_of("/\\");
    if (slash != std::string::npos) baseName = baseName.substr(slash + 1);
    const size_t dot = baseName.find_last_of('.');
    if (dot != std::string::npos) baseName = baseName.substr(0, dot);
    if (baseName.empty()) baseName = "CSP Brush";

    std::shared_ptr<BrushTipBitmap> bestTip;
    size_t bestPixels = 0;
    for (size_t i = 0; i + 8 < data.size(); ++i) {
        if (!isPngAt(data, i)) continue;
        const size_t end = pngEnd(data, i);
        if (end == 0) continue;
        auto tip = decodePngTip(data.data() + i, end - i);
        if (tip) {
            const size_t pixels = static_cast<size_t>(tip->width) * static_cast<size_t>(tip->height);
            if (pixels > bestPixels) {
                bestPixels = pixels;
                bestTip = tip;
            }
        }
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
