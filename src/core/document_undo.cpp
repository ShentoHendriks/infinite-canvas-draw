#include "core/document.hpp"
#include <algorithm>
#include <cmath>
#include <utility>

namespace canvas {

Layer& Document::addLayerRecorded(const std::string& name)
{
    Layer& layer = addLayer(name);
    recordLayerAdded(layers_.size() - 1);
    return layer;
}

void Document::recordLayerAdded(size_t index)
{
    if (index >= layers_.size()) return;
    UndoTransaction tx;
    tx.label = "Add Layer";
    LayerPresenceOp op;
    op.index = index;
    op.layerId = layers_[index]->id;
    op.added = true;
    // Snapshot is captured on undo (the layer is moved out of the document), so adding
    // a large pasted image does not duplicate its pixels up front.
    tx.op = std::move(op);
    pushUndo(std::move(tx));
}

void Document::recordLayerRemoved(size_t index)
{
    if (index >= layers_.size()) return;
    UndoTransaction tx;
    tx.label = "Delete Layer";
    LayerPresenceOp op;
    op.index = index;
    op.layerId = layers_[index]->id;
    op.snapshot = cloneLayerDeep(*layers_[index]);
    op.added = false;
    tx.op = std::move(op);
    pushUndo(std::move(tx));
}

bool Document::deleteLayerRecorded(size_t index)
{
    if (index >= layers_.size()) return false;
    recordLayerRemoved(index);
    return deleteLayer(index);
}

bool Document::duplicateLayerRecorded(size_t index)
{
    if (index >= layers_.size()) return false;
    auto copy = cloneLayerDeep(*layers_[index]);
    copy->id = nextLayerId_++;
    const std::string base = layers_[index]->name;
    std::string name = base + " copy";
    for (int suffix = 2; ; ++suffix) {
        bool taken = false;
        for (const auto& l : layers_) {
            if (l && l->name == name) { taken = true; break; }
        }
        if (!taken) break;
        name = base + " copy " + std::to_string(suffix);
    }
    copy->name = name;
    copy->isFrameBackground = false; // a duplicate is a normal layer, not the frame background
    const size_t insertIdx = index + 1;
    layers_.insert(layers_.begin() + static_cast<ptrdiff_t>(insertIdx), std::move(copy));
    activeLayerIndex_ = insertIdx;
    markAllCompositeDirty();
    recordLayerAdded(insertIdx);
    return true;
}

void Document::recordFrameAdded(size_t index)
{
    if (index >= artboards_.size()) return;
    UndoTransaction tx;
    tx.label = "Create Frame";
    FramePresenceOp op;
    op.index = index;
    op.artboard = artboards_[index];
    op.added = true;
    for (const auto& l : layers_) {
        if (l && l->frameId == op.artboard.id) op.adoptedLayerIds.push_back(l->id);
    }
    tx.op = std::move(op);
    pushUndo(std::move(tx));
}

bool Document::deleteFrameRecorded(size_t index)
{
    if (index >= artboards_.size()) return false;
    UndoTransaction tx;
    tx.label = "Delete Frame";
    FramePresenceOp op;
    op.index = index;
    op.artboard = artboards_[index];
    op.added = false;
    for (size_t i = 0; i < layers_.size(); ++i) {
        if (layers_[i]->frameId == op.artboard.id) {
            op.contents.emplace_back(i, cloneLayerDeep(*layers_[i]));
        }
    }
    const bool emptiesDocument = (op.contents.size() == layers_.size());
    deleteFrameAndContents(index);
    if (emptiesDocument && layers_.size() == 1) {
        op.fallbackLayerId = layers_[0]->id;
    }
    tx.op = std::move(op);
    pushUndo(std::move(tx));
    return true;
}

void Document::recordImageTransform(uint64_t layerId,
                              float bx, float by, float bw, float bh,
                              float ax, float ay, float aw, float ah)
{
    if (bx == ax && by == ay && bw == aw && bh == ah) return;
    UndoTransaction tx;
    tx.label = "Transform Image";
    ImageTransformOp op;
    op.layerId = layerId;
    op.beforeX = bx; op.beforeY = by; op.beforeW = bw; op.beforeH = bh;
    op.afterX = ax; op.afterY = ay; op.afterW = aw; op.afterH = ah;
    tx.op = std::move(op);
    pushUndo(std::move(tx));
}

void Document::recordFrameTransform(uint64_t artboardId, const Artboard& before, const Artboard& after,
                              int32_t contentDx, int32_t contentDy)
{
    if (before.x == after.x && before.y == after.y &&
        before.width == after.width && before.height == after.height) {
        return;
    }
    UndoTransaction tx;
    tx.label = "Transform Frame";
    FrameTransformOp op;
    op.artboardId = artboardId;
    op.before = before;
    op.after = after;
    op.contentDx = contentDx;
    op.contentDy = contentDy;
    tx.op = std::move(op);
    pushUndo(std::move(tx));
}

void Document::beginTransaction(const std::string& label)
{
    if (inTransaction_) commitTransaction();
    if (!hasActiveLayer()) {
        inTransaction_ = false;
        pendingBeforeTiles_.clear();
        return;
    }
    inTransaction_ = true;
    pendingLayerId_ = activeLayer().id;
    pendingLabel_ = label;
    pendingBeforeTiles_.clear();
}

void Document::snapshotTileBeforeEdit(const TileKey& key)
{
    dirtyExpanded(key, layerReachById(pendingLayerId_) > 0 ? layerReachById(pendingLayerId_)
                                                          : documentMaxReach());
    if (!inTransaction_) return;
    if (pendingBeforeTiles_.find(key) != pendingBeforeTiles_.end()) return;
    Layer* layer = findLayerById(pendingLayerId_);
    if (!layer) return;
    pendingBeforeTiles_.emplace(key, layer->grid.cloneTileAny(key));
}

void Document::commitTransaction()
{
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
        dirtyExpanded(tk, layerReachById(pendingLayerId_));
    }
    pendingBeforeTiles_.clear();

