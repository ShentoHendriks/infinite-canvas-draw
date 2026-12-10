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
constexpr uint32_t kFormatVersionV5 = 5;
constexpr uint32_t kFormatVersionV6 = 6; // v6: WebP image-layer sources + raster blobs
constexpr uint32_t kFormatVersionV7 = 7; // v7: fast zstd image sources, no duplicated raster blobs
constexpr uint32_t kFormatVersionV8 = 8; // v8: raster WebP sources keep straight (non-premultiplied) alpha
constexpr uint32_t kFormatVersionV9 = 9; // v9: zstd raster sources (fast, straight alpha)
constexpr uint32_t kFormatVersion = 10;  // v10: camera zoom is a true physical scale (100% = 1:1); pre-v10 zooms used a 0.55 base and are migrated on load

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

struct LegacyVectorStroke {
    BrushSettings brush;
    bool alphaLock = false;
    std::vector<StrokeSample> samples;
};

bool deserializeVectorStrokesV5(const uint8_t* data, size_t size, std::vector<LegacyVectorStroke>& out) {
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

        LegacyVectorStroke& st = out[si];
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

bool deserializeVectorStrokes(const uint8_t* data, size_t size, std::vector<LegacyVectorStroke>& out) {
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
        LegacyVectorStroke st;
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

void replayLegacyVectorStrokes(Layer& layer, const std::vector<LegacyVectorStroke>& strokes, const ClipRect& clip) {
    BrushEngine engine;
    for (const auto& st : strokes) {
        if (st.samples.empty()) continue;
        engine.beginStroke(st.samples[0]);
        engine.stampDab(layer.grid, st.brush, st.samples[0].x, st.samples[0].y,
                        st.samples[0].pressure, st.samples[0].tiltX, st.samples[0].tiltY,
                        st.alphaLock, clip);
        for (size_t i = 1; i < st.samples.size(); ++i) {
            engine.strokeTo(layer.grid, st.brush, st.samples[i], st.alphaLock, clip);
        }
        engine.endStroke();
    }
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

bool saveProjectICDraw(const Document& doc, const Camera& cam, const std::string& path,
                       const ProjectToolState* toolState) {
    json manifest;
    manifest["version"] = kFormatVersion;
    manifest["camera"] = {
        {"x", cam.x}, {"y", cam.y}, {"zoom", cam.zoom},
        {"rotation", cam.rotation}, {"flipX", cam.flipX}, {"flipY", cam.flipY}
    };
    manifest["activeLayerIndex"] = doc.hasActiveLayer()
        ? static_cast<int64_t>(doc.activeLayerIndex())
        : int64_t{-1}; // -1: no layer selected (Background row selected)
    manifest["activeArtboardIndex"] = doc.activeArtboardIndex();

    json layersJson = json::array();
    uint32_t totalTiles = 0;
    for (const auto& l : doc.layers()) {
        json lj;
        lj["id"] = l->id;
        lj["frameId"] = l->frameId;
        lj["frameBg"] = l->isFrameBackground;
        lj["name"] = l->name;
        lj["visible"] = l->visible;
        lj["opacity"] = l->opacity;
        lj["fillOpacity"] = l->fillOpacity;
        lj["alphaLock"] = l->alphaLock;
        lj["clipped"] = l->clipped;
        lj["blendMode"] = static_cast<int>(l->blendMode);
        {
            const auto& fx = l->effects;
            auto colJson = [](const float c[3]) { return json{c[0], c[1], c[2]}; };
            lj["effects"] = json{
                {"dropShadow", json{
                    {"enabled", fx.dropShadow.enabled}, {"opacity", fx.dropShadow.opacity},
                    {"offsetX", fx.dropShadow.offsetX}, {"offsetY", fx.dropShadow.offsetY},
                    {"blur", fx.dropShadow.blur}, {"spread", fx.dropShadow.spread},
                    {"color", colJson(fx.dropShadow.colorSRGB)}}},
                {"innerShadow", json{
                    {"enabled", fx.innerShadow.enabled}, {"opacity", fx.innerShadow.opacity},
                    {"offsetX", fx.innerShadow.offsetX}, {"offsetY", fx.innerShadow.offsetY},
                    {"blur", fx.innerShadow.blur},
                    {"color", colJson(fx.innerShadow.colorSRGB)}}},
                {"outerGlow", json{
                    {"enabled", fx.outerGlow.enabled}, {"opacity", fx.outerGlow.opacity},
                    {"blur", fx.outerGlow.blur}, {"spread", fx.outerGlow.spread},
                    {"color", colJson(fx.outerGlow.colorSRGB)}}},
                {"innerGlow", json{
                    {"enabled", fx.innerGlow.enabled}, {"opacity", fx.innerGlow.opacity},
                    {"blur", fx.innerGlow.blur}, {"spread", fx.innerGlow.spread},
                    {"color", colJson(fx.innerGlow.colorSRGB)}}},
                {"stroke", json{
                    {"enabled", fx.stroke.enabled},
                    {"position", static_cast<int>(fx.stroke.position)},
                    {"width", fx.stroke.width}, {"opacity", fx.stroke.opacity},
                    {"color", colJson(fx.stroke.colorSRGB)}}},
                {"colorOverlay", json{
                    {"enabled", fx.colorOverlay.enabled}, {"opacity", fx.colorOverlay.opacity},
                    {"color", colJson(fx.colorOverlay.colorSRGB)}}},
                {"gradientOverlay", json{
                    {"enabled", fx.gradientOverlay.enabled}, {"opacity", fx.gradientOverlay.opacity},
                    {"angleDeg", fx.gradientOverlay.angleDeg},
                    {"color1", colJson(fx.gradientOverlay.color1SRGB)},
                    {"color2", colJson(fx.gradientOverlay.color2SRGB)}}},
                {"bevel", json{
                    {"enabled", fx.bevel.enabled}, {"opacity", fx.bevel.opacity},
                    {"size", fx.bevel.size}, {"strength", fx.bevel.strength},
                    {"angleDeg", fx.bevel.angleDeg},
                    {"highlight", colJson(fx.bevel.highlightSRGB)},
                    {"shadow", colJson(fx.bevel.shadowSRGB)}}}
            };
        }
        lj["isTextLayer"] = l->textData.isTextLayer;
        if (l->textData.isTextLayer) {
            lj["text"] = l->textData.text;
            lj["textX"] = l->textData.x;
            lj["textY"] = l->textData.y;
            lj["fontSize"] = l->textData.fontSize;
            lj["textColor"] = {l->textData.colorSRGB[0], l->textData.colorSRGB[1], l->textData.colorSRGB[2]};
            lj["fontPath"] = l->textData.fontPath;
        }
        lj["isImageLayer"] = l->imageData.isImageLayer;
        if (l->imageData.isImageLayer) {
            lj["imageX"] = l->imageData.x;
            lj["imageY"] = l->imageData.y;
            lj["imageWidth"] = l->imageData.width;
            lj["imageHeight"] = l->imageData.height;
            lj["imageSrcW"] = l->imageData.srcW;
            lj["imageSrcH"] = l->imageData.srcH;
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

    if (toolState) {
        json ts;
        ts["activeTool"] = toolState->activeTool;
        ts["activePresetIdx"] = toolState->activePresetIdx;
        ts["subToolCategory"] = toolState->subToolCategory;
        ts["lastPencilPresetIdx"] = toolState->lastPencilPresetIdx;
        ts["lastPenPresetIdx"] = toolState->lastPenPresetIdx;
        ts["lastBrushPresetIdx"] = toolState->lastBrushPresetIdx;
        ts["lastEraserPresetIdx"] = toolState->lastEraserPresetIdx;
        ts["colorSRGB"] = {toolState->colorSRGB[0], toolState->colorSRGB[1], toolState->colorSRGB[2]};
        ts["secondaryColorSRGB"] = {toolState->secondaryColorSRGB[0], toolState->secondaryColorSRGB[1], toolState->secondaryColorSRGB[2]};
        ts["canvasBgSRGB"] = {toolState->canvasBgSRGB[0], toolState->canvasBgSRGB[1], toolState->canvasBgSRGB[2]};
        ts["showCanvasBg"] = toolState->showCanvasBg;
        ts["colorHue"] = toolState->colorHue;
        ts["colorSat"] = toolState->colorSat;
        ts["colorVal"] = toolState->colorVal;

        json presetsJson = json::array();
        for (const auto& b : toolState->customPresetBrushes) {
            json curveJson = json::array();
            for (const auto& pt : b.pressureCurve) curveJson.push_back({pt[0], pt[1]});
            presetsJson.push_back({
                {"size", b.size}, {"hardness", b.hardness}, {"opacity", b.opacity},
                {"flow", b.flow}, {"spacing", b.spacing}, {"scatter", b.scatter},
                {"angleDeg", b.angleDeg}, {"roundness", b.roundness}, {"stabilizer", b.stabilizer},
                {"pressureGamma", b.pressureGamma}, {"pressureSize", b.pressureSize},
                {"pressureOpacity", b.pressureOpacity}, {"tiltAngle", b.tiltAngle},
                {"eraser", b.eraser}, {"tip", static_cast<int>(b.tip)},
                {"pressureCurveActive", b.pressureCurveActive},
                {"pressureCurve", curveJson},
                {"barrelAngle", b.barrelAngle}, {"initialDirection", b.initialDirection},
                {"directionRotation", b.directionRotation}, {"angleFadeSteps", b.angleFadeSteps},
                {"angleSweep", b.angleSweep}, {"angleSweepMin", b.angleSweepMin},
                {"dualSize", b.dualSize}, {"dualAngleDeg", b.dualAngleDeg},
                {"dualRoundness", b.dualRoundness}, {"dualBlendMode", b.dualBlendMode},
                {"tiltSize", b.tiltSize}, {"tiltRoundness", b.tiltRoundness},
                {"roundnessMin", b.roundnessMin}, {"taperInPx", b.taperInPx},
                {"taperRatio", b.taperRatio}, {"taperOutPx", b.taperOutPx},
                {"taperOutRatio", b.taperOutRatio}, {"patternSequential", b.patternSequential}
            });
        }
        ts["customPresetBrushes"] = presetsJson;

        json histJson = json::array();
        for (const auto& c : toolState->colorHistory) {
            histJson.push_back({c[0], c[1], c[2]});
        }
        ts["colorHistory"] = histJson;
        manifest["toolState"] = ts;
    }

    std::string manifestStr = manifest.dump();
    auto compressedManifest = zstdCompress(manifestStr.data(), manifestStr.size(), 19);
    if (compressedManifest.empty()) return false;

    struct LayerRasterBlob {
        uint64_t layerId = 0;
        int32_t minX = 0;
        int32_t minY = 0;
        uint32_t w = 0;
        uint32_t h = 0;
        std::vector<uint8_t> data;
    };
    std::vector<LayerRasterBlob> layerImages;
    for (const auto& l : doc.layers()) {
        // Image layers are stored once as their original source below; the raster tiles are
        // just a resampled cache and are rebuilt on load (keeps saving instant).
        const auto& img = l->imageData;
        if (img.isImageLayer && img.srcW > 0 && img.srcH > 0 &&
            img.srcRGBA.size() == static_cast<size_t>(img.srcW) * static_cast<size_t>(img.srcH) * 4u) {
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
                    // Tiles store straight (non-premultiplied) linear RGB. Keep it straight in the
                    // WebP source too, otherwise bright channels clamp and blue edges turn teal.
                    float r = linearToSrgb(halfToFloat(p.r));
                    float g = linearToSrgb(halfToFloat(p.g));
                    float b = linearToSrgb(halfToFloat(p.b));
                    rgba[idx + 0] = static_cast<uint8_t>(std::round(std::clamp(r, 0.0f, 1.0f) * 255.0f));
                    rgba[idx + 1] = static_cast<uint8_t>(std::round(std::clamp(g, 0.0f, 1.0f) * 255.0f));
                    rgba[idx + 2] = static_cast<uint8_t>(std::round(std::clamp(b, 0.0f, 1.0f) * 255.0f));
                    rgba[idx + 3] = static_cast<uint8_t>(std::round(a * 255.0f));
                }
            }
        });

        // zstd is dramatically faster than lossless WebP for raster layers and stays lossless.
        auto compressed = zstdCompress(rgba.data(), rgba.size(), 3);
        if (compressed.empty()) return false;
        LayerRasterBlob lw;
        lw.layerId = l->id;
        lw.minX = minX;
        lw.minY = minY;
        lw.w = w;
        lw.h = h;
        lw.data = std::move(compressed);
        layerImages.push_back(std::move(lw));
    }

    // v7: keep the original RGBA source of image layers with fast zstd compression so
    // save/autosave/close stays instant even for large photos (lossless WebP was far too slow).
    struct ImageSourceBlob {
        uint64_t layerId = 0;
        uint32_t w = 0;
        uint32_t h = 0;
        std::vector<uint8_t> data;
    };
    std::vector<ImageSourceBlob> imageSources;
    for (const auto& l : doc.layers()) {
        const auto& img = l->imageData;
        if (!img.isImageLayer || img.srcW <= 0 || img.srcH <= 0 ||
            img.srcRGBA.size() != static_cast<size_t>(img.srcW) * static_cast<size_t>(img.srcH) * 4u) {
            continue;
        }
        auto comp = zstdCompress(img.srcRGBA.data(), img.srcRGBA.size(), 1);
        if (comp.empty()) continue;
        ImageSourceBlob is;
        is.layerId = l->id;
        is.w = static_cast<uint32_t>(img.srcW);
        is.h = static_cast<uint32_t>(img.srcH);
        is.data = std::move(comp);
        imageSources.push_back(std::move(is));
    }

    std::ofstream out(path, std::ios::binary);
    if (!out) return false;

    out.write(kMagic, 4);
    writeU32(out, kFormatVersion);
    writeU32(out, static_cast<uint32_t>(manifestStr.size()));
    writeU32(out, static_cast<uint32_t>(compressedManifest.size()));
    out.write(reinterpret_cast<const char*>(compressedManifest.data()),
              static_cast<std::streamsize>(compressedManifest.size()));

    writeU32(out, static_cast<uint32_t>(layerImages.size()));
    for (const auto& lw : layerImages) {
        writeU64(out, lw.layerId);
        writeI32(out, lw.minX);
        writeI32(out, lw.minY);
        writeU32(out, lw.w);
        writeU32(out, lw.h);
        writeU32(out, static_cast<uint32_t>(lw.data.size()));
        out.write(reinterpret_cast<const char*>(lw.data.data()),
                  static_cast<std::streamsize>(lw.data.size()));
    }

    writeU32(out, static_cast<uint32_t>(imageSources.size()));
    for (const auto& is : imageSources) {
        writeU64(out, is.layerId);
        writeU32(out, is.w);
        writeU32(out, is.h);
        writeU32(out, static_cast<uint32_t>(is.data.size()));
        out.write(reinterpret_cast<const char*>(is.data.data()),
                  static_cast<std::streamsize>(is.data.size()));
    }
    return static_cast<bool>(out);
}

bool loadProjectICDraw(Document& doc, Camera& cam, const std::string& path,
                       ProjectToolState* toolState) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;

    char magic[4]{};
    if (!in.read(magic, 4) || std::memcmp(magic, kMagic, 4) != 0) return false;
    uint32_t version = 0, rawManifestSz = 0, compManifestSz = 0;
    if (!readU32(in, version) ||
        (version != kFormatVersionV1 && version != kFormatVersionV2 &&
         version != kFormatVersionV3 && version != kFormatVersionV4 &&
         version != kFormatVersionV5 && version != kFormatVersionV6 &&
         version != kFormatVersionV7 && version != kFormatVersionV8 &&
         version != kFormatVersionV9 && version != kFormatVersion)) {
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
            // Pre-v10 files encoded zoom against the legacy 0.55 base scale
            // (100% showed 0.55 screen px per canvas px). Rescale so the
            // restored view is pixel-identical under the true 1:1 scale.
            if (version < kFormatVersion) stagedCam.zoom *= 0.55f;
            stagedCam.rotation = c.value("rotation", 0.0f);
            stagedCam.flipX = c.value("flipX", false);
            stagedCam.flipY = c.value("flipY", false);
        }

        stagedDoc.layers().clear();
        const bool hasLayersArray = manifest.contains("layers") && manifest["layers"].is_array();
        if (hasLayersArray) {
            for (const auto& lj : manifest["layers"]) {
                if (!lj.is_object()) return false;
                uint64_t id = lj.value("id", 1ULL);
                std::string name = lj.value("name", "Layer");
                auto layer = std::make_unique<Layer>(id, name);
                layer->frameId = lj.value("frameId", 0ULL);
                layer->isFrameBackground = lj.value("frameBg", false);
                layer->visible = lj.value("visible", true);
                layer->opacity = std::clamp(lj.value("opacity", 1.0f), 0.0f, 1.0f);
                layer->fillOpacity = std::clamp(lj.value("fillOpacity", 1.0f), 0.0f, 1.0f);
                layer->alphaLock = lj.value("alphaLock", false);
                layer->clipped = lj.value("clipped", false);
                {
                    const int bm = lj.value("blendMode", 0);
                    layer->blendMode = (bm >= 0 && bm < kBlendModeCount)
                        ? static_cast<BlendMode>(bm) : BlendMode::Normal;
                }
                if (lj.contains("effects") && lj["effects"].is_object()) {
                    const auto& ej = lj["effects"];
                    auto& fx = layer->effects;
                    auto readCol = [](const json& node, const char* key, float c[3]) {
                        if (node.is_object() && node.contains(key) && node[key].is_array() &&
                            node[key].size() == 3) {
                            for (int i = 0; i < 3; ++i)
                                c[i] = std::clamp(node[key][static_cast<size_t>(i)].get<float>(), 0.0f, 1.0f);
                        }
                    };
                    auto sub = [&ej](const char* key) -> json {
                        return (ej.contains(key) && ej[key].is_object()) ? ej[key] : json::object();
                    };
                    auto cl01 = [](float v) { return std::clamp(v, 0.0f, 1.0f); };
                    {
                        const json s = sub("dropShadow");
                        fx.dropShadow.enabled = s.value("enabled", false);
                        fx.dropShadow.opacity = cl01(s.value("opacity", fx.dropShadow.opacity));
                        fx.dropShadow.offsetX = std::clamp(s.value("offsetX", fx.dropShadow.offsetX), -1000.0f, 1000.0f);
                        fx.dropShadow.offsetY = std::clamp(s.value("offsetY", fx.dropShadow.offsetY), -1000.0f, 1000.0f);
                        fx.dropShadow.blur = std::clamp(s.value("blur", fx.dropShadow.blur), 0.0f, 250.0f);
                        fx.dropShadow.spread = cl01(s.value("spread", fx.dropShadow.spread));
                        readCol(s, "color", fx.dropShadow.colorSRGB);
                    }
                    {
                        const json s = sub("innerShadow");
                        fx.innerShadow.enabled = s.value("enabled", false);
                        fx.innerShadow.opacity = cl01(s.value("opacity", fx.innerShadow.opacity));
                        fx.innerShadow.offsetX = std::clamp(s.value("offsetX", fx.innerShadow.offsetX), -1000.0f, 1000.0f);
                        fx.innerShadow.offsetY = std::clamp(s.value("offsetY", fx.innerShadow.offsetY), -1000.0f, 1000.0f);
                        fx.innerShadow.blur = std::clamp(s.value("blur", fx.innerShadow.blur), 0.0f, 250.0f);
                        readCol(s, "color", fx.innerShadow.colorSRGB);
                    }
                    {
                        const json s = sub("outerGlow");
                        fx.outerGlow.enabled = s.value("enabled", false);
                        fx.outerGlow.opacity = cl01(s.value("opacity", fx.outerGlow.opacity));
                        fx.outerGlow.blur = std::clamp(s.value("blur", fx.outerGlow.blur), 0.0f, 250.0f);
                        fx.outerGlow.spread = cl01(s.value("spread", fx.outerGlow.spread));
                        readCol(s, "color", fx.outerGlow.colorSRGB);
                    }
                    {
                        const json s = sub("innerGlow");
                        fx.innerGlow.enabled = s.value("enabled", false);
                        fx.innerGlow.opacity = cl01(s.value("opacity", fx.innerGlow.opacity));
                        fx.innerGlow.blur = std::clamp(s.value("blur", fx.innerGlow.blur), 0.0f, 250.0f);
                        fx.innerGlow.spread = cl01(s.value("spread", fx.innerGlow.spread));
                        readCol(s, "color", fx.innerGlow.colorSRGB);
                    }
                    {
                        const json s = sub("stroke");
                        fx.stroke.enabled = s.value("enabled", false);
                        const int pos = s.value("position", 0);
                        fx.stroke.position = (pos >= 0 && pos <= 2)
                            ? static_cast<StrokeSettings::Position>(pos) : StrokeSettings::Position::Outside;
                        fx.stroke.width = std::clamp(s.value("width", fx.stroke.width), 0.0f, 500.0f);
                        fx.stroke.opacity = cl01(s.value("opacity", fx.stroke.opacity));
                        readCol(s, "color", fx.stroke.colorSRGB);
                    }
                    {
                        const json s = sub("colorOverlay");
                        fx.colorOverlay.enabled = s.value("enabled", false);
                        fx.colorOverlay.opacity = cl01(s.value("opacity", fx.colorOverlay.opacity));
                        readCol(s, "color", fx.colorOverlay.colorSRGB);
                    }
                    {
                        const json s = sub("gradientOverlay");
                        fx.gradientOverlay.enabled = s.value("enabled", false);
                        fx.gradientOverlay.opacity = cl01(s.value("opacity", fx.gradientOverlay.opacity));
                        fx.gradientOverlay.angleDeg = std::clamp(s.value("angleDeg", fx.gradientOverlay.angleDeg), -3600.0f, 3600.0f);
                        readCol(s, "color1", fx.gradientOverlay.color1SRGB);
                        readCol(s, "color2", fx.gradientOverlay.color2SRGB);
                    }
                    {
                        const json s = sub("bevel");
                        fx.bevel.enabled = s.value("enabled", false);
                        fx.bevel.opacity = cl01(s.value("opacity", fx.bevel.opacity));
                        fx.bevel.size = std::clamp(s.value("size", fx.bevel.size), 0.0f, 250.0f);
                        fx.bevel.strength = std::clamp(s.value("strength", fx.bevel.strength), 0.0f, 4.0f);
                        fx.bevel.angleDeg = std::clamp(s.value("angleDeg", fx.bevel.angleDeg), -3600.0f, 3600.0f);
                        readCol(s, "highlight", fx.bevel.highlightSRGB);
                        readCol(s, "shadow", fx.bevel.shadowSRGB);
                    }
                }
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
                layer->imageData.isImageLayer = lj.value("isImageLayer", false);
                if (layer->imageData.isImageLayer) {
                    layer->imageData.x = lj.value("imageX", 0.0f);
                    layer->imageData.y = lj.value("imageY", 0.0f);
                    layer->imageData.width = lj.value("imageWidth", 0.0f);
                    layer->imageData.height = lj.value("imageHeight", 0.0f);
                    layer->imageData.srcW = lj.value("imageSrcW", 0);
                    layer->imageData.srcH = lj.value("imageSrcH", 0);
                }
                idMap[id] = layer.get();
                stagedDoc.layers().push_back(std::move(layer));
            }
        }
        // An explicit empty layers array is a saved zero-layer document; only a
        // missing array (legacy/corrupt manifest) falls back to one fresh layer.
        if (stagedDoc.layers().empty() && !hasLayersArray) stagedDoc.addLayer("Layer 1");
        if (!stagedDoc.layers().empty()) {
            const int64_t savedActive = manifest.value("activeLayerIndex", int64_t{0});
            if (savedActive >= 0) {
                stagedDoc.setActiveLayerIndex(std::min<size_t>(static_cast<size_t>(savedActive), stagedDoc.layers().size() - 1));
            } else {
                stagedDoc.clearActiveLayer();
            }
        }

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

        if (toolState) {
            *toolState = ProjectToolState{};
            if (manifest.contains("toolState") && manifest["toolState"].is_object()) {
                const auto& ts = manifest["toolState"];
                toolState->valid = true;
                toolState->activeTool = ts.value("activeTool", 0);
                toolState->activePresetIdx = ts.value("activePresetIdx", 0);
                toolState->subToolCategory = ts.value("subToolCategory", 0);
                toolState->lastPencilPresetIdx = ts.value("lastPencilPresetIdx", 0);
                toolState->lastPenPresetIdx = ts.value("lastPenPresetIdx", 3);
                toolState->lastBrushPresetIdx = ts.value("lastBrushPresetIdx", 4);
                toolState->lastEraserPresetIdx = ts.value("lastEraserPresetIdx", 7);
                if (ts.contains("colorSRGB") && ts["colorSRGB"].is_array() && ts["colorSRGB"].size() == 3) {
                    for (int i = 0; i < 3; ++i) toolState->colorSRGB[i] = ts["colorSRGB"][i].get<float>();
                }
                if (ts.contains("secondaryColorSRGB") && ts["secondaryColorSRGB"].is_array() && ts["secondaryColorSRGB"].size() == 3) {
                    for (int i = 0; i < 3; ++i) toolState->secondaryColorSRGB[i] = ts["secondaryColorSRGB"][i].get<float>();
                }
                if (ts.contains("canvasBgSRGB") && ts["canvasBgSRGB"].is_array() && ts["canvasBgSRGB"].size() == 3) {
                    for (int i = 0; i < 3; ++i) toolState->canvasBgSRGB[i] = ts["canvasBgSRGB"][i].get<float>();
                }
                toolState->showCanvasBg = ts.value("showCanvasBg", true);
                toolState->colorHue = ts.value("colorHue", 225.0f);
                toolState->colorSat = ts.value("colorSat", 0.20f);
                toolState->colorVal = ts.value("colorVal", 0.10f);
                if (ts.contains("customPresetBrushes") && ts["customPresetBrushes"].is_array()) {
                    for (const auto& pj : ts["customPresetBrushes"]) {
                        if (!pj.is_object()) continue;
                        BrushSettings b;
                        b.size = pj.value("size", b.size);
                        b.hardness = pj.value("hardness", b.hardness);
                        b.opacity = pj.value("opacity", b.opacity);
                        b.flow = pj.value("flow", b.flow);
                        b.spacing = pj.value("spacing", b.spacing);
                        b.scatter = pj.value("scatter", b.scatter);
                        b.angleDeg = pj.value("angleDeg", b.angleDeg);
                        b.roundness = pj.value("roundness", b.roundness);
                        b.stabilizer = pj.value("stabilizer", b.stabilizer);
                        b.pressureGamma = pj.value("pressureGamma", b.pressureGamma);
                        b.pressureSize = pj.value("pressureSize", b.pressureSize);
                        b.pressureOpacity = pj.value("pressureOpacity", b.pressureOpacity);
                        b.tiltAngle = pj.value("tiltAngle", b.tiltAngle);
                        b.eraser = pj.value("eraser", b.eraser);
                        b.tip = static_cast<BrushTipKind>(pj.value("tip", static_cast<int>(b.tip)));
                        b.pressureCurveActive = pj.value("pressureCurveActive", b.pressureCurveActive);
                        b.barrelAngle = pj.value("barrelAngle", b.barrelAngle);
                        b.initialDirection = pj.value("initialDirection", b.initialDirection);
                        b.directionRotation = std::clamp(pj.value("directionRotation", b.directionRotation), -1.0f, 1.0f);
                        b.angleFadeSteps = pj.value("angleFadeSteps", b.angleFadeSteps);
                        b.angleSweep = pj.value("angleSweep", b.angleSweep);
                        b.angleSweepMin = std::clamp(pj.value("angleSweepMin", b.angleSweepMin), 0.0f, 1.0f);
                        b.dualSize = std::max(0.0f, pj.value("dualSize", b.dualSize));
                        b.dualAngleDeg = pj.value("dualAngleDeg", b.dualAngleDeg);
                        b.dualRoundness = std::clamp(pj.value("dualRoundness", b.dualRoundness), 0.1f, 1.0f);
                        b.dualBlendMode = pj.value("dualBlendMode", b.dualBlendMode);
                        b.tiltSize = pj.value("tiltSize", b.tiltSize);
                        b.tiltRoundness = pj.value("tiltRoundness", b.tiltRoundness);
                        b.roundnessMin = std::clamp(pj.value("roundnessMin", b.roundnessMin), 0.1f, 1.0f);
                        b.taperInPx = std::max(0.0f, pj.value("taperInPx", b.taperInPx));
                        b.taperRatio = std::clamp(pj.value("taperRatio", b.taperRatio), 0.05f, 1.0f);
                        b.taperOutPx = std::max(0.0f, pj.value("taperOutPx", b.taperOutPx));
                        b.taperOutRatio = std::clamp(pj.value("taperOutRatio", b.taperOutRatio), 0.05f, 1.0f);
                        b.patternSequential = pj.value("patternSequential", b.patternSequential);
                        if (pj.contains("pressureCurve") && pj["pressureCurve"].is_array() &&
                            pj["pressureCurve"].size() == 5) {
                            for (size_t ci = 0; ci < 5; ++ci) {
                                const auto& pt = pj["pressureCurve"][ci];
                                if (pt.is_array() && pt.size() == 2) {
                                    b.pressureCurve[ci][0] = std::clamp(pt[0].get<float>(), 0.0f, 1.0f);
                                    b.pressureCurve[ci][1] = std::clamp(pt[1].get<float>(), 0.0f, 1.0f);
                                }
                            }
                        }
                        toolState->customPresetBrushes.push_back(b);
                    }
                }
                if (ts.contains("colorHistory") && ts["colorHistory"].is_array()) {
                    for (const auto& cj : ts["colorHistory"]) {
                        if (cj.is_array() && cj.size() == 3) {
                            toolState->colorHistory.push_back({cj[0].get<float>(), cj[1].get<float>(), cj[2].get<float>()});
                        }
                    }
                }
            }
        }
    } catch (const json::exception&) {
        return false;
    }

    if (version == kFormatVersionV5 || version == kFormatVersionV4) {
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
                    std::vector<LegacyVectorStroke> strokes;
                    bool ok = (version == kFormatVersionV5)
                        ? deserializeVectorStrokesV5(rawVec.data(), rawVec.size(), strokes)
                        : deserializeVectorStrokes(rawVec.data(), rawVec.size(), strokes);
                    if (!ok) return false;
                    replayLegacyVectorStrokes(*it->second, strokes, clip);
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
                    for (uint32_t y = 0; y < h; ++y) {
                        for (uint32_t x = 0; x < w; ++x) {
                            const uint8_t* sp = decoded + (static_cast<size_t>(y) * w + x) * 4;
                            if (sp[3] == 0) continue;
                            const float a = static_cast<float>(sp[3]) / 255.0f;
                            float r = srgbToLinear(static_cast<float>(sp[0]) / 255.0f) * a;
                            float g = srgbToLinear(static_cast<float>(sp[1]) / 255.0f) * a;
                            float b = srgbToLinear(static_cast<float>(sp[2]) / 255.0f) * a;
                            if (a > 0.02f && a < 0.995f) {
                                constexpr float kClampEps = 0.004f;
                                if (std::abs(r - a) < kClampEps) r = 1.0f;
                                if (std::abs(g - a) < kClampEps) g = 1.0f;
                                if (std::abs(b - a) < kClampEps) b = 1.0f;
                            }
                            RGBA16F px{floatToHalf(r), floatToHalf(g), floatToHalf(b), floatToHalf(a)};
                            it->second->grid.setPixel(minX + static_cast<int32_t>(x),
                                                      minY + static_cast<int32_t>(y), px);
                        }
                    }
                }
                WebPFree(decoded);
            }
        }
    } else if (version == kFormatVersion || version == kFormatVersionV9 ||
               version == kFormatVersionV8 ||
               version == kFormatVersionV7 || version == kFormatVersionV6 ||
               version == kFormatVersionV3) {
        uint32_t layerImgCount = 0;
        if (!readU32(in, layerImgCount) || layerImgCount > 4096u) return false;
        for (uint32_t i = 0; i < layerImgCount; ++i) {
            uint64_t layerId = 0;
            int32_t minX = 0, minY = 0;
            uint32_t w = 0, h = 0, compSz = 0;
            if (!readU64(in, layerId) || !readI32(in, minX) || !readI32(in, minY) ||
                !readU32(in, w) || !readU32(in, h) || !readU32(in, compSz)) {
                return false;
            }
            if (w == 0 || h == 0 || w > 32768u || h > 32768u || compSz == 0 || compSz > 64u * 1024u * 1024u) {
                return false;
            }
            std::vector<uint8_t> payload(compSz);
            if (!in.read(reinterpret_cast<char*>(payload.data()), compSz)) return false;
            std::vector<uint8_t> decoded;
            if (version == kFormatVersion || version == kFormatVersionV9) {
                decoded = zstdDecompress(payload.data(), payload.size(),
                                         static_cast<size_t>(w) * h * 4u);
                if (decoded.size() != static_cast<size_t>(w) * h * 4u) return false;
            } else {
                int decW = 0, decH = 0;
                uint8_t* webp = WebPDecodeRGBA(payload.data(), compSz, &decW, &decH);
                if (!webp || decW != static_cast<int>(w) || decH != static_cast<int>(h)) {
                    if (webp) WebPFree(webp);
                    return false;
                }
                decoded.assign(webp, webp + static_cast<size_t>(w) * h * 4u);
                WebPFree(webp);
            }
            const bool straightSource =
                (version == kFormatVersion || version == kFormatVersionV9 ||
                 version == kFormatVersionV8);
            auto it = idMap.find(layerId);
            if (it != idMap.end()) {
                for (uint32_t y = 0; y < h; ++y) {
                    for (uint32_t x = 0; x < w; ++x) {
                        const uint8_t* sp = decoded.data() + (static_cast<size_t>(y) * w + x) * 4;
                        if (sp[3] == 0) continue;
                        const float a = static_cast<float>(sp[3]) / 255.0f;
                        float r = srgbToLinear(static_cast<float>(sp[0]) / 255.0f);
                        float g = srgbToLinear(static_cast<float>(sp[1]) / 255.0f);
                        float b = srgbToLinear(static_cast<float>(sp[2]) / 255.0f);
                        if (!straightSource) {
                            // v7 and older divided color by alpha before storing. Undo that and
                            // repair bright channels that were clamped back to exactly alpha.
                            r *= a; g *= a; b *= a;
                            if (a > 0.02f && a < 0.995f) {
                                constexpr float kClampEps = 0.004f;
                                if (std::abs(r - a) < kClampEps) r = 1.0f;
                                if (std::abs(g - a) < kClampEps) g = 1.0f;
                                if (std::abs(b - a) < kClampEps) b = 1.0f;
                            }
                        }
                        RGBA16F px{floatToHalf(r), floatToHalf(g), floatToHalf(b), floatToHalf(a)};
                        it->second->grid.setPixel(minX + static_cast<int32_t>(x),
                                                  minY + static_cast<int32_t>(y), px);
                    }
                }
            }
        }

        // v7/v8/v9/v10: fast zstd image sources; raster tiles are rebuilt from them on open.
        if (version == kFormatVersion || version == kFormatVersionV9 ||
            version == kFormatVersionV8 || version == kFormatVersionV7) {
            uint32_t imageSourceCount = 0;
            if (!readU32(in, imageSourceCount) || imageSourceCount > 4096u) return false;
            for (uint32_t i = 0; i < imageSourceCount; ++i) {
                uint64_t layerId = 0;
                uint32_t w = 0, h = 0, compSz = 0;
                if (!readU64(in, layerId) || !readU32(in, w) || !readU32(in, h) || !readU32(in, compSz)) {
                    return false;
                }
                if (w == 0 || h == 0 || w > 32768u || h > 32768u || compSz == 0 || compSz > 512u * 1024u * 1024u) {
                    return false;
                }
                std::vector<uint8_t> comp(compSz);
                if (!in.read(reinterpret_cast<char*>(comp.data()), compSz)) return false;
                auto it = idMap.find(layerId);
                if (it == idMap.end()) continue;
                Layer* layer = it->second;
                if (!layer->imageData.isImageLayer) continue;

                const size_t expected = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
                auto raw = zstdDecompress(comp.data(), compSz, expected);
                if (raw.size() != expected) {
                    layer->imageData = ImageLayerData{};
                    continue;
                }
                layer->imageData.srcW = static_cast<int32_t>(w);
                layer->imageData.srcH = static_cast<int32_t>(h);
                layer->imageData.srcRGBA = std::move(raw);
                if (layer->imageData.width <= 0.0f || layer->imageData.height <= 0.0f) {
                    layer->imageData.width = static_cast<float>(w);
                    layer->imageData.height = static_cast<float>(h);
                }
            }

            for (auto& l : stagedDoc.layers()) {
                if (!l->imageData.isImageLayer) continue;
                if (l->imageData.srcW <= 0 || l->imageData.srcH <= 0 ||
                    l->imageData.srcRGBA.size() != static_cast<size_t>(l->imageData.srcW) * static_cast<size_t>(l->imageData.srcH) * 4u) {
                    l->imageData = ImageLayerData{};
                    continue;
                }
                rasterizeImageLayer(*l, false);
            }
        } else if (version == kFormatVersionV6) {
            // v6: original sources were stored as lossless WebP alongside the raster blob.
            uint32_t imageSourceCount = 0;
            if (!readU32(in, imageSourceCount) || imageSourceCount > 4096u) return false;
            for (uint32_t i = 0; i < imageSourceCount; ++i) {
                uint64_t layerId = 0;
                uint32_t w = 0, h = 0, webpSz = 0;
                if (!readU64(in, layerId) || !readU32(in, w) || !readU32(in, h) || !readU32(in, webpSz)) {
                    return false;
                }
                if (w == 0 || h == 0 || w > 32768u || h > 32768u || webpSz == 0 || webpSz > 256u * 1024u * 1024u) {
                    return false;
                }
                std::vector<uint8_t> webpBuf(webpSz);
                if (!in.read(reinterpret_cast<char*>(webpBuf.data()), webpSz)) return false;
                auto it = idMap.find(layerId);
                if (it == idMap.end()) continue;
                Layer* layer = it->second;
                if (!layer->imageData.isImageLayer) continue;

                int decW = 0, decH = 0;
                uint8_t* decoded = WebPDecodeRGBA(webpBuf.data(), webpSz, &decW, &decH);
                if (!decoded || decW != static_cast<int>(w) || decH != static_cast<int>(h)) {
                    if (decoded) WebPFree(decoded);
                    layer->imageData.isImageLayer = false;
                    layer->imageData.srcRGBA.clear();
                    continue;
                }
                layer->imageData.srcW = decW;
                layer->imageData.srcH = decH;
                layer->imageData.srcRGBA.assign(decoded, decoded + static_cast<size_t>(decW) * static_cast<size_t>(decH) * 4u);
                if (layer->imageData.width <= 0.0f || layer->imageData.height <= 0.0f) {
                    layer->imageData.width = static_cast<float>(decW);
                    layer->imageData.height = static_cast<float>(decH);
                }
                WebPFree(decoded);
            }

            // Any image layer whose payload was missing or invalid falls back to a plain raster layer.
            for (auto& l : stagedDoc.layers()) {
                if (!l->imageData.isImageLayer) continue;
                if (l->imageData.srcW <= 0 || l->imageData.srcH <= 0 ||
                    l->imageData.srcRGBA.size() != static_cast<size_t>(l->imageData.srcW) * static_cast<size_t>(l->imageData.srcH) * 4u) {
                    l->imageData = ImageLayerData{};
                }
            }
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

bool atomicAutosaveICDraw(const Document& doc, const Camera& cam, const std::string& path,
                          const ProjectToolState* toolState) {
    std::string tmpPath = path + ".tmp";
    if (!saveProjectICDraw(doc, cam, tmpPath, toolState)) return false;
    std::error_code ec;
    fs::rename(tmpPath, path, ec);
    if (ec) {
        fs::remove(path, ec);
        ec.clear();
        fs::rename(tmpPath, path, ec);
    }
    return !ec;
}

bool saveAtelierSession(const AtelierSessionState& session, const std::string& path) {
    json j;
    j["recentFiles"] = session.recentFiles;
    j["lastProjectPath"] = session.lastProjectPath;
    j["hasNamedProject"] = session.hasNamedProject;
    j["wasUnsaved"] = session.wasUnsaved;
    j["penCalibrated"] = session.penCalibration.calibrated;
    j["penSoft"] = session.penCalibration.soft;
    j["penUsual"] = session.penCalibration.usual;
    j["penHard"] = session.penCalibration.hard;
    j["penStrength"] = session.penCalibration.strength;
    j["penUsageCount"] = session.penUsageCount;
    j["penCalOptOut"] = session.penCalOptOut;
    if (session.hasWindowRect) {
        j["winX"] = session.windowX;
        j["winY"] = session.windowY;
        j["winW"] = session.windowW;
        j["winH"] = session.windowH;
        j["winMax"] = session.windowMaximized;
    }
    {
        json arr = json::array();
        for (const auto& sz : session.customFrameSizes) {
            const FrameSizePreset clean = sanitizeFrameSizePreset(sz);
            arr.push_back({{"name", clean.name}, {"w", clean.width}, {"h", clean.height}});
        }
        j["customFrameSizes"] = std::move(arr);
    }
    j["framePaperDpi"] = sanitizeFramePaperDpi(session.framePaperDpi);
    j["framePaperLandscape"] = session.framePaperLandscape;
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
    session.penCalibration.calibrated = j.value("penCalibrated", false);
    session.penCalibration.soft = j.value("penSoft", 0.05f);
    session.penCalibration.usual = j.value("penUsual", 0.30f);
    session.penCalibration.hard = j.value("penHard", 0.70f);
    session.penCalibration.strength = j.value("penStrength", 1.0f);
    session.penUsageCount = j.value("penUsageCount", 0u);
    session.penCalOptOut = j.value("penCalOptOut", false);
    session.hasWindowRect = j.contains("winW") && j.contains("winH");
    if (session.hasWindowRect) {
        session.windowX = j.value("winX", 0);
        session.windowY = j.value("winY", 0);
        session.windowW = j.value("winW", 1440);
        session.windowH = j.value("winH", 900);
        session.windowMaximized = j.value("winMax", false);
    }
    session.customFrameSizes.clear();
    if (j.contains("customFrameSizes") && j["customFrameSizes"].is_array()) {
        for (const auto& item : j["customFrameSizes"]) {
            if (!item.is_object()) continue;
            FrameSizePreset p;
            p.name = item.value("name", std::string());
            p.width = item.value("w", 0);
            p.height = item.value("h", 0);
            addCustomFrameSize(session.customFrameSizes, std::move(p));
        }
    }
    session.framePaperDpi = sanitizeFramePaperDpi(j.value("framePaperDpi", 300));
    session.framePaperLandscape = j.value("framePaperLandscape", false);
    session.penCalibration = sanitizePenCalibration(session.penCalibration);
    return true;
}

bool writePDFFromRGB8(const std::string& path, int32_t w, int32_t h, const std::vector<uint8_t>& rgb8) {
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

bool writeRGBA8ToFile(const std::string& path,
                      int32_t w, int32_t h,
                      const std::vector<uint8_t>& rgba8,
                      const float bgSRGB[3],
                      ExportImageFormat fmt,
                      int quality) {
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

namespace {

// Windowed-sinc (Lanczos-2) kernel. Sharper than Catmull-Rom bicubic when
// magnifying, and -- widened by the minification ratio -- a proper
// anti-aliased area filter when downscaling (the old fixed 2px bicubic
// point sample aliased badly: every output pixel only saw 4x4 source
// pixels no matter how far the viewport was zoomed out). Lanczos-2 rather
// than -3: same edge steepness once output sharpening is applied, but a
// fraction of the sidelobe ringing (Lanczos-3 leaves a visible ghost band
// ~2 source px from hard edges, amplified by the unsharp mask).
inline float lanczos2(float t) {
    if (t == 0.0f) return 1.0f;
    if (t <= -2.0f || t >= 2.0f) return 0.0f;
    const float x = 3.141592653589793f * t;
    const float sincX = std::sin(x) / x;
    const float sincX2 = std::sin(x / 2.0f) / (x / 2.0f);
    return sincX * sincX2;
}

struct AxisKernel {
    int32_t first = 0;
    std::vector<float> weights; // normalized over in-bounds taps (sum = 1)
};

// Kernel for one output position. Centre convention: source pixel i is
// centred at i + 0.5. filterScale = source px per output px on this axis;
// the kernel widens only when minifying (filterScale > 1).
AxisKernel buildAxisKernel(float centre, float filterScale, int32_t srcCount) {
    const float scale = std::max(1.0f, filterScale);
    const float radius = 2.0f * scale;
    const int32_t lo = std::max(0, static_cast<int32_t>(std::floor(centre - 0.5f - radius)));
    const int32_t hi = std::min(srcCount - 1, static_cast<int32_t>(std::ceil(centre - 0.5f + radius)));
    AxisKernel kernel;
    if (hi < lo) return kernel;
    kernel.first = lo;
    kernel.weights.reserve(static_cast<size_t>(hi - lo + 1));
    float sum = 0.0f;
    for (int32_t i = lo; i <= hi; ++i) {
        const float w = lanczos2(((static_cast<float>(i) + 0.5f) - centre) / scale);
        kernel.weights.push_back(w);
        sum += w;
    }
    if (sum != 0.0f) {
        const float inv = 1.0f / sum;
        for (float& w : kernel.weights) w *= inv;
    }
    return kernel;
}

// Separable Lanczos-2 resample of straight linear RGBA into premultiplied
// linear RGBA. Filtering premultiplied avoids transparent-pixel colour
// bleed; taps outside the source are dropped and the kernel renormalized,
// which keeps region/artboard borders hard instead of smearing edge pixels.
std::vector<float> resamplePremultiplied(const std::vector<float>& src, int32_t srcW, int32_t srcH,
                                         int32_t dstW, int32_t dstH,
                                         const std::vector<float>& centreX, const std::vector<float>& centreY,
                                         float scaleX, float scaleY) {
    std::vector<AxisKernel> kx(static_cast<size_t>(dstW)), ky(static_cast<size_t>(dstH));
    for (int32_t x = 0; x < dstW; ++x) kx[static_cast<size_t>(x)] = buildAxisKernel(centreX[static_cast<size_t>(x)], scaleX, srcW);
    for (int32_t y = 0; y < dstH; ++y) ky[static_cast<size_t>(y)] = buildAxisKernel(centreY[static_cast<size_t>(y)], scaleY, srcH);

    std::vector<float> tmp(static_cast<size_t>(dstW) * static_cast<size_t>(srcH) * 4u, 0.0f);
    for (int32_t y = 0; y < srcH; ++y) {
        const float* srcRow = &src[static_cast<size_t>(y) * static_cast<size_t>(srcW) * 4u];
        float* tmpRow = &tmp[static_cast<size_t>(y) * static_cast<size_t>(dstW) * 4u];
        for (int32_t x = 0; x < dstW; ++x) {
            const AxisKernel& k = kx[static_cast<size_t>(x)];
            float pr = 0.0f, pg = 0.0f, pb = 0.0f, pa = 0.0f;
            for (size_t t = 0; t < k.weights.size(); ++t) {
                const size_t idx = static_cast<size_t>(k.first + static_cast<int32_t>(t)) * 4u;
                const float a = std::clamp(srcRow[idx + 3], 0.0f, 1.0f);
                const float w = k.weights[t];
                pr += srcRow[idx + 0] * a * w;
                pg += srcRow[idx + 1] * a * w;
                pb += srcRow[idx + 2] * a * w;
                pa += a * w;
            }
            tmpRow[static_cast<size_t>(x) * 4u + 0] = pr;
            tmpRow[static_cast<size_t>(x) * 4u + 1] = pg;
            tmpRow[static_cast<size_t>(x) * 4u + 2] = pb;
            tmpRow[static_cast<size_t>(x) * 4u + 3] = pa;
        }
    }

    std::vector<float> dst(static_cast<size_t>(dstW) * static_cast<size_t>(dstH) * 4u, 0.0f);
    for (int32_t y = 0; y < dstH; ++y) {
        const AxisKernel& k = ky[static_cast<size_t>(y)];
        float* dstRow = &dst[static_cast<size_t>(y) * static_cast<size_t>(dstW) * 4u];
        for (size_t t = 0; t < k.weights.size(); ++t) {
            const float* tmpRow = &tmp[static_cast<size_t>(k.first + static_cast<int32_t>(t)) * static_cast<size_t>(dstW) * 4u];
            const float w = k.weights[t];
            for (size_t i = 0; i < static_cast<size_t>(dstW) * 4u; ++i) dstRow[i] += tmpRow[i] * w;
        }
    }
    return dst;
}

// Output sharpening (unsharp mask) in premultiplied space. Upscaling a 1:1
// raster can never add detail beyond the source pixels, but the plain
// interpolation rolls edges off over several output pixels; a
// magnification-scaled unsharp restores the edge acutance so 2x/3x/4x
// exports stay crisp instead of mushy. Mild downscales get a light pass;
// strong minification is already anti-aliased clean by the widened kernel.
void sharpenPremultiplied(std::vector<float>& img, int32_t w, int32_t h, float magnification) {
    float amount = 0.0f, sigma = 0.0f;
    if (magnification > 1.15f) {
        amount = 0.85f * (magnification - 1.0f) / magnification;
        sigma = std::clamp(0.55f * magnification, 0.9f, 6.0f);
    } else if (magnification > 0.45f) {
        amount = 0.30f;
        sigma = 1.0f;
    } else {
        return;
    }
    const int32_t radius = std::max(1, static_cast<int32_t>(std::ceil(3.0f * sigma)));
    std::vector<float> kernel(static_cast<size_t>(2 * radius + 1));
    float kSum = 0.0f;
    for (int32_t i = -radius; i <= radius; ++i) {
        const float v = std::exp(-static_cast<float>(i * i) / (2.0f * sigma * sigma));
        kernel[static_cast<size_t>(i + radius)] = v;
        kSum += v;
    }
    for (float& v : kernel) v /= kSum;

    const size_t rowPx = static_cast<size_t>(w) * 4u;
    std::vector<float> blur(img.size(), 0.0f), tmp(img.size(), 0.0f);
    for (int32_t y = 0; y < h; ++y) { // horizontal
        const float* srcRow = &img[static_cast<size_t>(y) * rowPx];
        float* tmpRow = &tmp[static_cast<size_t>(y) * rowPx];
        for (int32_t x = 0; x < w; ++x) {
            float acc[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            for (int32_t t = -radius; t <= radius; ++t) {
                const int32_t sx = std::clamp(x + t, 0, w - 1);
                const float kw = kernel[static_cast<size_t>(t + radius)];
                const float* px = srcRow + static_cast<size_t>(sx) * 4u;
                acc[0] += px[0] * kw; acc[1] += px[1] * kw; acc[2] += px[2] * kw; acc[3] += px[3] * kw;
            }
            float* dstPx = tmpRow + static_cast<size_t>(x) * 4u;
            dstPx[0] = acc[0]; dstPx[1] = acc[1]; dstPx[2] = acc[2]; dstPx[3] = acc[3];
        }
    }
    for (int32_t y = 0; y < h; ++y) { // vertical
        float* blurRow = &blur[static_cast<size_t>(y) * rowPx];
        for (int32_t x = 0; x < w; ++x) {
            float acc[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            for (int32_t t = -radius; t <= radius; ++t) {
                const int32_t sy = std::clamp(y + t, 0, h - 1);
                const float kw = kernel[static_cast<size_t>(t + radius)];
                const float* px = &tmp[static_cast<size_t>(sy) * rowPx + static_cast<size_t>(x) * 4u];
                acc[0] += px[0] * kw; acc[1] += px[1] * kw; acc[2] += px[2] * kw; acc[3] += px[3] * kw;
            }
            float* dstPx = blurRow + static_cast<size_t>(x) * 4u;
            dstPx[0] = acc[0]; dstPx[1] = acc[1]; dstPx[2] = acc[2]; dstPx[3] = acc[3];
        }
    }
    for (size_t i = 0; i < img.size(); ++i) {
        img[i] = std::clamp(img[i] + amount * (img[i] - blur[i]), 0.0f, 1.0f);
    }
}

void unpremultiplyInPlace(std::vector<float>& img) {
    for (size_t i = 0; i + 3 < img.size(); i += 4) {
        const float a = std::clamp(img[i + 3], 0.0f, 1.0f);
        img[i + 3] = a;
        if (a > 1e-5f) {
            img[i + 0] = std::clamp(img[i + 0] / a, 0.0f, 1.0f);
            img[i + 1] = std::clamp(img[i + 1] / a, 0.0f, 1.0f);
            img[i + 2] = std::clamp(img[i + 2] / a, 0.0f, 1.0f);
        } else {
            img[i + 0] = img[i + 1] = img[i + 2] = 0.0f;
        }
    }
}

// --- True-resolution export compositing for image/text layers -----------------
// Painted tiles only exist at 1:1, so they are Lanczos-resampled like before.
// But image layers keep their full-resolution source pixels and text layers
// keep font size/position, so at export scale > 1 those layers can be
// re-rendered at the OUTPUT resolution instead of upscaling their baked 1:1
// tiles (which threw the source detail away). Used only when the document
// has visible image/text layers; pure-painting docs keep the fast path.

struct ScaledExportSources {
    std::vector<std::unique_ptr<Layer>> textLayers; // parallel to doc.layers(), null if not re-rendered
    float textScale = 1.0f;
};

bool prepareScaledExportSources(const Document& doc, float textScale, ScaledExportSources& out) {
    out.textLayers.resize(doc.layers().size());
    out.textScale = std::max(1.0f, textScale);
    bool any = false;
    for (size_t i = 0; i < doc.layers().size(); ++i) {
        const Layer& layer = *doc.layers()[i];
        if (!layer.visible) continue;
        const auto& img = layer.imageData;
        if (img.isImageLayer && img.srcW > 0 && img.srcH > 0 &&
            img.srcRGBA.size() == static_cast<size_t>(img.srcW) * static_cast<size_t>(img.srcH) * 4u &&
            img.width > 0.0f && img.height > 0.0f) {
            any = true;
        }
        if (layer.textData.isTextLayer) {
            any = true;
            if (out.textScale > 1.0f) {
                auto clone = cloneLayerDeep(layer);
                clone->textData.x *= out.textScale;
                clone->textData.y *= out.textScale;
                clone->textData.fontSize *= out.textScale;
                if (rasterizeTextLayer(*clone)) out.textLayers[i] = std::move(clone);
            }
        }
    }
    return any;
}

inline void premultToStraight(float pr, float pg, float pb, float pa,
                              float& r, float& g, float& b, float& a) {
    a = std::clamp(pa, 0.0f, 1.0f);
    if (a > 1e-5f) {
        r = std::clamp(pr / a, 0.0f, 1.0f);
        g = std::clamp(pg / a, 0.0f, 1.0f);
        b = std::clamp(pb / a, 0.0f, 1.0f);
    } else {
        r = g = b = 0.0f;
    }
}

// Lanczos-2 premultiplied sample of a painted layer's tile grid at canvas
// continuous coordinate (fx, fy) (pixel i centre at i + 0.5), with the kernel
// widened by the canvas footprint per output pixel.
void sampleGridPremult(const SparseTileGrid& grid, float fx, float fy, float fsx, float fsy,
                       float& pr, float& pg, float& pb, float& pa) {
    const float scX = std::max(1.0f, fsx), scY = std::max(1.0f, fsy);
    const float radX = 2.0f * scX, radY = 2.0f * scY;
    const int32_t x0 = static_cast<int32_t>(std::floor(fx - 0.5f - radX));
    const int32_t x1 = static_cast<int32_t>(std::ceil(fx - 0.5f + radX));
    const int32_t y0 = static_cast<int32_t>(std::floor(fy - 0.5f - radY));
    const int32_t y1 = static_cast<int32_t>(std::ceil(fy - 0.5f + radY));
    pr = pg = pb = pa = 0.0f;
    float wSum = 0.0f;
    for (int32_t sy = y0; sy <= y1; ++sy) {
        const float wy = lanczos2(((static_cast<float>(sy) + 0.5f) - fy) / scY);
        if (wy == 0.0f) continue;
        for (int32_t sx = x0; sx <= x1; ++sx) {
            const float w = wy * lanczos2(((static_cast<float>(sx) + 0.5f) - fx) / scX);
            if (w == 0.0f) continue;
            float r, g, b, a;
            grid.getPixel(sx, sy).toLinear(r, g, b, a);
            // Weight counts even for transparent taps (their premultiplied
            // terms vanish): normalizing only over opaque taps would dilate
            // semi-transparent edges. The grid is infinite, so wSum is the
            // full kernel sum.
            wSum += w;
            pr += r * a * w;
            pg += g * a * w;
            pb += b * a * w;
            pa += a * w;
        }
    }
    if (wSum != 0.0f) {
        const float inv = 1.0f / wSum;
        pr *= inv; pg *= inv; pb *= inv; pa *= inv;
    }
}

// Bilinear premultiplied sample of a tile grid at continuous (gx, gy) in grid
// pixel coordinates (used for the re-rendered-at-scale text grids).
void sampleGridBilinearPremult(const SparseTileGrid& grid, float gx, float gy,
                               float& pr, float& pg, float& pb, float& pa) {
    const float fx = gx - 0.5f, fy = gy - 0.5f;
    const int32_t x0 = static_cast<int32_t>(std::floor(fx));
    const int32_t y0 = static_cast<int32_t>(std::floor(fy));
    const float tx = fx - static_cast<float>(x0);
    const float ty = fy - static_cast<float>(y0);
    pr = pg = pb = pa = 0.0f;
    const int32_t xs[2] = {x0, x0 + 1};
    const int32_t ys[2] = {y0, y0 + 1};
    const float wx[2] = {1.0f - tx, tx};
    const float wy[2] = {1.0f - ty, ty};
    for (int j = 0; j < 2; ++j) {
        for (int i = 0; i < 2; ++i) {
            const float w = wx[i] * wy[j];
            if (w == 0.0f) continue;
            float r, g, b, a;
            grid.getPixel(xs[i], ys[j]).toLinear(r, g, b, a);
            pr += r * a * w;
            pg += g * a * w;
            pb += b * a * w;
            pa += a * w;
        }
    }
}

// Lanczos-2 premultiplied sample of an image layer's ORIGINAL source pixels
// at canvas continuous coordinate (fx, fy). The box mapping matches
// rasterizeImageLayer (floor(x), round(width)) so the export lands exactly
// where the canvas shows the image, but sampled from full-res source.
void sampleImageLayerPremult(const ImageLayerData& img, float fx, float fy, float fsx, float fsy,
                             float& pr, float& pg, float& pb, float& pa) {
    pr = pg = pb = pa = 0.0f;
    const float boxX = std::floor(img.x), boxY = std::floor(img.y);
    const float boxW = std::max(1.0f, std::round(img.width));
    const float boxH = std::max(1.0f, std::round(img.height));
    const float sx = (fx - boxX) * static_cast<float>(img.srcW) / boxW;
    const float sy = (fy - boxY) * static_cast<float>(img.srcH) / boxH;
    const float fsSrcX = std::abs(fsx) * static_cast<float>(img.srcW) / boxW;
    const float fsSrcY = std::abs(fsy) * static_cast<float>(img.srcH) / boxH;
    const float scX = std::max(1.0f, fsSrcX), scY = std::max(1.0f, fsSrcY);
    const float radX = 2.0f * scX, radY = 2.0f * scY;
    const int32_t x0 = std::max(0, static_cast<int32_t>(std::floor(sx - 0.5f - radX)));
    const int32_t x1 = std::min(img.srcW - 1, static_cast<int32_t>(std::ceil(sx - 0.5f + radX)));
    const int32_t y0 = std::max(0, static_cast<int32_t>(std::floor(sy - 0.5f - radY)));
    const int32_t y1 = std::min(img.srcH - 1, static_cast<int32_t>(std::ceil(sy - 0.5f + radY)));
    if (x1 < x0 || y1 < y0) return;
    float wSum = 0.0f;
    for (int32_t yy = y0; yy <= y1; ++yy) {
        const float wy = lanczos2(((static_cast<float>(yy) + 0.5f) - sy) / scY);
        if (wy == 0.0f) continue;
        const uint8_t* srcRow = &img.srcRGBA[static_cast<size_t>(yy) * static_cast<size_t>(img.srcW) * 4u];
        for (int32_t xx = x0; xx <= x1; ++xx) {
            const float w = wy * lanczos2(((static_cast<float>(xx) + 0.5f) - sx) / scX);
            if (w == 0.0f) continue;
            const size_t idx = static_cast<size_t>(xx) * 4u;
            const float a = static_cast<float>(srcRow[idx + 3]) / 255.0f;
            // In-bounds taps count toward normalization even when transparent
            // (hard box edge preserved by the in-bounds tap range itself);
            // their premultiplied terms are zero.
            wSum += w;
            pr += srgbToLinear(static_cast<float>(srcRow[idx + 0]) / 255.0f) * a * w;
            pg += srgbToLinear(static_cast<float>(srcRow[idx + 1]) / 255.0f) * a * w;
            pb += srgbToLinear(static_cast<float>(srcRow[idx + 2]) / 255.0f) * a * w;
            pa += a * w;
        }
    }
    if (wSum != 0.0f) {
        const float inv = 1.0f / wSum;
        pr *= inv; pg *= inv; pb *= inv; pa *= inv;
    }
}

// Composite all layers at one canvas point (straight linear accumulator).
void compositeExportPixel(const Document& doc, const ScaledExportSources& scaled,
                          float fx, float fy, float fsx, float fsy,
                          float& r, float& g, float& b, float& a) {
    r = g = b = a = 0.0f;
    for (size_t i = 0; i < doc.layers().size(); ++i) {
        const Layer& layer = *doc.layers()[i];
        if (!layer.visible || layer.opacity <= 0.0001f) continue;
        float pr, pg, pb, pa;
        if (layer.imageData.isImageLayer && layer.imageData.srcW > 0 && layer.imageData.width > 0.0f &&
            layer.imageData.srcRGBA.size() ==
                static_cast<size_t>(layer.imageData.srcW) * static_cast<size_t>(layer.imageData.srcH) * 4u) {
            sampleImageLayerPremult(layer.imageData, fx, fy, fsx, fsy, pr, pg, pb, pa);
        } else if (scaled.textLayers[i]) {
            sampleGridBilinearPremult(scaled.textLayers[i]->grid, fx * scaled.textScale,
                                      fy * scaled.textScale, pr, pg, pb, pa);
        } else {
            sampleGridPremult(layer.grid, fx, fy, fsx, fsy, pr, pg, pb, pa);
        }
        float sr, sg, sb, sa;
        premultToStraight(pr, pg, pb, pa, sr, sg, sb, sa);
        compositePixelLinear(r, g, b, a, sr, sg, sb, sa, layer.opacity, layer.blendMode);
    }
}

} // namespace

bool exportRegionImage(const Document& doc,
                       int32_t x, int32_t y, int32_t w, int32_t h,
                       const std::string& path,
                       ExportImageFormat fmt,
                       int quality,
                       const float bgSRGB[3],
                       int scale) {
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
                         const float bgSRGB[3], int scale) {
    if (artboardIdx >= doc.artboards().size()) return false;
    const auto& ab = doc.artboards()[artboardIdx];
    return exportRegionImage(doc, ab.x, ab.y, ab.width, ab.height, path, fmt, quality, bgSRGB, scale);
}

bool exportFullCanvasImage(const Document& doc, const std::string& path,
                           ExportImageFormat fmt, int quality,
                           const float bgSRGB[3], int scale) {
    int32_t minX = 0, minY = 0, maxX = 0, maxY = 0;
    if (!doc.computeDocumentBounds(minX, minY, maxX, maxY)) return false;
    return exportRegionImage(doc, minX, minY, maxX - minX, maxY - minY, path, fmt, quality, bgSRGB, scale);
}

bool exportViewportImage(const Document& doc, const Camera& cam,
                         int32_t vpW, int32_t vpH, const float bgSRGB[3],
                         const std::string& path, ExportImageFormat fmt,
                         int quality, int scale) {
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

void rasterizeImageLayer(Layer& layer, bool fastPreview, bool forceNearest) {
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
                                  int32_t originX, int32_t originY, const std::string& layerName) {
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
    return importImageFromMemoryAsLayer(doc, rgba.data(), w, h, originX, originY,
                                        "Image: " + fs::path(path).filename().string());
}

} // namespace canvas
