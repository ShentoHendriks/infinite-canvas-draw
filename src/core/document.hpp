#pragma once
#include "brush_engine.hpp"
#include "half_float.hpp"
#include "blend_modes.hpp"
#include "layer_effects.hpp"
#include "sparse_tile_grid.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

namespace canvas {



struct Layer {
    uint64_t id = 1;
    uint64_t frameId = 0; // 0 = canvas/root, >0 = belongs to Artboard::id
    bool isFrameBackground = false; // the frame's own background (paper) layer
    std::string name = "Layer 1";
    bool visible = true;
    float opacity = 1.0f;
    float fillOpacity = 1.0f; // Photoshop Fill: scales content only, not effects
    bool alphaLock = false;   // lock transparent pixels
    bool clipped = false;     // clipping mask: clipped to the layer below (its base)
    BlendMode blendMode = BlendMode::Normal;
    LayerEffects effects;
    SparseTileGrid grid;
    TextLayerData textData;
    ImageLayerData imageData;

    explicit Layer(uint64_t layerId, std::string layerName,
                   size_t maxTiles = std::numeric_limits<size_t>::max())
        : id(layerId), name(std::move(layerName)), grid(maxTiles) {}
};

struct Artboard {
    uint64_t id = 1;
    std::string name = "Artboard 1";
    int32_t x = -512;
    int32_t y = -320;
    int32_t width = 1024;
    int32_t height = 640;
    bool clipToArtboard = true;
};

// Hit classification for grabbing a frame with the pointer. The border band
// (in canvas units) extends a little outside the rect so edges are easy to
// grab; handleIdx follows the 8-handle order used by the Select tool overlay
// (0 TL, 1 TM, 2 TR, 3 MR, 4 BR, 5 BM, 6 BL, 7 ML) when kind is Border.
enum class FrameHitKind { None, Inside, Border };

struct FrameHit {
    FrameHitKind kind = FrameHitKind::None;
    int handleIdx = -1;
};

FrameHit classifyFrameHit(const Artboard& ab, float px, float py,
                          float borderCanvasPx) noexcept;

// Topmost frame (last created) under the point wins. Returns its index in
// `frames`, or -1 (with out reset to None) when the point is off every frame.
int hitTestFrame(const std::vector<Artboard>& frames, float px, float py,
                 float borderCanvasPx, FrameHit& out);


// Defined in io/image_import.cpp; declared here so undo can rebuild image-layer pixels.
void rasterizeImageLayer(Layer& layer, bool fastPreview = false, bool forceNearest = false);

std::unique_ptr<Layer> cloneLayerDeep(const Layer& src);


struct TileDelta {
    TileKey key;
    std::unique_ptr<Tile> before; // nullptr if tile did not exist before
    std::unique_ptr<Tile> after;  // nullptr if tile did not exist after
};

struct LayerTileDeltas {
    uint64_t layerId = 0;
    std::vector<TileDelta> deltas;
};

// Undo operations that are not simple tile edits (selection transforms, layer/frame lifetime).
struct ImageTransformOp {
    uint64_t layerId = 0;
    float beforeX = 0.0f, beforeY = 0.0f, beforeW = 0.0f, beforeH = 0.0f;
    float afterX = 0.0f, afterY = 0.0f, afterW = 0.0f, afterH = 0.0f;
};

struct FrameTransformOp {
    uint64_t artboardId = 0;
    Artboard before;
    Artboard after;
    int32_t contentDx = 0;
    int32_t contentDy = 0;
};

struct LayerPresenceOp {
    size_t index = 0;
    uint64_t layerId = 0;
    std::unique_ptr<Layer> snapshot;
    bool added = false; // true: undo removes the layer, redo puts it back
};

struct LayerReplaceOp {
    size_t index = 0;
    std::unique_ptr<Layer> before;
    std::unique_ptr<Layer> after;
};

struct FramePresenceOp {
    size_t index = 0;
    Artboard artboard;
    std::vector<std::pair<size_t, std::unique_ptr<Layer>>> contents;
    std::vector<uint64_t> adoptedLayerIds; // pre-existing layers owned by a newly created frame
    uint64_t fallbackLayerId = 0; // empty layer auto-created when the frame held every layer
    bool added = false; // true: undo removes the frame, redo puts it back
};

using UndoOp = std::variant<std::monostate, ImageTransformOp, FrameTransformOp,
                            LayerPresenceOp, LayerReplaceOp, FramePresenceOp>;

struct UndoTransaction {
    uint64_t layerId = 0;
    std::string label;
    std::vector<TileDelta> deltas;
    std::vector<LayerTileDeltas> layerGroups; // multi-layer pixel edits (selection transforms)
    UndoOp op;
};

class Document {
public:
    explicit Document(size_t maxResidentTilesPerLayer = std::numeric_limits<size_t>::max(),
                      size_t maxUndoDepth = 100);

