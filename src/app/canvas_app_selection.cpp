#include "app/canvas_app.hpp"
#include "features/brush_import.hpp"
#include "features/brush_presets.hpp"
#include "core/camera.hpp"
#include "core/color_space.hpp"
#include "core/half_float.hpp"
#include "core/text_renderer.hpp"
#include "core/tools_engine.hpp"
#include "ui/atelier_logo.hpp"
#include "ui/studio_theme.hpp"
#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace canvas::app {

namespace fs = std::filesystem;

canvas::Layer* CanvasApp::selectedImageLayer()
{
    if (state.selectedImageLayerId == 0) return nullptr;
    for (auto& l : doc.layers()) {
        if (l && l->id == state.selectedImageLayerId && l->imageData.isImageLayer) return l.get();
    }
    return nullptr;
}

void CanvasApp::rememberLayerBeforeSelection()
{
    if (state.selectedImageLayerId != 0) return;
    if (!doc.hasActiveLayer()) return;
    const auto& current = doc.activeLayer();
    if (current.imageData.isImageLayer) return;
    if (state.lastLayerBeforeSelection == 0 || doc.activeArtboardIndex() < 0) {
        state.lastLayerBeforeSelection = current.id;
    }
}

void CanvasApp::restoreLayerBeforeSelection()
{
    if (state.lastLayerBeforeSelection == 0) return;
    const uint64_t targetId = state.lastLayerBeforeSelection;
    state.lastLayerBeforeSelection = 0;
    for (size_t i = 0; i < doc.layers().size(); ++i) {
        if (doc.layers()[i] && doc.layers()[i]->id == targetId) {
            doc.setActiveLayerIndex(i);
            return;
        }
    }
}

void CanvasApp::deselectImageAndRestoreLayer()
{
    if (state.selectedImageLayerId == 0) return;
    state.selectedImageLayerId = 0;
    restoreLayerBeforeSelection();
}

void CanvasApp::beginSelectionPreview()
{
    if (!hasLiftedSelection || state.selection.w <= 0 || state.selection.h <= 0) return;
    // The lifted pixels are already removed from the active layer, so drawing the preview
    // shows the move/scale in real time without duplicating the source.
    if (static_cast<int64_t>(state.selection.w) * state.selection.h > 8000000) return;
    const canvas::Layer* active = doc.findLayerById(liftedSelectionLayerId);
    if (!active) return;
    std::vector<uint8_t> rgba;
    if (!canvas::buildLiftedPreviewRGBA8(liftedSelectionPixels, state.selection.w, state.selection.h,
                                         active->opacity, rgba)) return;
    SDL_GPUTexture* tex = renderer.uploadPreviewRGBA8(
        rgba.data(), state.selection.w, state.selection.h);
    if (tex) {
        state.isLiveSelectionPreview = true;
        state.liveSelectionTex = tex;
    }
}

void CanvasApp::endSelectionPreview()
{
    state.isLiveSelectionPreview = false;
    state.liveSelectionTex = nullptr;
}

void CanvasApp::restoreSelectionPreviewTiles()
{
    if (selectionPreviewTiles.empty()) {
        selectionPreviewBaseTiles.clear();
        return;
    }
    canvas::Layer* layer = nullptr;
    for (auto& l : doc.layers()) {
        if (l && l->id == liftedSelectionLayerId) { layer = l.get(); break; }
    }
    if (layer) {
        for (const canvas::TileKey& key : selectionPreviewTiles) {
            auto it = selectionPreviewBaseTiles.find(key);
            if (it != selectionPreviewBaseTiles.end() && it->second) {
                layer->grid.setTile(key, std::make_unique<canvas::Tile>(it->second->clone()));
            } else {
                layer->grid.removeTile(key);
            }
            doc.markTileDirty(key);
        }
    }
    selectionPreviewTiles.clear();
    selectionPreviewBaseTiles.clear();
}

void CanvasApp::rebuildSelectionPreview(float dx, float dy, float scale)
{
    canvas::Layer* layer = nullptr;
    for (auto& l : doc.layers()) {
        if (l && l->id == liftedSelectionLayerId) { layer = l.get(); break; }
    }
    if (!layer) return;

    restoreSelectionPreviewTiles();

    auto captureBaseTile = [&](const canvas::TileKey& key) {
        if (selectionPreviewBaseTiles.find(key) == selectionPreviewBaseTiles.end()) {
            selectionPreviewBaseTiles.emplace(key, layer->grid.cloneTileAny(key));
            selectionPreviewTiles.push_back(key);
        }
    };

    canvas::dropTransformedSelection(doc, *layer, state.selection, liftedSelectionPixels,
                                     dx, dy, scale, 0.0f, true, captureBaseTile);

    for (const canvas::TileKey& key : selectionPreviewTiles) {
        doc.markTileDirty(key);
    }
}

