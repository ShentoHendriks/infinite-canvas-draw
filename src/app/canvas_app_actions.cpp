#include "app/canvas_app.hpp"
#include "app/clipboard.hpp"
#include "app/platform_dialogs.hpp"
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

void CanvasApp::persistSession()
{
    canvas::AtelierSessionState s;
    s.recentFiles = state.recentFiles;
    s.lastProjectPath = state.projectPath;
    s.hasNamedProject = state.hasNamedProject;
    s.wasUnsaved = doc.isUnsaved();
    s.penCalibration = state.penCalibration;
    s.penCalOptOut = state.penCalibrationOptOut;
    s.penUsageCount = state.penUsageCount;
    s.customFrameSizes = state.customFrameSizes;
    s.framePaperDpi = state.framePaperDpi;
    s.framePaperLandscape = state.framePaperLandscape;
    SDL_GetWindowPosition(window, &s.windowX, &s.windowY);
    SDL_GetWindowSize(window, &s.windowW, &s.windowH);
    s.windowMaximized = (SDL_GetWindowFlags(window) & SDL_WINDOW_MAXIMIZED) != 0;
    s.hasWindowRect = true;
    canvas::saveAtelierSession(s, sessionPath);
}

canvas::ProjectToolState CanvasApp::exportToolState()
{
    canvas::ProjectToolState ts;
    ts.valid = true;
    ts.activeTool = static_cast<int>(state.activeTool);
    ts.activePresetIdx = state.activePresetIdx;
    ts.subToolCategory = state.subToolCategory;
    ts.lastPencilPresetIdx = state.lastPencilPresetIdx;
    ts.lastPenPresetIdx = state.lastPenPresetIdx;
    ts.lastBrushPresetIdx = state.lastBrushPresetIdx;
    ts.lastEraserPresetIdx = state.lastEraserPresetIdx;
    for (int i = 0; i < 3; ++i) {
        ts.colorSRGB[i] = state.colorSRGB[i];
        ts.secondaryColorSRGB[i] = state.secondaryColorSRGB[i];
        ts.canvasBgSRGB[i] = state.canvasBgSRGB[i];
    }
    ts.showCanvasBg = state.showCanvasBg;
    ts.colorHue = state.colorHue;
    ts.colorSat = state.colorSat;
    ts.colorVal = state.colorVal;
    if (state.customPresetsInitialized) {
        ts.customPresetBrushes.assign(std::begin(state.customPresetBrushes),
                                      std::end(state.customPresetBrushes));
    }
    ts.colorHistory = state.colorHistory;
    return ts;
}