    // --- Layers ---
    Layer& addLayer(const std::string& name);

    // A document may hold zero layers: deleting the last (bottom/background)
    // layer removes it for real instead of clearing it in place.
    bool deleteLayer(size_t index);

    void deleteOrClearLayer(size_t index);

    bool moveLayer(size_t fromIdx, size_t toIdx);

    Layer* findLayerById(uint64_t id);

    const Layer* findLayerById(uint64_t id) const;

    // Precondition: hasActiveLayer(). Prefer activeLayerPtr() at call sites
    // that can run on a document whose last layer was deleted.
    Layer& activeLayer();
    const Layer& activeLayer() const;
    bool hasActiveLayer() const noexcept {
        return !layers_.empty() && activeLayerIndex_ < layers_.size();
    }
    Layer* activeLayerPtr() noexcept;
    const Layer* activeLayerPtr() const noexcept;
    size_t activeLayerIndex() const noexcept { return activeLayerIndex_; }
    void setActiveLayerIndex(size_t idx) {
        if (idx < layers_.size()) activeLayerIndex_ = idx;
    }
    // No layer is selected (e.g. the Background row was clicked, which selects
    // it instead of any layer). activeLayerIndex() then reads as SIZE_MAX and
    // hasActiveLayer() is false until a layer is clicked/added again.
    void clearActiveLayer() noexcept {
        activeLayerIndex_ = std::numeric_limits<size_t>::max();
    }

    std::vector<std::unique_ptr<Layer>>& layers() noexcept { return layers_; }
    const std::vector<std::unique_ptr<Layer>>& layers() const noexcept { return layers_; }

    // Photoshop-style solo (Alt-click the eye): when non-zero, only that layer
    // (plus its clipping group: its base below and clipped layers above) is
    // composited. Runtime-only UI state; not persisted.
    uint64_t soloLayerId = 0;

    bool layerShownInComposite(size_t idx, uint64_t onlyFrameId = 0) const;

    // True when the document cannot use the GPU fast path (fixed-function
    // blend pipelines) and must go through the CPU compositor.
    bool needsCpuComposite() const;

    // --- Artboards ---
    Artboard& addArtboard(const std::string& name, int32_t x, int32_t y, int32_t w, int32_t h);

    void removeArtboard(size_t idx);

    void deleteFrameAndContents(size_t idx);

    void translateFrameContents(uint64_t frameId, int32_t dx, int32_t dy, bool markCompositeDirty = true);

    void adoptOverlappingLayersToFrame(const Artboard& ab);

    const Artboard* findArtboardById(uint64_t id) const;

    ClipRect activeClipRect() const noexcept;

    std::vector<Artboard>& artboards() noexcept { return artboards_; }
    const std::vector<Artboard>& artboards() const noexcept { return artboards_; }
    int activeArtboardIndex() const noexcept { return activeArtboardIndex_; }
    void setActiveArtboardIndex(int idx) noexcept {
        if (activeArtboardIndex_ != idx) {
            activeArtboardIndex_ = idx;
            allCompositeDirty_ = true;
        }
    }

    // --- Undoable user operations (layers, frames, selection transforms) ---
    Layer& addLayerRecorded(const std::string& name);

    void recordLayerAdded(size_t index);

    void recordLayerRemoved(size_t index);

    bool deleteLayerRecorded(size_t index);

    // Deep-copies the layer directly above the original (new id, "<name> copy"),
    // makes the copy active, and records it as one undoable step.
    bool duplicateLayerRecorded(size_t index);

    void recordFrameAdded(size_t index);

    bool deleteFrameRecorded(size_t index);

    void recordImageTransform(uint64_t layerId,
    float bx, float by, float bw, float bh,
    float ax, float ay, float aw, float ah);

    void recordFrameTransform(uint64_t artboardId, const Artboard& before, const Artboard& after,
    int32_t contentDx, int32_t contentDy);

    // --- Copy-on-Write Tile-Delta Undo/Redo ---
    void beginTransaction(const std::string& label);

    void snapshotTileBeforeEdit(const TileKey& key);