    if (!tx.deltas.empty()) {
        pushUndo(std::move(tx));
    }
}

void Document::cancelTransaction()
{
    inTransaction_ = false;
    pendingBeforeTiles_.clear();
}

void Document::beginMultiLayerTransaction(const std::string& label)
{
    if (inTransaction_) commitTransaction();
    if (inMultiTransaction_) commitMultiLayerTransaction();
    inMultiTransaction_ = true;
    pendingMultiLabel_ = label;
    pendingMultiTiles_.clear();
}

void Document::snapshotTileBeforeEditOnLayer(uint64_t layerId, const TileKey& key)
{
    dirtyExpanded(key, layerReachById(layerId));
    if (inTransaction_) {
        // Single-layer transaction keeps using its bound layer.
        if (layerId != pendingLayerId_) return;
        if (pendingBeforeTiles_.find(key) != pendingBeforeTiles_.end()) return;
        Layer* layer = findLayerById(pendingLayerId_);
        if (!layer) return;
        pendingBeforeTiles_.emplace(key, layer->grid.cloneTileAny(key));
        return;
    }
    if (!inMultiTransaction_) return;
    auto& tiles = pendingMultiTiles_[layerId];
    if (tiles.find(key) != tiles.end()) return;
    Layer* layer = findLayerById(layerId);
    if (!layer) return;
    tiles.emplace(key, layer->grid.cloneTileAny(key));
}

void Document::commitMultiLayerTransaction()
{
    if (!inMultiTransaction_) return;
    inMultiTransaction_ = false;
    UndoTransaction tx;
    tx.label = pendingMultiLabel_;
    for (auto& [layerId, tiles] : pendingMultiTiles_) {
        Layer* layer = findLayerById(layerId);
        if (!layer) continue;
        LayerTileDeltas group;
        group.layerId = layerId;
        for (auto& [tk, beforeTile] : tiles) {
            TileDelta d;
            d.key = tk;
            d.before = std::move(beforeTile);
            d.after = layer->grid.cloneTileAny(tk);
            group.deltas.push_back(std::move(d));
            dirtyExpanded(tk, layerReachById(layerId));
        }
        if (!group.deltas.empty()) tx.layerGroups.push_back(std::move(group));
    }
    pendingMultiTiles_.clear();
    if (!tx.layerGroups.empty()) {
        pushUndo(std::move(tx));
    }
}