void CanvasApp::importToolState(const canvas::ProjectToolState& ts)
{
    if (!ts.valid) return;
    state.activeTool = static_cast<canvas::ToolKind>(std::clamp(ts.activeTool, 0, 11));
    const int maxPresetIdx = static_cast<int>(canvas::features::studioBrushPresets().size()) - 1;
    state.activePresetIdx = std::clamp(ts.activePresetIdx, 0, maxPresetIdx);
    state.subToolCategory = ts.subToolCategory;
    state.lastPencilPresetIdx = std::clamp(ts.lastPencilPresetIdx, 0, maxPresetIdx);
    state.lastPenPresetIdx = std::clamp(ts.lastPenPresetIdx, 0, maxPresetIdx);
    state.lastBrushPresetIdx = std::clamp(ts.lastBrushPresetIdx, 0, maxPresetIdx);
    state.lastEraserPresetIdx = std::clamp(ts.lastEraserPresetIdx, 0, maxPresetIdx);
    for (int i = 0; i < 3; ++i) {
        state.colorSRGB[i] = ts.colorSRGB[i];
        state.secondaryColorSRGB[i] = ts.secondaryColorSRGB[i];
        state.canvasBgSRGB[i] = ts.canvasBgSRGB[i];
    }
    state.showCanvasBg = ts.showCanvasBg;
    state.colorHue = ts.colorHue;
    state.colorSat = ts.colorSat;
    state.colorVal = ts.colorVal;
    const size_t savedPresetCount = ts.customPresetBrushes.size();
    if (savedPresetCount == 9 || savedPresetCount == 10) {
        for (size_t i = 0; i < savedPresetCount; ++i) state.customPresetBrushes[i] = ts.customPresetBrushes[i];
        state.customPresetsInitialized = true;
        const auto& defaultPresets = canvas::features::studioBrushPresets();
        // Projects saved before Ballpoint Pen existed have only 9 entries; seed the new
        // preset from its bundled default instead of leaving it default-constructed.
        for (size_t i = savedPresetCount; i < defaultPresets.size(); ++i) {
            canvas::features::applyPresetToBrush(defaultPresets[i], state.customPresetBrushes[i]);
        }
        // Older projects saved HB Sketch without the bundled custom tip; attach it now
        // while keeping the project's own size/opacity settings.
        if (state.customPresetBrushes[0].customTip == nullptr &&
            defaultPresets[0].customTip != nullptr) {
            canvas::BrushSettings& hb = state.customPresetBrushes[0];
            const float savedSize = hb.size;
            const bool oldDefaultSize = std::abs(savedSize - 10.0f) < 0.01f ||
                                        std::abs(savedSize - 4.0f) < 0.01f;
            canvas::features::applyPresetToBrush(defaultPresets[0], hb);
            if (!oldDefaultSize) hb.size = savedSize;
        }
        // Project files do not serialize tip/texture bitmaps, so reattach the Ballpoint
        // Pen tip and pattern the same way while keeping the project's own settings.
        if (state.customPresetBrushes[9].customTip == nullptr &&
            defaultPresets[9].customTip != nullptr) {
            state.customPresetBrushes[9].customTip = defaultPresets[9].customTip;
        }
        if (state.customPresetBrushes[9].texture == nullptr &&
            defaultPresets[9].texture != nullptr) {
            canvas::BrushSettings& bp = state.customPresetBrushes[9];
            bp.texture = defaultPresets[9].texture;
            bp.textureDepthPct = defaultPresets[9].textureDepthPct;
            bp.textureMinDepthPct = defaultPresets[9].textureMinDepthPct;
            bp.textureDepthControl = defaultPresets[9].textureDepthControl;
            bp.textureDepthJitterPct = defaultPresets[9].textureDepthJitterPct;
            bp.textureFadeSteps = defaultPresets[9].textureFadeSteps;
            bp.textureBlendMode = defaultPresets[9].textureBlendMode;
            bp.textureBrightness = defaultPresets[9].textureBrightness;
            bp.textureContrast = defaultPresets[9].textureContrast;
            bp.textureInvert = defaultPresets[9].textureInvert;
            bp.textureEachTip = defaultPresets[9].textureEachTip;
        }
        state.brush = state.customPresetBrushes[static_cast<size_t>(state.activePresetIdx)];
    }
    state.syncColorFromSRGB();
    state.colorHistory = ts.colorHistory;
}

void CanvasApp::flushPendingGpuDabs()
{
    if (pendingGpuDabs_.empty()) return;
    canvas::Layer* target = doc.findLayerById(pendingGpuLayerId_);
    if (target) {
        auto onTouch = [&](const canvas::TileKey& tk) { doc.snapshotTileBeforeEdit(tk); };
        if (!renderer.stampDabsGPU(target->id, target->grid, pendingGpuDabs_, onTouch)) {
            for (const auto& rd : pendingGpuDabs_) {
                brushEngine.stampResolvedDab(target->grid, rd, onTouch);
            }
        }
    }
    pendingGpuDabs_.clear();
}

void CanvasApp::syncAllGpuStaleTiles()
{
    flushPendingGpuDabs();
    for (const auto& l : doc.layers()) {
        if (l) renderer.syncLayerTiles(l->id, l->grid);
    }
}

bool CanvasApp::saveDocTo(const std::string& path)
{
    syncAllGpuStaleTiles();
    canvas::ProjectToolState ts = exportToolState();
    const bool ok = canvas::atomicAutosaveICDraw(doc, state.camera, path, &ts);
    if (ok) lastAutosaveRevision = doc.revision();
    return ok;
}

