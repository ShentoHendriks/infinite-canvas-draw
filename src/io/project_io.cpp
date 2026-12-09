#include "io/project_io.hpp"
#include "core/half_float.hpp"
#include "core/text_renderer.hpp"

#include <nlohmann/json.hpp>
#include <zstd.h>
#include <webp/encode.h>
#include <webp/decode.h>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace canvas {

namespace {

constexpr char kMagic[4] = {'I', 'C', 'D', 'R'};
constexpr uint32_t kFormatVersionV1 = 1;
constexpr uint32_t kFormatVersionV2 = 2;
constexpr uint32_t kFormatVersionV3 = 3;
constexpr uint32_t kFormatVersionV4 = 4;
constexpr uint32_t kFormatVersion = 5;

void writeU32(std::ofstream& out, uint32_t v) {
    out.write(reinterpret_cast<const char*>(&v), sizeof(v));
}
void writeI32(std::ofstream& out, int32_t v) {
    out.write(reinterpret_cast<const char*>(&v), sizeof(v));
}
void writeU64(std::ofstream& out, uint64_t v) {
    out.write(reinterpret_cast<const char*>(&v), sizeof(v));
}

bool readU32(std::ifstream& in, uint32_t& v) {
    return static_cast<bool>(in.read(reinterpret_cast<char*>(&v), sizeof(v)));
}
bool readI32(std::ifstream& in, int32_t& v) {
    return static_cast<bool>(in.read(reinterpret_cast<char*>(&v), sizeof(v)));
}
bool readU64(std::ifstream& in, uint64_t& v) {
    return static_cast<bool>(in.read(reinterpret_cast<char*>(&v), sizeof(v)));
}

std::vector<uint8_t> zstdCompress(const void* src, size_t srcSize, int level = 3) {
    size_t bound = ZSTD_compressBound(srcSize);
    std::vector<uint8_t> out(bound);
    size_t written = ZSTD_compress(out.data(), bound, src, srcSize, level);
    if (ZSTD_isError(written)) return {};
    out.resize(written);
    return out;
}

std::vector<uint8_t> zstdDecompress(const void* src, size_t srcSize, size_t expectedSize) {
    std::vector<uint8_t> out(expectedSize);
    size_t res = ZSTD_decompress(out.data(), expectedSize, src, srcSize);
    if (ZSTD_isError(res) || res != expectedSize) return {};
    return out;
}

void writeVarU32(std::vector<uint8_t>& buf, uint32_t v) {
    while (v >= 0x80u) {
        buf.push_back(static_cast<uint8_t>((v & 0x7Fu) | 0x80u));
        v >>= 7;
    }
    buf.push_back(static_cast<uint8_t>(v));
}

void writeVarS64(std::vector<uint8_t>& buf, int64_t v) {
    uint64_t uv = (static_cast<uint64_t>(v) << 1) ^ static_cast<uint64_t>(v >> 63);
    while (uv >= 0x80ULL) {
        buf.push_back(static_cast<uint8_t>((uv & 0x7FULL) | 0x80ULL));
        uv >>= 7;
    }
    buf.push_back(static_cast<uint8_t>(uv));
}

bool readVarU32(const uint8_t* data, size_t size, size_t& off, uint32_t& out) {
    uint32_t result = 0;
    int shift = 0;
    while (off < size) {
        uint8_t b = data[off++];
        result |= static_cast<uint32_t>(b & 0x7Fu) << shift;
        if ((b & 0x80u) == 0) {
            out = result;
            return true;
        }
        shift += 7;
        if (shift >= 35) return false;
    }
    return false;
}

bool readVarS64(const uint8_t* data, size_t size, size_t& off, int64_t& out) {
    uint64_t result = 0;
    int shift = 0;
    while (off < size) {
        uint8_t b = data[off++];
        result |= static_cast<uint64_t>(b & 0x7Fu) << shift;
        if ((b & 0x80u) == 0) {
            out = static_cast<int64_t>((result >> 1) ^ (~(result & 1ULL) + 1ULL));
            return true;
        }
        shift += 7;
        if (shift >= 70) return false;
    }
    return false;
}

struct PackedBrushKey {
    float fvals[13];
    uint8_t flags;
    uint8_t tip;
    bool operator==(const PackedBrushKey& o) const noexcept {
        return flags == o.flags && tip == o.tip && std::memcmp(fvals, o.fvals, sizeof(fvals)) == 0;
    }
};

PackedBrushKey packBrush(const BrushSettings& bs, bool alphaLock) noexcept {
    PackedBrushKey k{};
    k.fvals[0] = bs.size; k.fvals[1] = bs.hardness; k.fvals[2] = bs.opacity; k.fvals[3] = bs.flow;
    k.fvals[4] = bs.spacing; k.fvals[5] = bs.scatter; k.fvals[6] = bs.angleDeg; k.fvals[7] = bs.roundness;
    k.fvals[8] = bs.stabilizer; k.fvals[9] = bs.pressureGamma;
    k.fvals[10] = bs.colorR; k.fvals[11] = bs.colorG; k.fvals[12] = bs.colorB;
    k.flags = (bs.pressureSize ? 1u : 0u) |
              (bs.pressureOpacity ? 2u : 0u) |
              (bs.tiltAngle ? 4u : 0u) |
              (bs.eraser ? 8u : 0u) |
              (alphaLock ? 16u : 0u);
    k.tip = static_cast<uint8_t>(bs.tip);
    return k;
}

void unpackBrush(const PackedBrushKey& k, BrushSettings& bs, bool& alphaLock) noexcept {
    bs.size = k.fvals[0]; bs.hardness = k.fvals[1]; bs.opacity = k.fvals[2]; bs.flow = k.fvals[3];
    bs.spacing = k.fvals[4]; bs.scatter = k.fvals[5]; bs.angleDeg = k.fvals[6]; bs.roundness = k.fvals[7];
    bs.stabilizer = k.fvals[8]; bs.pressureGamma = k.fvals[9];
    bs.colorR = k.fvals[10]; bs.colorG = k.fvals[11]; bs.colorB = k.fvals[12];
    bs.pressureSize = (k.flags & 1u) != 0;
    bs.pressureOpacity = (k.flags & 2u) != 0;
    bs.tiltAngle = (k.flags & 4u) != 0;
    bs.eraser = (k.flags & 8u) != 0;
    alphaLock = (k.flags & 16u) != 0;
    bs.tip = static_cast<BrushTipKind>(k.tip);
}

std::vector<uint8_t> serializeVectorStrokesV5(const std::vector<VectorStroke>& strokes) {
    std::vector<PackedBrushKey> palette;
    std::vector<uint32_t> strokeBrushIdx;
    strokeBrushIdx.reserve(strokes.size());

    for (const auto& st : strokes) {
        PackedBrushKey key = packBrush(st.brush, st.alphaLock);
        uint32_t idx = static_cast<uint32_t>(palette.size());
        for (uint32_t i = 0; i < palette.size(); ++i) {
            if (palette[i] == key) { idx = i; break; }
        }
        if (idx == palette.size()) palette.push_back(key);
        strokeBrushIdx.push_back(idx);
    }

    std::vector<uint8_t> buf;
    buf.reserve(strokes.size() * 24 + palette.size() * 54 + 16);
    writeVarU32(buf, static_cast<uint32_t>(palette.size()));
    for (const auto& pk : palette) {
        const uint8_t* f = reinterpret_cast<const uint8_t*>(pk.fvals);
        buf.insert(buf.end(), f, f + sizeof(pk.fvals));
        buf.push_back(pk.flags);
        buf.push_back(pk.tip);
    }

    writeVarU32(buf, static_cast<uint32_t>(strokes.size()));
    for (size_t si = 0; si < strokes.size(); ++si) {
        const auto& st = strokes[si];
        writeVarU32(buf, strokeBrushIdx[si]);
        bool hasTilt = false;
        for (const auto& s : st.samples) {
            if (std::abs(s.tiltX) > 0.004f || std::abs(s.tiltY) > 0.004f) {
                hasTilt = true;
                break;
            }
        }
        uint32_t nSamples = static_cast<uint32_t>(st.samples.size());
        writeVarU32(buf, (nSamples << 1) | (hasTilt ? 1u : 0u));

        int64_t prevX = 0, prevY = 0, prevP = 0;
        for (const auto& s : st.samples) {
            int64_t qx = static_cast<int64_t>(std::llround(s.x * 16.0f));
            int64_t qy = static_cast<int64_t>(std::llround(s.y * 16.0f));
            int64_t qp = std::clamp<int64_t>(std::llround(s.pressure * 4095.0f), 0, 4095);
            writeVarS64(buf, qx - prevX);
            writeVarS64(buf, qy - prevY);
            writeVarS64(buf, qp - prevP);
            prevX = qx;
            prevY = qy;
            prevP = qp;
            if (hasTilt) {
                int8_t tx = static_cast<int8_t>(std::clamp<long long>(std::llround(s.tiltX * 127.0f), -127, 127));
                int8_t ty = static_cast<int8_t>(std::clamp<long long>(std::llround(s.tiltY * 127.0f), -127, 127));
                buf.push_back(static_cast<uint8_t>(tx));
                buf.push_back(static_cast<uint8_t>(ty));
            }
        }
    }
    return buf;
}

bool deserializeVectorStrokesV5(const uint8_t* data, size_t size, std::vector<VectorStroke>& out) {
    size_t off = 0;
    uint32_t paletteCount = 0;
    if (!readVarU32(data, size, off, paletteCount) || paletteCount > 100000u) return false;
    std::vector<PackedBrushKey> palette(paletteCount);
    for (uint32_t i = 0; i < paletteCount; ++i) {
        if (off + sizeof(PackedBrushKey::fvals) + 2 > size) return false;
        std::memcpy(palette[i].fvals, data + off, sizeof(PackedBrushKey::fvals));
        off += sizeof(PackedBrushKey::fvals);
        palette[i].flags = data[off++];
        palette[i].tip = data[off++];
    }

    uint32_t strokeCount = 0;
    if (!readVarU32(data, size, off, strokeCount) || strokeCount > 10000000u) return false;
    out.clear();
    out.resize(strokeCount);

    for (uint32_t si = 0; si < strokeCount; ++si) {
        uint32_t brushIdx = 0, header = 0;
        if (!readVarU32(data, size, off, brushIdx) || brushIdx >= paletteCount) return false;
        if (!readVarU32(data, size, off, header)) return false;
        const bool hasTilt = (header & 1u) != 0;
        const uint32_t nSamples = header >> 1;
        if (nSamples > 1000000u) return false;

        VectorStroke& st = out[si];
        unpackBrush(palette[brushIdx], st.brush, st.alphaLock);
        st.samples.resize(nSamples);

        int64_t prevX = 0, prevY = 0, prevP = 0;
        for (uint32_t i = 0; i < nSamples; ++i) {
            int64_t dx = 0, dy = 0, dp = 0;
            if (!readVarS64(data, size, off, dx) ||
                !readVarS64(data, size, off, dy) ||
                !readVarS64(data, size, off, dp)) {
                return false;
            }
            prevX += dx;
            prevY += dy;
            prevP += dp;
            StrokeSample& s = st.samples[i];
            s.x = static_cast<float>(prevX) / 16.0f;
            s.y = static_cast<float>(prevY) / 16.0f;
            s.pressure = static_cast<float>(prevP) / 4095.0f;
            if (hasTilt) {
                if (off + 2 > size) return false;
                s.tiltX = static_cast<float>(static_cast<int8_t>(data[off++])) / 127.0f;
                s.tiltY = static_cast<float>(static_cast<int8_t>(data[off++])) / 127.0f;
            }
        }
    }
    return off == size;
}

std::vector<uint8_t> serializeVectorStrokes(const std::vector<VectorStroke>& strokes) {
    std::vector<uint8_t> buf;
    auto pushBytes = [&](const void* p, size_t n) {
        const uint8_t* b = reinterpret_cast<const uint8_t*>(p);
        buf.insert(buf.end(), b, b + n);
    };
    uint32_t count = static_cast<uint32_t>(strokes.size());
    pushBytes(&count, sizeof(count));
    for (const auto& st : strokes) {
        const BrushSettings& bs = st.brush;
        float fvals[13] = {
            bs.size, bs.hardness, bs.opacity, bs.flow, bs.spacing,
            bs.scatter, bs.angleDeg, bs.roundness, bs.stabilizer, bs.pressureGamma,
            bs.colorR, bs.colorG, bs.colorB
        };
        pushBytes(fvals, sizeof(fvals));
        uint8_t flags = (bs.pressureSize ? 1u : 0u) |
                        (bs.pressureOpacity ? 2u : 0u) |
                        (bs.tiltAngle ? 4u : 0u) |
                        (bs.eraser ? 8u : 0u) |
                        (st.alphaLock ? 16u : 0u);
        uint8_t tip = static_cast<uint8_t>(bs.tip);
        pushBytes(&flags, 1);
        pushBytes(&tip, 1);
        uint32_t nSamples = static_cast<uint32_t>(st.samples.size());
        pushBytes(&nSamples, sizeof(nSamples));
        if (nSamples > 0) {
            pushBytes(st.samples.data(), static_cast<size_t>(nSamples) * sizeof(StrokeSample));
        }
    }
    return buf;
}

bool deserializeVectorStrokes(const uint8_t* data, size_t size, std::vector<VectorStroke>& out) {
    size_t off = 0;
    auto readBytes = [&](void* dst, size_t n) -> bool {
        if (off + n > size) return false;
        std::memcpy(dst, data + off, n);
        off += n;
        return true;
    };
    uint32_t count = 0;
    if (!readBytes(&count, sizeof(count)) || count > 200000u) return false;
    out.clear();
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        VectorStroke st;
        float fvals[13]{};
        uint8_t flags = 0, tip = 0;
        uint32_t nSamples = 0;
        if (!readBytes(fvals, sizeof(fvals)) || !readBytes(&flags, 1) ||
            !readBytes(&tip, 1) || !readBytes(&nSamples, sizeof(nSamples))) {
            return false;
        }
        if (nSamples > 500000u) return false;
        BrushSettings& bs = st.brush;
        bs.size = fvals[0]; bs.hardness = fvals[1]; bs.opacity = fvals[2]; bs.flow = fvals[3];
        bs.spacing = fvals[4]; bs.scatter = fvals[5]; bs.angleDeg = fvals[6]; bs.roundness = fvals[7];
        bs.stabilizer = fvals[8]; bs.pressureGamma = fvals[9];
        bs.colorR = fvals[10]; bs.colorG = fvals[11]; bs.colorB = fvals[12];
        bs.pressureSize = (flags & 1u) != 0;
        bs.pressureOpacity = (flags & 2u) != 0;
        bs.tiltAngle = (flags & 4u) != 0;
        bs.eraser = (flags & 8u) != 0;
        st.alphaLock = (flags & 16u) != 0;
        bs.tip = static_cast<BrushTipKind>(tip);
        st.samples.resize(nSamples);
        if (nSamples > 0 && !readBytes(st.samples.data(), static_cast<size_t>(nSamples) * sizeof(StrokeSample))) {
            return false;
        }
        out.push_back(std::move(st));
    }
    return off == size;
}

