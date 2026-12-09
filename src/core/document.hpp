#pragma once
#include "brush_engine.hpp"
#include "half_float.hpp"
#include "sparse_tile_grid.hpp"
#include <algorithm>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace canvas {

enum class BlendMode : int {
    Normal = 0,
    Multiply = 1,
    Screen = 2,
    Overlay = 3,
    Add = 4
};

inline const char* blendModeName(BlendMode m) noexcept {
    switch (m) {
        case BlendMode::Normal:   return "Normal";
        case BlendMode::Multiply: return "Multiply";
        case BlendMode::Screen:   return "Screen";
        case BlendMode::Overlay:  return "Overlay";
        case BlendMode::Add:      return "Add";
    }
    return "Normal";
}

inline float blendChannel(float base, float src, BlendMode mode) noexcept {
    switch (mode) {
        case BlendMode::Normal:
            return src;
        case BlendMode::Multiply:
            return base * src;
        case BlendMode::Screen:
            return 1.0f - (1.0f - std::clamp(base, 0.0f, 1.0f)) * (1.0f - std::clamp(src, 0.0f, 1.0f));
        case BlendMode::Overlay: {
            float b = std::clamp(base, 0.0f, 1.0f);
            float s = std::clamp(src, 0.0f, 1.0f);
            return (b < 0.5f) ? (2.0f * b * s) : (1.0f - 2.0f * (1.0f - b) * (1.0f - s));
        }
        case BlendMode::Add:
            return base + src;
    }
    return src;
}

// Composite straight linear src (with layerOpacity & blendMode) over straight linear dst
inline void compositePixelLinear(float& dr, float& dg, float& db, float& da,
                                 float sr, float sg, float sb, float sa,
                                 float layerOpacity, BlendMode mode) noexcept {
    float effSa = std::clamp(sa * layerOpacity, 0.0f, 1.0f);
    if (effSa <= 0.0001f) return;

    if (mode == BlendMode::Add) {
        // Additive glow in linear space
        float outA = std::clamp(effSa + da * (1.0f - effSa), 0.0f, 1.0f);
        if (outA > 0.0001f) {
            dr = (dr * da + sr * effSa) / outA;
            dg = (dg * da + sg * effSa) / outA;
            db = (db * da + sb * effSa) / outA;
            da = outA;
        }
        return;
    }

    float br = (da > 0.0001f) ? blendChannel(dr, sr, mode) : sr;
    float bg = (da > 0.0001f) ? blendChannel(dg, sg, mode) : sg;
    float bb = (da > 0.0001f) ? blendChannel(db, sb, mode) : sb;

    // Porter-Duff SrcOver with blended RGB where both src & dst overlap
    float outA = effSa + da * (1.0f - effSa);
    if (outA > 0.0001f) {
        float srcWeight = effSa * (1.0f - da);
        float overlapWeight = effSa * da;
        float dstWeight = da * (1.0f - effSa);
        dr = (sr * srcWeight + br * overlapWeight + dr * dstWeight) / outA;
        dg = (sg * srcWeight + bg * overlapWeight + dg * dstWeight) / outA;
        db = (sb * srcWeight + bb * overlapWeight + db * dstWeight) / outA;
        da = outA;
    }
}

struct TextLayerData {
    bool isTextLayer = false;
    std::string text = "Studio Note";
    float x = 0.0f;
    float y = 0.0f;
    float fontSize = 48.0f;
    float colorSRGB[3] = {0.94f, 0.95f, 0.97f};
    std::string fontPath;
};

struct ImageLayerData {
    bool isImageLayer = false;
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    int32_t srcW = 0;
    int32_t srcH = 0;
    std::vector<uint8_t> srcRGBA;
};

struct Layer {
    uint64_t id = 1;
    uint64_t frameId = 0; // 0 = canvas/root, >0 = belongs to Artboard::id
    std::string name = "Layer 1";
    bool visible = true;
    float opacity = 1.0f;
    bool alphaLock = false;
    BlendMode blendMode = BlendMode::Normal;
    SparseTileGrid grid;
    TextLayerData textData;
    ImageLayerData imageData;

