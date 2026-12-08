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
constexpr uint32_t kFormatVersion = 1;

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
    auto compressedManifest = zstdCompress(manifestStr.data(), manifestStr.size(), 3);
    if (compressedManifest.empty()) return false;

    std::ofstream out(path, std::ios::binary);
    if (!out) return false;

    out.write(kMagic, 4);
    writeU32(out, kFormatVersion);
    writeU32(out, static_cast<uint32_t>(manifestStr.size()));
    writeU32(out, static_cast<uint32_t>(compressedManifest.size()));
    out.write(reinterpret_cast<const char*>(compressedManifest.data()),
              static_cast<std::streamsize>(compressedManifest.size()));

    writeU32(out, totalTiles);
    for (const auto& l : doc.layers()) {
        bool writeOk = true;
        l->grid.forEachAllTiles([&](const TileKey& tk, const std::vector<RGBA16F>& pixels) {
            if (!writeOk) return;
            size_t rawBytes = pixels.size() * sizeof(RGBA16F);
            auto comp = zstdCompress(pixels.data(), rawBytes, 3);
            if (comp.empty()) { writeOk = false; return; }
            writeU64(out, l->id);
            writeI32(out, tk.tx);
            writeI32(out, tk.ty);
            writeU32(out, static_cast<uint32_t>(comp.size()));
            out.write(reinterpret_cast<const char*>(comp.data()), static_cast<std::streamsize>(comp.size()));
        });
        if (!writeOk) return false;
    }
    return static_cast<bool>(out);
}

bool loadProjectICDraw(Document& doc, Camera& cam, const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;

    char magic[4]{};
    if (!in.read(magic, 4) || std::memcmp(magic, kMagic, 4) != 0) return false;
    uint32_t version = 0, rawManifestSz = 0, compManifestSz = 0;
    if (!readU32(in, version) || version != kFormatVersion) return false;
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

    uint32_t totalTiles = 0;
    if (!readU32(in, totalTiles) || totalTiles > kMaxTotalTiles) return false;
    const size_t expectedTileBytes = static_cast<size_t>(kTilePixelCount) * sizeof(RGBA16F);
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
        // Composite over dark obsidian studio backdrop for opaque JPEG
        std::vector<uint8_t> rgb8(static_cast<size_t>(w) * static_cast<size_t>(h) * 3u);
        for (size_t i = 0; i < static_cast<size_t>(w) * static_cast<size_t>(h); ++i) {
            float a = static_cast<float>(rgba8[i * 4 + 3]) / 255.0f;
            rgb8[i * 3 + 0] = static_cast<uint8_t>(std::round(rgba8[i * 4 + 0] * a + 17.0f * (1.0f - a)));
            rgb8[i * 3 + 1] = static_cast<uint8_t>(std::round(rgba8[i * 4 + 1] * a + 19.0f * (1.0f - a)));
            rgb8[i * 3 + 2] = static_cast<uint8_t>(std::round(rgba8[i * 4 + 2] * a + 23.0f * (1.0f - a)));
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
