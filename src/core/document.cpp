#include "core/document.hpp"
#include <algorithm>
#include <cmath>

namespace canvas {

Document::Document(size_t maxResidentTilesPerLayer , size_t maxUndoDepth )
        : maxResidentTiles_(maxResidentTilesPerLayer), maxUndoDepth_(maxUndoDepth)
{
    addLayer("Layer 1");
}

Layer& Document::addLayer(const std::string& name)
{
    uint64_t id = nextLayerId_++;
    std::string finalName = name.empty() ? ("Layer " + std::to_string(layers_.size() + 1)) : name;
    layers_.push_back(std::make_unique<Layer>(id, std::move(finalName), maxResidentTiles_));
    activeLayerIndex_ = layers_.size() - 1;
    markAllCompositeDirty();
    return *layers_.back();
}

bool Document::deleteLayer(size_t index)
{
    if (index >= layers_.size()) return false;
    if (!hasNoActiveLayer() && index < activeLayerIndex_) activeLayerIndex_--; // keep the same layer active
    layers_.erase(layers_.begin() + static_cast<ptrdiff_t>(index));
    if (!hasNoActiveLayer()) {
        if (layers_.empty()) {
            activeLayerIndex_ = 0;
        } else if (activeLayerIndex_ >= layers_.size()) {
            activeLayerIndex_ = layers_.size() - 1;
        }
    }
    markAllCompositeDirty();
    return true;
}

void Document::deleteOrClearLayer(size_t index)
{
    if (index >= layers_.size()) return;
    deleteLayer(index);
}

bool Document::moveLayer(size_t fromIdx, size_t toIdx)
{
    if (fromIdx >= layers_.size() || toIdx >= layers_.size() || fromIdx == toIdx) return false;
    auto ptr = std::move(layers_[fromIdx]);
    layers_.erase(layers_.begin() + static_cast<ptrdiff_t>(fromIdx));
    layers_.insert(layers_.begin() + static_cast<ptrdiff_t>(toIdx), std::move(ptr));
    activeLayerIndex_ = toIdx;
    markAllCompositeDirty();
    return true;
}

Layer* Document::findLayerById(uint64_t id)
{
    for (auto& l : layers_) {
        if (l->id == id) return l.get();
    }
    return nullptr;
}

const Layer* Document::findLayerById(uint64_t id) const
{
    for (const auto& l : layers_) {
        if (l->id == id) return l.get();
    }
    return nullptr;
}

Layer& Document::activeLayer()
{ return *layers_[activeLayerIndex_]; }

const Layer& Document::activeLayer() const
{ return *layers_[activeLayerIndex_]; }

Layer* Document::activeLayerPtr() noexcept
{
    return hasActiveLayer() ? layers_[activeLayerIndex_].get() : nullptr;
}

const Layer* Document::activeLayerPtr() const noexcept
{
    return hasActiveLayer() ? layers_[activeLayerIndex_].get() : nullptr;
}

bool Document::layerShownInComposite(size_t idx, uint64_t onlyFrameId) const
{
    if (idx >= layers_.size() || !layers_[idx] || !layers_[idx]->visible) return false;
    uint64_t filterFrame = onlyFrameId;
    if (filterFrame == 0 && activeArtboardIndex_ >= 0 &&
        activeArtboardIndex_ < static_cast<int>(artboards_.size())) {
        filterFrame = artboards_[static_cast<size_t>(activeArtboardIndex_)].id;
    }
    if (filterFrame != 0 && layers_[idx]->frameId != filterFrame) return false;
    if (onlyFrameId != 0) return true;
    if (soloLayerId == 0) return true;
    size_t solo = layers_.size();
    for (size_t i = 0; i < layers_.size(); ++i) {
        if (layers_[i] && layers_[i]->id == soloLayerId) { solo = i; break; }
    }
    if (solo >= layers_.size()) return true; // stale solo id: show normally
    if (idx == solo) return true;
    size_t base = solo;
    while (base > 0 && layers_[base]->clipped) --base;
    if (idx >= base && idx < solo) return true; // base + clipped siblings at/below solo
    if (idx > solo) {
        bool chain = true;
        for (size_t k = solo + 1; k <= idx; ++k) {
            if (!layers_[k]->clipped) { chain = false; break; }
        }
        if (chain) return true;
    }
    return false;
}

Artboard& Document::addArtboard(const std::string& name, int32_t x, int32_t y, int32_t w, int32_t h)
{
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

void Document::removeArtboard(size_t idx)
{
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

void Document::deleteFrameAndContents(size_t idx)
{
    if (idx >= artboards_.size()) return;
    const uint64_t frameId = artboards_[idx].id;
    std::erase_if(layers_, [frameId](const std::unique_ptr<Layer>& l) {
        return l && l->frameId == frameId;
    });
    if (!hasNoActiveLayer()) {
        if (layers_.empty()) {
            activeLayerIndex_ = 0;
        } else if (activeLayerIndex_ >= layers_.size()) {
            activeLayerIndex_ = layers_.size() - 1;
        }
    }
    artboards_.erase(artboards_.begin() + static_cast<ptrdiff_t>(idx));
    if (artboards_.empty()) activeArtboardIndex_ = -1;
    else if (activeArtboardIndex_ >= static_cast<int>(artboards_.size())) {
        activeArtboardIndex_ = static_cast<int>(artboards_.size()) - 1;
    }
    markAllCompositeDirty();
}

void Document::translateFrameContents(uint64_t frameId, int32_t dx, int32_t dy, bool markCompositeDirty )
{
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
            l->grid.translateInto(shifted, dx, dy);
            l->grid = std::move(shifted);
        }
    }
    if (markCompositeDirty) markAllCompositeDirty();
}

void Document::adoptOverlappingLayersToFrame(const Artboard& ab)
{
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

const Artboard* Document::findArtboardById(uint64_t id) const
{
    for (const auto& ab : artboards_) {
        if (ab.id == id) return &ab;
    }
    return nullptr;
}

ClipRect Document::activeClipRect() const noexcept
{
    if (activeArtboardIndex_ >= 0 && activeArtboardIndex_ < static_cast<int>(artboards_.size())) {
        const auto& ab = artboards_[static_cast<size_t>(activeArtboardIndex_)];
        return {true, ab.x, ab.y, ab.width, ab.height};
    }
    if (hasActiveLayer()) {
        const Layer& layer = activeLayer();
        if (layer.frameId != 0) {
            if (const Artboard* ab = findArtboardById(layer.frameId)) {
                return {true, ab->x, ab->y, ab->width, ab->height};
            }
        }
    }
    return ClipRect{};
}

void Document::syncNextIds() noexcept
{
    uint64_t maxL = 0;
    for (const auto& l : layers_) maxL = std::max(maxL, l->id);
    nextLayerId_ = std::max(nextLayerId_, maxL + 1);
    uint64_t maxA = 0;
    for (const auto& ab : artboards_) maxA = std::max(maxA, ab.id);
    nextArtboardId_ = std::max(nextArtboardId_, maxA + 1);
}

void Document::resetAll()
{
    layers_.clear();
    artboards_.clear();
    activeArtboardIndex_ = -1;
    clearHistory();
    nextLayerId_ = 1;
    nextArtboardId_ = 1;
    addLayer("Layer 1");
}

Artboard* Document::findArtboardById(uint64_t id)
{
    for (auto& ab : artboards_) {
        if (ab.id == id) return &ab;
    }
    return nullptr;
}

size_t Document::findLayerIndexById(uint64_t id) const
{
    for (size_t i = 0; i < layers_.size(); ++i) {
        if (layers_[i] && layers_[i]->id == id) return i;
    }
    return layers_.size();
}

void Document::clampActiveIndices()
{
    if (layers_.empty()) {
        if (!hasNoActiveLayer()) activeLayerIndex_ = 0;
        if (artboards_.empty()) activeArtboardIndex_ = -1;
        return;
    }
    if (hasNoActiveLayer()) {
        if (artboards_.empty()) activeArtboardIndex_ = -1;
        else if (activeArtboardIndex_ >= static_cast<int>(artboards_.size())) {
            activeArtboardIndex_ = static_cast<int>(artboards_.size()) - 1;
        }
        return;
    }
    if (activeLayerIndex_ >= layers_.size()) activeLayerIndex_ = layers_.size() - 1;
    if (artboards_.empty()) activeArtboardIndex_ = -1;
    else if (activeArtboardIndex_ >= static_cast<int>(artboards_.size())) {
        activeArtboardIndex_ = static_cast<int>(artboards_.size()) - 1;
    }
}

FrameHit classifyFrameHit(const Artboard& ab, float px, float py,
                                 float borderCanvasPx) noexcept {
    const float b = std::max(0.0f, borderCanvasPx);
    const float fx0 = static_cast<float>(ab.x);
    const float fy0 = static_cast<float>(ab.y);
    const float fx1 = fx0 + static_cast<float>(ab.width);
    const float fy1 = fy0 + static_cast<float>(ab.height);
    if (px < fx0 - b || px > fx1 + b || py < fy0 - b || py > fy1 + b) return {};
    const bool nearL = px <= fx0 + b;
    const bool nearR = px >= fx1 - b;
    const bool nearT = py <= fy0 + b;
    const bool nearB = py >= fy1 - b;
    if (!nearL && !nearR && !nearT && !nearB) return {FrameHitKind::Inside, -1};
    FrameHit hit{FrameHitKind::Border, -1};
    if (nearL && nearT) hit.handleIdx = 0;
    else if (nearR && nearT) hit.handleIdx = 2;
    else if (nearR && nearB) hit.handleIdx = 4;
    else if (nearL && nearB) hit.handleIdx = 6;
    else if (nearT) hit.handleIdx = 1;
    else if (nearR) hit.handleIdx = 3;
    else if (nearB) hit.handleIdx = 5;
    else hit.handleIdx = 7;
    return hit;
}

// Topmost frame (last created) under the point wins. Returns its index in
// `frames`, or -1 (with out reset to None) when the point is off every frame.
int hitTestFrame(const std::vector<Artboard>& frames, float px, float py,
                        float borderCanvasPx, FrameHit& out) {
    out = {};
    for (size_t i = frames.size(); i > 0; --i) {
        const FrameHit h = classifyFrameHit(frames[i - 1], px, py, borderCanvasPx);
        if (h.kind != FrameHitKind::None) {
            out = h;
            return static_cast<int>(i - 1);
        }
    }
    return -1;
}

std::unique_ptr<Layer> cloneLayerDeep(const Layer& src) {
    auto dst = std::make_unique<Layer>(src.id, src.name, src.grid.maxResidentTiles());
    dst->frameId = src.frameId;
    dst->isFrameBackground = src.isFrameBackground;
    dst->visible = src.visible;
    dst->opacity = src.opacity;
    dst->fillOpacity = src.fillOpacity;
    dst->alphaLock = src.alphaLock;
    dst->clipped = src.clipped;
    dst->blendMode = src.blendMode;
    dst->effects = src.effects;
    dst->textData = src.textData;
    dst->imageData = src.imageData;
    src.grid.forEachAllTiles([&](const TileKey& key, const std::vector<RGBA16F>& pixels) {
        auto tile = std::make_unique<Tile>();
        tile->pixels = pixels;
        dst->grid.setTile(key, std::move(tile));
    });
    return dst;
}

} // namespace canvas