void replayVectorStrokesRange(Document* doc, Layer& layer, const ClipRect& clip, size_t startIdx, size_t endIdx) {
    BrushEngine engine;
    auto onTouch = [&](const TileKey& tk) {
        if (doc) doc->markTileDirty(tk);
    };
    const size_t limit = std::min(endIdx, layer.vectorStrokes.size());
    for (size_t si = startIdx; si < limit; ++si) {
        const auto& st = layer.vectorStrokes[si];
        if (st.samples.empty()) continue;
        engine.beginStroke(st.samples[0]);
        engine.stampDab(layer.grid, st.brush, st.samples[0].x, st.samples[0].y,
                        st.samples[0].pressure, st.samples[0].tiltX, st.samples[0].tiltY,
                        st.alphaLock, clip, onTouch);
        for (size_t i = 1; i < st.samples.size(); ++i) {
            engine.strokeTo(layer.grid, st.brush, st.samples[i], st.alphaLock, clip, onTouch);
        }
        engine.endStroke();
    }
    layer.replayedStrokeCount = std::max(layer.replayedStrokeCount, limit);
}

bool isTileAllZero(const std::vector<RGBA16F>& pixels) noexcept {
    const uint64_t* words = reinterpret_cast<const uint64_t*>(pixels.data());
    for (size_t i = 0; i < pixels.size(); ++i) {
        if (words[i] != 0) return false;
    }
    return true;
}