    explicit Layer(uint64_t layerId, std::string layerName, size_t maxTiles = 2048)
        : id(layerId), name(std::move(layerName)), grid(maxTiles) {}
};

struct Artboard {
    uint64_t id = 1;
    std::string name = "Artboard 1";
    int32_t x = -512;
    int32_t y = -320;
    int32_t width = 1024;
    int32_t height = 640;
    bool clipToArtboard = false;
};

struct TileDelta {
    TileKey key;
    std::unique_ptr<Tile> before; // nullptr if tile did not exist before
    std::unique_ptr<Tile> after;  // nullptr if tile did not exist after
};

struct UndoTransaction {
    uint64_t layerId = 0;
    std::string label;
    std::vector<TileDelta> deltas;
};

class Document {
public:
    explicit Document(size_t maxResidentTilesPerLayer = 2048, size_t maxUndoDepth = 100)
        : maxResidentTiles_(maxResidentTilesPerLayer), maxUndoDepth_(maxUndoDepth) {
        addLayer("Layer 1");
    }

    // --- Layers ---
    Layer& addLayer(const std::string& name) {
        uint64_t id = nextLayerId_++;
        std::string finalName = name.empty() ? ("Layer " + std::to_string(layers_.size() + 1)) : name;
        layers_.push_back(std::make_unique<Layer>(id, std::move(finalName), maxResidentTiles_));
        activeLayerIndex_ = layers_.size() - 1;
        markAllCompositeDirty();
        return *layers_.back();
    }

    bool deleteLayer(size_t index) {
        if (layers_.size() <= 1 || index >= layers_.size()) return false;
        layers_.erase(layers_.begin() + static_cast<ptrdiff_t>(index));
        if (activeLayerIndex_ >= layers_.size()) activeLayerIndex_ = layers_.size() - 1;
        markAllCompositeDirty();
        return true;
    }

    void deleteOrClearLayer(size_t index) {
        if (index >= layers_.size()) return;
        if (layers_.size() > 1) {
            deleteLayer(index);
            return;
        }
        layers_[0]->grid.clear();
        layers_[0]->imageData = ImageLayerData{};
        layers_[0]->textData = TextLayerData{};
        layers_[0]->name = "Layer 1";
        markAllCompositeDirty();
    }

    bool moveLayer(size_t fromIdx, size_t toIdx) {
        if (fromIdx >= layers_.size() || toIdx >= layers_.size() || fromIdx == toIdx) return false;
        auto ptr = std::move(layers_[fromIdx]);
        layers_.erase(layers_.begin() + static_cast<ptrdiff_t>(fromIdx));
        layers_.insert(layers_.begin() + static_cast<ptrdiff_t>(toIdx), std::move(ptr));
        activeLayerIndex_ = toIdx;
        markAllCompositeDirty();
        return true;
    }

    Layer* findLayerById(uint64_t id) {
        for (auto& l : layers_) {
            if (l->id == id) return l.get();
        }
        return nullptr;
    }

    const Layer* findLayerById(uint64_t id) const {
        for (const auto& l : layers_) {
            if (l->id == id) return l.get();
        }
        return nullptr;
    }

    Layer& activeLayer() { return *layers_[activeLayerIndex_]; }
    const Layer& activeLayer() const { return *layers_[activeLayerIndex_]; }
    size_t activeLayerIndex() const noexcept { return activeLayerIndex_; }
    void setActiveLayerIndex(size_t idx) {
        if (idx < layers_.size()) activeLayerIndex_ = idx;
    }

    std::vector<std::unique_ptr<Layer>>& layers() noexcept { return layers_; }
    const std::vector<std::unique_ptr<Layer>>& layers() const noexcept { return layers_; }

    // --- Artboards ---
    Artboard& addArtboard(const std::string& name, int32_t x, int32_t y, int32_t w, int32_t h) {
        Artboard ab;
        ab.id = nextArtboardId_++;
        ab.name = name;
        ab.x = x;
        ab.y = y;
        ab.width = std::max(16, w);
        ab.height = std::max(16, h);
        artboards_.push_back(ab);
        activeArtboardIndex_ = static_cast<int>(artboards_.size()) - 1;
        return artboards_.back();
    }

