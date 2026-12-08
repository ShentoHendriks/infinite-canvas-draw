#pragma once
#include <cstdint>
#include <functional>

namespace canvas {

constexpr int32_t kTileSize = 256;
constexpr int32_t kTilePixelCount = kTileSize * kTileSize;

struct TileKey {
    int32_t tx = 0;
    int32_t ty = 0;

    bool operator==(const TileKey& o) const noexcept {
        return tx == o.tx && ty == o.ty;
    }
};

struct TileKeyHash {
    size_t operator()(const TileKey& k) const noexcept {
        uint64_t u = (static_cast<uint64_t>(static_cast<uint32_t>(k.tx)) << 32) |
                     static_cast<uint64_t>(static_cast<uint32_t>(k.ty));
        // SplitMix64 finalizer
        u ^= u >> 30;
        u *= 0xbf58476d1ce4e5b9ULL;
        u ^= u >> 27;
        u *= 0x94d049bb133111ebULL;
        u ^= u >> 31;
        return static_cast<size_t>(u);
    }
};

// Floor division that maps negative coordinates cleanly:
// x = -1 -> tx = -1, lx = 255; x = -256 -> tx = -1, lx = 0
inline int32_t floorDivTile(int32_t coord) noexcept {
    if (coord >= 0) return coord / kTileSize;
    return -(((-coord) + kTileSize - 1) / kTileSize);
}

inline int32_t floorModTile(int32_t coord) noexcept {
    int32_t m = coord % kTileSize;
    return (m < 0) ? (m + kTileSize) : m;
}

inline void worldToTileLocal(int32_t wx, int32_t wy, TileKey& key, int32_t& lx, int32_t& ly) noexcept {
    key.tx = floorDivTile(wx);
    key.ty = floorDivTile(wy);
    lx = floorModTile(wx);
    ly = floorModTile(wy);
}

inline void tileLocalToWorld(const TileKey& key, int32_t lx, int32_t ly, int32_t& wx, int32_t& wy) noexcept {
    wx = key.tx * kTileSize + lx;
    wy = key.ty * kTileSize + ly;
}

} // namespace canvas
