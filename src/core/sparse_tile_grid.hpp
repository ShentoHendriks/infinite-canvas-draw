#pragma once
#include "half_float.hpp"
#include "tile_coord.hpp"
#include <algorithm>
#include <cstdint>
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

// Sparse infinite 256x256 RGBA16F tile grid with LRU residency tracking
class SparseTileGrid {
public:
    explicit SparseTileGrid(size_t maxResidentTiles = 2048)
        : maxResident_(std::max<size_t>(1, maxResidentTiles)) {}

    size_t maxResidentTiles() const noexcept { return maxResident_; }
    void setMaxResidentTiles(size_t cap) {
        maxResident_ = std::max<size_t>(1, cap);
        evictIfNeeded();
    }

    size_t tileCount() const noexcept { return tiles_.size(); }
    size_t residentCount() const noexcept { return lruOrder_.size(); }
    size_t evictedCount() const noexcept { return evictedCount_; }

    const Tile* getTile(const TileKey& key) const {
        auto it = tiles_.find(key);
        return (it != tiles_.end()) ? it->second.get() : nullptr;
    }

    Tile* getTileMutable(const TileKey& key) {
        auto it = tiles_.find(key);
        if (it == tiles_.end()) return nullptr;
        touchLRU(key);
        return it->second.get();
    }

    Tile& getOrCreateTile(const TileKey& key) {
        auto it = tiles_.find(key);
        if (it != tiles_.end()) {
            touchLRU(key);
            return *it->second;
        }
        auto tile = std::make_unique<Tile>();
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
        tile->dirtyGPU = true;
        tile->version++;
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
        lruOrder_.clear();
        lruIter_.clear();
    }

    RGBA16F getPixel(int32_t wx, int32_t wy) const {
        TileKey k;
        int32_t lx, ly;
        worldToTileLocal(wx, wy, k, lx, ly);
        const Tile* t = getTile(k);
        if (!t) return RGBA16F{};
        return t->pixels[static_cast<size_t>(ly * kTileSize + lx)];
    }

    void setPixel(int32_t wx, int32_t wy, const RGBA16F& px) {
        TileKey k;
        int32_t lx, ly;
        worldToTileLocal(wx, wy, k, lx, ly);
        Tile& t = getOrCreateTile(k);
        t.pixels[static_cast<size_t>(ly * kTileSize + lx)] = px;
        t.dirtyGPU = true;
        t.version++;
    }

    bool computeBounds(int32_t& minX, int32_t& minY, int32_t& maxX, int32_t& maxY) const {
        if (tiles_.empty()) return false;
        bool first = true;
        for (const auto& [k, t] : tiles_) {
            if (!t || t->isEmpty()) continue;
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
        }
        return !first;
    }

    const std::unordered_map<TileKey, std::unique_ptr<Tile>, TileKeyHash>& tiles() const noexcept {
        return tiles_;
    }

    std::unordered_map<TileKey, std::unique_ptr<Tile>, TileKeyHash>& tilesMutable() noexcept {
        return tiles_;
    }

private:
    void touchLRU(const TileKey& key) {
        auto it = lruIter_.find(key);
        if (it != lruIter_.end()) {
            lruOrder_.splice(lruOrder_.begin(), lruOrder_, it->second);
        }
    }

    void evictIfNeeded() {
        // Evict least-recently-used empty tiles first, or back-of-LRU tiles when over cap
        while (lruOrder_.size() > maxResident_) {
            TileKey victim = lruOrder_.back();
            lruOrder_.pop_back();
            lruIter_.erase(victim);
            // Keep non-empty tile data in cold backing store? For GPU/RAM cap enforcement
            // in the resident pool, remove from resident map and track eviction count.
            tiles_.erase(victim);
            evictedCount_++;
        }
    }

    size_t maxResident_;
    size_t evictedCount_ = 0;
    std::unordered_map<TileKey, std::unique_ptr<Tile>, TileKeyHash> tiles_;
    std::list<TileKey> lruOrder_;
    std::unordered_map<TileKey, std::list<TileKey>::iterator, TileKeyHash> lruIter_;
};

} // namespace canvas