    void removeArtboard(size_t idx) {
        if (idx >= artboards_.size()) return;
        uint64_t removedId = artboards_[idx].id;
        for (auto& l : layers_) {
            if (l->frameId == removedId) l->frameId = 0;
        }
        artboards_.erase(artboards_.begin() + static_cast<ptrdiff_t>(idx));
        if (artboards_.empty()) activeArtboardIndex_ = -1;
        else if (activeArtboardIndex_ >= static_cast<int>(artboards_.size())) {
            activeArtboardIndex_ = static_cast<int>(artboards_.size()) - 1;
        }
    }

    void deleteFrameAndContents(size_t idx) {
        if (idx >= artboards_.size()) return;
        const uint64_t frameId = artboards_[idx].id;
        std::erase_if(layers_, [frameId](const std::unique_ptr<Layer>& l) {
            return l && l->frameId == frameId;
        });
        if (layers_.empty()) {
            addLayer("Layer 1");
        }
        if (activeLayerIndex_ >= layers_.size()) {
            activeLayerIndex_ = layers_.size() - 1;
        }
        artboards_.erase(artboards_.begin() + static_cast<ptrdiff_t>(idx));
        if (artboards_.empty()) activeArtboardIndex_ = -1;
        else if (activeArtboardIndex_ >= static_cast<int>(artboards_.size())) {
            activeArtboardIndex_ = static_cast<int>(artboards_.size()) - 1;
        }
        markAllCompositeDirty();
    }

    void translateFrameContents(uint64_t frameId, int32_t dx, int32_t dy) {
        if (frameId == 0 || (dx == 0 && dy == 0)) return;
        for (auto& l : layers_) {
            if (!l || l->frameId != frameId) continue;
            if (l->imageData.isImageLayer) {
                l->imageData.x += static_cast<float>(dx);
                l->imageData.y += static_cast<float>(dy);
            }
            if (l->textData.isTextLayer) {
                l->textData.x += static_cast<float>(dx);
                l->textData.y += static_cast<float>(dy);
            }
            if (l->grid.tileCount() > 0) {
                SparseTileGrid shifted(maxResidentTiles_);
                l->grid.forEachAllTiles([&](const TileKey& tk, const std::vector<RGBA16F>& pixels) {
                    const int32_t tx0 = tk.tx * kTileSize;
                    const int32_t ty0 = tk.ty * kTileSize;
                    for (int32_t py = 0; py < kTileSize; ++py) {
                        for (int32_t px = 0; px < kTileSize; ++px) {
                            const RGBA16F& c = pixels[static_cast<size_t>(py) * kTileSize + static_cast<size_t>(px)];
                            if (c.a != 0) {
                                shifted.setPixel(tx0 + px + dx, ty0 + py + dy, c);
                            }
                        }
                    }
                });
                l->grid = std::move(shifted);
            }
        }
        markAllCompositeDirty();
    }

    void adoptOverlappingLayersToFrame(const Artboard& ab) {
        const int32_t fx0 = ab.x, fy0 = ab.y;
        const int32_t fx1 = ab.x + ab.width, fy1 = ab.y + ab.height;
        for (auto& l : layers_) {
            if (l->frameId != 0 || l->grid.tileCount() == 0) continue;
            bool overlaps = false;
            l->grid.forEachAllTiles([&](const TileKey& tk, const std::vector<RGBA16F>& pixels) {
                if (overlaps) return;
                int32_t tx0 = tk.tx * kTileSize;
                int32_t ty0 = tk.ty * kTileSize;
                if (tx0 + kTileSize <= fx0 || tx0 >= fx1 || ty0 + kTileSize <= fy0 || ty0 >= fy1) return;
                for (int32_t ly = 0; ly < kTileSize && !overlaps; ++ly) {
                    int32_t gy = ty0 + ly;
                    if (gy < fy0 || gy >= fy1) continue;
                    for (int32_t lx = 0; lx < kTileSize; ++lx) {
                        int32_t gx = tx0 + lx;
                        if (gx >= fx0 && gx < fx1 && pixels[static_cast<size_t>(ly) * kTileSize + lx].a != 0) {
                            overlaps = true;
                            break;
                        }
                    }
                }
            });
            if (overlaps) l->frameId = ab.id;
        }
    }