bool CanvasApp::loadDocFrom(const std::string& path)
{
    pendingGpuDabs_.clear();
    canvas::ProjectToolState ts;
    if (!canvas::loadProjectICDraw(doc, state.camera, path, &ts)) return false;
    importToolState(ts);
    state.selectedImageLayerId = 0;
    state.selectedFrameId = 0;
    state.lastLayerBeforeSelection = 0;
    lastAutosaveRevision = doc.revision();
    return true;
}

bool CanvasApp::performUndo()
{
    cancelActiveSelectionEdit();
    syncAllGpuStaleTiles();
    renderer.invalidateStamps();
    const bool selectionOp = isSelectionTransformLabel(doc.peekUndoLabel());
    SelectionSnapshot snap;
    if (selectionOp && !selectionUndoSnapshots.empty()) snap = selectionUndoSnapshots.back();
    if (!doc.undo()) return false;
    if (selectionOp && !selectionUndoSnapshots.empty()) {
        selectionUndoSnapshots.pop_back();
        applySelectionSnapshot(snap, true);
        selectionRedoSnapshots.push_back(snap);
    }
    return true;
}

bool CanvasApp::performRedo()
{
    cancelActiveSelectionEdit();
    syncAllGpuStaleTiles();
    renderer.invalidateStamps();
    const bool selectionOp = isSelectionTransformLabel(doc.peekRedoLabel());
    SelectionSnapshot snap;
    if (selectionOp && !selectionRedoSnapshots.empty()) snap = selectionRedoSnapshots.back();
    if (!doc.redo()) return false;
    if (selectionOp && !selectionRedoSnapshots.empty()) {
        selectionRedoSnapshots.pop_back();
        applySelectionSnapshot(snap, false);
        selectionUndoSnapshots.push_back(snap);
    }
    return true;
}

float CanvasApp::getFbScale()
{
    return (io.DisplayFramebufferScale.x > 0.0f) ? io.DisplayFramebufferScale.x : 1.0f;
}

canvas::Vec2 CanvasApp::vpPhys()
{
    const float s = getFbScale();
    return {io.DisplaySize.x * s, io.DisplaySize.y * s};
}

void CanvasApp::usableViewportInset(float& leftInset, float& rightInset, float& topInset)
{
    leftInset = state.showLeftToolBar ? 40.0f : 0.0f;
    if (state.showLeftSubSidebar && state.activeTool != canvas::ToolKind::Frame) {
        leftInset += state.leftSubSidebarWidth;
    }
    rightInset = state.showRightDock ? state.layersPanelWidth : 0.0f;
    topInset = 58.0f;
}

void CanvasApp::fitRectToViewport(float cx, float cy, float w, float h)
{
    if (w <= 0.0f || h <= 0.0f) return;
    const float fb = getFbScale();
    float leftInset = 0.0f, rightInset = 0.0f, topInset = 0.0f;
    usableViewportInset(leftInset, rightInset, topInset);
    const float margin = 6.0f;
    const float availW = std::max(50.0f, io.DisplaySize.x - leftInset - rightInset - margin * 2.0f);
    const float availH = std::max(50.0f, io.DisplaySize.y - topInset - margin * 2.0f);
    state.camera.rotation = 0.0f;
    state.camera.flipX = false;
    state.camera.flipY = false;
    state.camera.setZoom(std::min((availW * fb) / w, (availH * fb) / h));
    const float targetX = (leftInset + margin + availW * 0.5f) * fb;
    const float targetY = (topInset + margin + availH * 0.5f) * fb;
    const canvas::Vec2 cur = state.camera.canvasToScreen({cx, cy}, vpPhys());
    state.camera.panByScreenDelta({targetX - cur.x, targetY - cur.y});
}

void CanvasApp::fitFrameToViewport(const canvas::Artboard& ab)
{
    fitRectToViewport(static_cast<float>(ab.x) + static_cast<float>(ab.width) * 0.5f,
                      static_cast<float>(ab.y) + static_cast<float>(ab.height) * 0.5f,
                      static_cast<float>(ab.width), static_cast<float>(ab.height));
}