bool CanvasApp::startSelectionLift()
{
    if (!doc.hasActiveLayer()) return false;
    canvas::Layer& layer = doc.activeLayer();
    // Image layers keep their source transform; rectangle-selection pixel edits would bake them.
    if (layer.imageData.isImageLayer) return false;
    selectionBeforeActive = state.selection.active;
    selectionBeforeRect[0] = state.selection.x;
    selectionBeforeRect[1] = state.selection.y;
    selectionBeforeRect[2] = state.selection.w;
    selectionBeforeRect[3] = state.selection.h;
    if (!canvas::liftSelectionFromLayer(doc, layer, state.selection, liftedSelectionPixels)) {
        return false;
    }
    liftedSelectionLayerId = layer.id;
    hasLiftedSelection = true;
    selectionPreviewTiles.clear();
    selectionPreviewBaseTiles.clear();
    selectionPreviewDirty = false;
    selectionGpuGrid.clear();
    selectionGpuGrid.fillRegion(state.selection.x, state.selection.y,
                                state.selection.w, state.selection.h,
                                liftedSelectionPixels);
    selectionGpuLayerId = layer.id ^ 0x8000000000000000ULL;
    selectionGpuPreview = true;
    return true;
}

void CanvasApp::cancelSelectionLift()
{
    restoreSelectionPreviewTiles();
    if (hasLiftedSelection && !doc.layers().empty()) {
        for (auto& l : doc.layers()) {
            if (l && l->id == liftedSelectionLayerId) {
                canvas::restoreLiftedSelection(doc, *l, state.selection, liftedSelectionPixels);
                doc.markAllCompositeDirty();
                break;
            }
        }
    }
    hasLiftedSelection = false;
    liftedSelectionLayerId = 0;
    liftedSelectionPixels.clear();
    selectionPreviewDirty = false;
    selectionGpuPreview = false;
    selectionGpuLayerId = 0;
    selectionGpuGrid.clear();
    endSelectionPreview();
}

void CanvasApp::beginFramePreview(const canvas::Artboard& ab)
{
    if (ab.width <= 0 || ab.height <= 0) return;
    if (static_cast<int64_t>(ab.width) * ab.height > 8000000) return;
    std::vector<uint8_t> rgba;
    if (!canvas::buildFramePreviewRGBA8(doc, ab.id, ab.x, ab.y, ab.width, ab.height, rgba)) return;
    SDL_GPUTexture* tex = renderer.uploadPreviewRGBA8(rgba.data(), ab.width, ab.height);
    if (!tex) return;
    state.isLiveFramePreview = true;
    state.liveFramePreviewTex = tex;
    state.liveFrameX = static_cast<float>(ab.x);
    state.liveFrameY = static_cast<float>(ab.y);
    state.liveFrameW = static_cast<float>(ab.width);
    state.liveFrameH = static_cast<float>(ab.height);

    hiddenFramePreviewLayers.clear();
    for (auto& l : doc.layers()) {
        if (l && l->visible && l->frameId == ab.id) {
            l->visible = false;
            hiddenFramePreviewLayers.push_back(l->id);
        }
    }
    doc.markAllCompositeDirty();
}

void CanvasApp::endFramePreview()
{
    if (!hiddenFramePreviewLayers.empty()) {
        for (uint64_t id : hiddenFramePreviewLayers) {
            for (auto& l : doc.layers()) {
                if (l && l->id == id) { l->visible = true; break; }
            }
        }
        hiddenFramePreviewLayers.clear();
        doc.markAllCompositeDirty();
    }
    state.isLiveFramePreview = false;
    state.liveFramePreviewTex = nullptr;
}

void CanvasApp::cancelFrameMove()
{
    if (xformFrameId != 0) {
        for (auto& ab : doc.artboards()) {
            if (ab.id == xformFrameId) { ab = xformFrameBefore; break; }
        }
    }
    xformFrameId = 0;
    pendingFrameTranslateId = 0;
    pendingFrameDx = 0;
    pendingFrameDy = 0;
}

void CanvasApp::cancelImageTransform()
{
    if (xformImageLayerId == 0) return;
    for (auto& l : doc.layers()) {
        if (l && l->id == xformImageLayerId) {
            l->imageData.x = xformImgBeforeX;
            l->imageData.y = xformImgBeforeY;
            l->imageData.width = xformImgBeforeW;
            l->imageData.height = xformImgBeforeH;
            canvas::rasterizeImageLayer(*l, false);
            doc.markAllCompositeDirty();
            break;
        }
    }
    xformImageLayerId = 0;
    imageGpuPreview = false;
    imagePreviewDirty = false;
    imagePendingShiftX = 0;
    imagePendingShiftY = 0;
    selectDragMode = SelectDragMode::None;
    selectHandleIdx = -1;
}

