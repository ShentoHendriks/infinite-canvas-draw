#pragma once
// Internal shared declarations for the project_io translation units.
// Not a public header: only src/io/*.cpp may include this.
#include "core/document.hpp"
#include <cstdint>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace canvas {

inline constexpr char kMagic[4] = {'I', 'C', 'D', 'R'};
inline constexpr uint32_t kFormatVersionV1 = 1;
inline constexpr uint32_t kFormatVersionV2 = 2;
inline constexpr uint32_t kFormatVersionV3 = 3;
inline constexpr uint32_t kFormatVersionV4 = 4;
inline constexpr uint32_t kFormatVersionV5 = 5;
inline constexpr uint32_t kFormatVersionV6 = 6;   // v6: WebP image-layer sources + raster blobs
inline constexpr uint32_t kFormatVersionV7 = 7;   // v7: fast zstd image sources, no duplicated raster blobs
inline constexpr uint32_t kFormatVersionV8 = 8;   // v8: raster WebP sources keep straight (non-premultiplied) alpha
inline constexpr uint32_t kFormatVersionV9 = 9;   // v9: zstd raster sources (fast, straight alpha)
inline constexpr uint32_t kFormatVersionV10 = 10; // v10: camera zoom is a true physical scale (100% = 1:1); pre-v10 zooms used a 0.55 base and are migrated on load
inline constexpr uint32_t kFormatVersion = 11;    // v11: sparse non-empty tiles in parallel zstd chunks (fast save/load, unbounded canvas extent)

struct PackedBrushKey {
    float fvals[13];
    uint8_t flags;
    uint8_t tip;
    bool operator==(const PackedBrushKey& o) const noexcept {
        return flags == o.flags && tip == o.tip && std::memcmp(fvals, o.fvals, sizeof(fvals)) == 0;
    }
};

struct LegacyVectorStroke {
    BrushSettings brush;
    bool alphaLock = false;
    std::vector<StrokeSample> samples;
};

struct AxisKernel {
    int32_t first = 0;
    std::vector<float> weights; // normalized over in-bounds taps (sum = 1)
};

struct ScaledExportSources {
    std::vector<std::unique_ptr<Layer>> textLayers; // parallel to doc.layers(), null if not re-rendered
    float textScale = 1.0f;
};

float lanczos2(float t);
void writeU32(std::ofstream& out, uint32_t v);
void writeI32(std::ofstream& out, int32_t v);
void writeU64(std::ofstream& out, uint64_t v);
bool readU32(std::ifstream& in, uint32_t& v);
bool readI32(std::ifstream& in, int32_t& v);
bool readU64(std::ifstream& in, uint64_t& v);
std::vector<uint8_t> zstdCompress(const void* src, size_t srcSize, int level = 3);
std::vector<uint8_t> zstdDecompress(const void* src, size_t srcSize, size_t expectedSize);
void writeVarU32(std::vector<uint8_t>& buf, uint32_t v);
void writeVarS64(std::vector<uint8_t>& buf, int64_t v);
bool readVarU32(const uint8_t* data, size_t size, size_t& off, uint32_t& out);
bool readVarS64(const uint8_t* data, size_t size, size_t& off, int64_t& out);
PackedBrushKey packBrush(const BrushSettings& bs, bool alphaLock) noexcept;
void unpackBrush(const PackedBrushKey& k, BrushSettings& bs, bool& alphaLock) noexcept;
bool isTileAllZero(const std::vector<RGBA16F>& pixels) noexcept;
bool loadV11SparseTiles(std::ifstream& in, const std::unordered_map<uint64_t, Layer*>& idMap);
bool loadDenseRasterBlobV9V10(std::ifstream& in, uint32_t compSz, int32_t minX, int32_t minY,
                              uint32_t w, uint32_t h, Layer* layer);
bool loadDenseRasterBlobLegacyWebP(std::ifstream& in, uint32_t compSz, int32_t minX, int32_t minY,
                                   uint32_t w, uint32_t h, bool straightSource, Layer* layer);
bool deserializeVectorStrokesV5(const uint8_t* data, size_t size, std::vector<LegacyVectorStroke>& out);
bool deserializeVectorStrokes(const uint8_t* data, size_t size, std::vector<LegacyVectorStroke>& out);
void replayLegacyVectorStrokes(Layer& layer, const std::vector<LegacyVectorStroke>& strokes, const ClipRect& clip);
bool writePNG16(const std::string& path, int32_t w, int32_t h, const std::vector<float>& linearRGBA);
std::vector<float> resamplePremultiplied(const std::vector<float>& src, int32_t srcW, int32_t srcH,
                                         int32_t dstW, int32_t dstH,
                                         const std::vector<float>& centreX, const std::vector<float>& centreY,
                                         float scaleX, float scaleY);
void sharpenPremultiplied(std::vector<float>& img, int32_t w, int32_t h, float magnification);
void unpremultiplyInPlace(std::vector<float>& img);
bool prepareScaledExportSources(const Document& doc, float textScale, ScaledExportSources& out);
void compositeExportPixel(const Document& doc, const ScaledExportSources& scaled,
                          float fx, float fy, float fsx, float fsy,
                          float& r, float& g, float& b, float& a);

} // namespace canvas