bool Document::undo()
{
    if (inTransaction_) commitTransaction();
    if (inMultiTransaction_) commitMultiLayerTransaction();
    if (undoStack_.empty()) return false;
    UndoTransaction tx = std::move(undoStack_.back());
    undoStack_.pop_back();

    applyUndoRedo(tx, true);
    redoStack_.push_back(std::move(tx));
    revision_++;
    return true;
}

bool Document::redo()
{
    if (inTransaction_) commitTransaction();
    if (inMultiTransaction_) commitMultiLayerTransaction();
    if (redoStack_.empty()) return false;
    UndoTransaction tx = std::move(redoStack_.back());
    redoStack_.pop_back();

    applyUndoRedo(tx, false);
    undoStack_.push_back(std::move(tx));
    revision_++;
    return true;
}

void Document::clearHistory()
{
    undoStack_.clear();
    redoStack_.clear();
    pendingBeforeTiles_.clear();
    pendingMultiTiles_.clear();
    inTransaction_ = false;
    inMultiTransaction_ = false;
}

void Document::pushUndo(UndoTransaction&& tx)
{
    undoStack_.push_back(std::move(tx));
    while (undoStack_.size() > maxUndoDepth_) {
        undoStack_.pop_front();
    }
    redoStack_.clear();
    revision_++;
}