// --- Minimal spec-compliant 16-bit RGBA PNG writer (big-endian 16-bit channels, stored zlib blocks) ---
uint32_t crc32Update(uint32_t crc, const uint8_t* data, size_t len) {
    static uint32_t table[256];
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        init = true;
    }
    crc = ~crc;
    for (size_t i = 0; i < len; ++i) crc = table[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
    return ~crc;
}

void pushBE32(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    buf.push_back(static_cast<uint8_t>(v & 0xFF));
}

void writePNGChunk(std::vector<uint8_t>& out, const char type[4], const std::vector<uint8_t>& payload) {
    pushBE32(out, static_cast<uint32_t>(payload.size()));
    size_t typePos = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), payload.begin(), payload.end());
    uint32_t crc = crc32Update(0, out.data() + typePos, 4 + payload.size());
    pushBE32(out, crc);
}

bool writePNG16(const std::string& path, int32_t w, int32_t h, const std::vector<float>& linearRGBA) {
    // Raw scanlines: 1 filter byte (0) + w * 8 bytes (RGBA16 big-endian sRGB)
    size_t rowBytes = 1u + static_cast<size_t>(w) * 8u;
    std::vector<uint8_t> raw(rowBytes * static_cast<size_t>(h), 0);
    for (int32_t y = 0; y < h; ++y) {
        uint8_t* dst = raw.data() + static_cast<size_t>(y) * rowBytes;
        dst[0] = 0; // Filter type None
        for (int32_t x = 0; x < w; ++x) {
            size_t si = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4u;
            uint16_t vals[4] = {
                static_cast<uint16_t>(std::round(linearToSrgb(linearRGBA[si + 0]) * 65535.0f)),
                static_cast<uint16_t>(std::round(linearToSrgb(linearRGBA[si + 1]) * 65535.0f)),
                static_cast<uint16_t>(std::round(linearToSrgb(linearRGBA[si + 2]) * 65535.0f)),
                static_cast<uint16_t>(std::round(std::clamp(linearRGBA[si + 3], 0.0f, 1.0f) * 65535.0f))
            };
            uint8_t* p = dst + 1u + static_cast<size_t>(x) * 8u;
            for (int c = 0; c < 4; ++c) {
                p[c * 2 + 0] = static_cast<uint8_t>((vals[c] >> 8) & 0xFF);
                p[c * 2 + 1] = static_cast<uint8_t>(vals[c] & 0xFF);
            }
        }
    }

    // Wrap raw scanlines in valid zlib stream with stored (uncompressed) deflate blocks
    std::vector<uint8_t> zstream;
    zstream.push_back(0x78); // CMF
    zstream.push_back(0x01); // FLG (no dict, fastest)
    size_t offset = 0;
    while (offset < raw.size()) {
        size_t chunk = std::min<size_t>(65535u, raw.size() - offset);
        uint8_t bfinal = (offset + chunk == raw.size()) ? 1u : 0u;
        zstream.push_back(bfinal); // BTYPE=00 (stored)
        uint16_t len = static_cast<uint16_t>(chunk);
        uint16_t nlen = static_cast<uint16_t>(~len);
        zstream.push_back(static_cast<uint8_t>(len & 0xFF));
        zstream.push_back(static_cast<uint8_t>((len >> 8) & 0xFF));
        zstream.push_back(static_cast<uint8_t>(nlen & 0xFF));
        zstream.push_back(static_cast<uint8_t>((nlen >> 8) & 0xFF));
        zstream.insert(zstream.end(), raw.begin() + static_cast<ptrdiff_t>(offset),
                       raw.begin() + static_cast<ptrdiff_t>(offset + chunk));
        offset += chunk;
    }
    // Adler-32
    uint32_t s1 = 1, s2 = 0;
    for (uint8_t b : raw) {
        s1 = (s1 + b) % 65521u;
        s2 = (s2 + s1) % 65521u;
    }
    pushBE32(zstream, (s2 << 16) | s1);

    std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    std::vector<uint8_t> ihdr;
    pushBE32(ihdr, static_cast<uint32_t>(w));
    pushBE32(ihdr, static_cast<uint32_t>(h));
    ihdr.push_back(16); // bit depth 16
    ihdr.push_back(6);  // color type 6 = RGBA
    ihdr.push_back(0);  // compression
    ihdr.push_back(0);  // filter
    ihdr.push_back(0);  // interlace
    writePNGChunk(png, "IHDR", ihdr);
    writePNGChunk(png, "IDAT", zstream);
    writePNGChunk(png, "IEND", {});

    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    f.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    return static_cast<bool>(f);
}

} // namespace