int CanvasApp::selectedFrameIndex() const
{
    if (state.selectedFrameId == 0) return -1;
    for (size_t i = 0; i < doc.artboards().size(); ++i) {
        if (doc.artboards()[i].id == state.selectedFrameId) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void CanvasApp::selectFrame(int abIdx)
{
    if (abIdx < 0 || abIdx >= static_cast<int>(doc.artboards().size())) {
        state.selectedFrameId = 0;
        return;
    }
    rememberLayerBeforeSelection();
    deselectImageAndRestoreLayer();
    state.selection.clear();
    state.canvasBgSelected = false;
    state.selectedImageLayerId = 0;
    state.selectedFrameId = doc.artboards()[static_cast<size_t>(abIdx)].id;
}

void CanvasApp::enterFrame(int abIdx)
{
    if (abIdx < 0 || abIdx >= static_cast<int>(doc.artboards().size())) return;
    const auto& ab = doc.artboards()[static_cast<size_t>(abIdx)];
    rememberLayerBeforeSelection();
    deselectImageAndRestoreLayer();
    state.selection.clear();
    state.canvasBgSelected = false;
    state.selectedImageLayerId = 0;
    state.selectedFrameId = ab.id;
    doc.setActiveArtboardIndex(abIdx);
    const canvas::Layer* cur = doc.activeLayerPtr();
    if (!cur || cur->frameId != ab.id) {
        size_t topContent = doc.layers().size();
        size_t bgIdx = doc.layers().size();
        for (size_t i = doc.layers().size(); i > 0; --i) {
            const auto& l = doc.layers()[i - 1];
            if (!l || l->frameId != ab.id) continue;
            if (!l->isFrameBackground && topContent == doc.layers().size()) topContent = i - 1;
            if (l->isFrameBackground && bgIdx == doc.layers().size()) bgIdx = i - 1;
        }
        if (topContent < doc.layers().size()) doc.setActiveLayerIndex(topContent);
        else if (bgIdx < doc.layers().size()) doc.setActiveLayerIndex(bgIdx);
    }
    fitFrameToViewport(ab);
}

void CanvasApp::exitFrame()
{
    doc.setActiveArtboardIndex(-1);
    restoreLayerBeforeSelection();
    state.selectedImageLayerId = 0;
    state.selectedFrameId = 0;
    state.showRightDock = true;
}

size_t CanvasApp::createFrameWithBackground(const std::string& name, int32_t x, int32_t y,
                                         int32_t w, int32_t h)
{
    auto& ab = doc.addArtboard(name, x, y, w, h);
    state.selectedFrameId = ab.id;
    const float sr = state.showCanvasBg ? state.canvasBgSRGB[0] : 1.0f;
    const float sg = state.showCanvasBg ? state.canvasBgSRGB[1] : 1.0f;
    const float sb = state.showCanvasBg ? state.canvasBgSRGB[2] : 1.0f;
    // Adopt first so the background inserts below the adopted content.
    doc.adoptOverlappingLayersToFrame(ab);
    canvas::Layer* bg = canvas::addFrameBackgroundLayer(doc, ab,
        canvas::RGBA16F::fromLinear(canvas::srgbToLinear(sr), canvas::srgbToLinear(sg),
                                    canvas::srgbToLinear(sb), 1.0f));
    doc.recordFrameAdded(doc.artboards().size() - 1);
    // Draw on the topmost real content layer of the new frame when there
    // is one; the background is only the fallback active layer.
    size_t topContent = doc.layers().size();
    for (size_t i = doc.layers().size(); i > 0; --i) {
        const auto& l = doc.layers()[i - 1];
        if (l && l->frameId == ab.id && !l->isFrameBackground) { topContent = i - 1; break; }
    }
    if (topContent < doc.layers().size()) {
        doc.setActiveLayerIndex(topContent);
    } else if (bg) {
        for (size_t i = 0; i < doc.layers().size(); ++i) {
            if (doc.layers()[i] && doc.layers()[i]->id == bg->id) doc.setActiveLayerIndex(i);
        }
    }
    doc.markModified();
    return doc.artboards().size() - 1;
}

void CanvasApp::handleStudioActions(StudioActions& actions) {
    // Exports/saves/loads below read CPU pixels; make sure GPU-stamped
    // tiles are downloaded first (no-op when nothing is stamp-dirty).
    syncAllGpuStaleTiles();
    if (state.penCalibrationDirty) {
        persistSession();
        state.penCalibrationDirty = false;
    }

    if (state.frameSizesDirty) {
        persistSession();
        state.frameSizesDirty = false;
    }

    // Persist brush-library edits (rename/reorder/delete) and release deleted icon textures.
    if (state.brushLibraryDirty) {
        canvas::saveBrushLibrary(brushLibraryDir, state.importedBrushes);
        state.brushLibraryDirty = false;
    }
    for (const auto& fileName : state.pendingBrushFileRemove) {
        std::error_code ec;
        fs::remove(fs::path(brushLibraryDir) / fileName, ec);
    }
    state.pendingBrushFileRemove.clear();

    if (actions.wantNewDoc || actions.wantCloseDoc) {
        doc.resetAll();
        doc.markSaved();
        renderer.clearAllTileTextures();
        state.selection.clear();
        state.selectedImageLayerId = 0;
        state.selectedFrameId = 0;
        state.lastLayerBeforeSelection = 0;
        std::snprintf(state.projectPath, sizeof(state.projectPath), "Untitled.icdraw");
        state.hasNamedProject = false;
        state.showToast(actions.wantNewDoc ? "New infinite canvas" : "Closed document");
    }
    if (actions.wantOpenDialog) {
        std::string chosen = showOpenICDrawDialog();
        if (!chosen.empty() && loadDocFrom(chosen)) {
            std::snprintf(state.projectPath, sizeof(state.projectPath), "%s", chosen.c_str());
            state.hasNamedProject = true;
            state.addRecentFile(chosen);
            doc.markSaved();
            renderer.clearAllTileTextures();
            persistSession();
            state.showToast(std::string("Loaded ") + state.projectPath);
        }
    }
    if (!actions.wantOpenRecentPath.empty()) {
        if (loadDocFrom(actions.wantOpenRecentPath)) {
            std::snprintf(state.projectPath, sizeof(state.projectPath), "%s", actions.wantOpenRecentPath.c_str());
            state.hasNamedProject = true;
            state.addRecentFile(actions.wantOpenRecentPath);
            doc.markSaved();
            renderer.clearAllTileTextures();
            persistSession();
            state.showToast(std::string("Loaded ") + state.projectPath);
        } else {
            state.showToast(std::string("Error loading ") + actions.wantOpenRecentPath);
        }
    }
    if (actions.wantUndo && performUndo()) state.showToast("Undo");
    if (actions.wantRedo && performRedo()) state.showToast("Redo");
    if (actions.wantSaveAsDialog) {
        std::string chosen = showSaveICDrawDialog(state.projectPath);
        if (!chosen.empty() && saveDocTo(chosen)) {
            std::snprintf(state.projectPath, sizeof(state.projectPath), "%s", chosen.c_str());
            state.hasNamedProject = true;
            state.addRecentFile(chosen);
            doc.markSaved();
            persistSession();
            state.showToast(std::string("Saved ") + state.projectPath);
        }
    }
    if (actions.wantSaveProject) {
        std::string target = state.hasNamedProject
            ? std::string(state.projectPath)
            : showSaveICDrawDialog(state.projectPath);
        if (!target.empty() && saveDocTo(target)) {
            std::snprintf(state.projectPath, sizeof(state.projectPath), "%s", target.c_str());
            state.hasNamedProject = true;
            state.addRecentFile(target);
            doc.markSaved();
            persistSession();
            state.showToast(std::string("Saved ") + state.projectPath);
        }
    }
    if (actions.wantLoadProject) {
        if (canvas::loadProjectICDraw(doc, state.camera, state.projectPath)) {
            doc.markSaved();
            state.selectedImageLayerId = 0;
            state.lastLayerBeforeSelection = 0;
            renderer.clearAllTileTextures();
            state.showToast(std::string("Loaded ") + state.projectPath);
        } else {
            state.showToast(std::string("Error loading ") + state.projectPath);
        }
    }
    if (actions.wantEnterFrame && actions.enterFrameIdx >= 0 &&
        actions.enterFrameIdx < static_cast<int>(doc.artboards().size())) {
        enterFrame(actions.enterFrameIdx);
    }
    if (actions.wantExitFrame) {
        exitFrame();
        state.showToast("Exited frame");
    }
    if (actions.wantFitFrame && actions.fitFrameIdx >= 0 &&
        actions.fitFrameIdx < static_cast<int>(doc.artboards().size())) {
        fitFrameToViewport(doc.artboards()[static_cast<size_t>(actions.fitFrameIdx)]);
    }
    if (actions.wantCreateFrame) {
        const canvas::Vec2 center = state.camera.screenToCanvas({vpPhys().x * 0.5f, vpPhys().y * 0.5f}, vpPhys());
        const int32_t fx = static_cast<int32_t>(std::round(center.x - actions.newFrameW * 0.5f));
        const int32_t fy = static_cast<int32_t>(std::round(center.y - actions.newFrameH * 0.5f));
        std::string fname = actions.newFrameName.empty()
            ? ("Frame " + std::to_string(doc.artboards().size() + 1))
            : actions.newFrameName;
        rememberLayerBeforeSelection();
        const size_t newIdx = createFrameWithBackground(fname, fx, fy,
                                                        actions.newFrameW, actions.newFrameH);
        state.selectedImageLayerId = 0;
        state.showToast("Created " + fname);
        // Close the picker and focus on the new frame.
        state.showRightDock = false;
        fitFrameToViewport(doc.artboards()[newIdx]);
    }
    // Removed background exports as transparent (PNG/WebP keep alpha;
    // JPEG/PDF flatten onto the exporters' white fallback).
    const float* exportBg = state.showCanvasBg ? state.canvasBgSRGB : nullptr;
    if (actions.wantExportArtboard) {
        int abIdx = actions.exportArtboardIdx;
        if (abIdx < 0 || abIdx >= static_cast<int>(doc.artboards().size())) {
            abIdx = doc.activeArtboardIndex();
        }
        if (abIdx < 0 || abIdx >= static_cast<int>(doc.artboards().size())) {
            abIdx = selectedFrameIndex();
        }
        if (abIdx >= 0 && abIdx < static_cast<int>(doc.artboards().size())) {
            const auto& ab = doc.artboards()[static_cast<size_t>(abIdx)];
            std::string outPath = showExportFileDialog(ab.name.c_str(), actions.exportFormat);
            if (!outPath.empty()) {
                if (canvas::exportArtboardImage(doc, static_cast<size_t>(abIdx), outPath,
                                                actions.exportFormat, actions.exportQuality,
                                                exportBg, actions.exportScale)) {
                    state.showToast("Exported " + outPath);
                } else {
                    state.showToast("Export frame failed");
                }
            }
        } else {
            state.showToast("Select a frame to export");
        }
    }
    if (actions.wantExportAllArtboards) {
        const char* ext = (actions.exportFormat == canvas::ExportImageFormat::JPEG) ? ".jpg" :
                          (actions.exportFormat == canvas::ExportImageFormat::PDF)  ? ".pdf" :
                          (actions.exportFormat == canvas::ExportImageFormat::WebP) ? ".webp" : ".png";
        size_t count = 0;
        for (size_t i = 0; i < doc.artboards().size(); ++i) {
            std::string p = "artboard_" + std::to_string(i + 1) + ext;
            if (canvas::exportArtboardImage(doc, i, p, actions.exportFormat, actions.exportQuality,
                                            exportBg, actions.exportScale)) count++;
        }
        state.showToast(count > 0 ? ("Exported " + std::to_string(count) + " artboards") : "No artboards to export");
    }
    if (actions.wantExportFullCanvas) {
        std::string outPath = showExportFileDialog("canvas", actions.exportFormat);
        if (!outPath.empty()) {
            if (canvas::exportFullCanvasImage(doc, outPath, actions.exportFormat,
                                              actions.exportQuality, exportBg, actions.exportScale)) {
                state.showToast("Exported " + outPath);
            } else {
                state.showToast("Export full canvas failed (canvas empty)");
            }
        }
    }
    if (actions.wantExportViewport) {
        std::string outPath = showExportFileDialog("viewport", actions.exportFormat);
        if (!outPath.empty()) {
            const canvas::Vec2 vp = vpPhys();
            if (canvas::exportViewportImage(doc, state.camera,
                                            static_cast<int>(std::round(vp.x)),
                                            static_cast<int>(std::round(vp.y)),
                                            exportBg, outPath,
                                            actions.exportFormat, actions.exportQuality,
                                            actions.exportScale)) {
                state.showToast("Exported " + outPath);
            } else {
                state.showToast("Export viewport failed");
            }
        }
    }
    if (actions.wantImportBrushes) {
        const std::string brushPath = showBrushImportDialog();
        if (!brushPath.empty()) {
            auto imported = canvas::features::importBrushFile(brushPath);
            if (imported.empty()) {
                state.showToast("No brushes found in " + brushPath);
            } else {
                // Re-importing a brush refreshes its library entry in place
                // instead of stacking a same-name duplicate (whose stale
                // persisted tip the user might keep selecting).
                int firstNew = -1;
                for (auto& brush : imported) {
                    size_t insertAt = state.importedBrushes.size();
                    for (size_t i = 0; i < state.importedBrushes.size();) {
                        if (state.importedBrushes[i].name == brush.name) {
                            if (insertAt == state.importedBrushes.size()) insertAt = i;
                            std::error_code ec;
                            for (const auto& f : state.importedBrushes[i].tipFiles)
                                fs::remove(fs::path(brushLibraryDir) / f, ec);
                            if (!state.importedBrushes[i].iconFile.empty())
                                fs::remove(fs::path(brushLibraryDir) / state.importedBrushes[i].iconFile, ec);
                            if (!state.importedBrushes[i].textureFile.empty())
                                fs::remove(fs::path(brushLibraryDir) / state.importedBrushes[i].textureFile, ec);
                            if (!state.importedBrushes[i].dualTipFile.empty())
                                fs::remove(fs::path(brushLibraryDir) / state.importedBrushes[i].dualTipFile, ec);
                            state.importedBrushes.erase(state.importedBrushes.begin() + static_cast<ptrdiff_t>(i));
                        } else {
                            ++i;
                        }
                    }
                    canvas::BrushLibraryEntry entry;
                    entry.id = nextBrushId++;
                    entry.name = brush.name;
                    entry.settings = std::move(brush.settings);
                    canvas::persistBrushFiles(brushLibraryDir, entry);
                    if (firstNew < 0) firstNew = static_cast<int>(insertAt);
                    state.importedBrushes.insert(state.importedBrushes.begin() + static_cast<ptrdiff_t>(insertAt),
                                                 std::move(entry));
                }
                canvas::saveBrushLibrary(brushLibraryDir, state.importedBrushes);
                const float cr = state.brush.colorR;
                const float cg = state.brush.colorG;
                const float cb = state.brush.colorB;
                std::string tipInfo;
                if (firstNew >= 0 && firstNew < static_cast<int>(state.importedBrushes.size())) {
                    state.brush = state.importedBrushes[static_cast<size_t>(firstNew)].settings;
                    state.brush.colorR = cr;
                    state.brush.colorG = cg;
                    state.brush.colorB = cb;
                    state.brush.eraser = false;
                    state.activeTool = canvas::ToolKind::Brush;
                    state.activePresetIdx = -1;
                    state.activeImportedBrushIdx = firstNew;
                    // Imported brushes live only in Custom Brushes: land there.
                    state.customBrushMode = true;
                    state.showLeftSubSidebar = true;
                    const auto& s = state.brush;
                    const canvas::BrushTipBitmap* tip =
                        (!s.customTips.empty() && s.customTips.front()) ? s.customTips.front().get()
                        : (s.customTip ? s.customTip.get() : nullptr);
                    if (tip && tip->valid()) {
                        tipInfo = " — tip " + std::to_string(tip->width) + "x" + std::to_string(tip->height);
                    }
                }
                state.showToast("Imported " + std::to_string(imported.size()) + " brush(es)" + tipInfo);
            }
        }
    }
    if (actions.wantImportImage) {
        rememberLayerBeforeSelection();
        if (canvas::importImageAsLayer(doc, state.importPath, 0, 0)) {
            doc.recordLayerAdded(doc.layers().size() - 1);
            doc.setActiveArtboardIndex(-1);
            state.selectedFrameId = 0;
            state.selectedImageLayerId = doc.activeLayer().id;
            state.showToast("Imported image layer");
        } else {
            state.showToast(std::string("Import failed: ") + state.importPath);
        }
    }
    if (actions.wantApplyTransform && state.selection.active && !doc.hasActiveLayer()) {
        state.showToast("No layer selected — click a layer first");
        state.transformDX = state.transformDY = state.transformRotDeg = 0.0f;
        state.transformScale = 1.0f;
    }
    if (actions.wantApplyTransform && state.selection.active && doc.hasActiveLayer()) {
        canvas::Layer& active = doc.activeLayer();
        if (active.imageData.isImageLayer) {
            state.showToast("Use Select (V) to move or resize image layers");
        } else {
            const bool beforeActive = state.selection.active;
            int32_t beforeRect[4] = {0, 0, 0, 0};
            captureSelectionRect(beforeRect);
            const float dx = state.transformDX;
            const float dy = state.transformDY;
            const float scale = state.transformScale;
            const float angleRad = state.transformRotDeg * 3.14159265f / 180.0f;
            canvas::transformSelection(doc, state.selection, dx, dy, scale, angleRad);
            if (active.textData.isTextLayer) active.textData = canvas::TextLayerData{};
            const bool pureMove = std::abs(scale - 1.0f) < 0.001f && std::abs(angleRad) < 0.001f;
            if (pureMove) {
                state.selection.x += static_cast<int32_t>(std::llround(dx));
                state.selection.y += static_cast<int32_t>(std::llround(dy));
            } else {
                state.selection.clear();
            }
            doc.markAllCompositeDirty();
            doc.markModified();
            state.showToast("Transformed selection on the active layer");
            recordSelectionSnapshot(beforeActive, beforeRect);
        }
        state.transformDX = state.transformDY = state.transformRotDeg = 0.0f;
        state.transformScale = 1.0f;
    }
    if (actions.wantRasterizeActiveText && doc.hasActiveLayer()) {
        doc.beginTransaction("Edit Text Layer");
        doc.activeLayer().grid.forEachAllTiles([&](const canvas::TileKey& tk, const std::vector<canvas::RGBA16F>&) {
            doc.snapshotTileBeforeEdit(tk);
        });
        canvas::rasterizeTextLayer(doc.activeLayer());
        doc.activeLayer().grid.forEachAllTiles([&](const canvas::TileKey& tk, const std::vector<canvas::RGBA16F>&) {
            doc.snapshotTileBeforeEdit(tk);
        });
        doc.commitTransaction();
        doc.markAllCompositeDirty();
    }

    if (actions.wantMinimize) {
        SDL_MinimizeWindow(window);
    }
    if (actions.wantToggleMaximize) {
        if (SDL_GetWindowFlags(window) & SDL_WINDOW_MAXIMIZED) {
            SDL_RestoreWindow(window);
        } else {
            SDL_MaximizeWindow(window);
        }
    }
    if (actions.wantClose) {
        cancelActiveSelectionEdit();
        cancelFrameMove();
        running = false;
    }
}
} // namespace canvas::app