    ClipRect activeClipRect() const noexcept {
        if (activeArtboardIndex_ >= 0 && activeArtboardIndex_ < static_cast<int>(artboards_.size())) {
            const auto& ab = artboards_[static_cast<size_t>(activeArtboardIndex_)];
            if (ab.clipToArtboard) {
                return {true, ab.x, ab.y, ab.width, ab.height};
            }
        }
        return ClipRect{};
    }

    std::vector<Artboard>& artboards() noexcept { return artboards_; }
    const std::vector<Artboard>& artboards() const noexcept { return artboards_; }
    int activeArtboardIndex() const noexcept { return activeArtboardIndex_; }
    void setActiveArtboardIndex(int idx) noexcept { activeArtboardIndex_ = idx; }

    // --- Copy-on-Write Tile-Delta Undo/Redo ---
    void beginTransaction(const std::string& label) {
        if (inTransaction_) commitTransaction();
        inTransaction_ = true;
        pendingLayerId_ = activeLayer().id;
        pendingLabel_ = label;
        pendingBeforeTiles_.clear();
    }

    void snapshotTileBeforeEdit(const TileKey& key) {
        dirtyCompositeTiles_.insert(key);
        if (!inTransaction_) return;
        if (pendingBeforeTiles_.find(key) != pendingBeforeTiles_.end()) return;
        Layer* layer = findLayerById(pendingLayerId_);
        if (!layer) return;
        pendingBeforeTiles_.emplace(key, layer->grid.cloneTileAny(key));
    }

    void commitTransaction() {
        if (!inTransaction_) return;
        inTransaction_ = false;
        Layer* layer = findLayerById(pendingLayerId_);
        if (!layer || pendingBeforeTiles_.empty()) {
            pendingBeforeTiles_.clear();
            return;
        }

        UndoTransaction tx;
        tx.layerId = pendingLayerId_;
        tx.label = pendingLabel_;
        for (auto& [tk, beforeTile] : pendingBeforeTiles_) {
            TileDelta d;
            d.key = tk;
            d.before = std::move(beforeTile);
            d.after = layer->grid.cloneTileAny(tk);
            tx.deltas.push_back(std::move(d));
            dirtyCompositeTiles_.insert(tk);
        }
        pendingBeforeTiles_.clear();

        if (!tx.deltas.empty()) {
            undoStack_.push_back(std::move(tx));
            while (undoStack_.size() > maxUndoDepth_) {
                undoStack_.pop_front();
            }
            redoStack_.clear();
            revision_++;
        }
    }

    bool canUndo() const noexcept { return !undoStack_.empty(); }
    bool canRedo() const noexcept { return !redoStack_.empty(); }
    size_t undoDepth() const noexcept { return undoStack_.size(); }
    size_t redoDepth() const noexcept { return redoStack_.size(); }
    bool isUnsaved() const noexcept { return revision_ != savedRevision_ || inTransaction_; }
    void markSaved() noexcept { savedRevision_ = revision_; }
    void markUnsaved() noexcept { savedRevision_ = UINT64_MAX; }
    void markModified() noexcept { revision_++; }

    bool undo() {
        if (inTransaction_) commitTransaction();
        if (undoStack_.empty()) return false;
        UndoTransaction tx = std::move(undoStack_.back());
        undoStack_.pop_back();

        Layer* layer = findLayerById(tx.layerId);
        if (layer) {
            for (const auto& d : tx.deltas) {
                if (d.before) {
                    layer->grid.setTile(d.key, std::make_unique<Tile>(d.before->clone()));
                } else {
                    layer->grid.removeTile(d.key);
                }
                dirtyCompositeTiles_.insert(d.key);
            }
        }
        redoStack_.push_back(std::move(tx));
        revision_++;
        return true;
    }

    bool redo() {
        if (inTransaction_) commitTransaction();
        if (redoStack_.empty()) return false;
        UndoTransaction tx = std::move(redoStack_.back());
        redoStack_.pop_back();

        Layer* layer = findLayerById(tx.layerId);
        if (layer) {
            for (const auto& d : tx.deltas) {
                if (d.after) {
                    layer->grid.setTile(d.key, std::make_unique<Tile>(d.after->clone()));
                } else {
                    layer->grid.removeTile(d.key);
                }
                dirtyCompositeTiles_.insert(d.key);
            }
        }
        undoStack_.push_back(std::move(tx));
        revision_++;
        return true;
    }