void CanvasApp::markCanvasRectDirty(float x, float y, float w, float h)
{
    if (w <= 0.0f || h <= 0.0f) return;
    // Only tiles that can be on screen need recompositing during a drag.
    const float fb = (io.DisplayFramebufferScale.x > 0.0f) ? io.DisplayFramebufferScale.x : 1.0f;
    const canvas::Vec2 vp{io.DisplaySize.x * fb, io.DisplaySize.y * fb};
    const canvas::Vec2 v0 = state.camera.screenToCanvas({0.0f, 0.0f}, vp);
    const canvas::Vec2 v1 = state.camera.screenToCanvas({vp.x, 0.0f}, vp);
    const canvas::Vec2 v2 = state.camera.screenToCanvas({0.0f, vp.y}, vp);
    const canvas::Vec2 v3 = state.camera.screenToCanvas({vp.x, vp.y}, vp);
    const float vx0 = std::min({v0.x, v1.x, v2.x, v3.x});
    const float vx1 = std::max({v0.x, v1.x, v2.x, v3.x});
    const float vy0 = std::min({v0.y, v1.y, v2.y, v3.y});
    const float vy1 = std::max({v0.y, v1.y, v2.y, v3.y});
    const float rx0 = std::max(x, vx0);
    const float ry0 = std::max(y, vy0);
    const float rx1 = std::min(x + w, vx1);
    const float ry1 = std::min(y + h, vy1);
    if (rx1 <= rx0 || ry1 <= ry0) return;

    const int32_t tx0 = static_cast<int32_t>(std::floor(rx0 / canvas::kTileSize));
    const int32_t ty0 = static_cast<int32_t>(std::floor(ry0 / canvas::kTileSize));
    const int32_t tx1 = static_cast<int32_t>(std::floor((rx1 - 1.0f) / canvas::kTileSize));
    const int32_t ty1 = static_cast<int32_t>(std::floor((ry1 - 1.0f) / canvas::kTileSize));
    for (int32_t ty = ty0; ty <= ty1 && ty - ty0 < 256; ++ty) {
        for (int32_t tx = tx0; tx <= tx1 && tx - tx0 < 256; ++tx) {
            doc.markTileDirty({tx, ty});
        }
    }
}

void CanvasApp::beginImageGpuPreview(const canvas::ImageLayerData& img)
{
    imageGpuPreview = true;
    imageGpuBaseX = img.x;
    imageGpuBaseY = img.y;
    imageGpuBaseW = std::max(1.0f, img.width);
    imageGpuBaseH = std::max(1.0f, img.height);
}

void CanvasApp::captureSelectionRect(int32_t out[4])
{
    out[0] = state.selection.x;
    out[1] = state.selection.y;
    out[2] = state.selection.w;
    out[3] = state.selection.h;
}

void CanvasApp::applySelectionSnapshot(const SelectionSnapshot& snap, bool before)
{
    state.transformDX = state.transformDY = state.transformRotDeg = 0.0f;
    state.transformScale = 1.0f;
    const bool active = before ? snap.beforeActive : snap.afterActive;
    const int32_t* r = before ? snap.before : snap.after;
    if (active) {
        state.selection.setRect(r[0], r[1], r[0] + r[2], r[1] + r[3]);
    } else {
        state.selection.clear();
    }
}

void CanvasApp::recordSelectionSnapshot(bool beforeActive, const int32_t before[4])
{
    SelectionSnapshot snap;
    snap.beforeActive = beforeActive;
    for (int i = 0; i < 4; ++i) snap.before[i] = before[i];
    snap.afterActive = state.selection.active;
    captureSelectionRect(snap.after);
    selectionUndoSnapshots.push_back(snap);
    selectionRedoSnapshots.clear();
}

void CanvasApp::cancelActiveSelectionEdit()
{
    if (isMovingSelection || isScalingSelection || hasLiftedSelection) {
        isMovingSelection = false;
        isScalingSelection = false;
        selectionScaleHandle = -1;
        state.transformDX = state.transformDY = state.transformRotDeg = 0.0f;
        state.transformScale = 1.0f;
        cancelSelectionLift();
    }
    if (xformFrameId != 0) {
        cancelFrameMove();
    }
    cancelImageTransform();
}

} // namespace canvas::app
