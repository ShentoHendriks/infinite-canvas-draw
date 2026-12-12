#pragma once
#include "half_float.hpp"
#include "tile_coord.hpp"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <list>
#include <memory>
#include <unordered_map>
#include <vector>

namespace canvas {

struct Tile {
    std::vector<RGBA16F> pixels;
    uint64_t version = 1;
    bool dirtyGPU = true;

    Tile() : pixels(static_cast<size_t>(kTilePixelCount), RGBA16F{}) {}

    Tile clone() const {
        Tile t;
        t.pixels = pixels;
        t.version = version;
        t.dirtyGPU = true;
        return t;
    }

    bool isEmpty() const noexcept {
        for (const auto& p : pixels) {
            if (p.a != 0) return false;
        }
        return true;
    }
};

// Sparse infinite 256x256 RGBA16F tile grid with LRU residency cap + lossless cold backing store
class SparseTileGrid {
public:
    // Default unbounded residency: coldBacking_ holds the same uncompressed RGBA16F
    // tile vector in RAM, so evicting at 2048 saved zero memory while hiding tiles
    // beyond 2048 from GPU rendering and corrupting GPU-stamped strokes.
    explicit SparseTileGrid(size_t maxResidentTiles = std::numeric_limits<size_t>::max())
        : maxResident_(std::max<size_t>(1, maxResidentTiles)) {}

    size_t maxResidentTiles() const noexcept { return maxResident_; }
    void setMaxResidentTiles(size_t cap) {
        maxResident_ = std::max<size_t>(1, cap);
        evictIfNeeded();
    }

    size_t tileCount() const noexcept { return tiles_.size() + coldBacking_.size(); }
    size_t residentCount() const noexcept { return lruOrder_.size(); }
    size_t coldCount() const noexcept { return coldBacking_.size(); }
    size_t evictedCount() const noexcept { return evictedCount_; }

    const Tile* getTile(const TileKey& key) const {
        auto it = tiles_.find(key);
        return (it != tiles_.end()) ? it->second.get() : nullptr;
    }

    // Const lookup that also checks cold backing store (for lossless read/export/save)
    bool hasAnyTile(const TileKey& key) const {
        return tiles_.find(key) != tiles_.end() || coldBacking_.find(key) != coldBacking_.end();
    }

    const std::vector<RGBA16F>* getTilePixelsAny(const TileKey& key) const {
        auto it = tiles_.find(key);
        if (it != tiles_.end() && it->second) return &it->second->pixels;
        auto cit = coldBacking_.find(key);
        if (cit != coldBacking_.end()) return &cit->second;
        return nullptr;
    }

    std::unique_ptr<Tile> cloneTileAny(const TileKey& key) const {
        const auto* px = getTilePixelsAny(key);
        if (!px) return nullptr;
        auto t = std::make_unique<Tile>();
        t->pixels = *px;
        t->dirtyGPU = true;
        return t;
    }

    Tile* getTileMutable(const TileKey& key) {
        auto it = tiles_.find(key);
        if (it != tiles_.end()) {
            touchLRU(key);
            return it->second.get();
        }
        auto cit = coldBacking_.find(key);
        if (cit != coldBacking_.end()) {
            return &rehydrateColdTile(key);
        }
        return nullptr;
    }

    Tile& getOrCreateTile(const TileKey& key) {
        auto it = tiles_.find(key);
        if (it != tiles_.end()) {
            touchLRU(key);
            return *it->second;
        }
        if (coldBacking_.find(key) != coldBacking_.end()) {
            return rehydrateColdTile(key);
        }
        auto tile = std::make_unique<Tile>();
        tile->version = ++nextVersion_;
        Tile& ref = *tile;
        tiles_.emplace(key, std::move(tile));
        lruOrder_.push_front(key);
        lruIter_.emplace(key, lruOrder_.begin());
        evictIfNeeded();
        return ref;
    }

    void setTile(const TileKey& key, std::unique_ptr<Tile> tile) {
        if (!tile) {
            removeTile(key);
            return;
        }
        coldBacking_.erase(key);
        tile->dirtyGPU = true;
        tile->version = ++nextVersion_;
        auto it = tiles_.find(key);
        if (it != tiles_.end()) {
            it->second = std::move(tile);
            touchLRU(key);
        } else {
            tiles_.emplace(key, std::move(tile));
            lruOrder_.push_front(key);
            lruIter_.emplace(key, lruOrder_.begin());
            evictIfNeeded();
        }
    }