    void clearHistory() {
        undoStack_.clear();
        redoStack_.clear();
        pendingBeforeTiles_.clear();
        inTransaction_ = false;
    }

    // --- Compositor (Linear RGBA16F across all visible layers with blend modes) ---
    void markTileDirty(const TileKey& tk) { dirtyCompositeTiles_.insert(tk); }

    void markAllCompositeDirty() {
        allCompositeDirty_ = true;
    }

    // Rebuild dirty composited tiles so GPU renders exact Normal/Multiply/Screen/Overlay/Add
    const SparseTileGrid& compositeGrid() {
        if (allCompositeDirty_) {
            compositeGrid_.clear();
            dirtyCompositeTiles_.clear();
            for (const auto& l : layers_) {
                if (!l->visible || l->opacity <= 0.0001f) continue;
                l->grid.forEachAllTiles([&](const TileKey& tk, const std::vector<RGBA16F>&) {
                    dirtyCompositeTiles_.insert(tk);
                });
            }
            allCompositeDirty_ = false;
        }

        for (const TileKey& tk : dirtyCompositeTiles_) {
            bool anyLayerHasTile = false;
            for (const auto& l : layers_) {
                if (l->visible && l->opacity > 0.0001f && l->grid.hasAnyTile(tk)) {
                    anyLayerHasTile = true;
                    break;
                }
            }
            if (!anyLayerHasTile) {
                compositeGrid_.removeTile(tk);
                continue;
            }

            Tile& dst = compositeGrid_.getOrCreateTile(tk);
            std::fill(dst.pixels.begin(), dst.pixels.end(), RGBA16F{});

            for (const auto& l : layers_) {
                if (!l->visible || l->opacity <= 0.0001f) continue;
                const auto* srcPixels = l->grid.getTilePixelsAny(tk);
                if (!srcPixels) continue;

                for (size_t i = 0; i < static_cast<size_t>(kTilePixelCount); ++i) {
                    if ((*srcPixels)[i].a == 0) continue;
                    float sr, sg, sb, sa;
                    (*srcPixels)[i].toLinear(sr, sg, sb, sa);
                    float dr, dg, db, da;
                    dst.pixels[i].toLinear(dr, dg, db, da);
                    compositePixelLinear(dr, dg, db, da, sr, sg, sb, sa, l->opacity, l->blendMode);
                    dst.pixels[i] = RGBA16F::fromLinear(dr, dg, db, da);
                }
            }
            dst.dirtyGPU = true;
            dst.version = ++nextCompositeVersion_;
        }
        dirtyCompositeTiles_.clear();
        return compositeGrid_;
    }

    void syncNextIds() noexcept {
        uint64_t maxL = 0;
        for (const auto& l : layers_) maxL = std::max(maxL, l->id);
        nextLayerId_ = std::max(nextLayerId_, maxL + 1);
        uint64_t maxA = 0;
        for (const auto& ab : artboards_) maxA = std::max(maxA, ab.id);
        nextArtboardId_ = std::max(nextArtboardId_, maxA + 1);
    }

    // Sample composited linear RGBA at infinite world coordinate (Eyedropper)
    void sampleCompositedLinear(int32_t wx, int32_t wy, float& r, float& g, float& b, float& a) const {
        r = g = b = a = 0.0f;
        for (const auto& l : layers_) {
            if (!l->visible || l->opacity <= 0.0001f) continue;
            RGBA16F px = l->grid.getPixel(wx, wy);
            if (px.a == 0) continue;
            float sr, sg, sb, sa;
            px.toLinear(sr, sg, sb, sa);
            compositePixelLinear(r, g, b, a, sr, sg, sb, sa, l->opacity, l->blendMode);
        }
    }