bool saveProjectICDraw(const Document& doc, const Camera& cam, const std::string& path) {
    json manifest;
    manifest["version"] = kFormatVersion;
    manifest["camera"] = {
        {"x", cam.x}, {"y", cam.y}, {"zoom", cam.zoom},
        {"rotation", cam.rotation}, {"flipX", cam.flipX}, {"flipY", cam.flipY}
    };
    manifest["activeLayerIndex"] = doc.activeLayerIndex();
    manifest["activeArtboardIndex"] = doc.activeArtboardIndex();

    json layersJson = json::array();
    uint32_t totalTiles = 0;
    for (const auto& l : doc.layers()) {
        json lj;
        lj["id"] = l->id;
        lj["name"] = l->name;
        lj["visible"] = l->visible;
        lj["opacity"] = l->opacity;
        lj["alphaLock"] = l->alphaLock;
        lj["blendMode"] = static_cast<int>(l->blendMode);
        lj["isTextLayer"] = l->textData.isTextLayer;
        if (l->textData.isTextLayer) {
            lj["text"] = l->textData.text;
            lj["textX"] = l->textData.x;
            lj["textY"] = l->textData.y;
            lj["fontSize"] = l->textData.fontSize;
            lj["textColor"] = {l->textData.colorSRGB[0], l->textData.colorSRGB[1], l->textData.colorSRGB[2]};
            lj["fontPath"] = l->textData.fontPath;
        }
        layersJson.push_back(lj);
        totalTiles += static_cast<uint32_t>(l->grid.tileCount());
    }
    manifest["layers"] = layersJson;

    json artboardsJson = json::array();
    for (const auto& ab : doc.artboards()) {
        artboardsJson.push_back({
            {"id", ab.id}, {"name", ab.name},
            {"x", ab.x}, {"y", ab.y}, {"width", ab.width}, {"height", ab.height},
            {"clipToArtboard", ab.clipToArtboard}
        });
    }
    manifest["artboards"] = artboardsJson;

    std::string manifestStr = manifest.dump();
    auto compressedManifest = zstdCompress(manifestStr.data(), manifestStr.size(), 19);
    if (compressedManifest.empty()) return false;

    struct LayerPayload {
        uint64_t layerId = 0;
        uint8_t mode = 0; // 0 = 8-bit WebP Lossless raster, 1 = Zstd vector strokes
        int32_t minX = 0;
        int32_t minY = 0;
        uint32_t w = 0;
        uint32_t h = 0;
        uint32_t rawVecSz = 0;
        std::vector<uint8_t> data;
    };
    std::vector<LayerPayload> layerPayloads;
    for (const auto& l : doc.layers()) {
        if (!l->hasRasterOnlyEdits && !l->vectorStrokes.empty()) {
            auto rawVec = serializeVectorStrokesV5(l->vectorStrokes);
            int zstdLvl = (rawVec.size() < 256u * 1024u) ? 19 : 6;
            auto compVec = zstdCompress(rawVec.data(), rawVec.size(), zstdLvl);
            if (compVec.empty()) return false;
            LayerPayload lp;
            lp.layerId = l->id;
            lp.mode = 1;
            lp.rawVecSz = static_cast<uint32_t>(rawVec.size());
            lp.data = std::move(compVec);
            layerPayloads.push_back(std::move(lp));
            continue;
        }

        int32_t minX = INT32_MAX, minY = INT32_MAX;
        int32_t maxX = INT32_MIN, maxY = INT32_MIN;
        l->grid.forEachAllTiles([&](const TileKey& tk, const std::vector<RGBA16F>& pixels) {
            for (int32_t ly = 0; ly < kTileSize; ++ly) {
                for (int32_t lx = 0; lx < kTileSize; ++lx) {
                    if (pixels[static_cast<size_t>(ly) * kTileSize + lx].a != 0) {
                        int32_t gx = tk.tx * kTileSize + lx;
                        int32_t gy = tk.ty * kTileSize + ly;
                        minX = std::min(minX, gx);
                        minY = std::min(minY, gy);
                        maxX = std::max(maxX, gx);
                        maxY = std::max(maxY, gy);
                    }
                }
            }
        });
        if (maxX < minX || maxY < minY) continue;

        const uint32_t w = static_cast<uint32_t>(maxX - minX + 1);
        const uint32_t h = static_cast<uint32_t>(maxY - minY + 1);
        std::vector<uint8_t> rgba(static_cast<size_t>(w) * h * 4, 0);
        l->grid.forEachAllTiles([&](const TileKey& tk, const std::vector<RGBA16F>& pixels) {
            for (int32_t ly = 0; ly < kTileSize; ++ly) {
                for (int32_t lx = 0; lx < kTileSize; ++lx) {
                    const RGBA16F& p = pixels[static_cast<size_t>(ly) * kTileSize + lx];
                    if (p.a == 0) continue;
                    const int32_t gx = tk.tx * kTileSize + lx - minX;
                    const int32_t gy = tk.ty * kTileSize + ly - minY;
                    const size_t idx = (static_cast<size_t>(gy) * w + static_cast<size_t>(gx)) * 4;
                    float a = std::clamp(halfToFloat(p.a), 0.0f, 1.0f);
                    float invA = (a > 1e-5f) ? (1.0f / a) : 0.0f;
                    float r = linearToSrgb(halfToFloat(p.r) * invA);
                    float g = linearToSrgb(halfToFloat(p.g) * invA);
                    float b = linearToSrgb(halfToFloat(p.b) * invA);
                    rgba[idx + 0] = static_cast<uint8_t>(std::round(std::clamp(r, 0.0f, 1.0f) * 255.0f));
                    rgba[idx + 1] = static_cast<uint8_t>(std::round(std::clamp(g, 0.0f, 1.0f) * 255.0f));
                    rgba[idx + 2] = static_cast<uint8_t>(std::round(std::clamp(b, 0.0f, 1.0f) * 255.0f));
                    rgba[idx + 3] = static_cast<uint8_t>(std::round(a * 255.0f));
                }
            }
        });

        uint8_t* webpOut = nullptr;
        size_t webpSz = WebPEncodeLosslessRGBA(rgba.data(), static_cast<int>(w), static_cast<int>(h),
                                               static_cast<int>(w) * 4, &webpOut);
        if (webpSz == 0 || !webpOut) {
            if (webpOut) WebPFree(webpOut);
            return false;
        }
        LayerPayload lp;
        lp.layerId = l->id;
        lp.mode = 0;
        lp.minX = minX;
        lp.minY = minY;
        lp.w = w;
        lp.h = h;
        lp.data.assign(webpOut, webpOut + webpSz);
        WebPFree(webpOut);
        layerPayloads.push_back(std::move(lp));
    }

    std::ofstream out(path, std::ios::binary);
    if (!out) return false;

    out.write(kMagic, 4);
    writeU32(out, kFormatVersion);
    writeU32(out, static_cast<uint32_t>(manifestStr.size()));
    writeU32(out, static_cast<uint32_t>(compressedManifest.size()));
    out.write(reinterpret_cast<const char*>(compressedManifest.data()),
              static_cast<std::streamsize>(compressedManifest.size()));

    writeU32(out, static_cast<uint32_t>(layerPayloads.size()));
    for (const auto& lp : layerPayloads) {
        writeU64(out, lp.layerId);
        out.write(reinterpret_cast<const char*>(&lp.mode), 1);
        if (lp.mode == 1) {
            writeU32(out, lp.rawVecSz);
            writeU32(out, static_cast<uint32_t>(lp.data.size()));
            out.write(reinterpret_cast<const char*>(lp.data.data()),
                      static_cast<std::streamsize>(lp.data.size()));
        } else {
            writeI32(out, lp.minX);
            writeI32(out, lp.minY);
            writeU32(out, lp.w);
            writeU32(out, lp.h);
            writeU32(out, static_cast<uint32_t>(lp.data.size()));
            out.write(reinterpret_cast<const char*>(lp.data.data()),
                      static_cast<std::streamsize>(lp.data.size()));
        }
    }
    return static_cast<bool>(out);
}