void Document::applyUndoRedo(UndoTransaction& tx, bool isUndo)
{
    if (std::holds_alternative<std::monostate>(tx.op)) {
        if (!tx.layerGroups.empty()) {
            for (const auto& group : tx.layerGroups) {
                Layer* groupLayer = findLayerById(group.layerId);
                if (!groupLayer) continue;
                for (const auto& d : group.deltas) {
                    const std::unique_ptr<Tile>& snap = isUndo ? d.before : d.after;
                    if (snap) {
                        groupLayer->grid.setTile(d.key, std::make_unique<Tile>(snap->clone()));
                    } else {
                        groupLayer->grid.removeTile(d.key);
                    }
                    dirtyExpanded(d.key, groupLayer->effects.maxReach());
                }
            }
            return;
        }
        Layer* layer = findLayerById(tx.layerId);
        if (!layer) return;
        for (const auto& d : tx.deltas) {
            const std::unique_ptr<Tile>& snap = isUndo ? d.before : d.after;
            if (snap) {
                layer->grid.setTile(d.key, std::make_unique<Tile>(snap->clone()));
            } else {
                layer->grid.removeTile(d.key);
            }
            dirtyExpanded(d.key, layer->effects.maxReach());
        }
        return;
    }

    if (auto* op = std::get_if<ImageTransformOp>(&tx.op)) {
        Layer* layer = findLayerById(op->layerId);
        if (!layer || !layer->imageData.isImageLayer) return;
        if (isUndo) {
            layer->imageData.x = op->beforeX;
            layer->imageData.y = op->beforeY;
            layer->imageData.width = op->beforeW;
            layer->imageData.height = op->beforeH;
        } else {
            layer->imageData.x = op->afterX;
            layer->imageData.y = op->afterY;
            layer->imageData.width = op->afterW;
            layer->imageData.height = op->afterH;
        }
        rasterizeImageLayer(*layer, false);
        markAllCompositeDirty();
        return;
    }

    if (auto* op = std::get_if<FrameTransformOp>(&tx.op)) {
        Artboard* ab = findArtboardById(op->artboardId);
        if (!ab) return;
        *ab = isUndo ? op->before : op->after;
        const int32_t dx = isUndo ? -op->contentDx : op->contentDx;
        const int32_t dy = isUndo ? -op->contentDy : op->contentDy;
        if (dx != 0 || dy != 0) {
            translateFrameContents(op->artboardId, dx, dy);
        }
        markAllCompositeDirty();
        return;
    }

    if (auto* op = std::get_if<LayerPresenceOp>(&tx.op)) {
        const bool remove = (isUndo == op->added);
        if (remove) {
            const size_t idx = findLayerIndexById(op->layerId);
            if (idx >= layers_.size()) return;
            op->index = idx;
            op->snapshot = std::move(layers_[idx]);
            layers_.erase(layers_.begin() + static_cast<ptrdiff_t>(idx));
        } else {
            if (!op->snapshot) return;
            const size_t idx = std::min(op->index, layers_.size());
            layers_.insert(layers_.begin() + static_cast<ptrdiff_t>(idx), std::move(op->snapshot));
            activeLayerIndex_ = idx;
        }
        clampActiveIndices();
        markAllCompositeDirty();
        return;
    }

    if (auto* op = std::get_if<LayerReplaceOp>(&tx.op)) {
        if (layers_.empty()) return;
        size_t idx = std::min(op->index, layers_.size() - 1);
        const std::unique_ptr<Layer>& snap = isUndo ? op->before : op->after;
        if (!snap) return;
        layers_[idx] = cloneLayerDeep(*snap);
        if (!hasNoActiveLayer()) {
            activeLayerIndex_ = std::min(activeLayerIndex_, layers_.size() - 1);
        }
        markAllCompositeDirty();
        return;
    }

    if (auto* op = std::get_if<FramePresenceOp>(&tx.op)) {
        const bool remove = (isUndo == op->added);
        if (remove) {
            size_t abIdx = artboards_.size();
            for (size_t i = 0; i < artboards_.size(); ++i) {
                if (artboards_[i].id == op->artboard.id) { abIdx = i; break; }
            }
            if (abIdx >= artboards_.size()) return;
            op->index = abIdx;
            if (op->added) {
                // Undo of frame creation: release adopted layers instead of deleting them.
                for (auto& l : layers_) {
                    if (l && l->frameId == op->artboard.id) l->frameId = 0;
                }
            } else {
                op->contents.clear();
                for (size_t i = layers_.size(); i > 0; --i) {
                    if (layers_[i - 1] && layers_[i - 1]->frameId == op->artboard.id) {
                        op->contents.emplace_back(i - 1, std::move(layers_[i - 1]));
                        layers_.erase(layers_.begin() + static_cast<ptrdiff_t>(i - 1));
                    }
                }
                std::reverse(op->contents.begin(), op->contents.end());
                // Deleting a frame may leave zero layers; that is a valid document.
            }
            artboards_.erase(artboards_.begin() + static_cast<ptrdiff_t>(abIdx));
        } else {
            const size_t abIdx = std::min(op->index, artboards_.size());
            artboards_.insert(artboards_.begin() + static_cast<ptrdiff_t>(abIdx), op->artboard);
            if (op->added) {
                // Redo of frame creation: re-adopt the layers that belonged to it.
                for (uint64_t lid : op->adoptedLayerIds) {
                    Layer* l = findLayerById(lid);
                    if (l) l->frameId = op->artboard.id;
                }
            } else {
                if (op->fallbackLayerId != 0) {
                    const size_t fi = findLayerIndexById(op->fallbackLayerId);
                    if (fi < layers_.size()) {
                        layers_.erase(layers_.begin() + static_cast<ptrdiff_t>(fi));
                    }
                }
                bool setActiveContent = false;
                for (auto& [index, layer] : op->contents) {
                    if (!layer) continue;
                    const size_t idx = std::min(index, layers_.size());
                    layers_.insert(layers_.begin() + static_cast<ptrdiff_t>(idx), std::move(layer));
                    if (!setActiveContent) {
                        activeLayerIndex_ = idx;
                        setActiveContent = true;
                    }
                }
                op->contents.clear();
            }
            activeArtboardIndex_ = static_cast<int>(abIdx);
        }
        clampActiveIndices();
        markAllCompositeDirty();
    }
}

} // namespace canvas