    // Composite arbitrary rectangular region into linear float RGBA buffer (tile-batched O(W*H))
    std::vector<float> compositeRegionLinear(int32_t x, int32_t y, int32_t w, int32_t h) const {
        std::vector<float> out(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u, 0.0f);
        if (w <= 0 || h <= 0) return out;

        int32_t minTx = floorDivTile(x);
        int32_t maxTx = floorDivTile(x + w - 1);
        int32_t minTy = floorDivTile(y);
        int32_t maxTy = floorDivTile(y + h - 1);

        for (const auto& l : layers_) {
            if (!l->visible || l->opacity <= 0.0001f) continue;
            for (int32_t ty = minTy; ty <= maxTy; ++ty) {
                for (int32_t tx = minTx; tx <= maxTx; ++tx) {
                    TileKey tk{tx, ty};
                    if (!l->grid.hasAnyTile(tk)) continue;
                    int32_t tileX0 = tx * kTileSize;
                    int32_t tileY0 = ty * kTileSize;
                    int32_t xStart = std::max(x, tileX0);
                    int32_t xEnd   = std::min(x + w - 1, tileX0 + kTileSize - 1);
                    int32_t yStart = std::max(y, tileY0);
                    int32_t yEnd   = std::min(y + h - 1, tileY0 + kTileSize - 1);

                    const Tile* hot = l->grid.getTile(tk);
                    for (int32_t wy = yStart; wy <= yEnd; ++wy) {
                        int32_t row = wy - y;
                        int32_t ly = wy - tileY0;
                        for (int32_t wx = xStart; wx <= xEnd; ++wx) {
                            RGBA16F px = hot ? hot->pixels[static_cast<size_t>(ly * kTileSize + (wx - tileX0))]
                                             : l->grid.getPixel(wx, wy);
                            if (px.a == 0) continue;
                            float sr, sg, sb, sa;
                            px.toLinear(sr, sg, sb, sa);
                            size_t idx = (static_cast<size_t>(row) * static_cast<size_t>(w) + static_cast<size_t>(wx - x)) * 4u;
                            compositePixelLinear(out[idx], out[idx + 1], out[idx + 2], out[idx + 3],
                                                 sr, sg, sb, sa, l->opacity, l->blendMode);
                        }
                    }
                }
            }
        }
        return out;
    }

    bool computeDocumentBounds(int32_t& minX, int32_t& minY, int32_t& maxX, int32_t& maxY) const {
        bool found = false;
        for (const auto& l : layers_) {
            if (!l->visible) continue;
            int32_t lx0, ly0, lx1, ly1;
            if (l->grid.computeBounds(lx0, ly0, lx1, ly1)) {
                if (!found) {
                    minX = lx0; minY = ly0; maxX = lx1; maxY = ly1;
                    found = true;
                } else {
                    minX = std::min(minX, lx0);
                    minY = std::min(minY, ly0);
                    maxX = std::max(maxX, lx1);
                    maxY = std::max(maxY, ly1);
                }
            }
        }
        return found;
    }

    size_t totalRAMTiles() const noexcept {
        size_t total = 0;
        for (const auto& l : layers_) total += l->grid.tileCount();
        return total;
    }

    void resetAll() {
        layers_.clear();
        artboards_.clear();
        activeArtboardIndex_ = -1;
        clearHistory();
        nextLayerId_ = 1;
        nextArtboardId_ = 1;
        addLayer("Layer 1");
    }

private:
    size_t maxResidentTiles_;
    size_t maxUndoDepth_;
    uint64_t nextLayerId_ = 1;
    uint64_t nextArtboardId_ = 1;
    std::vector<std::unique_ptr<Layer>> layers_;
    size_t activeLayerIndex_ = 0;

    std::vector<Artboard> artboards_;
    int activeArtboardIndex_ = -1;

    bool inTransaction_ = false;
    uint64_t pendingLayerId_ = 0;
    std::string pendingLabel_;
    std::unordered_map<TileKey, std::unique_ptr<Tile>, TileKeyHash> pendingBeforeTiles_;
    std::deque<UndoTransaction> undoStack_;
    std::deque<UndoTransaction> redoStack_;

    SparseTileGrid compositeGrid_{4096};
    std::unordered_set<TileKey, TileKeyHash> dirtyCompositeTiles_;
    bool allCompositeDirty_ = true;
    uint64_t nextCompositeVersion_ = 1;
    uint64_t revision_ = 0;
    uint64_t savedRevision_ = 0;
};

} // namespace canvas