bool loadProjectICDraw(Document& doc, Camera& cam, const std::string& path, bool deferLargeReplay) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;

    char magic[4]{};
    if (!in.read(magic, 4) || std::memcmp(magic, kMagic, 4) != 0) return false;
    uint32_t version = 0, rawManifestSz = 0, compManifestSz = 0;
    if (!readU32(in, version) ||
        (version != kFormatVersionV1 && version != kFormatVersionV2 &&
         version != kFormatVersionV3 && version != kFormatVersionV4 &&
         version != kFormatVersion)) {
        return false;
    }
    if (!readU32(in, rawManifestSz) || !readU32(in, compManifestSz)) return false;

    // Header size sanity caps (prevent OOM on malformed files)
    constexpr uint32_t kMaxManifestBytes = 64u * 1024u * 1024u;
    constexpr uint32_t kMaxTotalTiles = 100000u;
    constexpr uint32_t kMaxCompTileBytes = 4u * 1024u * 1024u;
    if (rawManifestSz == 0 || rawManifestSz > kMaxManifestBytes || compManifestSz == 0 || compManifestSz > kMaxManifestBytes) {
        return false;
    }

    std::vector<uint8_t> compManifest(compManifestSz);
    if (!in.read(reinterpret_cast<char*>(compManifest.data()), compManifestSz)) return false;
    auto rawManifest = zstdDecompress(compManifest.data(), compManifestSz, rawManifestSz);
    if (rawManifest.empty()) return false;

    json manifest = json::parse(rawManifest.begin(), rawManifest.end(), nullptr, false);
    if (manifest.is_discarded() || !manifest.is_object()) return false;

    // Deserialize into staging Document & Camera so corrupt files never wipe the open document
    Document stagedDoc;
    Camera stagedCam = cam;
    std::unordered_map<uint64_t, Layer*> idMap;

    try {
        if (manifest.contains("camera") && !manifest["camera"].is_object()) return false;
        if (manifest.contains("layers") && !manifest["layers"].is_array()) return false;
        if (manifest.contains("artboards") && !manifest["artboards"].is_array()) return false;

        if (manifest.contains("camera")) {
            const auto& c = manifest["camera"];
            stagedCam.x = c.value("x", 0.0f);
            stagedCam.y = c.value("y", 0.0f);
            stagedCam.zoom = c.value("zoom", 1.0f);
            stagedCam.rotation = c.value("rotation", 0.0f);
            stagedCam.flipX = c.value("flipX", false);
            stagedCam.flipY = c.value("flipY", false);
        }

        stagedDoc.layers().clear();
        if (manifest.contains("layers") && manifest["layers"].is_array()) {
            for (const auto& lj : manifest["layers"]) {
                if (!lj.is_object()) return false;
                uint64_t id = lj.value("id", 1ULL);
                std::string name = lj.value("name", "Layer");
                auto layer = std::make_unique<Layer>(id, name);
                layer->visible = lj.value("visible", true);
                layer->opacity = lj.value("opacity", 1.0f);
                layer->alphaLock = lj.value("alphaLock", false);
                layer->blendMode = static_cast<BlendMode>(lj.value("blendMode", 0));
                layer->textData.isTextLayer = lj.value("isTextLayer", false);
                if (layer->textData.isTextLayer) {
                    layer->textData.text = lj.value("text", "");
                    layer->textData.x = lj.value("textX", 0.0f);
                    layer->textData.y = lj.value("textY", 0.0f);
                    layer->textData.fontSize = lj.value("fontSize", 48.0f);
                    if (lj.contains("textColor") && lj["textColor"].is_array() && lj["textColor"].size() == 3) {
                        layer->textData.colorSRGB[0] = lj["textColor"][0].get<float>();
                        layer->textData.colorSRGB[1] = lj["textColor"][1].get<float>();
                        layer->textData.colorSRGB[2] = lj["textColor"][2].get<float>();
                    }
                    layer->textData.fontPath = lj.value("fontPath", "");
                }
                idMap[id] = layer.get();
                if (version != kFormatVersion) {
                    layer->hasRasterOnlyEdits = true;
                }
                stagedDoc.layers().push_back(std::move(layer));
            }
        }
        if (stagedDoc.layers().empty()) stagedDoc.addLayer("Background Ink");
        stagedDoc.setActiveLayerIndex(std::min<size_t>(manifest.value("activeLayerIndex", 0u), stagedDoc.layers().size() - 1));

        stagedDoc.artboards().clear();
        if (manifest.contains("artboards") && manifest["artboards"].is_array()) {
            for (const auto& aj : manifest["artboards"]) {
                if (!aj.is_object()) return false;
                Artboard& ab = stagedDoc.addArtboard(aj.value("name", "Artboard"),
                                                     aj.value("x", 0), aj.value("y", 0),
                                                     aj.value("width", 1024), aj.value("height", 640));
                ab.id = aj.value("id", ab.id);
                ab.clipToArtboard = aj.value("clipToArtboard", false);
            }
        }
        stagedDoc.setActiveArtboardIndex(manifest.value("activeArtboardIndex", -1));
        stagedDoc.syncNextIds();
    } catch (const json::exception&) {
        return false;
    }

    if (version == kFormatVersion || version == kFormatVersionV4) {
        uint32_t payloadCount = 0;
        if (!readU32(in, payloadCount) || payloadCount > 4096u) return false;
        const ClipRect clip = stagedDoc.activeClipRect();
        for (uint32_t i = 0; i < payloadCount; ++i) {
            uint64_t layerId = 0;
            uint8_t mode = 0;
            if (!readU64(in, layerId) || !in.read(reinterpret_cast<char*>(&mode), 1)) return false;
            auto it = idMap.find(layerId);
            if (mode == 1) {
                uint32_t rawVecSz = 0, compVecSz = 0;
                if (!readU32(in, rawVecSz) || !readU32(in, compVecSz)) return false;
                if (rawVecSz == 0 || rawVecSz > 256u * 1024u * 1024u || compVecSz == 0 || compVecSz > 256u * 1024u * 1024u) {
                    return false;
                }
                std::vector<uint8_t> compVec(compVecSz);
                if (!in.read(reinterpret_cast<char*>(compVec.data()), compVecSz)) return false;
                auto rawVec = zstdDecompress(compVec.data(), compVecSz, rawVecSz);
                if (rawVec.size() != rawVecSz) return false;
                if (it != idMap.end()) {
                    bool ok = (version == kFormatVersion)
                        ? deserializeVectorStrokesV5(rawVec.data(), rawVec.size(), it->second->vectorStrokes)
                        : deserializeVectorStrokes(rawVec.data(), rawVec.size(), it->second->vectorStrokes);
                    if (!ok) return false;
                    it->second->hasRasterOnlyEdits = false;
                    it->second->replayedStrokeCount = 0;
                    if (!deferLargeReplay || it->second->vectorStrokes.size() <= 1500) {
                        replayVectorStrokesRange(nullptr, *it->second, clip, 0, it->second->vectorStrokes.size());
                    } else {
                        replayVectorStrokesRange(nullptr, *it->second, clip, 0, 500);
                    }
                }
            } else {
                int32_t minX = 0, minY = 0;
                uint32_t w = 0, h = 0, webpSz = 0;
                if (!readI32(in, minX) || !readI32(in, minY) ||
                    !readU32(in, w) || !readU32(in, h) || !readU32(in, webpSz)) {
                    return false;
                }
                if (w == 0 || h == 0 || w > 32768u || h > 32768u || webpSz == 0 || webpSz > 64u * 1024u * 1024u) {
                    return false;
                }
                std::vector<uint8_t> webpBuf(webpSz);
                if (!in.read(reinterpret_cast<char*>(webpBuf.data()), webpSz)) return false;
                int decW = 0, decH = 0;
                uint8_t* decoded = WebPDecodeRGBA(webpBuf.data(), webpSz, &decW, &decH);
                if (!decoded || decW != static_cast<int>(w) || decH != static_cast<int>(h)) {
                    if (decoded) WebPFree(decoded);
                    return false;
                }
                if (it != idMap.end()) {
                    it->second->hasRasterOnlyEdits = true;
                    for (uint32_t y = 0; y < h; ++y) {
                        for (uint32_t x = 0; x < w; ++x) {
                            const uint8_t* sp = decoded + (static_cast<size_t>(y) * w + x) * 4;
                            if (sp[3] == 0) continue;
                            float a = static_cast<float>(sp[3]) / 255.0f;
                            float r = srgbToLinear(static_cast<float>(sp[0]) / 255.0f) * a;
                            float g = srgbToLinear(static_cast<float>(sp[1]) / 255.0f) * a;
                            float b = srgbToLinear(static_cast<float>(sp[2]) / 255.0f) * a;
                            RGBA16F px{floatToHalf(r), floatToHalf(g), floatToHalf(b), floatToHalf(a)};
                            it->second->grid.setPixel(minX + static_cast<int32_t>(x),
                                                      minY + static_cast<int32_t>(y), px);
                        }
                    }
                }
                WebPFree(decoded);
            }
        }
    } else if (version == kFormatVersionV3) {
        uint32_t layerImgCount = 0;
        if (!readU32(in, layerImgCount) || layerImgCount > 4096u) return false;
        for (uint32_t i = 0; i < layerImgCount; ++i) {
            uint64_t layerId = 0;
            int32_t minX = 0, minY = 0;
            uint32_t w = 0, h = 0, webpSz = 0;
            if (!readU64(in, layerId) || !readI32(in, minX) || !readI32(in, minY) ||
                !readU32(in, w) || !readU32(in, h) || !readU32(in, webpSz)) {
                return false;
            }
            if (w == 0 || h == 0 || w > 32768u || h > 32768u || webpSz == 0 || webpSz > 64u * 1024u * 1024u) {
                return false;
            }
            std::vector<uint8_t> webpBuf(webpSz);
            if (!in.read(reinterpret_cast<char*>(webpBuf.data()), webpSz)) return false;
            int decW = 0, decH = 0;
            uint8_t* decoded = WebPDecodeRGBA(webpBuf.data(), webpSz, &decW, &decH);
            if (!decoded || decW != static_cast<int>(w) || decH != static_cast<int>(h)) {
                if (decoded) WebPFree(decoded);
                return false;
            }
            auto it = idMap.find(layerId);
            if (it != idMap.end()) {
                for (uint32_t y = 0; y < h; ++y) {
                    for (uint32_t x = 0; x < w; ++x) {
                        const uint8_t* sp = decoded + (static_cast<size_t>(y) * w + x) * 4;
                        if (sp[3] == 0) continue;
                        float a = static_cast<float>(sp[3]) / 255.0f;
                        float r = srgbToLinear(static_cast<float>(sp[0]) / 255.0f) * a;
                        float g = srgbToLinear(static_cast<float>(sp[1]) / 255.0f) * a;
                        float b = srgbToLinear(static_cast<float>(sp[2]) / 255.0f) * a;
                        RGBA16F px{floatToHalf(r), floatToHalf(g), floatToHalf(b), floatToHalf(a)};
                        it->second->grid.setPixel(minX + static_cast<int32_t>(x),
                                                  minY + static_cast<int32_t>(y), px);
                    }
                }
            }
            WebPFree(decoded);
        }
    } else {
        uint32_t totalTiles = 0;
        if (!readU32(in, totalTiles) || totalTiles > kMaxTotalTiles) return false;
        const size_t expectedTileBytes = static_cast<size_t>(kTilePixelCount) * sizeof(RGBA16F);
        if (version == kFormatVersionV1) {
            for (uint32_t i = 0; i < totalTiles; ++i) {
                uint64_t layerId = 0;
                int32_t tx = 0, ty = 0;
                uint32_t compSz = 0;
                if (!readU64(in, layerId) || !readI32(in, tx) || !readI32(in, ty) || !readU32(in, compSz)) return false;
                if (compSz == 0 || compSz > kMaxCompTileBytes) return false;
                std::vector<uint8_t> comp(compSz);
                if (!in.read(reinterpret_cast<char*>(comp.data()), compSz)) return false;
                auto raw = zstdDecompress(comp.data(), compSz, expectedTileBytes);
                if (raw.size() != expectedTileBytes) return false;
                auto it = idMap.find(layerId);
                if (it != idMap.end()) {
                    auto tile = std::make_unique<Tile>();
                    std::memcpy(tile->pixels.data(), raw.data(), expectedTileBytes);
                    it->second->grid.setTile({tx, ty}, std::move(tile));
                }
            }
        } else if (totalTiles > 0) {
            uint64_t rawSolidSz = 0, compSolidSz = 0;
            if (!readU64(in, rawSolidSz) || !readU64(in, compSolidSz)) return false;
            const size_t entryBytes = 16 + expectedTileBytes;
            const uint64_t expectedSolidSz = static_cast<uint64_t>(totalTiles) * entryBytes;
            if (rawSolidSz != expectedSolidSz || compSolidSz == 0 || compSolidSz > expectedSolidSz + 1024ULL * 1024ULL) {
                return false;
            }
            std::vector<uint8_t> compSolid(static_cast<size_t>(compSolidSz));
            if (!in.read(reinterpret_cast<char*>(compSolid.data()), static_cast<std::streamsize>(compSolidSz))) return false;
            auto rawSolid = zstdDecompress(compSolid.data(), static_cast<size_t>(compSolidSz), static_cast<size_t>(rawSolidSz));
            if (rawSolid.size() != static_cast<size_t>(rawSolidSz)) return false;

            for (uint32_t i = 0; i < totalTiles; ++i) {
                const uint8_t* src = rawSolid.data() + static_cast<size_t>(i) * entryBytes;
                uint64_t layerId = 0;
                int32_t tx = 0, ty = 0;
                std::memcpy(&layerId, src, 8);
                std::memcpy(&tx, src + 8, 4);
                std::memcpy(&ty, src + 12, 4);
                auto it = idMap.find(layerId);
                if (it != idMap.end()) {
                    auto tile = std::make_unique<Tile>();
                    std::memcpy(tile->pixels.data(), src + 16, expectedTileBytes);
                    it->second->grid.setTile({tx, ty}, std::move(tile));
                }
            }
        }
    }

    stagedDoc.markAllCompositeDirty();
    stagedDoc.clearHistory();
    doc = std::move(stagedDoc);
    cam = stagedCam;
    return true;
}