    void commitTransaction();

    void cancelTransaction();

    // Multi-layer pixel edits (e.g. transforming a selection across every visible layer) are
    // recorded as one undo step with one tile-delta group per layer.
    void beginMultiLayerTransaction(const std::string& label);

    void snapshotTileBeforeEditOnLayer(uint64_t layerId, const TileKey& key);

    void commitMultiLayerTransaction();

    bool canUndo() const noexcept { return !undoStack_.empty(); }
    bool canRedo() const noexcept { return !redoStack_.empty(); }
    const std::string& peekUndoLabel() const noexcept {
        static const std::string empty;
        return undoStack_.empty() ? empty : undoStack_.back().label;
    }
    const std::string& peekRedoLabel() const noexcept {
        static const std::string empty;
        return redoStack_.empty() ? empty : redoStack_.back().label;
    }
    size_t undoDepth() const noexcept { return undoStack_.size(); }
    size_t redoDepth() const noexcept { return redoStack_.size(); }
    bool isUnsaved() const noexcept { return revision_ != savedRevision_ || inTransaction_; }
    uint64_t revision() const noexcept { return revision_; }
    void markSaved() noexcept { savedRevision_ = revision_; }
    void markUnsaved() noexcept { savedRevision_ = UINT64_MAX; }
    void markModified() noexcept { revision_++; }

    bool undo();

    bool redo();

    void clearHistory();

    // --- Compositor (Linear RGBA16F across all visible layers with blend modes) ---
    void markTileDirty(const TileKey& tk);

    void markAllCompositeDirty();

    // Rebuild dirty composited tiles through the shared stack evaluator
    // (blend modes, clipping masks, fill opacity and layer styles).
    const SparseTileGrid& compositeGrid();

    void syncNextIds() noexcept;

    // Sample composited linear RGBA at infinite world coordinate (Eyedropper).
    // Evaluates the whole tile stack for the containing tile, so clipping,
    // effects and every blend mode match what is on screen/exported.
    void sampleCompositedLinear(int32_t wx, int32_t wy, float& r, float& g, float& b, float& a) const;

    // Composite arbitrary rectangular region into linear float RGBA buffer,
    // tile by tile through the shared stack evaluator (export path).
    // When onlyFrameId != 0, only layers belonging to that frame are composited.
    std::vector<float> compositeRegionLinear(int32_t x, int32_t y, int32_t w, int32_t h,
                                             uint64_t onlyFrameId = 0) const;

    bool computeDocumentBounds(int32_t& minX, int32_t& minY, int32_t& maxX, int32_t& maxY) const;

    size_t totalRAMTiles() const noexcept {
        size_t total = 0;
        for (const auto& l : layers_) total += l->grid.tileCount();
        return total;
    }

    void resetAll();

private:
    int layerReachById(uint64_t id) const;

    int documentMaxReach() const;

    // Mark a tile (and the ring of neighbours a layer style can reach into)
    // for composite rebuild. Reach is capped at 3 tile rings.
    void dirtyExpanded(const TileKey& tk, int reachPx);

    // Evaluate the full layer stack for one tile into straight linear RGBA
    // (65536*4 floats). Handles every blend mode, clipping masks, fill
    // opacity, layer styles and solo. This is the one compositor used by
    // compositeGrid(), compositeRegionLinear() and sampleCompositedLinear().
    //
    // Clipping semantics: a clipped layer's whole contribution (content and
    // styles) is multiplied per-pixel by its base layer's straight alpha x
    // base opacity, where the base is the nearest layer below that is not
    // itself clipped. Consecutive clipped layers share the same base. A
    // clipped layer with no layer below renders unclipped.
    void compositeTileStack(const TileKey& tk, std::vector<float>& out,
                            uint64_t onlyFrameId = 0) const;

    void pushUndo(UndoTransaction&& tx);

    Artboard* findArtboardById(uint64_t id);

    size_t findLayerIndexById(uint64_t id) const;

    bool hasNoActiveLayer() const noexcept {
        return activeLayerIndex_ == std::numeric_limits<size_t>::max();
    }

    void clampActiveIndices();

    void applyUndoRedo(UndoTransaction& tx, bool isUndo);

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
    bool inMultiTransaction_ = false;
    std::string pendingMultiLabel_;
    std::unordered_map<uint64_t,
        std::unordered_map<TileKey, std::unique_ptr<Tile>, TileKeyHash>> pendingMultiTiles_;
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