    void removeTile(const TileKey& key) {
        coldBacking_.erase(key);
        auto it = tiles_.find(key);
        if (it == tiles_.end()) return;
        tiles_.erase(it);
        auto lit = lruIter_.find(key);
        if (lit != lruIter_.end()) {
            lruOrder_.erase(lit->second);
            lruIter_.erase(lit);
        }
    }

    void clear() {
        tiles_.clear();
        coldBacking_.clear();
        lruOrder_.clear();
        lruIter_.clear();
    }

    // Bulk copy a w*h RGBA16F rectangle into the grid (row memcpy per tile).
    void fillRegion(int32_t x, int32_t y, int32_t w, int32_t h,
                    const std::vector<RGBA16F>& pixels) {
        if (w <= 0 || h <= 0 ||
            pixels.size() < static_cast<size_t>(w) * static_cast<size_t>(h)) return;
        auto floorDiv = [](int32_t v, int32_t d) -> int32_t {
            int32_t q = v / d;
            if (v % d != 0 && ((v < 0) != (d < 0))) --q;
            return q;
        };
        const int32_t tx0 = floorDiv(x, kTileSize);
        const int32_t ty0 = floorDiv(y, kTileSize);
        const int32_t tx1 = floorDiv(x + w - 1, kTileSize);
        const int32_t ty1 = floorDiv(y + h - 1, kTileSize);
        for (int32_t ty = ty0; ty <= ty1; ++ty) {
            for (int32_t tx = tx0; tx <= tx1; ++tx) {
                Tile& tile = getOrCreateTile({tx, ty});
                const int32_t tileX0 = tx * kTileSize;
                const int32_t tileY0 = ty * kTileSize;
                const int32_t xStart = std::max(x, tileX0);
                const int32_t xEnd = std::min(x + w, tileX0 + kTileSize);
                const int32_t yStart = std::max(y, tileY0);
                const int32_t yEnd = std::min(y + h, tileY0 + kTileSize);
                for (int32_t py = yStart; py < yEnd; ++py) {
                    const RGBA16F* src = pixels.data() +
                        (static_cast<size_t>(py - y) * static_cast<size_t>(w) + static_cast<size_t>(xStart - x));
                    RGBA16F* dst = &tile.pixels[static_cast<size_t>(py - tileY0) * kTileSize +
                                                 static_cast<size_t>(xStart - tileX0)];
                    std::memcpy(dst, src, static_cast<size_t>(xEnd - xStart) * sizeof(RGBA16F));
                }
            }
        }
    }

    // Fast whole-grid translation using row segment copies into a destination grid.
    void translateInto(SparseTileGrid& dst, int32_t dx, int32_t dy) const {
        if (dx == 0 && dy == 0) return;
        auto floorDiv = [](int32_t v, int32_t d) -> int32_t {
            int32_t q = v / d;
            if (v % d != 0 && ((v < 0) != (d < 0))) --q;
            return q;
        };
        forEachAllTiles([&](const TileKey& tk, const std::vector<RGBA16F>& pixels) {
            for (int32_t ly = 0; ly < kTileSize; ++ly) {
                const int32_t worldY = tk.ty * kTileSize + ly + dy;
                const int32_t ty = floorDiv(worldY, kTileSize);
                const int32_t destLy = worldY - ty * kTileSize;
                int32_t lx = 0;
                while (lx < kTileSize) {
                    const int32_t worldX = tk.tx * kTileSize + lx + dx;
                    const int32_t tx = floorDiv(worldX, kTileSize);
                    const int32_t destLx = worldX - tx * kTileSize;
                    const int32_t run = std::min(kTileSize - lx, kTileSize - destLx);
                    Tile& tile = dst.getOrCreateTile({tx, ty});
                    std::memcpy(&tile.pixels[static_cast<size_t>(destLy) * kTileSize + destLx],
                                &pixels[static_cast<size_t>(ly) * kTileSize + lx],
                                static_cast<size_t>(run) * sizeof(RGBA16F));
                    lx += run;
                }
            }
        });
        dst.evictIfNeeded();
    }