bool atomicAutosaveICDraw(const Document& doc, const Camera& cam, const std::string& path) {
    std::string tmpPath = path + ".tmp";
    if (!saveProjectICDraw(doc, cam, tmpPath)) return false;
    std::error_code ec;
    fs::rename(tmpPath, path, ec);
    if (ec) {
        fs::remove(path, ec);
        ec.clear();
        fs::rename(tmpPath, path, ec);
    }
    return !ec;
}

bool stepPendingReplay(Document& doc, double budgetMs) {
    if (!doc.hasPendingReplay()) return false;
    const auto tStart = std::chrono::steady_clock::now();
    const ClipRect clip = doc.activeClipRect();
    constexpr size_t kChunk = 64;
    for (auto& l : doc.layers()) {
        while (l->replayedStrokeCount < l->vectorStrokes.size()) {
            size_t nextEnd = std::min(l->vectorStrokes.size(), l->replayedStrokeCount + kChunk);
            replayVectorStrokesRange(&doc, *l, clip, l->replayedStrokeCount, nextEnd);
            double elapsedMs = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - tStart).count();
            if (elapsedMs >= budgetMs) {
                return true;
            }
        }
    }
    return doc.hasPendingReplay();
}

bool saveAtelierSession(const AtelierSessionState& session, const std::string& path) {
    json j;
    j["recentFiles"] = session.recentFiles;
    j["lastProjectPath"] = session.lastProjectPath;
    j["hasNamedProject"] = session.hasNamedProject;
    j["wasUnsaved"] = session.wasUnsaved;
    std::string tmpPath = path + ".tmp";
    {
        std::ofstream out(tmpPath, std::ios::binary);
        if (!out) return false;
        std::string s = j.dump(2);
        out.write(s.data(), static_cast<std::streamsize>(s.size()));
        if (!out) return false;
    }
    std::error_code ec;
    fs::rename(tmpPath, path, ec);
    if (ec) {
        fs::remove(path, ec);
        ec.clear();
        fs::rename(tmpPath, path, ec);
    }
    return !ec;
}

