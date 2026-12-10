#include "io/project_io_internal.hpp"
#include <zstd.h>
#include <cstring>
#include <fstream>

namespace canvas {

void writeU32(std::ofstream& out, uint32_t v)
{
    out.write(reinterpret_cast<const char*>(&v), sizeof(v));
}

void writeI32(std::ofstream& out, int32_t v)
{
    out.write(reinterpret_cast<const char*>(&v), sizeof(v));
}

void writeU64(std::ofstream& out, uint64_t v)
{
    out.write(reinterpret_cast<const char*>(&v), sizeof(v));
}

bool readU32(std::ifstream& in, uint32_t& v)
{
    return static_cast<bool>(in.read(reinterpret_cast<char*>(&v), sizeof(v)));
}

bool readI32(std::ifstream& in, int32_t& v)
{
    return static_cast<bool>(in.read(reinterpret_cast<char*>(&v), sizeof(v)));
}

bool readU64(std::ifstream& in, uint64_t& v)
{
    return static_cast<bool>(in.read(reinterpret_cast<char*>(&v), sizeof(v)));
}

std::vector<uint8_t> zstdCompress(const void* src, size_t srcSize, int level )
{
    size_t bound = ZSTD_compressBound(srcSize);
    std::vector<uint8_t> out(bound);
    size_t written = ZSTD_compress(out.data(), bound, src, srcSize, level);
    if (ZSTD_isError(written)) return {};
    out.resize(written);
    return out;
}

std::vector<uint8_t> zstdDecompress(const void* src, size_t srcSize, size_t expectedSize)
{
    std::vector<uint8_t> out(expectedSize);
    size_t res = ZSTD_decompress(out.data(), expectedSize, src, srcSize);
    if (ZSTD_isError(res) || res != expectedSize) return {};
    return out;
}

void writeVarU32(std::vector<uint8_t>& buf, uint32_t v)
{
    while (v >= 0x80u) {
        buf.push_back(static_cast<uint8_t>((v & 0x7Fu) | 0x80u));
        v >>= 7;
    }
    buf.push_back(static_cast<uint8_t>(v));
}

void writeVarS64(std::vector<uint8_t>& buf, int64_t v)
{
    uint64_t uv = (static_cast<uint64_t>(v) << 1) ^ static_cast<uint64_t>(v >> 63);
    while (uv >= 0x80ULL) {
        buf.push_back(static_cast<uint8_t>((uv & 0x7FULL) | 0x80ULL));
        uv >>= 7;
    }
    buf.push_back(static_cast<uint8_t>(uv));
}

bool readVarU32(const uint8_t* data, size_t size, size_t& off, uint32_t& out)
{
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

bool readVarS64(const uint8_t* data, size_t size, size_t& off, int64_t& out)
{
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

PackedBrushKey packBrush(const BrushSettings& bs, bool alphaLock) noexcept
{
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

void unpackBrush(const PackedBrushKey& k, BrushSettings& bs, bool& alphaLock) noexcept
{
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

bool isTileAllZero(const std::vector<RGBA16F>& pixels) noexcept
{
    const uint64_t* words = reinterpret_cast<const uint64_t*>(pixels.data());
    for (size_t i = 0; i < pixels.size(); ++i) {
        if (words[i] != 0) return false;
    }
    return true;
}

} // namespace canvas
