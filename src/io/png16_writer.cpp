#include "io/project_io_internal.hpp"
#include <fstream>

namespace canvas {

static uint32_t crc32Update(uint32_t crc, const uint8_t* data, size_t len)
{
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

static void pushBE32(std::vector<uint8_t>& buf, uint32_t v)
{
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    buf.push_back(static_cast<uint8_t>(v & 0xFF));
}

static void writePNGChunk(std::vector<uint8_t>& out, const char type[4], const std::vector<uint8_t>& payload)
{
    pushBE32(out, static_cast<uint32_t>(payload.size()));
    size_t typePos = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), payload.begin(), payload.end());
    uint32_t crc = crc32Update(0, out.data() + typePos, 4 + payload.size());
    pushBE32(out, crc);
}

bool writePNG16(const std::string& path, int32_t w, int32_t h, const std::vector<float>& linearRGBA)
{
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

} // namespace canvas