bool loadAtelierSession(AtelierSessionState& session, const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    json j = json::parse(content, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return false;
    session.recentFiles.clear();
    if (j.contains("recentFiles") && j["recentFiles"].is_array()) {
        for (const auto& item : j["recentFiles"]) {
            if (item.is_string()) {
                std::string p = item.get<std::string>();
                if (!p.empty() && fs::exists(p)) {
                    session.recentFiles.push_back(std::move(p));
                }
            }
        }
    }
    session.lastProjectPath = j.value("lastProjectPath", std::string("Untitled.icdraw"));
    session.hasNamedProject = j.value("hasNamedProject", false);
    session.wasUnsaved = j.value("wasUnsaved", false);
    return true;
}

bool exportRegionImage(const Document& doc,
                       int32_t x, int32_t y, int32_t w, int32_t h,
                       const std::string& path,
                       ExportImageFormat fmt,
                       int quality) {
    if (w <= 0 || h <= 0) return false;
    auto linear = doc.compositeRegionLinear(x, y, w, h);

    if (fmt == ExportImageFormat::PNG16) {
        return writePNG16(path, w, h, linear);
    }

    // Convert linear RGBA -> 8-bit sRGB RGBA
    std::vector<uint8_t> rgba8(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
    for (size_t i = 0; i < static_cast<size_t>(w) * static_cast<size_t>(h); ++i) {
        rgba8[i * 4 + 0] = static_cast<uint8_t>(std::round(linearToSrgb(linear[i * 4 + 0]) * 255.0f));
        rgba8[i * 4 + 1] = static_cast<uint8_t>(std::round(linearToSrgb(linear[i * 4 + 1]) * 255.0f));
        rgba8[i * 4 + 2] = static_cast<uint8_t>(std::round(linearToSrgb(linear[i * 4 + 2]) * 255.0f));
        rgba8[i * 4 + 3] = static_cast<uint8_t>(std::round(std::clamp(linear[i * 4 + 3], 0.0f, 1.0f) * 255.0f));
    }

    if (fmt == ExportImageFormat::PNG8) {
        return stbi_write_png(path.c_str(), w, h, 4, rgba8.data(), w * 4) != 0;
    }
    if (fmt == ExportImageFormat::JPEG) {
        // Composite over pure white paper backdrop for opaque JPEG
        std::vector<uint8_t> rgb8(static_cast<size_t>(w) * static_cast<size_t>(h) * 3u);
        for (size_t i = 0; i < static_cast<size_t>(w) * static_cast<size_t>(h); ++i) {
            float a = static_cast<float>(rgba8[i * 4 + 3]) / 255.0f;
            rgb8[i * 3 + 0] = static_cast<uint8_t>(std::round(rgba8[i * 4 + 0] * a + 255.0f * (1.0f - a)));
            rgb8[i * 3 + 1] = static_cast<uint8_t>(std::round(rgba8[i * 4 + 1] * a + 255.0f * (1.0f - a)));
            rgb8[i * 3 + 2] = static_cast<uint8_t>(std::round(rgba8[i * 4 + 2] * a + 255.0f * (1.0f - a)));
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

bool exportArtboardImage(const Document& doc, size_t artboardIdx, const std::string& path, ExportImageFormat fmt) {
    if (artboardIdx >= doc.artboards().size()) return false;
    const auto& ab = doc.artboards()[artboardIdx];
    return exportRegionImage(doc, ab.x, ab.y, ab.width, ab.height, path, fmt);
}

bool exportFullCanvasImage(const Document& doc, const std::string& path, ExportImageFormat fmt) {
    int32_t minX = 0, minY = 0, maxX = 0, maxY = 0;
    if (!doc.computeDocumentBounds(minX, minY, maxX, maxY)) return false;
    return exportRegionImage(doc, minX, minY, maxX - minX, maxY - minY, path, fmt);
}

bool importImageAsLayer(Document& doc, const std::string& path, int32_t originX, int32_t originY) {
    int w = 0, h = 0, comp = 0;
    std::vector<uint8_t> rgba;

    std::string ext = fs::path(path).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);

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
    Layer& layer = doc.addLayer("Import: " + fs::path(path).filename().string());
    for (int32_t y = 0; y < h; ++y) {
        for (int32_t x = 0; x < w; ++x) {
            size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4u;
            uint8_t a8 = rgba[idx + 3];
            if (a8 == 0) continue;
            float r = static_cast<float>(rgba[idx + 0]) / 255.0f;
            float g = static_cast<float>(rgba[idx + 1]) / 255.0f;
            float b = static_cast<float>(rgba[idx + 2]) / 255.0f;
            float a = static_cast<float>(a8) / 255.0f;
            layer.grid.setPixel(originX + x, originY + y, RGBA16F::fromSRGB(r, g, b, a));
        }
    }
    doc.markAllCompositeDirty();
    return true;
}

} // namespace canvas
