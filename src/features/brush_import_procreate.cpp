#include "features/brush_import_internal.hpp"
#include <stb_image.h>
#include <zlib.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <unordered_map>

namespace canvas::features {

namespace brush_import_detail {

struct ZipEntryData {
    std::string name;
    std::vector<uint8_t> data;
};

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

static bool inflateRawBytes(const uint8_t* src, size_t srcSize, size_t outSize,
                            std::vector<uint8_t>& out)
{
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

static bool readZipEntries(const std::vector<uint8_t>& data, std::vector<ZipEntryData>& out)
{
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

static PlistValue parseBplistObject(const std::vector<uint8_t>& data,
                                    const std::vector<size_t>& offsets,
                                    size_t refSize, size_t index, int depth)
{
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

static PlistValue resolvePlistUids(const PlistValue& v, const PlistValue& objects, int depth)
{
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

static PlistValue parsePlistArchive(const std::vector<uint8_t>& data)
{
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

static const PlistValue* plistDictGet(const PlistValue& dict, const char* key)
{
    if (dict.kind != PlistValue::Kind::Dict) return nullptr;
    for (const auto& kv : dict.dict) {
        if (kv.first == key) return &kv.second;
    }
    return nullptr;
}

static double plistNum(const PlistValue& dict, const char* key, double fallback)
{
    const PlistValue* v = plistDictGet(dict, key);
    if (!v) return fallback;
    if (v->kind == PlistValue::Kind::Real) return v->real;
    if (v->kind == PlistValue::Kind::Int) return static_cast<double>(v->integer);
    return fallback;
}

static bool plistBool(const PlistValue& dict, const char* key, bool fallback)
{
    const PlistValue* v = plistDictGet(dict, key);
    if (!v || v->kind != PlistValue::Kind::Bool) return fallback;
    return v->boolean;
}

static std::string plistStr(const PlistValue& dict, const char* key, const std::string& fallback)
{
    const PlistValue* v = plistDictGet(dict, key);
    if (!v || v->kind != PlistValue::Kind::String) return fallback;
    return v->str;
}

static bool procreatePressureCurve(const PlistValue* curveObj,
                                   std::array<std::array<float, 2>, 5>& out)
{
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

static std::string lowerAscii(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

static std::string plistBaseName(const std::string& path)
{
    const size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

static AbrPatternImage downscaleGray(const uint8_t* gray, int w, int h, int maxDim)
{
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

static std::shared_ptr<BrushTipBitmap> decodeProcreateShape(const uint8_t* data, size_t size)
{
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

std::vector<ImportedBrush> importProcreateBrush(const std::string& path,
                                                       const std::vector<uint8_t>& data)
{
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

} // namespace brush_import_detail

} // namespace canvas::features
