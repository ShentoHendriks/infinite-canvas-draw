#pragma once
#include "core/brush_engine.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include <stb_image.h>
#include <zlib.h>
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

// Gaussian blur of tip alpha (CSP BrushBlur softening). Replaces the old
// box blur, whose flat kernel turned puff detail into featureless mush at
// the same nominal radius; sigma = radius/2 keeps a comparable spread.
inline std::shared_ptr<BrushTipBitmap> blurTipAlpha(
    const std::shared_ptr<BrushTipBitmap>& src, int radius) {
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

// Big-endian IEEE-754 double at a byte offset (0 when out of range).
inline double abrBeDouble(const std::vector<uint8_t>& data, size_t at) {
    if (at + 8 > data.size()) return 0.0;
    uint64_t bits = 0;
    for (int i = 0; i < 8; ++i) bits = (bits << 8) | data[at + static_cast<size_t>(i)];
    double value = 0.0;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

// One Photoshop brush-dynamics variable (size/angle/roundness/texture-depth/paint...).
// Control enum as stored in the descriptor: 0 = Off, 1 = Fade, 2 = Pen Pressure,
// 3 = Pen Tilt, 4 = Stylus Wheel, 5 = Rotation (barrel), 6 = Initial Direction,
// 7 = Direction (angle dynamics only, ABR spec).
struct AbrDynamics {
    bool present = false;
    int control = -1;
    double jitter = 0.0;  // percent
    double minPct = 0.0;  // "Mnm " minimum, percent
    int fadeSteps = 25;   // "fStp" fade length in steps
};

inline AbrDynamics abrDynamics(const std::vector<uint8_t>& data, const char* objKey) {
    AbrDynamics out;
    const std::string pattern = std::string(objKey) + "Objc";
    auto begin = std::search(data.begin(), data.end(), pattern.begin(), pattern.end());
    if (begin == data.end()) return out;
    const size_t start = static_cast<size_t>(begin - data.begin());
    // Bound the search at the next dynamics object so fields can't bleed across objects.
    size_t end = std::min(start + 512, data.size());
    for (const char* other : {"szVr", "angleDynamics", "roundnessDynamics", "textureDepthDynamics",
                              "prVr", "opVr", "wtVr", "mxVr"}) {
        const std::string otherPat = std::string(other) + "Objc";
        if (otherPat == pattern) continue;
        auto it = std::search(data.begin() + static_cast<ptrdiff_t>(start + pattern.size()),
                              data.end(), otherPat.begin(), otherPat.end());
        if (it != data.end()) end = std::min(end, static_cast<size_t>(it - data.begin()));
    }
    auto findIn = [&](const char* pat) -> size_t {
        const std::string p(pat);
        auto it = std::search(data.begin() + static_cast<ptrdiff_t>(start),
                              data.begin() + static_cast<ptrdiff_t>(end), p.begin(), p.end());
        return it == data.end() ? std::string::npos : static_cast<size_t>(it - data.begin()) + p.size();
    };
    out.present = true;
    const size_t bvt = findIn("bVTylong");
    if (bvt != std::string::npos && bvt + 4 <= data.size()) {
        out.control = static_cast<int>((static_cast<uint32_t>(data[bvt]) << 24) |
                                       (static_cast<uint32_t>(data[bvt + 1]) << 16) |
                                       (static_cast<uint32_t>(data[bvt + 2]) << 8) |
                                       static_cast<uint32_t>(data[bvt + 3]));
    }
    if (const size_t f = findIn("fStplong"); f != std::string::npos && f + 4 <= data.size()) {
        out.fadeSteps = static_cast<int>((static_cast<uint32_t>(data[f]) << 24) |
                                         (static_cast<uint32_t>(data[f + 1]) << 16) |
                                         (static_cast<uint32_t>(data[f + 2]) << 8) |
                                         static_cast<uint32_t>(data[f + 3]));
    }
    if (const size_t j = findIn("jitterUntF#Prc"); j != std::string::npos) out.jitter = abrBeDouble(data, j);
    if (const size_t m = findIn("Mnm UntF#Prc"); m != std::string::npos) out.minPct = abrBeDouble(data, m);
    return out;
}

// Scatter amount (percent): the UntF value stored right after useScatter.
inline double abrScatterAmount(const std::vector<uint8_t>& data) {
    const std::string key = "useScatter";
    auto it = std::search(data.begin(), data.end(), key.begin(), key.end());
    if (it == data.end()) return -1.0;
    const std::string unit = "UntF#Prc";
    auto uit = std::search(it, data.end(), unit.begin(), unit.end());
    if (uit == data.end()) return -1.0;
    return abrBeDouble(data, static_cast<size_t>(uit - data.begin()) + unit.size());
}

// Tool-options smoothing toggle + value (percent), searched from toolOptionsObjc onward
// so "pressureSmoothing" later in the object can't shadow the plain smoothing key.
inline bool abrSmoothing(const std::vector<uint8_t>& data, bool& enabled, double& value) {
    const std::string anchor = "toolOptionsObjc";
    auto begin = std::search(data.begin(), data.end(), anchor.begin(), anchor.end());
    const size_t start = begin == data.end() ? 0 : static_cast<size_t>(begin - data.begin());
    const std::string boolPat = "smoothingbool";
    auto bit = std::search(data.begin() + static_cast<ptrdiff_t>(start), data.end(),
                           boolPat.begin(), boolPat.end());
    if (bit == data.end()) return false;
    const size_t at = static_cast<size_t>(bit - data.begin()) + boolPat.size();
    enabled = at < data.size() && data[at] != 0;
    const std::string valPat = "smoothingValuedoub";
    auto vit = std::search(bit, data.end(), valPat.begin(), valPat.end());
    value = vit == data.end() ? 0.0 : abrBeDouble(data, static_cast<size_t>(vit - data.begin()) + valPat.size());
    return true;
}

// One pattern image decoded from an ABR "patt" section (chunky, channels as stored).
struct AbrPatternImage {
    std::string guid;
    int32_t width = 0;
    int32_t height = 0;
    int32_t channels = 0;
    std::vector<uint8_t> data; // width * height * channels
};

// ABR patt layout (Photoshop v6+): u32 total length, u32 pattern count, then per pattern:
// u32 mode, u16 width, u16 height, u32 UCS-2 name length + name, u8 GUID length + GUID,
// u32 mode, u32 image-block length, then the image block: u16 compression (0 = raw,
// 1 = PackBits), u16 reserved, u32 reserved, u32 width, u32 height, u32 depth (bits per
// pixel), u32 planar configuration (1 = chunky, 2 = planar), u32 plane length, u32 bits
// per channel, bounds (top/left/bottom/right u32), u16 bits, u8 compression, pixel data.
inline std::vector<AbrPatternImage> parseAbrPatterns(const std::vector<uint8_t>& payload) {
    std::vector<AbrPatternImage> out;
    BeReader r(payload);
    r.u32(); // total length (excluding this field)
    const uint32_t count = r.u32();
    if (count == 0 || count > 64) return out;
    for (uint32_t i = 0; i < count && r.ok(8); ++i) {
        const uint32_t mode = r.u32();
        const uint16_t w16 = r.u16();
        const uint16_t h16 = r.u16();
        const uint32_t nameChars = r.u32();
        if (nameChars > 4096) break;
        r.skip(static_cast<size_t>(nameChars) * 2);
        const uint8_t guidLen = r.u8();
        const uint8_t* guidPtr = r.raw(guidLen);
        if (!guidPtr) break;
        AbrPatternImage pat;
        pat.guid.assign(reinterpret_cast<const char*>(guidPtr), guidLen);
        const uint32_t mode2 = r.u32();
        const uint32_t blockLen = r.u32();
        const size_t blockStart = r.pos();
        const uint32_t compression = r.u16();
        r.skip(2);
        r.u32();
        const uint32_t w32 = r.u32();
        const uint32_t h32 = r.u32();
        const uint32_t depth = r.u32();
        const uint32_t planar = r.u32();
        r.u32(); // plane length
        r.u32(); // bits per channel
        r.u32(); // top
        r.u32(); // left
        r.u32(); // bottom
        r.u32(); // right
        r.u16(); // bits
        r.u8();  // compression (repeated)
        pat.width = w32 ? static_cast<int32_t>(w32) : w16;
        pat.height = h32 ? static_cast<int32_t>(h32) : h16;
        int32_t channels = depth >= 8 ? static_cast<int32_t>(depth / 8) : 0;
        if (mode == 1 || mode2 == 1) channels = 1;
        if (mode == 3 || mode2 == 3) channels = 3;
        pat.channels = std::clamp(channels, 1, 4);
        const int64_t needed = static_cast<int64_t>(pat.width) * pat.height * pat.channels;
        bool ok = pat.width > 0 && pat.height > 0 && needed > 0 && needed <= 200000000;
        if (ok && compression == 0) {
            pat.data.assign(static_cast<size_t>(needed), 0);
            if (planar == 2) {
                const size_t planeBytes = static_cast<size_t>(pat.width) * pat.height;
                for (int32_t c = 0; c < pat.channels && ok; ++c) {
                    const uint8_t* plane = r.raw(planeBytes);
                    if (!plane) { ok = false; break; }
                    for (size_t px = 0; px < planeBytes; ++px) {
                        pat.data[px * static_cast<size_t>(pat.channels) + c] = plane[px];
                    }
                }
            } else {
                const uint8_t* rawPtr = r.raw(static_cast<size_t>(needed));
                if (!rawPtr) ok = false;
                else std::memcpy(pat.data.data(), rawPtr, static_cast<size_t>(needed));
            }
        } else if (ok && compression == 1 && planar != 2) {
            // PackBits stream (chunky): packets run continuously across rows.
            size_t idx = r.pos();
            while (static_cast<int64_t>(pat.data.size()) < needed && idx < payload.size()) {
                const int8_t n = static_cast<int8_t>(payload[idx++]);
                if (n >= 0) {
                    const size_t cnt = static_cast<size_t>(n) + 1;
                    const size_t copy = std::min({cnt, payload.size() - idx,
                                                  static_cast<size_t>(needed) - pat.data.size()});
                    pat.data.insert(pat.data.end(), payload.begin() + static_cast<ptrdiff_t>(idx),
                                    payload.begin() + static_cast<ptrdiff_t>(idx + copy));
                    idx += cnt;
                } else if (n != -128) {
                    if (idx >= payload.size()) break;
                    const uint8_t value = payload[idx++];
                    const size_t cnt = static_cast<size_t>(-n) + 1;
                    const size_t copy = std::min(cnt, static_cast<size_t>(needed) - pat.data.size());
                    pat.data.insert(pat.data.end(), copy, value);
                }
            }
            r.seek(idx);
            ok = static_cast<int64_t>(pat.data.size()) >= needed;
        } else {
            ok = false;
        }
        if (ok) out.push_back(std::move(pat));
        if (blockLen == 0 || blockStart + blockLen > payload.size()) break;
        r.seek(blockStart + blockLen);
    }
    return out;
}

// Prepares a pattern for the engine: box-downscales to its authored display scale
// (textureScale percent) so sampling is ~1:1, converts to chunky RGB, and records the
// on-canvas tile period (original size * scale).
inline std::shared_ptr<const BrushTextureBitmap> makeBrushTexture(const AbrPatternImage& raw,
                                                                  float scalePct) {
    if (raw.width <= 0 || raw.height <= 0 || raw.channels <= 0 ||
        raw.data.size() < static_cast<size_t>(raw.width) * raw.height * raw.channels) {
        return nullptr;
    }
    const float scale = scalePct > 0.0f ? scalePct / 100.0f : 1.0f;
    int32_t dw = static_cast<int32_t>(std::lround(raw.width * scale));
    int32_t dh = static_cast<int32_t>(std::lround(raw.height * scale));
    dw = std::clamp(dw, 1, raw.width);
    dh = std::clamp(dh, 1, raw.height);
    while (static_cast<int64_t>(dw) * dh > 16000000 && (dw > 1 || dh > 1)) {
        dw = std::max(1, dw / 2);
        dh = std::max(1, dh / 2);
    }
    auto tex = std::make_shared<BrushTextureBitmap>();
    tex->width = dw;
    tex->height = dh;
    tex->tileW = raw.width * scale;
    tex->tileH = raw.height * scale;
    tex->rgb.resize(static_cast<size_t>(dw) * dh * 3u);
    const int32_t sw = raw.width, sh = raw.height, ch = raw.channels;
    for (int32_t oy = 0; oy < dh; ++oy) {
        const int32_t y0 = oy * sh / dh;
        const int32_t y1 = std::min(sh, std::max(y0 + 1, (oy + 1) * sh / dh));
        for (int32_t ox = 0; ox < dw; ++ox) {
            const int32_t x0 = ox * sw / dw;
            const int32_t x1 = std::min(sw, std::max(x0 + 1, (ox + 1) * sw / dw));
            uint32_t sum[3] = {0, 0, 0};
            for (int32_t sy = y0; sy < y1; ++sy) {
                const uint8_t* row = &raw.data[static_cast<size_t>(sy) * sw * ch];
                for (int32_t sx = x0; sx < x1; ++sx) {
                    const uint8_t* px = row + static_cast<size_t>(sx) * ch;
                    if (ch == 1) {
                        sum[0] += px[0]; sum[1] += px[0]; sum[2] += px[0];
                    } else {
                        sum[0] += px[0]; sum[1] += px[1]; sum[2] += px[2];
                    }
                }
            }
            const uint32_t count = static_cast<uint32_t>(x1 - x0) * (y1 - y0);
            uint8_t* dst = &tex->rgb[(static_cast<size_t>(oy) * dw + ox) * 3];
            for (int32_t c = 0; c < 3; ++c) dst[c] = static_cast<uint8_t>((sum[c] + count / 2) / count);
        }
    }
    return tex;
}

// Texture pattern GUID from the descriptor's Ptrn/Idnt item (UCS-2BE text).
inline std::string abrTextureGuid(const std::vector<uint8_t>& data) {
    const std::string pattern = "IdntTEXT";
    auto it = std::search(data.begin(), data.end(), pattern.begin(), pattern.end());
    if (it == data.end()) return {};
    size_t at = static_cast<size_t>(it - data.begin()) + pattern.size();
    if (at + 4 > data.size()) return {};
    const uint32_t count = (static_cast<uint32_t>(data[at]) << 24) |
                           (static_cast<uint32_t>(data[at + 1]) << 16) |
                           (static_cast<uint32_t>(data[at + 2]) << 8) |
                           static_cast<uint32_t>(data[at + 3]);
    at += 4;
    std::string out;
    for (uint32_t i = 0; i < count && at + 2 <= data.size(); ++i, at += 2) {
        const uint16_t ch = static_cast<uint16_t>((data[at] << 8) | data[at + 1]);
        if (ch > 0 && ch < 0x80) out.push_back(static_cast<char>(ch));
    }
    return out;
}

// Texture blend mode OSType (the value half of the enum) mapped to BrushTextureBlend.
inline int abrTextureBlendMode(const std::vector<uint8_t>& data) {
    const std::string pattern = "textureBlendModeenum";
    auto it = std::search(data.begin(), data.end(), pattern.begin(), pattern.end());
    if (it == data.end()) return 0;
    size_t at = static_cast<size_t>(it - data.begin()) + pattern.size();
    auto readTag = [&]() {
        if (at + 4 > data.size()) return std::string{};
        at += 4; // string-length prefix
        std::string tag;
        if (at + 4 <= data.size()) tag.assign(reinterpret_cast<const char*>(data.data() + at), 4);
        at += 4;
        return tag;
    };
    readTag(); // enum type class (BlnM)
    const std::string value = readTag();
    // BlnM codes (ag-psd/blnm_decode): note Hght = Height (ABR-only texture mode),
    // while Hard Light is "HrdL".
    if (value == "Hght") return static_cast<int>(BrushTextureBlend::Height);
    if (value == "linearHeight") return static_cast<int>(BrushTextureBlend::LinearHeight);
    if (value == "HrdL") return static_cast<int>(BrushTextureBlend::HardLight);
    if (value == "SftL") return static_cast<int>(BrushTextureBlend::SoftLight);
    if (value == "Ovrl") return static_cast<int>(BrushTextureBlend::Overlay);
    if (value == "Mltp" || value == "Mly ") return static_cast<int>(BrushTextureBlend::Multiply);
    if (value == "Scrn") return static_cast<int>(BrushTextureBlend::Screen);
    if (value == "Drkn") return static_cast<int>(BrushTextureBlend::Darken);
    if (value == "Lghn") return static_cast<int>(BrushTextureBlend::Lighten);
    if (value == "CDdg") return static_cast<int>(BrushTextureBlend::ColorDodge);
    if (value == "CBrn") return static_cast<int>(BrushTextureBlend::ColorBurn);
    if (value == "linearDodge") return static_cast<int>(BrushTextureBlend::LinearDodge);
    if (value == "linearBurn") return static_cast<int>(BrushTextureBlend::LinearBurn);
    if (value == "hardMix") return static_cast<int>(BrushTextureBlend::HardMix);
    if (value == "Sbtr" || value == "blendSubtraction")
        return static_cast<int>(BrushTextureBlend::Subtract);
    if (value == "Dslv") return static_cast<int>(BrushTextureBlend::Dissolve);
    return static_cast<int>(BrushTextureBlend::Normal);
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
    AbrDynamics descSizeDyn, descAngleDyn, descRoundDyn, descFlowDyn, descOpacityDyn, descTexDepthDyn;
    double descMinDiameterPct = 0.0, descMinRoundnessPct = -1.0, descScatterPct = -1.0;
    bool descSmoothingFound = false, descSmoothingEnabled = false;
    double descSmoothingValue = 0.0;
    bool descUseTexture = false, descTextureInvert = false;
    bool descTextureEachTip = false; // TxtC
    double descTextureScalePct = 100.0, descTextureDepthPct = 0.0, descTextureMinDepthPct = 0.0;
    int descTextureBrightness = 0, descTextureContrast = 0, descTextureBlend = 0;
    std::string descTextureGuid;
    std::vector<AbrPatternImage> abrPatterns;
    // Dual brush (Photoshop): descriptor segment + sampled-tip UUID resolution.
    bool descUseDual = false;
    double descDualSize = 0.0, descDualAngle = 0.0, descDualRoundness = 100.0;
    int descDualBlend = 0;
    bool descDualFlipX = false, descDualFlipY = false;
    std::string descDualUuid;
    std::unordered_map<std::string, std::shared_ptr<const BrushTipBitmap>> sampTipsByUuid;
    auto normalizeUuid = [](const std::string& in) {
        std::string out;
        for (char c : in) {
            const unsigned char u = static_cast<unsigned char>(c);
            if ((u >= '0' && u <= '9') || (u >= 'a' && u <= 'f')) out.push_back(static_cast<char>(u));
            else if (u >= 'A' && u <= 'F') out.push_back(static_cast<char>(u - 'A' + 'a'));
        }
        return out;
    };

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
                // Peek the 36-char sampled-tip UUID (for dual-brush resolution).
                std::string recordUuid;
                {
                    const size_t at = r.pos();
                    if (at + 36 <= data.size()) {
                        bool ok = true;
                        for (size_t k = 0; k < 36; ++k) {
                            const unsigned char c = data[at + k];
                            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') || c == '-')) { ok = false; break; }
                        }
                        if (ok) recordUuid.assign(reinterpret_cast<const char*>(data.data() + at), 36);
                    }
                }
                ImportedBrush brush;
                if (readSampledBrush(r, version, subversion, recordEnd, baseName, index, brush)) {
                    if (!recordUuid.empty() && brush.settings.customTip) {
                        sampTipsByUuid[normalizeUuid(recordUuid)] = brush.settings.customTip;
                    }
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
            // Photoshop brushes usually drive pressure response through dynamics variables
            // (control = Pen Pressure) even when the pressure-override flags above are off.
            descSizeDyn = abrDynamics(desc, "szVr");
            descAngleDyn = abrDynamics(desc, "angleDynamics");
            descRoundDyn = abrDynamics(desc, "roundnessDynamics");
            descMinRoundnessPct = abrDescriptorUntF(desc, "minimumRoundness", "#Prc");
            descFlowDyn = abrDynamics(desc, "prVr");
            descOpacityDyn = abrDynamics(desc, "opVr");
            descMinDiameterPct = abrDescriptorUntF(desc, "minimumDiameter", "#Prc");
            descScatterPct = abrScatterAmount(desc);
            descSmoothingFound = abrSmoothing(desc, descSmoothingEnabled, descSmoothingValue);
            descUseTexture = abrDescriptorBool(desc, "useTexture");
            // TxtC = Texture Each Tip. (protectTexturebool is Photoshop's preset-switch
            // lock for texture settings, not a rendering mode, so it is not mapped.)
            descTextureEachTip = abrDescriptorBool(desc, "TxtC");
            descTextureInvert = abrDescriptorBool(desc, "InvT");
            descTextureScalePct = abrDescriptorUntF(desc, "textureScale", "#Prc");
            descTextureDepthPct = abrDescriptorUntF(desc, "textureDepth", "#Prc");
            descTextureMinDepthPct = abrDescriptorUntF(desc, "minimumDepth", "#Prc");
            descTextureBrightness = abrDescriptorLong(desc, "textureBrightness");
            descTextureContrast = abrDescriptorLong(desc, "textureContrast");
            descTextureBlend = abrTextureBlendMode(desc);
            descTextureGuid = abrTextureGuid(desc);
            descTexDepthDyn = abrDynamics(desc, "textureDepthDynamics");
            // Dual brush: parse the dualBrushObjc segment (bounded at the next object).
            descUseDual = abrDescriptorBool(desc, "useDualBrush");
            if (descUseDual) {
                const std::string anchor = "dualBrushObjc";
                auto begin = std::search(desc.begin(), desc.end(), anchor.begin(), anchor.end());
                if (begin != desc.end()) {
                    const size_t segStart = static_cast<size_t>(begin - desc.begin());
                    size_t segEnd = std::min(segStart + 4096, desc.size());
                    const std::string nextObj = "Objc";
                    auto nit = std::search(desc.begin() + static_cast<ptrdiff_t>(segStart + anchor.size()),
                                           desc.end(), nextObj.begin(), nextObj.end());
                    if (nit != desc.end()) segEnd = std::min(segEnd, static_cast<size_t>(nit - desc.begin()));
                    const std::vector<uint8_t> seg(desc.begin() + static_cast<ptrdiff_t>(segStart),
                                                   desc.begin() + static_cast<ptrdiff_t>(segEnd));
                    descDualSize = abrDescriptorUntF(seg, "Dmtr", "#Pxl");
                    descDualAngle = abrDescriptorUntF(seg, "Angl", "#Ang");
                    descDualRoundness = abrDescriptorUntF(seg, "Rndn", "#Prc");
                    descDualFlipX = abrDescriptorBool(seg, "flipX");
                    descDualFlipY = abrDescriptorBool(seg, "flipY");
                    // Blend mode enum (BlnM class, value tag after two length prefixes).
                    const std::string blendKey = "BlnMenum";
                    auto bit = std::search(seg.begin(), seg.end(), blendKey.begin(), blendKey.end());
                    if (bit != seg.end()) {
                        size_t at = static_cast<size_t>(bit - seg.begin()) + blendKey.size();
                        auto readTag = [&](const std::vector<uint8_t>& d, size_t& p) {
                            p += 4;
                            std::string tag;
                            if (p + 4 <= d.size()) tag.assign(reinterpret_cast<const char*>(d.data() + p), 4);
                            p += 4;
                            return tag;
                        };
                        readTag(seg, at);
                        const std::string value = readTag(seg, at);
                        if (value == "Hght") descDualBlend = static_cast<int>(BrushTextureBlend::Height);
                        else if (value == "linearHeight") descDualBlend = static_cast<int>(BrushTextureBlend::LinearHeight);
                        else if (value == "HrdL") descDualBlend = static_cast<int>(BrushTextureBlend::HardLight);
                        else if (value == "SftL") descDualBlend = static_cast<int>(BrushTextureBlend::SoftLight);
                        else if (value == "Ovrl") descDualBlend = static_cast<int>(BrushTextureBlend::Overlay);
                        else if (value == "Mltp" || value == "Mly ") descDualBlend = static_cast<int>(BrushTextureBlend::Multiply);
                        else if (value == "Scrn") descDualBlend = static_cast<int>(BrushTextureBlend::Screen);
                        else if (value == "Drkn") descDualBlend = static_cast<int>(BrushTextureBlend::Darken);
                        else if (value == "Lghn") descDualBlend = static_cast<int>(BrushTextureBlend::Lighten);
                        else if (value == "CDdg") descDualBlend = static_cast<int>(BrushTextureBlend::ColorDodge);
                        else if (value == "CBrn") descDualBlend = static_cast<int>(BrushTextureBlend::ColorBurn);
                        else if (value == "linearDodge") descDualBlend = static_cast<int>(BrushTextureBlend::LinearDodge);
                        else if (value == "linearBurn") descDualBlend = static_cast<int>(BrushTextureBlend::LinearBurn);
                        else if (value == "hardMix") descDualBlend = static_cast<int>(BrushTextureBlend::HardMix);
                        else if (value == "Sbtr" || value == "blendSubtraction") descDualBlend = static_cast<int>(BrushTextureBlend::Subtract);
                        else if (value == "Dslv") descDualBlend = static_cast<int>(BrushTextureBlend::Dissolve);
                    }
                    // sampledData TEXT UUID (UCS-2BE) naming the dual tip record.
                    const std::string sdKey = "sampledDataTEXT";
                    auto sit = std::search(seg.begin(), seg.end(), sdKey.begin(), sdKey.end());
                    if (sit != seg.end()) {
                        size_t at = static_cast<size_t>(sit - seg.begin()) + sdKey.size();
                        if (at + 4 <= seg.size()) {
                            const uint32_t count = (static_cast<uint32_t>(seg[at]) << 24) |
                                                   (static_cast<uint32_t>(seg[at + 1]) << 16) |
                                                   (static_cast<uint32_t>(seg[at + 2]) << 8) |
                                                   static_cast<uint32_t>(seg[at + 3]);
                            at += 4;
                            for (uint32_t i = 0; i < count && at + 2 <= seg.size(); ++i, at += 2) {
                                const uint16_t ch = static_cast<uint16_t>((seg[at] << 8) | seg[at + 1]);
                                if (ch > 0 && ch < 0x80) descDualUuid.push_back(static_cast<char>(ch));
                            }
                        }
                    }
                }
            }
        } else if (std::memcmp(sectionTag, "patt", 4) == 0 && sectionSize > 0) {
            const std::vector<uint8_t> payload(data.begin() + static_cast<ptrdiff_t>(sectionStart),
                                               data.begin() + static_cast<ptrdiff_t>(sectionStart + sectionSize));
            auto pats = parseAbrPatterns(payload);
            for (auto& p : pats) abrPatterns.push_back(std::move(p));
        }
        r.seek(sectionStart + sectionSize);
    }

    if (hasDescriptor) {
        // Resolve the descriptor's texture pattern (matched by GUID) once for all brushes.
        std::shared_ptr<const BrushTextureBitmap> preparedTexture;
        if (descUseTexture && !abrPatterns.empty()) {
            auto stripDollar = [](std::string s) {
                if (!s.empty() && s.front() == '$') s.erase(s.begin());
                return s;
            };
            const std::string wanted = stripDollar(descTextureGuid);
            const AbrPatternImage* match = nullptr;
            for (const auto& p : abrPatterns) {
                if (stripDollar(p.guid) == wanted && !wanted.empty()) { match = &p; break; }
            }
            if (!match && abrPatterns.size() == 1) match = &abrPatterns.front();
            if (match) {
                preparedTexture = makeBrushTexture(*match, static_cast<float>(descTextureScalePct));
            }
        }
        // Resolve the dual tip once (flips baked into a copy when authored).
        std::shared_ptr<const BrushTipBitmap> dualTipResolved;
        if (descUseDual && !descDualUuid.empty()) {
            auto dit = sampTipsByUuid.find(normalizeUuid(descDualUuid));
            if (dit != sampTipsByUuid.end() && dit->second && dit->second->valid()) {
                dualTipResolved = dit->second;
                if (descDualFlipX || descDualFlipY) {
                    auto flipped = std::make_shared<BrushTipBitmap>();
                    flipped->width = dualTipResolved->width;
                    flipped->height = dualTipResolved->height;
                    flipped->alpha.resize(dualTipResolved->alpha.size());
                    for (int32_t yy = 0; yy < flipped->height; ++yy) {
                        const int32_t sy = descDualFlipY ? (flipped->height - 1 - yy) : yy;
                        const uint8_t* srcRow = &dualTipResolved->alpha[static_cast<size_t>(sy) * flipped->width];
                        uint8_t* dstRow = &flipped->alpha[static_cast<size_t>(yy) * flipped->width];
                        for (int32_t xx = 0; xx < flipped->width; ++xx) {
                            const int32_t sx = descDualFlipX ? (flipped->width - 1 - xx) : xx;
                            dstRow[xx] = srcRow[sx];
                        }
                    }
                    dualTipResolved = std::move(flipped);
                }
            }
        }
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
            // Photoshop size dynamics are linear in the control variable (the ABR carries
            // no pressure curve points), so the authored response is gamma 1.
            s.pressureGamma = 1.0f;
            // Size dynamics (Pen Pressure): diameter ranges from the larger of the dynamics
            // minimum and the sampled-tip minimum diameter up to the authored diameter.
            if (descSizeDyn.present && descSizeDyn.control == 2) {
                s.pressureSize = true;
                const double loPct = std::max(descSizeDyn.minPct, descMinDiameterPct);
                s.pressureSizeMin = std::clamp(static_cast<float>(loPct / 100.0), 0.05f, 1.0f);
                s.pressureSizeMax = 1.0f;
            }
            // Size dynamics (Pen Tilt): same range, driven by tilt magnitude.
            if (descSizeDyn.present && descSizeDyn.control == 3) {
                s.tiltSize = true;
                const double loPct = std::max(descSizeDyn.minPct, descMinDiameterPct);
                s.pressureSizeMin = std::clamp(static_cast<float>(loPct / 100.0), 0.05f, 1.0f);
                s.pressureSizeMax = 1.0f;
            }
            // Size jitter: random per-dab size variation as a percentage (Photoshop
            // varies between the authored diameter and its minimum; the engine's
            // symmetric jitter at half that amplitude matches the spread).
            if (descSizeDyn.present && descSizeDyn.jitter > 0.0) {
                s.sizeJitter = std::clamp(static_cast<float>(descSizeDyn.jitter / 200.0), 0.0f, 0.5f);
            }
            // Paint dynamics (Pen Pressure): opacity and flow minima fold into one pressure
            // opacity range (the engine has no separate pressure-flow curve).
            const bool flowDynPressure = descFlowDyn.present && descFlowDyn.control == 2;
            const bool opacityDynPressure = descOpacityDyn.present && descOpacityDyn.control == 2;
            if (flowDynPressure || opacityDynPressure) {
                const double opMin = opacityDynPressure ? descOpacityDyn.minPct / 100.0 : 1.0;
                const double flMin = flowDynPressure ? descFlowDyn.minPct / 100.0 : 1.0;
                s.pressureOpacity = true;
                s.pressureOpacityMin = std::clamp(static_cast<float>(opMin * flMin), 0.05f, 1.0f);
                s.pressureOpacityMax = 1.0f;
            }
            // (Opacity/Flow accumulate per dab like Photoshop's textured dabs; the
            // canvas-anchored texture holes survive buildup, keeping the grain.)
            // Angle dynamics (ABR control enum): 3 Pen Tilt azimuth, 5 barrel Rotation,
            // 6 Initial Direction, 7 Direction (follow stroke). 1 Fade rotates a full
            // turn over the fade steps. Angle jitter is a percentage of a full turn of
            // random per-dab rotation applied on top of whichever control drives the
            // angle (Photoshop's Angle Jitter slider is independent of Control).
            if (descAngleDyn.present) {
                s.randomRotation = std::clamp(static_cast<float>(descAngleDyn.jitter / 100.0), 0.0f, 1.0f);
                if (descAngleDyn.control == 3) s.tiltAngle = true;
                else if (descAngleDyn.control == 5) s.barrelAngle = true;
                else if (descAngleDyn.control == 6) s.initialDirection = true;
                else if (descAngleDyn.control == 7) s.directionRotation = 1.0f;
                else if (descAngleDyn.control == 1) s.angleFadeSteps = std::max(descAngleDyn.fadeSteps, 1);
                else if (descAngleDyn.control == 2 || descAngleDyn.control == 4) {
                    // Pen Pressure (2) / Stylus Wheel (4): sweep a full turn by the input,
                    // starting at the dynamics minimum percentage.
                    s.angleSweep = descAngleDyn.control == 2 ? 1 : 2;
                    s.angleSweepMin = std::clamp(static_cast<float>(descAngleDyn.minPct / 100.0), 0.0f, 1.0f);
                }
            }
            // Roundness dynamics with Pen Tilt: roundness sweeps minimumRoundness ->
            // authored roundness with tilt magnitude.
            if (descRoundDyn.present && descRoundDyn.control == 3) {
                s.tiltRoundness = true;
                s.roundnessMin = descMinRoundnessPct >= 0.0
                    ? std::clamp(static_cast<float>(descMinRoundnessPct / 100.0), 0.1f, 1.0f)
                    : 0.1f;
            }
            if (descUseScatter && descScatterPct >= 0.0) {
                s.scatter = std::clamp(static_cast<float>(descScatterPct / 100.0), 0.0f, 2.0f);
            }
            // Uniform 50% stabilization default for every brush (authored ABR
            // smoothing is still parsed above, but the studio default wins so
            // imported brushes feel consistent; editable per brush afterwards).
            (void)descSmoothingFound;
            (void)descSmoothingEnabled;
            (void)descSmoothingValue;
            s.stabilizer = 0.5f;
            if (preparedTexture) {
                s.texture = preparedTexture;
                s.textureDepthPct = static_cast<float>(descTextureDepthPct);
                s.textureMinDepthPct = static_cast<float>(descTextureMinDepthPct);
                s.textureDepthControl = descTexDepthDyn.present ? descTexDepthDyn.control : 0;
                s.textureDepthJitterPct = descTexDepthDyn.present
                    ? static_cast<float>(descTexDepthDyn.jitter) : 0.0f;
                s.textureFadeSteps = descTexDepthDyn.present ? descTexDepthDyn.fadeSteps : 25;
                s.textureBlendMode = descTextureBlend;
                s.textureBrightness = static_cast<float>(descTextureBrightness);
                s.textureContrast = static_cast<float>(descTextureContrast);
                s.textureInvert = descTextureInvert;
                s.textureEachTip = descTextureEachTip;
            }
            if (dualTipResolved) {
                s.dualTip = dualTipResolved;
                s.dualSize = std::clamp(static_cast<float>(descDualSize), 0.0f, 2000.0f);
                s.dualAngleDeg = static_cast<float>(descDualAngle);
                s.dualRoundness = std::clamp(static_cast<float>(descDualRoundness / 100.0), 0.1f, 1.0f);
                s.dualBlendMode = descDualBlend;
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

// --- Full-resolution CSP tip extraction ---
// A .sut pattern material's layer file (C2F envelope) holds the tip at full resolution
// as zlib-compressed 256x256 tiles (2 bytes/pixel: premultiplied gray + alpha planes),
// but the whole payload is written through a record layer that inserts a 4-byte
// big-endian sequence counter every S bytes (S observed 1024 or 4096). Stripping those
// counters makes every tile stream contiguous. Plane 0 (premultiplied gray) matches the
// thumbnail alpha closely for grayscale tips; the assembled result is validated against
// the thumbnail before use, with the thumbnail tip as fallback.

inline bool tarEntryData(const std::vector<uint8_t>& blob, const char* wantedSuffix,
                         std::vector<uint8_t>& out) {
    size_t pos = 0;
    const size_t suffixLen = std::strlen(wantedSuffix);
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
        if (name.size() >= suffixLen &&
            name.compare(name.size() - suffixLen, suffixLen, wantedSuffix) == 0) {
            out.assign(blob.begin() + static_cast<ptrdiff_t>(dataStart),
                       blob.begin() + static_cast<ptrdiff_t>(dataStart + fileSize));
            return true;
        }
        pos = dataStart + ((fileSize + 511) / 512) * 512;
    }
    return false;
}

inline std::vector<uint8_t> cspLargestDataChunk(const std::vector<uint8_t>& layer) {
    std::vector<uint8_t> best;
    static const uint8_t sig[8] = {0x89, 'C', '2', 'F', 0x0D, 0x0A, 0x1A, 0x0A};
    if (layer.size() < 8 || std::memcmp(layer.data(), sig, 8) != 0) return best;
    size_t pos = 8;
    while (pos + 12 <= layer.size()) {
        const uint32_t len = static_cast<uint32_t>(layer[pos]) |
                             (static_cast<uint32_t>(layer[pos + 1]) << 8) |
                             (static_cast<uint32_t>(layer[pos + 2]) << 16) |
                             (static_cast<uint32_t>(layer[pos + 3]) << 24);
        if (pos + 8 + len + 4 > layer.size()) break;
        if (std::memcmp(layer.data() + pos + 4, "dATA", 4) == 0 && len > best.size()) {
            best.assign(layer.begin() + static_cast<ptrdiff_t>(pos + 8),
                        layer.begin() + static_cast<ptrdiff_t>(pos + 8 + len));
        }
        pos += 8 + static_cast<size_t>(len) + 4;
    }
    return best;
}

// Finds the serializer counter grid: big-endian u32 values increasing by 1 every
// `spacing` bytes. Returns the first spacing/residue with a run of at least 12.
inline bool findCspCounterGrid(const std::vector<uint8_t>& d2, size_t& spacing, size_t& residue) {
    const size_t n = d2.size();
    for (size_t p = 0; p + 4 <= n; ++p) {
        if (d2[p] != 0 || d2[p + 1] != 0) continue;
        const uint32_t v0 = readBe32(d2, p);
        if (v0 == 0 || v0 > 1000) continue;
        for (const size_t S : {size_t(512), size_t(1024), size_t(2048), size_t(4096), size_t(8192)}) {
            size_t run = 1;
            uint32_t v = v0;
            for (size_t q = p + S; q + 4 <= n; q += S) {
                if (readBe32(d2, q) == v + 1) { ++run; ++v; } else break;
            }
            if (run >= 12) {
                spacing = S;
                residue = p % S;
                return true;
            }
        }
    }
    return false;
}

inline std::vector<uint8_t> stripCspCounterGrid(const std::vector<uint8_t>& d2,
                                                size_t spacing, size_t residue) {
    std::vector<uint8_t> out;
    out.reserve(d2.size());
    size_t next = residue;
    const size_t n = d2.size();
    for (size_t i = 0; i < n; ++i) {
        if (i == next && next + 4 <= n) {
            next += spacing;
            i += 3; // skip the 4 counter bytes (loop ++i makes 4)
            continue;
        }
        out.push_back(d2[i]);
    }
    return out;
}

// Inflates every zlib stream in `stripped` that decodes to exactly one 256x256 two-plane
// tile; returns plane 0 (premultiplied gray) of each, in file order.
inline std::vector<std::vector<uint8_t>> extractCspTilePlanes(const std::vector<uint8_t>& stripped) {
    std::vector<std::vector<uint8_t>> planes;
    const size_t n = stripped.size();
    std::vector<uint8_t> buf(131072);
    for (size_t i = 0; i + 1 < n; ++i) {
        if (stripped[i] != 0x78) continue;
        const unsigned hdr = (static_cast<unsigned>(stripped[i]) << 8) | stripped[i + 1];
        if (hdr % 31 != 0) continue;
        z_stream zs{};
        zs.next_in = const_cast<Bytef*>(stripped.data() + i);
        zs.avail_in = static_cast<uInt>(std::min<size_t>(n - i, size_t(1) << 20));
        zs.next_out = buf.data();
        zs.avail_out = 131072;
        if (inflateInit(&zs) != Z_OK) continue;
        const int ret = inflate(&zs, Z_FINISH);
        const unsigned long produced = zs.total_out;
        inflateEnd(&zs);
        if (ret == Z_STREAM_END && produced == 131072) {
            planes.emplace_back(buf.begin(), buf.begin() + 65536);
        }
    }
    return planes;
}

inline bool cspCanvasSize(const std::vector<uint8_t>& d2, int& w, int& h) {
    for (size_t i = 0; i + 24 <= d2.size(); ++i) {
        if (!isPngAt(d2, i)) continue;
        w = static_cast<int>(readBe32(d2, i + 16));
        h = static_cast<int>(readBe32(d2, i + 20));
        if (w > 0 && h > 0 && w <= 16384 && h <= 16384) return true;
    }
    return false;
}

// Hungarian assignment (rows <= cols), minimizing total cost. Returns col per row.
inline std::vector<int> hungarianAssign(const std::vector<std::vector<float>>& cost) {
    const int n = static_cast<int>(cost.size());
    if (n == 0) return {};
    const int m = static_cast<int>(cost[0].size());
    const float INF = 1e18f;
    std::vector<float> u(n + 1, 0.0f), v(m + 1, 0.0f);
    std::vector<int> p(m + 1, 0), way(m + 1, 0);
    for (int i = 1; i <= n; ++i) {
        p[0] = i;
        int j0 = 0;
        std::vector<float> minv(m + 1, INF);
        std::vector<char> used(m + 1, false);
        do {
            used[j0] = true;
            const int i0 = p[j0];
            float delta = INF;
            int j1 = -1;
            for (int j = 1; j <= m; ++j) {
                if (used[j]) continue;
                const float cur = cost[i0 - 1][j - 1] - u[i0] - v[j];
                if (cur < minv[j]) { minv[j] = cur; way[j] = j0; }
                if (minv[j] < delta) { delta = minv[j]; j1 = j; }
            }
            for (int j = 0; j <= m; ++j) {
                if (used[j]) { u[p[j]] += delta; v[j] -= delta; }
                else minv[j] -= delta;
            }
            j0 = j1;
        } while (p[j0] != 0);
        do {
            const int j1 = way[j0];
            p[j0] = p[j1];
            j0 = j1;
        } while (j0);
    }
    std::vector<int> ans(n, -1);
    for (int j = 1; j <= m; ++j) {
        if (p[j]) ans[p[j] - 1] = j - 1;
    }
    return ans;
}

inline double cspAssembledMad(const BrushTipBitmap& assembled, const BrushTipBitmap& thumb) {
    const int W = assembled.width, H = assembled.height;
    const int tw = thumb.width, th = thumb.height;
    if (W <= 0 || H <= 0 || tw <= 0 || th <= 0) return 1e9;
    double sum = 0.0;
    long long cnt = 0;
    for (int y = 0; y < th; ++y) {
        for (int x = 0; x < tw; ++x) {
            float acc = 0.0f;
            int k = 0;
            for (int sy = 0; sy < 4; ++sy) {
                const int cy = std::min(H - 1, static_cast<int>((y + (sy + 0.5f) / 4.0f) * H / th));
                const uint8_t* row = &assembled.alpha[static_cast<size_t>(cy) * W];
                for (int sx = 0; sx < 4; ++sx) {
                    const int cx = std::min(W - 1, static_cast<int>((x + (sx + 0.5f) / 4.0f) * W / tw));
                    acc += row[cx];
                    ++k;
                }
            }
            const float got = acc / static_cast<float>(k);
            const float want = static_cast<float>(thumb.alpha[static_cast<size_t>(y) * tw + x]);
            sum += std::fabs(got - want);
            ++cnt;
        }
    }
    return cnt ? sum / static_cast<double>(cnt) : 1e9;
}

inline std::shared_ptr<BrushTipBitmap> extractCspFullResTip(const std::vector<uint8_t>& tarBytes,
                                                            const BrushTipBitmap& thumbTip) {
    std::vector<uint8_t> layer;
    if (!tarEntryData(tarBytes, "material_0.layer", layer)) return nullptr;
    const std::vector<uint8_t> d2 = cspLargestDataChunk(layer);
    // Sparse tips (clouds/smoke) compress to a few KB, so a large size gate
    // rejects exactly the brushes that need full-res extraction most. The
    // structural parsers below plus the assembled-vs-thumbnail MAD check
    // (<=12) keep false positives out.
    if (d2.size() < 4096) return nullptr;
    int W = 0, H = 0;
    if (!cspCanvasSize(d2, W, H)) return nullptr;
    size_t spacing = 0, residue = 0;
    if (!findCspCounterGrid(d2, spacing, residue)) return nullptr;
    const std::vector<uint8_t> stripped = stripCspCounterGrid(d2, spacing, residue);
    const std::vector<std::vector<uint8_t>> planes = extractCspTilePlanes(stripped);
    const int COLS = (W + 255) / 256;
    const int ROWS = (H + 255) / 256;
    const int cells = COLS * ROWS;
    if (planes.empty() || static_cast<int>(planes.size()) > cells) return nullptr;
    if (!thumbTip.valid()) return nullptr;

    constexpr int N = 32;
    auto downscaleTile = [&](const std::vector<uint8_t>& plane) {
        std::array<float, N * N> out{};
        for (int oy = 0; oy < N; ++oy) {
            for (int ox = 0; ox < N; ++ox) {
                float acc = 0.0f;
                for (int dy = 0; dy < 8; ++dy) {
                    const uint8_t* row = &plane[static_cast<size_t>(oy * 8 + dy) * 256];
                    for (int dx = 0; dx < 8; ++dx) acc += row[ox * 8 + dx];
                }
                out[oy * N + ox] = acc / 64.0f;
            }
        }
        return out;
    };
    // Area-average the thumbnail over each 8x8 canvas block (matching
    // downscaleTile's averaging on the candidate planes). The old centre
    // point-sample inflated the assignment/validation error on detailed
    // tips and got valid full-resolution assemblies rejected, silently
    // falling back to the blurry thumbnail.
    auto thumbCell = [&](int cx, int cy) {
        std::array<float, N * N> out{};
        const int tw = thumbTip.width, th = thumbTip.height;
        for (int oy = 0; oy < N; ++oy) {
            int ty0 = (cy * 256 + oy * 8) * th / std::max(1, H);
            int ty1 = (cy * 256 + (oy + 1) * 8) * th / std::max(1, H);
            ty0 = std::clamp(ty0, 0, th - 1);
            ty1 = std::clamp(ty1, ty0 + 1, th);
            for (int ox = 0; ox < N; ++ox) {
                int tx0 = (cx * 256 + ox * 8) * tw / std::max(1, W);
                int tx1 = (cx * 256 + (ox + 1) * 8) * tw / std::max(1, W);
                tx0 = std::clamp(tx0, 0, tw - 1);
                tx1 = std::clamp(tx1, tx0 + 1, tw);
                uint32_t sum = 0;
                for (int yy = ty0; yy < ty1; ++yy) {
                    const uint8_t* row = &thumbTip.alpha[static_cast<size_t>(yy) * tw];
                    for (int xx = tx0; xx < tx1; ++xx) sum += row[xx];
                }
                const float count = static_cast<float>((tx1 - tx0) * (ty1 - ty0));
                out[oy * N + ox] = count > 0.0f ? static_cast<float>(sum) / count : 0.0f;
            }
        }
        return out;
    };

    std::vector<std::array<float, N * N>> tileThumbs;
    tileThumbs.reserve(planes.size());
    for (const auto& plane : planes) tileThumbs.push_back(downscaleTile(plane));
    std::vector<std::array<float, N * N>> cellThumbs;
    cellThumbs.reserve(static_cast<size_t>(cells));
    for (int cy = 0; cy < ROWS; ++cy) {
        for (int cx = 0; cx < COLS; ++cx) cellThumbs.push_back(thumbCell(cx, cy));
    }

    std::vector<std::vector<float>> cost(planes.size(), std::vector<float>(static_cast<size_t>(cells), 0.0f));
    for (size_t t = 0; t < planes.size(); ++t) {
        for (int c = 0; c < cells; ++c) {
            float s = 0.0f;
            const auto& a = tileThumbs[t];
            const auto& b = cellThumbs[static_cast<size_t>(c)];
            for (int i = 0; i < N * N; ++i) s += std::fabs(a[static_cast<size_t>(i)] - b[static_cast<size_t>(i)]);
            cost[t][static_cast<size_t>(c)] = s / static_cast<float>(N * N);
        }
    }
    const std::vector<int> assignment = hungarianAssign(cost);

    auto tip = std::make_shared<BrushTipBitmap>();
    tip->width = W;
    tip->height = H;
    tip->alpha.assign(static_cast<size_t>(W) * static_cast<size_t>(H), 0);
    for (size_t t = 0; t < planes.size(); ++t) {
        const int cell = (t < assignment.size()) ? assignment[t] : -1;
        if (cell < 0 || cell >= cells) continue;
        const int cx = cell % COLS;
        const int cy = cell / COLS;
        const int ox = cx * 256, oy = cy * 256;
        const auto& plane = planes[t];
        for (int y = 0; y < 256 && oy + y < H; ++y) {
            const uint8_t* src = &plane[static_cast<size_t>(y) * 256];
            uint8_t* dst = &tip->alpha[static_cast<size_t>(oy + y) * W + ox];
            const int copyW = std::min(256, W - ox);
            std::memcpy(dst, src, static_cast<size_t>(copyW));
        }
    }
    if (cspAssembledMad(*tip, thumbTip) > 12.0) return nullptr;
    return tip;
}

// --- Procreate .brush / .brushset import ---
// A .brush file is a ZIP archive: Brush.archive (NSKeyedArchiver binary plist with the
// SilicaBrush settings dict), optional shape image(s), Grain.png (2048x2048 grain), and
// a QuickLook thumbnail. .brushset packs several brushes in subfolders. Settings map
// onto BrushSettings where the engine has an equivalent; dynamics with no engine
// counterpart (taper lengths, wet/glaze mix, smudge accumulation, color jitter,
// speed effects, separate per-channel pressure curves) are noted and skipped.

struct ZipEntryData {
    std::string name;
    std::vector<uint8_t> data;
};

inline bool inflateRawBytes(const uint8_t* src, size_t srcSize, size_t outSize,
                            std::vector<uint8_t>& out) {
    out.assign(outSize, 0);
    z_stream zs{};
    zs.next_in = const_cast<Bytef*>(src);
    zs.avail_in = static_cast<uInt>(srcSize);
    zs.next_out = out.data();
    zs.avail_out = static_cast<uInt>(outSize);
    if (inflateInit2(&zs, -15) != Z_OK) return false;
    const int ret = inflate(&zs, Z_FINISH);
    const unsigned long produced = zs.total_out;
    inflateEnd(&zs);
    return ret == Z_STREAM_END && produced == outSize;
}

inline bool readZipEntries(const std::vector<uint8_t>& data, std::vector<ZipEntryData>& out) {
    auto le16 = [&](size_t o) -> uint16_t {
        return static_cast<uint16_t>(data[o] | (data[o + 1] << 8));
    };
    auto le32 = [&](size_t o) -> uint32_t {
        return static_cast<uint32_t>(data[o]) | (static_cast<uint32_t>(data[o + 1]) << 8) |
               (static_cast<uint32_t>(data[o + 2]) << 16) | (static_cast<uint32_t>(data[o + 3]) << 24);
    };
    size_t pos = 0;
    while (pos + 30 <= data.size()) {
        if (std::memcmp(data.data() + pos, "PK\x03\x04", 4) != 0) break;
        const uint16_t flags = le16(pos + 6);
        const uint16_t method = le16(pos + 8);
        const uint32_t compSize = le32(pos + 18);
        const uint32_t uncompSize = le32(pos + 22);
        const uint16_t nameLen = le16(pos + 26);
        const uint16_t extraLen = le16(pos + 28);
        if (nameLen == 0) break;
        const size_t dataStart = pos + 30 + static_cast<size_t>(nameLen) + extraLen;
        if (dataStart + compSize > data.size()) break;
        std::string name(reinterpret_cast<const char*>(data.data() + pos + 30), nameLen);
        const bool isDir = !name.empty() && name.back() == '/';
        if (!isDir && compSize != 0xFFFFFFFFu && uncompSize != 0xFFFFFFFFu) {
            ZipEntryData entry;
            entry.name = name;
            bool ok = false;
            if (method == 0) {
                entry.data.assign(data.begin() + static_cast<ptrdiff_t>(dataStart),
                                  data.begin() + static_cast<ptrdiff_t>(dataStart + compSize));
                ok = true;
            } else if (method == 8) {
                ok = inflateRawBytes(data.data() + dataStart, compSize, uncompSize, entry.data);
            }
            if (ok) out.push_back(std::move(entry));
        }
        pos = dataStart + compSize;
        if (flags & 0x08) {
            // Data descriptor: optional signature + crc + sizes.
            if (pos + 4 <= data.size() && std::memcmp(data.data() + pos, "PK\x07\x08", 4) == 0) pos += 16;
            else pos += 12;
            if (pos > data.size()) break;
        }
    }
    return !out.empty();
}

// Minimal binary-plist (bplist00) reader producing a small variant tree. UID nodes are
// kept as references; resolvePlistUids dereferences an NSKeyedArchiver graph.
struct PlistValue {
    enum class Kind { Null, Bool, Int, Real, String, Data, Array, Dict, Uid };
    Kind kind = Kind::Null;
    bool boolean = false;
    int64_t integer = 0;
    double real = 0.0;
    std::string str;
    std::vector<uint8_t> data;
    std::vector<PlistValue> array;
    std::vector<std::pair<std::string, PlistValue>> dict;
    int64_t uid = 0;
};

inline PlistValue parseBplistObject(const std::vector<uint8_t>& data,
                                    const std::vector<size_t>& offsets,
                                    size_t refSize, size_t index, int depth) {
    PlistValue out;
    if (depth > 64 || index >= offsets.size()) return out;
    const size_t n = data.size();
    size_t pos = offsets[index];
    if (pos >= n) return out;
    auto readBe = [&](size_t at, size_t bytes) -> uint64_t {
        uint64_t v = 0;
        for (size_t i = 0; i < bytes && at + i < n; ++i) v = (v << 8) | data[at + i];
        return v;
    };
    const uint8_t marker = data[pos++];
    const int type = marker >> 4;
    const int info = marker & 0x0F;
    auto readLength = [&](size_t& length) -> bool {
        if (info < 0x0F) { length = static_cast<size_t>(info); return true; }
        if (pos >= n) return false;
        const uint8_t m2 = data[pos++];
        if ((m2 >> 4) != 0x1) return false;
        const size_t bytes = size_t(1) << (m2 & 0x0F);
        if (pos + bytes > n || bytes > 8) return false;
        length = static_cast<size_t>(readBe(pos, bytes));
        pos += bytes;
        return true;
    };
    size_t len = 0;
    switch (type) {
        case 0x0:
            out.kind = PlistValue::Kind::Bool;
            out.boolean = (info == 0x9);
            if (info == 0x0) out.kind = PlistValue::Kind::Null;
            return out;
        case 0x1: {
            const size_t bytes = size_t(1) << info;
            if (pos + bytes > n || bytes > 8) return PlistValue{};
            const uint64_t bits = readBe(pos, bytes);
            out.kind = PlistValue::Kind::Int;
            out.integer = static_cast<int64_t>(bits);
            return out;
        }
        case 0x2: {
            const size_t bytes = size_t(1) << info;
            if (pos + bytes > n || bytes > 8) return PlistValue{};
            const uint64_t bits = readBe(pos, bytes);
            out.kind = PlistValue::Kind::Real;
            if (bytes == 4) {
                const uint32_t b32 = static_cast<uint32_t>(bits);
                float f = 0.0f;
                std::memcpy(&f, &b32, 4);
                out.real = f;
            } else {
                std::memcpy(&out.real, &bits, 8);
            }
            return out;
        }
        case 0x4:
            if (!readLength(len) || pos + len > n) return PlistValue{};
            out.kind = PlistValue::Kind::Data;
            out.data.assign(data.begin() + static_cast<ptrdiff_t>(pos),
                            data.begin() + static_cast<ptrdiff_t>(pos + len));
            return out;
        case 0x5: {
            if (!readLength(len) || pos + len > n) return PlistValue{};
            out.kind = PlistValue::Kind::String;
            out.str.assign(reinterpret_cast<const char*>(data.data() + pos), len);
            return out;
        }
        case 0x6: {
            if (!readLength(len) || pos + len * 2 > n) return PlistValue{};
            out.kind = PlistValue::Kind::String;
            for (size_t i = 0; i < len; ++i) {
                const uint16_t ch = static_cast<uint16_t>((data[pos + i * 2] << 8) | data[pos + i * 2 + 1]);
                if (ch == 0) continue;
                if (ch < 0x80) out.str.push_back(static_cast<char>(ch));
                else if (ch < 0x800) {
                    out.str.push_back(static_cast<char>(0xC0 | (ch >> 6)));
                    out.str.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
                } else {
                    out.str.push_back(static_cast<char>(0xE0 | (ch >> 12)));
                    out.str.push_back(static_cast<char>(0x80 | ((ch >> 6) & 0x3F)));
                    out.str.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
                }
            }
            return out;
        }
        case 0x8: {
            const size_t bytes = static_cast<size_t>(info) + 1;
            if (pos + bytes > n || bytes > 8) return PlistValue{};
            out.kind = PlistValue::Kind::Uid;
            out.uid = static_cast<int64_t>(readBe(pos, bytes));
            return out;
        }
        case 0xA:
        case 0xC: {
            if (!readLength(len) || pos + len * refSize > n) return PlistValue{};
            out.kind = PlistValue::Kind::Array;
            for (size_t i = 0; i < len; ++i) {
                const size_t ref = static_cast<size_t>(readBe(pos + i * refSize, refSize));
                out.array.push_back(parseBplistObject(data, offsets, refSize, ref, depth + 1));
            }
            return out;
        }
        case 0xD: {
            if (!readLength(len) || pos + len * refSize * 2 > n) return PlistValue{};
            out.kind = PlistValue::Kind::Dict;
            for (size_t i = 0; i < len; ++i) {
                const size_t keyRef = static_cast<size_t>(readBe(pos + i * refSize, refSize));
                const size_t valRef = static_cast<size_t>(readBe(pos + (len + i) * refSize, refSize));
                PlistValue key = parseBplistObject(data, offsets, refSize, keyRef, depth + 1);
                PlistValue val = parseBplistObject(data, offsets, refSize, valRef, depth + 1);
                out.dict.emplace_back(key.str, std::move(val));
            }
            return out;
        }
        default:
            return out;
    }
}

inline PlistValue resolvePlistUids(const PlistValue& v, const PlistValue& objects, int depth) {
    if (depth > 32) return PlistValue{};
    if (v.kind == PlistValue::Kind::Uid) {
        if (v.uid < 0 || static_cast<size_t>(v.uid) >= objects.array.size()) return PlistValue{};
        return resolvePlistUids(objects.array[static_cast<size_t>(v.uid)], objects, depth + 1);
    }
    if (v.kind == PlistValue::Kind::Array) {
        PlistValue out;
        out.kind = PlistValue::Kind::Array;
        for (const auto& e : v.array) out.array.push_back(resolvePlistUids(e, objects, depth + 1));
        return out;
    }
    if (v.kind == PlistValue::Kind::Dict) {
        PlistValue out;
        out.kind = PlistValue::Kind::Dict;
        for (const auto& kv : v.dict) {
            out.dict.emplace_back(kv.first, resolvePlistUids(kv.second, objects, depth + 1));
        }
        return out;
    }
    return v;
}

// Parses an NSKeyedArchiver binary plist and returns the resolved root object
// (null-kind value on failure). Plain (non-archiver) dict plists are returned as-is.
inline PlistValue parsePlistArchive(const std::vector<uint8_t>& data) {
    PlistValue nullVal;
    if (data.size() < 40 || std::memcmp(data.data(), "bplist00", 8) != 0) return nullVal;
    const size_t n = data.size();
    const size_t trailer = n - 32;
    auto be64 = [&](size_t at) -> uint64_t {
        uint64_t v = 0;
        for (size_t i = 0; i < 8; ++i) v = (v << 8) | data[at + i];
        return v;
    };
    auto beAt = [&](size_t at, size_t bytes) -> uint64_t {
        uint64_t v = 0;
        for (size_t i = 0; i < bytes; ++i) v = (v << 8) | data[at + i];
        return v;
    };
    const size_t offsetSize = data[trailer + 6];
    const size_t refSize = data[trailer + 7];
    if (offsetSize == 0 || offsetSize > 8 || refSize == 0 || refSize > 8) return nullVal;
    const uint64_t numObjects = be64(trailer + 8);
    const uint64_t topObject = be64(trailer + 16);
    const uint64_t offsetTableOff = be64(trailer + 24);
    if (numObjects == 0 || numObjects > 1000000 || topObject >= numObjects ||
        offsetTableOff + numObjects * offsetSize > n) {
        return nullVal;
    }
    std::vector<size_t> offsets(static_cast<size_t>(numObjects));
    for (uint64_t i = 0; i < numObjects; ++i) {
        offsets[static_cast<size_t>(i)] =
            static_cast<size_t>(beAt(static_cast<size_t>(offsetTableOff) + static_cast<size_t>(i) * offsetSize, offsetSize));
    }
    PlistValue root = parseBplistObject(data, offsets, refSize, static_cast<size_t>(topObject), 0);
    if (root.kind != PlistValue::Kind::Dict) return nullVal;
    const PlistValue* objectsVal = nullptr;
    const PlistValue* topVal = nullptr;
    for (const auto& kv : root.dict) {
        if (kv.first == "$objects") objectsVal = &kv.second;
        if (kv.first == "$top") topVal = &kv.second;
    }
    if (!objectsVal || objectsVal->kind != PlistValue::Kind::Array) return root;
    PlistValue objects = *objectsVal;
    if (topVal && topVal->kind == PlistValue::Kind::Dict) {
        for (const auto& kv : topVal->dict) {
            if (kv.first == "root") return resolvePlistUids(kv.second, objects, 0);
        }
    }
    return resolvePlistUids(root, objects, 0);
}

inline const PlistValue* plistDictGet(const PlistValue& dict, const char* key) {
    if (dict.kind != PlistValue::Kind::Dict) return nullptr;
    for (const auto& kv : dict.dict) {
        if (kv.first == key) return &kv.second;
    }
    return nullptr;
}

inline double plistNum(const PlistValue& dict, const char* key, double fallback) {
    const PlistValue* v = plistDictGet(dict, key);
    if (!v) return fallback;
    if (v->kind == PlistValue::Kind::Real) return v->real;
    if (v->kind == PlistValue::Kind::Int) return static_cast<double>(v->integer);
    return fallback;
}

inline bool plistBool(const PlistValue& dict, const char* key, bool fallback) {
    const PlistValue* v = plistDictGet(dict, key);
    if (!v || v->kind != PlistValue::Kind::Bool) return fallback;
    return v->boolean;
}

inline std::string plistStr(const PlistValue& dict, const char* key, const std::string& fallback) {
    const PlistValue* v = plistDictGet(dict, key);
    if (!v || v->kind != PlistValue::Kind::String) return fallback;
    return v->str;
}

// Evaluates a ValkyrieMagnitudinalCurve (points dict with NS.objects "{x, y}" strings)
// at the 5 engine control positions. Returns true when the curve is non-identity.
inline bool procreatePressureCurve(const PlistValue* curveObj,
                                   std::array<std::array<float, 2>, 5>& out) {
    if (!curveObj || curveObj->kind != PlistValue::Kind::Dict) return false;
    const PlistValue* points = plistDictGet(*curveObj, "points");
    if (!points || points->kind != PlistValue::Kind::Dict) return false;
    const PlistValue* objs = plistDictGet(*points, "NS.objects");
    if (!objs || objs->kind != PlistValue::Kind::Array || objs->array.empty()) return false;
    std::vector<std::pair<float, float>> pts;
    for (const auto& e : objs->array) {
        if (e.kind != PlistValue::Kind::String) continue;
        float x = 0.0f, y = 0.0f;
        if (std::sscanf(e.str.c_str(), "{%f,%f}", &x, &y) == 2) pts.emplace_back(x, y);
    }
    if (pts.size() < 2) return false;
    std::sort(pts.begin(), pts.end());
    auto eval = [&](float qx) {
        if (qx <= pts.front().first) return pts.front().second;
        if (qx >= pts.back().first) return pts.back().second;
        for (size_t i = 1; i < pts.size(); ++i) {
            if (qx <= pts[i].first) {
                const float span = pts[i].first - pts[i - 1].first;
                const float t = span > 0.0001f ? (qx - pts[i - 1].first) / span : 0.0f;
                return pts[i - 1].second + (pts[i].second - pts[i - 1].second) * t;
            }
        }
        return pts.back().second;
    };
    bool nonIdentity = false;
    const float xs[5] = {0.0f, 0.25f, 0.5f, 0.75f, 1.0f};
    for (int i = 0; i < 5; ++i) {
        const float y = std::clamp(eval(xs[i]), 0.0f, 1.0f);
        out[static_cast<size_t>(i)] = {xs[i], y};
        if (std::fabs(y - xs[i]) > 0.01f) nonIdentity = true;
    }
    return nonIdentity;
}

inline std::string lowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

inline std::string plistBaseName(const std::string& path) {
    const size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

// Box-downscales a grayscale image to at most maxDim on its longest side.
inline AbrPatternImage downscaleGray(const uint8_t* gray, int w, int h, int maxDim) {
    AbrPatternImage img;
    if (!gray || w <= 0 || h <= 0) return img;
    const int factor = std::max(1, (std::max(w, h) + maxDim - 1) / maxDim);
    const int dw = std::max(1, w / factor);
    const int dh = std::max(1, h / factor);
    img.width = dw;
    img.height = dh;
    img.channels = 1;
    img.data.resize(static_cast<size_t>(dw) * dh);
    for (int oy = 0; oy < dh; ++oy) {
        for (int ox = 0; ox < dw; ++ox) {
            uint32_t acc = 0;
            int cnt = 0;
            for (int dy = 0; dy < factor; ++dy) {
                const int sy = oy * factor + dy;
                if (sy >= h) break;
                const uint8_t* row = gray + static_cast<size_t>(sy) * w;
                for (int dx = 0; dx < factor; ++dx) {
                    const int sx = ox * factor + dx;
                    if (sx >= w) break;
                    acc += row[sx];
                    ++cnt;
                }
            }
            img.data[static_cast<size_t>(oy) * dw + ox] =
                static_cast<uint8_t>(cnt ? acc / static_cast<uint32_t>(cnt) : 0);
        }
    }
    return img;
}

// Procreate Shape images: white ink on black/transparent. Uses the alpha channel when
// it varies, otherwise luminance as the mask (white paints), then trims empty edges
// (converters trim shape images to their painted bbox).
inline std::shared_ptr<BrushTipBitmap> decodeProcreateShape(const uint8_t* data, size_t size) {
    int w = 0, h = 0, ch = 0;
    uint8_t* decoded = stbi_load_from_memory(data, static_cast<int>(size), &w, &h, &ch, 4);
    if (!decoded || w <= 0 || h <= 0) {
        if (decoded) stbi_image_free(decoded);
        return nullptr;
    }
    const size_t pixels = static_cast<size_t>(w) * static_cast<size_t>(h);
    std::vector<uint8_t> alpha(pixels, 0);
    bool hasAlpha = false;
    for (size_t i = 0; i < pixels; ++i) {
        const uint8_t a = decoded[i * 4 + 3];
        if (a != 0 && a != 255) hasAlpha = true;
    }
    int minX = w, minY = h, maxX = -1, maxY = -1;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const size_t i = static_cast<size_t>(y) * w + x;
            uint8_t a;
            if (hasAlpha) {
                a = decoded[i * 4 + 3];
            } else {
                a = static_cast<uint8_t>((decoded[i * 4 + 0] * 77 + decoded[i * 4 + 1] * 150 +
                                          decoded[i * 4 + 2] * 29) >> 8);
            }
            alpha[i] = a;
            if (a > 0) {
                minX = std::min(minX, x); maxX = std::max(maxX, x);
                minY = std::min(minY, y); maxY = std::max(maxY, y);
            }
        }
    }
    stbi_image_free(decoded);
    if (maxX < 0) return nullptr;
    auto tip = std::make_shared<BrushTipBitmap>();
    tip->width = maxX - minX + 1;
    tip->height = maxY - minY + 1;
    tip->alpha.resize(static_cast<size_t>(tip->width) * static_cast<size_t>(tip->height));
    for (int y = 0; y < tip->height; ++y) {
        const uint8_t* src = &alpha[static_cast<size_t>(minY + y) * w + minX];
        std::memcpy(&tip->alpha[static_cast<size_t>(y) * tip->width], src,
                    static_cast<size_t>(tip->width));
    }
    return tip;
}

inline std::vector<ImportedBrush> importProcreateBrush(const std::string& path,
                                                       const std::vector<uint8_t>& data) {
    std::vector<ImportedBrush> result;
    std::vector<ZipEntryData> entries;
    if (!readZipEntries(data, entries)) return result;

    auto folderOf = [](const std::string& name) {
        const size_t slash = name.find_last_of('/');
        return slash == std::string::npos ? std::string() : name.substr(0, slash);
    };

    for (const auto& archive : entries) {
        if (lowerAscii(plistBaseName(archive.name)) != "brush.archive") continue;
        const PlistValue settings = parsePlistArchive(archive.data);
        if (settings.kind != PlistValue::Kind::Dict) continue;
        const std::string folder = folderOf(archive.name);

        auto inFolder = [&](const ZipEntryData& e) { return folderOf(e.name) == folder; };

        ImportedBrush brush;
        brush.name = plistStr(settings, "name", "");
        if (brush.name.empty() || brush.name == "$null") {
            brush.name = !folder.empty() ? plistBaseName(folder) : std::string();
            if (brush.name.empty()) {
                brush.name = path;
                const size_t slash = brush.name.find_last_of("/\\");
                if (slash != std::string::npos) brush.name = brush.name.substr(slash + 1);
                const size_t dot = brush.name.find_last_of('.');
                if (dot != std::string::npos) brush.name = brush.name.substr(0, dot);
            }
        }
        if (brush.name.empty()) brush.name = "Procreate Brush";

        BrushSettings& s = brush.settings;
        s.tip = BrushTipKind::SoftRound;
        s.hardness = plistBool(settings, "shapeFilter", false) ? 0.9f : 0.7f;
        const double paintSize = plistNum(settings, "paintSize", 0.05);
        const double maxSizeFrac = plistNum(settings, "maxSize", 1.0);
        const double minSizeFrac = plistNum(settings, "minSize", 0.0);
        // Diameter is set after the shape lookup (round tips stamp at a share of the
        // size square). Brushconv descriptors: diameter = 256 * lerp(min,max,paintSize).
        (void)paintSize;
        const double paintOpacity = plistNum(settings, "paintOpacity", 1.0);
        const double maxOpacity = plistNum(settings, "maxOpacity", 1.0);
        const double minOpacity = plistNum(settings, "minOpacity", 0.0);
        // Opacity slider lerps min..max (brushconv Brush::opacity).
        s.opacity = std::clamp(static_cast<float>(minOpacity + (maxOpacity - minOpacity) * paintOpacity), 0.05f, 1.0f);
        const double glaze = plistNum(settings, "dynamicsGlazedFlow",
                                      plistNum(settings, "dynamicsGlazeFlow", 1.0));
        s.flow = std::clamp(static_cast<float>(std::pow(std::max(glaze, 0.0), 2.5)), 0.01f, 1.0f);
        // Procreate's build-up rendering accumulates sublinearly and keeps grain holes;
        // blendByDarken gives the same overlap compensation + strongest-texel wins.
        s.blendByDarken = true;
        const double plotSpacing = plistNum(settings, "plotSpacing", 0.0);
        // File spacing -> control: (v/2)^(1/2.2) (brushconv Curve(2.0)); 0 clamps to a
        // dense continuous stamp (engine minimum step still applies).
        const double spacingControl = std::pow(std::max(plotSpacing, 0.0) / 2.0, 1.0 / 2.2);
        s.spacing = std::clamp(static_cast<float>(spacingControl), 0.04f, 1.5f);
        // shapeScatter is rotation scatter (half-turns 0..2); lateral stamp throw comes
        // from plotJitter (Curve(3.0) control), used as the engine position scatter.
        const double lateralControl = std::pow(std::max(plistNum(settings, "plotJitter", 0.0), 0.0) / 3.0, 1.0 / 2.2);
        s.scatter = std::clamp(static_cast<float>(lateralControl), 0.0f, 2.0f);
        s.roundness = std::clamp(static_cast<float>(plistNum(settings, "shapeRoundness", 1.0)), 0.1f, 1.0f);
        s.sizeJitter = std::clamp(static_cast<float>(plistNum(settings, "dynamicsJitterSize", 0.0)), 0.0f, 1.0f);
        // Uniform 50% stabilization default for every brush (overrides authored
        // plotSmoothing; editable per brush afterwards).
        s.stabilizer = 0.5f;
        s.tiltAngle = plistBool(settings, "shapeAzimuth", false) &&
                      plistNum(settings, "dynamicsTiltAngle", 0.0) > 0.5;
        // shapeScatter is rotation scatter in half-turns (0..2); engine randomRotation
        // is a fraction of a full turn, gated by the randomise flag.
        s.randomRotation = plistBool(settings, "shapeRandomise", false)
            ? std::clamp(static_cast<float>(plistNum(settings, "shapeScatter", 0.0) * 0.5), 0.0f, 1.0f)
            : 0.0f;
        // shapeRotation (-1..1): stamps rotate with the stroke direction
        // (1 = follow, 0 = static, -1 = inverse). Azimuth overrides it when the
        // pencil tilts (engine precedence), matching Procreate's input styles.
        s.directionRotation = std::clamp(static_cast<float>(plistNum(settings, "shapeRotation", 0.0)), -1.0f, 1.0f);
        // Stroke-start/end taper: taper lengths are in the same length currency the
        // CSP converters use (CSP In/OutLength px / 400); taperSize is the end-size ratio.
        {
            const double taperStart = plistNum(settings, "taperStartLength", 0.0);
            const double taperEnd = plistNum(settings, "taperEndLength", 0.0);
            const float taperSize = std::clamp(static_cast<float>(plistNum(settings, "taperSize", 0.3)), 0.05f, 1.0f);
            if (taperStart > 0.0001) {
                s.taperInPx = static_cast<float>(taperStart * 400.0);
                s.taperRatio = taperSize;
            }
            if (taperEnd > 0.0001) {
                s.taperOutPx = static_cast<float>(taperEnd * 400.0);
                s.taperOutRatio = taperSize;
            }
        }

        // Pressure dynamics: strength gates the range; curves map onto the shared
        // engine pressure curve (opacity curve wins when both are active).
        const double opacityStrength = plistNum(settings, "dynamicsPressureOpacity", 0.0);
        s.pressureOpacity = opacityStrength > 0.5 && maxOpacity > 0.001;
        if (s.pressureOpacity) {
            s.pressureOpacityMin = std::clamp(static_cast<float>(minOpacity / maxOpacity), 0.01f, 1.0f);
            s.pressureOpacityMax = 1.0f;
        }
        const double sizeStrength = plistNum(settings, "dynamicsPressureSize", 0.0);
        s.pressureSize = sizeStrength > 0.5 && maxSizeFrac > 0.001;
        if (s.pressureSize) {
            s.pressureSizeMin = std::clamp(static_cast<float>(minSizeFrac / maxSizeFrac), 0.01f, 1.0f);
            s.pressureSizeMax = 1.0f;
        }
        std::array<std::array<float, 2>, 5> curve{};
        bool curveSet = procreatePressureCurve(plistDictGet(settings, "dynamicsPressureOverall"), curve);
        if (!curveSet && s.pressureOpacity) {
            curveSet = procreatePressureCurve(plistDictGet(settings, "dynamicsPressureOpacityCurve"), curve);
        }
        if (!curveSet && s.pressureSize) {
            curveSet = procreatePressureCurve(plistDictGet(settings, "dynamicsPressureSizeCurve"), curve);
        }
        if (curveSet) {
            s.pressureCurve = curve;
            s.pressureCurveActive = true;
        } else {
            // No authored curve bend: Procreate pressure response is linear between
            // the min/max strengths, so no gamma shaping either.
            s.pressureGamma = 1.0f;
        }

        // Shape/stamp image: the bundledShapePath entry when present in the archive,
        // otherwise the largest non-grain, non-thumbnail image in the same folder.
        const std::string shapePath = plistStr(settings, "bundledShapePath", "");
        const ZipEntryData* grainEntry = nullptr;
        const ZipEntryData* shapeEntry = nullptr;
        size_t shapeBytes = 0;
        for (const auto& e : entries) {
            if (!inFolder(e)) continue;
            const std::string base = lowerAscii(plistBaseName(e.name));
            const bool isImage = base.size() > 4 &&
                (base.substr(base.size() - 4) == ".png" || base.substr(base.size() - 4) == ".jpg" ||
                 base.substr(base.size() - 5) == ".jpeg");
            if (!isImage) continue;
            if (base.find("grain") != std::string::npos) {
                if (!grainEntry) grainEntry = &e;
                continue;
            }
            if (e.name.size() >= 10 && lowerAscii(e.name).find("quicklook") != std::string::npos) continue;
            if (!shapePath.empty() && shapePath != "$null" &&
                lowerAscii(plistBaseName(shapePath)) == base) {
                shapeEntry = &e;
                break;
            }
            if (e.data.size() > shapeBytes) {
                shapeBytes = e.data.size();
                shapeEntry = &e;
            }
        }
        {
            // Stamp diameter from the size slider (brushconv: 256px per size unit,
            // round tips cover a share of the square).
            const double share = shapeEntry ? 1.0 : 0.8157;
            const double diam = 256.0 * (minSizeFrac + (maxSizeFrac - minSizeFrac) * paintSize) * share;
            s.size = std::clamp(static_cast<float>(diam), 1.0f, 400.0f);
            const double orient = plistNum(settings, "shapeOrientation", 1.0);
            const double turnDeg = (orient >= 1.5 && orient < 2.5) ? 180.0
                                 : (orient >= 2.5 && orient < 3.5) ? 90.0
                                 : (orient >= 3.5) ? -90.0 : 0.0;
            s.angleDeg = static_cast<float>(
                plistNum(settings, "shapeAngle", 0.0) * 180.0 / 3.14159265 + turnDeg);
        }
        if (shapeEntry) {
            if (auto tip = decodeProcreateShape(shapeEntry->data.data(), shapeEntry->data.size())) {
                s.customTip = std::shared_ptr<const BrushTipBitmap>(tip);
            }
        }

        // Grain texture (canvas-anchored pattern), period scaled by textureScale.
        if (grainEntry) {
            int gw = 0, gh = 0, gch = 0;
            uint8_t* gray = stbi_load_from_memory(grainEntry->data.data(),
                                                  static_cast<int>(grainEntry->data.size()),
                                                  &gw, &gh, &gch, 1);
            if (gray && gw > 0 && gh > 0) {
                // Keep the grain at its authored resolution (2048x2048 in shipped
                // brushes); the period formula below maps texture pixels to canvas
                // pixels, so downscaling would only blur the grain the author drew.
                AbrPatternImage grain = downscaleGray(gray, gw, gh, 2048);
                stbi_image_free(gray);
                const double texScale = std::max(plistNum(settings, "textureScale", 1.0), 1.0 / 32.0);
                const double zoom = std::clamp(plistNum(settings, "textureZoom", 1.0), 0.0, 1.0);
                // Grain tile period (brushconv): a canvas-fixed (texturized) grain tiles
                // at imageWidth * scale / sqrt(2); a moving grain follows the moving-tile
                // formula (cropped constant vs stamp-following by zoom).
                const double texApplication = plistNum(settings, "textureApplication", 1.0);
                double period;
                if (texApplication < 0.5) {
                    const double follow = 0.70710678 / texScale;
                    const double cropped = s.size / std::max(362.038 * texScale, 362.038 / 32.0 / 128.0);
                    period = s.size / std::max(follow * (1.0 - zoom) + cropped * zoom, 1e-3);
                } else {
                    period = static_cast<double>(gw) * texScale / 1.41421356;
                }
                period = std::clamp(period, 8.0, 20000.0);
                const double scalePct = grain.width > 0
                    ? 100.0 * period / static_cast<double>(grain.width)
                    : 100.0;
                if (auto tex = makeBrushTexture(grain, static_cast<float>(scalePct))) {
                    s.texture = tex;
                    s.textureDepthPct = std::clamp(
                        static_cast<float>(plistNum(settings, "grainDepth", 1.0) * 100.0), 0.0f, 100.0f);
                    s.textureInvert = plistBool(settings, "textureInverted", false);
                    // Grain blend keys use the layer blend numbering (brushconv BLENDS):
                    // 0 Normal, 1 Multiply, 2 Screen, 3 Add, 4 Lighten, 7 Subtract,
                    // 8 LinearBurn, 9 ColorDodge, 10 ColorBurn, 11 Overlay, 12 HardLight,
                    // 17 SoftLight, 19/34 Darken, 20 HardMix.
                    const PlistValue* gbv = plistDictGet(settings, "grainBlendModeExtended");
                    if (!gbv) gbv = plistDictGet(settings, "grainBlendMode");
                    int mapped = static_cast<int>(BrushTextureBlend::Normal);
                    if (gbv && (gbv->kind == PlistValue::Kind::Real || gbv->kind == PlistValue::Kind::Int)) {
                        const double gv = gbv->kind == PlistValue::Kind::Real
                            ? gbv->real : static_cast<double>(gbv->integer);
                        switch (static_cast<int>(std::lround(gv))) {
                            case 1: mapped = static_cast<int>(BrushTextureBlend::Multiply); break;
                            case 2: mapped = static_cast<int>(BrushTextureBlend::Screen); break;
                            case 3: mapped = static_cast<int>(BrushTextureBlend::LinearDodge); break;
                            case 4: mapped = static_cast<int>(BrushTextureBlend::Lighten); break;
                            case 7: mapped = static_cast<int>(BrushTextureBlend::Subtract); break;
                            case 8: mapped = static_cast<int>(BrushTextureBlend::LinearBurn); break;
                            case 9: mapped = static_cast<int>(BrushTextureBlend::ColorDodge); break;
                            case 10: mapped = static_cast<int>(BrushTextureBlend::ColorBurn); break;
                            case 11: mapped = static_cast<int>(BrushTextureBlend::Overlay); break;
                            case 12: mapped = static_cast<int>(BrushTextureBlend::HardLight); break;
                            case 17: mapped = static_cast<int>(BrushTextureBlend::SoftLight); break;
                            case 19: mapped = static_cast<int>(BrushTextureBlend::Darken); break;
                            case 20: mapped = static_cast<int>(BrushTextureBlend::HardMix); break;
                            case 34: mapped = static_cast<int>(BrushTextureBlend::Darken); break;
                            default: break;
                        }
                    }
                    s.textureBlendMode = mapped;
                }
            }
        }

        result.push_back(std::move(brush));
    }
    return result;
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
    double rotationEffector = 0.0, patternOrderType = 3.0;
    double reverseH = 0.0, reverseV = 0.0;
    double useIn = 0.0, inLength = 0.0, inLengthUnit = 0.0, inRatio = 100.0;
    double brushSizeUnit = 0.0;
    double useOut = 0.0, outLength = 0.0, outLengthUnit = 0.0, outRatio = 100.0;
    int usePatternImage = 0, blendByDarken = 0;
    std::vector<uint8_t> patternArray;
    float pressureSizeMin = 0.18f, pressureSizeMax = 1.0f;
    float pressureOpacityMin = 0.08f, pressureOpacityMax = 1.0f;
    bool opacityRangeRead = false, flowRangeRead = false;
    float flowMin = 0.0f, flowMax = 1.0f;
    bool curveActive = false;
    std::array<std::array<float, 2>, 5> pressureCurve{};
    // The Node row points at the live Variant (NodeVariantID); the init variant is
    // the reset-to-default copy and a sparse override row may sort first, so
    // select by ID when available and fall back to the first full row.
    double nodeVariantId = -1.0;
    {
        void* nodeVarStmt = nullptr;
        if (prepareFn(db, "SELECT NodeVariantID FROM Node LIMIT 1;", -1, &nodeVarStmt, nullptr) == 0 && nodeVarStmt) {
            if (stepFn(nodeVarStmt) == 100) nodeVariantId = doubleFn(nodeVarStmt, 0);
            finalizeFn(nodeVarStmt);
        }
    }
    void* varStmt = nullptr;
    const char* kVariantCols =
        "BrushSize, BrushInterval, Opacity, BrushFlow, BrushHardness, "
        "BrushRotation, BrushRotationRandomScale, BrushBlur, BrushThickness, "
        "BrushUsePatternImage, BrushPatternImageArray, BrushBlendPatternByDarken, "
        "BrushSizeEffector, BrushOpacityEffector, BrushFlowEffector, "
        "BrushRotationEffector, BrushPatternOrderType, BrushPatternReverseHorizontal, "
        "BrushPatternReverseVertical, BrushUseIn, BrushInLength, BrushInLengthUnit, BrushInRatio, "
        "BrushSizeUnit, BrushUseOut, BrushOutLength, BrushOutLengthUnit, BrushOutRatio";
    std::string variantSql;
    if (nodeVariantId > 0.0) {
        char idBuf[32];
        std::snprintf(idBuf, sizeof(idBuf), "%lld", static_cast<long long>(nodeVariantId));
        variantSql = std::string("SELECT ") + kVariantCols + " FROM Variant WHERE VariantID=" + idBuf + " LIMIT 1;";
    } else {
        variantSql = std::string("SELECT ") + kVariantCols +
                     " FROM Variant WHERE BrushSize IS NOT NULL ORDER BY _PW_ID LIMIT 1;";
    }
    if (prepareFn(db, variantSql.c_str(), -1, &varStmt, nullptr) != 0 || !varStmt) {
        // Older exports may lack the newer columns; retry with the legacy set.
        varStmt = nullptr;
        if (prepareFn(db, "SELECT BrushSize, BrushInterval, Opacity, BrushFlow, BrushHardness, "
                           "BrushRotation, BrushRotationRandomScale, BrushBlur, BrushThickness, "
                           "BrushUsePatternImage, BrushPatternImageArray, BrushBlendPatternByDarken, "
                           "BrushSizeEffector, BrushOpacityEffector "
                           "FROM Variant WHERE BrushSize IS NOT NULL ORDER BY _PW_ID LIMIT 1;",
                      -1, &varStmt, nullptr) != 0 || !varStmt) {
            varStmt = nullptr;
        }
    }
    if (varStmt) {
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
            rotationEffector = doubleFn(varStmt, 15);
            patternOrderType = doubleFn(varStmt, 16);
            reverseH = doubleFn(varStmt, 17);
            reverseV = doubleFn(varStmt, 18);
            useIn = doubleFn(varStmt, 19);
            inLength = doubleFn(varStmt, 20);
            inLengthUnit = doubleFn(varStmt, 21);
            inRatio = doubleFn(varStmt, 22);
            brushSizeUnit = doubleFn(varStmt, 23);
            useOut = doubleFn(varStmt, 24);
            outLength = doubleFn(varStmt, 25);
            outLengthUnit = doubleFn(varStmt, 26);
            outRatio = doubleFn(varStmt, 27);
            // Effector blobs (big-endian): [len][240][flags][min][max]... then a graph
            // object [len][type][inputMax][12][count][16][(double x, double y) * count].
            // Flags bit 0x10 selects pen pressure as the input. The graph maps pressure
            // across the min..max range; an identity graph leaves the range linear.
            auto readEffector = [&](int col, float& lo, float& hi, bool& rangeRead,
                                    std::array<std::array<float, 2>, 5>& graph, bool& graphSet) {
                const void* p = blobFn(varStmt, col);
                const int n = bytesFn(varStmt, col);
                if (!p || n < 20) return;
                const uint8_t* q = static_cast<const uint8_t*>(p);
                auto be32at = [&](size_t o) -> int32_t {
                    if (o + 4 > static_cast<size_t>(n)) return -1;
                    const uint32_t v = (static_cast<uint32_t>(q[o]) << 24) |
                                       (static_cast<uint32_t>(q[o + 1]) << 16) |
                                       (static_cast<uint32_t>(q[o + 2]) << 8) |
                                       static_cast<uint32_t>(q[o + 3]);
                    return static_cast<int32_t>(v);
                };
                const int32_t flags = be32at(8);
                if (!(flags & 0x10)) return; // pen-pressure input not enabled
                const int32_t a = be32at(12), b = be32at(16);
                if (a >= 0 && b >= 0 && a <= 100 && b <= 100 && b > a) {
                    lo = std::clamp(static_cast<float>(a) / 100.0f, 0.01f, 1.0f);
                    hi = std::clamp(static_cast<float>(b) / 100.0f, lo, 1.0f);
                    rangeRead = true;
                }
                // Graph object at offset 32; validate its fixed sub-header, then sample.
                if (n < 56 || be32at(44) != 12 || be32at(52) != 16) return;
                const int32_t count = be32at(48);
                if (count < 2 || count > 64 || 56 + static_cast<size_t>(count) * 16 > static_cast<size_t>(n)) return;
                auto beDouble = [&](size_t o) {
                    uint64_t bits = 0;
                    for (int i = 0; i < 8; ++i) bits = (bits << 8) | q[o + static_cast<size_t>(i)];
                    double v = 0.0;
                    std::memcpy(&v, &bits, sizeof(v));
                    return static_cast<float>(v);
                };
                std::vector<std::pair<float, float>> pts;
                for (int32_t i = 0; i < count; ++i) {
                    const size_t o = 56 + static_cast<size_t>(i) * 16;
                    const float gx = beDouble(o), gy = beDouble(o + 8);
                    if (!std::isfinite(gx) || !std::isfinite(gy)) return;
                    pts.emplace_back(std::clamp(gx, 0.0f, 1.0f), std::clamp(gy, 0.0f, 1.0f));
                }
                std::sort(pts.begin(), pts.end());
                bool nonIdentity = false;
                const float xs[5] = {0.0f, 0.25f, 0.5f, 0.75f, 1.0f};
                for (int i = 0; i < 5; ++i) {
                    float y = pts.back().second;
                    if (xs[i] <= pts.front().first) {
                        y = pts.front().second;
                    } else {
                        for (size_t k = 1; k < pts.size(); ++k) {
                            if (xs[i] <= pts[k].first) {
                                const float span = pts[k].first - pts[k - 1].first;
                                const float t = span > 1e-6f ? (xs[i] - pts[k - 1].first) / span : 0.0f;
                                y = pts[k - 1].second + (pts[k].second - pts[k - 1].second) * t;
                                break;
                            }
                        }
                    }
                    graph[static_cast<size_t>(i)] = {xs[i], std::clamp(y, 0.0f, 1.0f)};
                    if (std::fabs(graph[static_cast<size_t>(i)][1] - xs[i]) > 0.01f) nonIdentity = true;
                }
                if (nonIdentity) graphSet = true;
            };
            {
                std::array<std::array<float, 2>, 5> sizeGraph{}, opacityGraph{};
                bool sizeGraphSet = false, opacityGraphSet = false, discardRange = false;
                std::array<std::array<float, 2>, 5> discardGraph;
                bool discardGraphSet = false;
                readEffector(12, pressureSizeMin, pressureSizeMax, discardRange, sizeGraph, sizeGraphSet);
                readEffector(13, pressureOpacityMin, pressureOpacityMax, opacityRangeRead, opacityGraph, opacityGraphSet);
                readEffector(14, flowMin, flowMax, flowRangeRead, discardGraph, discardGraphSet);
                // The engine has one shared pressure curve; CSP authors separate size and
                // opacity graphs. Prefer the size graph, then opacity (flow graph noted).
                if (sizeGraphSet) { pressureCurve = sizeGraph; curveActive = true; }
                else if (opacityGraphSet) { pressureCurve = opacityGraph; curveActive = true; }
            }
        }
        finalizeFn(varStmt);
    }

    // Clip Studio pattern brushes store every pattern image as a separate MaterialFile row;
    // follow BrushPatternImageArray so duplicate entries weight patterns exactly like CSP.
    struct TipEntry {
        std::string uuid;
        std::shared_ptr<const BrushTipBitmap> tip;
        bool fullRes = false; // true when extracted from the layer payload, not the thumbnail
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
            // Prefer the full-resolution tile payload over the small thumbnail when the
            // layer file carries one (validated against the thumbnail before use).
            bool fullRes = false;
            if (auto full = extractCspFullResTip(tarBytes, *tip)) {
                tip = std::move(full);
                fullRes = true;
            }
            // CSP "reverse pattern horizontally/vertically" flips the stamp image.
            if (reverseH > 0.5 || reverseV > 0.5) {
                auto flipped = std::make_shared<BrushTipBitmap>();
                flipped->width = tip->width;
                flipped->height = tip->height;
                flipped->alpha.resize(tip->alpha.size());
                for (int32_t yy = 0; yy < tip->height; ++yy) {
                    const int32_t sy = reverseV > 0.5 ? (tip->height - 1 - yy) : yy;
                    const uint8_t* srcRow = &tip->alpha[static_cast<size_t>(sy) * tip->width];
                    uint8_t* dstRow = &flipped->alpha[static_cast<size_t>(yy) * tip->width];
                    for (int32_t xx = 0; xx < tip->width; ++xx) {
                        const int32_t sx = reverseH > 0.5 ? (tip->width - 1 - xx) : xx;
                        dstRow[xx] = srcRow[sx];
                    }
                }
                tip = std::move(flipped);
            }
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
            entries.push_back({uuid, std::shared_ptr<const BrushTipBitmap>(std::move(tip)), fullRes});
        }
        finalizeFn(fileStmt);
    }

    std::vector<std::shared_ptr<const BrushTipBitmap>> patternSequence;
    bool firstTipFullRes = false;
    for (const auto& uuid : sutPatternUuids(patternArray)) {
        for (const auto& entry : entries) {
            if (!uuid.empty() && entry.uuid == uuid) {
                if (patternSequence.empty()) firstTipFullRes = entry.fullRes;
                patternSequence.push_back(entry.tip);
                break;
            }
        }
    }
    if (patternSequence.empty()) {
        for (const auto& entry : entries) {
            if (patternSequence.empty()) firstTipFullRes = entry.fullRes;
            patternSequence.push_back(entry.tip);
        }
    }

    if (!patternSequence.empty()) {
        ImportedBrush brush;
        brush.name = brushName;
        brush.settings = importedTipSettings(patternSequence.front());
        brush.settings.customTip = patternSequence.front();
        brush.settings.customTips = patternSequence;
        if (patternSequence.size() > 1) brush.settings.customTip.reset();
        float defaultSize = static_cast<float>(brushSize);
        if (usePatternImage != 0 && brushSizeUnit > 1.5 && brushSizeUnit < 2.5) {
            // BrushSizeUnit 2 stores the size in 10px units, verified against CSP
            // itself: its Ground brush on a 2363px pattern stores 30.0 and CSP
            // displays (and stamps) 300.0px; Light crosshatch stores 50.0 and
            // displays 500.0. (Editing the size in CSP rewrites it as unit-0 px.)
            defaultSize *= 10.0f;
        }
        if (defaultSize > 0.0f) {
            brush.settings.size = std::clamp(defaultSize, 4.0f, 2000.0f);
        }
        if (interval > 0.0) {
            float spacing = static_cast<float>(interval / 100.0);
            if (usePatternImage != 0 && !firstTipFullRes) {
                // CSP pattern tips are soft; the embedded thumbnail is a hard silhouette, so wider
                // spacing keeps the individual cloud puffs visible instead of merging into a line.
                // Full-resolution tips carry their own soft detail, so the authored spacing stands.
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
        // CSP effector ranges/graphs are the authored pressure response (linear
        // between min/max unless a graph bends it), so no extra gamma shaping.
        brush.settings.pressureGamma = 1.0f;
        if (curveActive) {
            brush.settings.pressureCurve = pressureCurve;
            brush.settings.pressureCurveActive = true;
        }
        // Angle controllers (BrushRotationEffector bits): 0x10 pen direction (tilt
        // azimuth), 0x20 barrel rotation, 0x40 stroke direction (direction of line).
        const int rotEff = static_cast<int>(rotationEffector);
        if (rotEff & 0x10) brush.settings.tiltAngle = true;
        if (rotEff & 0x20) brush.settings.barrelAngle = true;
        if (rotEff & 0x40) brush.settings.directionRotation = 1.0f;
        // Pattern order type 0 cycles the pattern images in order; 3 picks randomly.
        if (patternOrderType < 0.5) brush.settings.patternSequential = true;
        // Stroke-start taper ("In"): size ramps from InRatio up over InLength.
        if (useIn > 0.5 && inLength > 0.0) {
            brush.settings.taperInPx = inLengthUnit < 0.5
                ? static_cast<float>(inLength)
                : static_cast<float>(inLength / 100.0) * brush.settings.size;
            brush.settings.taperRatio = std::clamp(static_cast<float>(inRatio / 100.0), 0.05f, 1.0f);
        }
        // Stroke-end taper ("Out"): size ramps down to OutRatio over OutLength.
        if (useOut > 0.5 && outLength > 0.0) {
            brush.settings.taperOutPx = outLengthUnit < 0.5
                ? static_cast<float>(outLength)
                : static_cast<float>(outLength / 100.0) * brush.settings.size;
            brush.settings.taperOutRatio = std::clamp(static_cast<float>(outRatio / 100.0), 0.05f, 1.0f);
        }
        brush.settings.pressureSizeMin = pressureSizeMin;
        brush.settings.pressureSizeMax = pressureSizeMax;
        // CSP multiplies opacity and flow effector responses; fold the flow range
        // into the opacity range (endpoints exact, middle linearised).
        if (flowRangeRead && opacityRangeRead) {
            pressureOpacityMin = std::clamp(pressureOpacityMin * flowMin, 0.01f, 1.0f);
            pressureOpacityMax = std::clamp(pressureOpacityMax * flowMax, pressureOpacityMin, 1.0f);
        }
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
    if ((lower.size() >= 9 && lower.substr(lower.size() - 9) == ".brushset") ||
        (lower.size() >= 6 && lower.substr(lower.size() - 6) == ".brush")) {
        return importProcreateBrush(path, data);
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
    if (data.size() >= 4 && std::memcmp(data.data(), "PK\x03\x04", 4) == 0) {
        auto procreate = importProcreateBrush(path, data);
        if (!procreate.empty()) return procreate;
    }
    return {};
}

} // namespace brush_import_detail

inline std::vector<ImportedBrush> importBrushFile(const std::string& path) {
    return brush_import_detail::importBrushFile(path);
}

} // namespace canvas::features