    RGBA16F getPixel(int32_t wx, int32_t wy) const {
        TileKey k;
        int32_t lx, ly;
        worldToTileLocal(wx, wy, k, lx, ly);
        size_t idx = static_cast<size_t>(ly * kTileSize + lx);
        auto it = tiles_.find(k);
        if (it != tiles_.end() && it->second) {
            return it->second->pixels[idx];
        }
        auto cit = coldBacking_.find(k);
        if (cit != coldBacking_.end()) {
            return cit->second[idx];
        }
        return RGBA16F{};
    }

    void setPixel(int32_t wx, int32_t wy, const RGBA16F& px) {
        TileKey k;
        int32_t lx, ly;
        worldToTileLocal(wx, wy, k, lx, ly);
        Tile& t = getOrCreateTile(k);
        t.pixels[static_cast<size_t>(ly * kTileSize + lx)] = px;
        t.dirtyGPU = true;
        t.version = ++nextVersion_;
    }

    // Iterate all non-empty tiles (both hot resident and cold backing)
    template <typename Fn>
    void forEachAllTiles(Fn&& fn) const {
        for (const auto& [k, t] : tiles_) {
            if (t) fn(k, t->pixels);
        }
        for (const auto& [k, px] : coldBacking_) {
            fn(k, px);
        }
    }

    bool computeBounds(int32_t& minX, int32_t& minY, int32_t& maxX, int32_t& maxY) const {
        if (tiles_.empty() && coldBacking_.empty()) return false;
        bool first = true;
        auto includeKey = [&](const TileKey& k, const std::vector<RGBA16F>& pixels) {
            bool empty = true;
            for (const auto& p : pixels) {
                if (p.a != 0) { empty = false; break; }
            }
            if (empty) return;
            int32_t x0 = k.tx * kTileSize;
            int32_t y0 = k.ty * kTileSize;
            int32_t x1 = x0 + kTileSize;
            int32_t y1 = y0 + kTileSize;
            if (first) {
                minX = x0; minY = y0; maxX = x1; maxY = y1;
                first = false;
            } else {
                minX = std::min(minX, x0);
                minY = std::min(minY, y0);
                maxX = std::max(maxX, x1);
                maxY = std::max(maxY, y1);
            }
        };
        forEachAllTiles(includeKey);
        return !first;
    }

    const std::unordered_map<TileKey, std::unique_ptr<Tile>, TileKeyHash>& tiles() const noexcept {
        return tiles_;
    }

    std::unordered_map<TileKey, std::unique_ptr<Tile>, TileKeyHash>& tilesMutable() noexcept {
        return tiles_;
    }

    uint64_t nextVersion() noexcept { return ++nextVersion_; }

private:
    Tile& rehydrateColdTile(const TileKey& key) {
        auto cit = coldBacking_.find(key);
        auto tile = std::make_unique<Tile>();
        tile->pixels = std::move(cit->second);
        tile->version = ++nextVersion_;
        tile->dirtyGPU = true;
        coldBacking_.erase(cit);
        Tile& ref = *tile;
        tiles_.emplace(key, std::move(tile));
        lruOrder_.push_front(key);
        lruIter_.emplace(key, lruOrder_.begin());
        evictIfNeeded();
        return ref;
    }

    void touchLRU(const TileKey& key) {
        auto it = lruIter_.find(key);
        if (it != lruIter_.end()) {
            lruOrder_.splice(lruOrder_.begin(), lruOrder_, it->second);
        }
    }

    void evictIfNeeded() {
        while (lruOrder_.size() > maxResident_) {
            TileKey victim = lruOrder_.back();
            lruOrder_.pop_back();
            lruIter_.erase(victim);
            auto it = tiles_.find(victim);
            if (it != tiles_.end()) {
                if (it->second && !it->second->isEmpty()) {
                    // Spill non-empty tile to cold backing store (lossless LRU eviction)
                    coldBacking_[victim] = std::move(it->second->pixels);
                }
                tiles_.erase(it);
                evictedCount_++;
            }
        }
    }

    size_t maxResident_;
    size_t evictedCount_ = 0;
    uint64_t nextVersion_ = 1;
    std::unordered_map<TileKey, std::unique_ptr<Tile>, TileKeyHash> tiles_;
    std::unordered_map<TileKey, std::vector<RGBA16F>, TileKeyHash> coldBacking_;
    std::list<TileKey> lruOrder_;
    std::unordered_map<TileKey, std::list<TileKey>::iterator, TileKeyHash> lruIter_;
};

} // namespace canvas
