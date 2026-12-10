#include "features/brush_import_internal.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <zlib.h>

namespace canvas::features {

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

struct AbrDynamics {
    bool present = false;
    int control = -1;
    double jitter = 0.0;  // percent
    double minPct = 0.0;  // "Mnm " minimum, percent
    int fadeSteps = 25;   // "fStp" fade length in steps
};

static std::string ucs2Name(BeReader& r)
{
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

static bool readSampledBrush(BeReader& r, int32_t version, int32_t subversion,
                             size_t recordEnd, const std::string& baseName, int32_t index,
                             ImportedBrush& out)
{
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

static bool abrDescriptorBool(const std::vector<uint8_t>& data, const char* key)
{
    const std::string pattern = std::string(key) + "bool";
    auto it = std::search(data.begin(), data.end(), pattern.begin(), pattern.end());
    if (it == data.end()) return false;
    const size_t at = static_cast<size_t>(it - data.begin()) + pattern.size();
    return at < data.size() && data[at] != 0;
}

static int abrDescriptorLong(const std::vector<uint8_t>& data, const char* key)
{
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

static double abrDescriptorUntF(const std::vector<uint8_t>& data, const char* key, const char* unit)
{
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

static double abrBeDouble(const std::vector<uint8_t>& data, size_t at)
{
    if (at + 8 > data.size()) return 0.0;
    uint64_t bits = 0;
    for (int i = 0; i < 8; ++i) bits = (bits << 8) | data[at + static_cast<size_t>(i)];
    double value = 0.0;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

static AbrDynamics abrDynamics(const std::vector<uint8_t>& data, const char* objKey)
{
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

static double abrScatterAmount(const std::vector<uint8_t>& data)
{
    const std::string key = "useScatter";
    auto it = std::search(data.begin(), data.end(), key.begin(), key.end());
    if (it == data.end()) return -1.0;
    const std::string unit = "UntF#Prc";
    auto uit = std::search(it, data.end(), unit.begin(), unit.end());
    if (uit == data.end()) return -1.0;
    return abrBeDouble(data, static_cast<size_t>(uit - data.begin()) + unit.size());
}

static bool abrSmoothing(const std::vector<uint8_t>& data, bool& enabled, double& value)
{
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

static std::vector<AbrPatternImage> parseAbrPatterns(const std::vector<uint8_t>& payload)
{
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

std::shared_ptr<const BrushTextureBitmap> makeBrushTexture(const AbrPatternImage& raw,
                                                                  float scalePct)
{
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

static std::string abrTextureGuid(const std::vector<uint8_t>& data)
{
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

static int abrTextureBlendMode(const std::vector<uint8_t>& data)
{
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


std::vector<ImportedBrush> importAbr(const std::string& path,
                                            const std::vector<uint8_t>& data)
{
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

} // namespace brush_import_detail

} // namespace canvas::features
