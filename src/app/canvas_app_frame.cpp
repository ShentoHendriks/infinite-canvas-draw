#include "app/canvas_app.hpp"
#include "app/capture_demo.hpp"
#include "imgui_impl_sdlgpu3.h"
#include "imgui_impl_sdl3.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <vector>

namespace canvas::app {

namespace fs = std::filesystem;

Uint64 CanvasApp::updateBeforeFrame() {
    ctrlHeld = (SDL_GetModState() & SDL_KMOD_CTRL) != 0;
    state.isZoomShortcutHeld = (ctrlHeld && spaceHeld);
    state.selectionDragging = (isMovingSelection || isScalingSelection);
    state.selectionActiveHandle = isScalingSelection ? selectionScaleHandle : -1;
    state.transformBoxDragging = (selectDragMode != SelectDragMode::None);
    state.transformBoxActiveHandle = (selectDragMode == SelectDragMode::Handle) ? selectHandleIdx : -1;
    state.isScrubZooming = isZooming;
    state.isPanShortcutHeld = (spaceHeld && !ctrlHeld);
    state.isPanningActive = isPanning;

    Uint64 now = SDL_GetTicksNS();
    double dt = static_cast<double>(now - lastTick) / 1e9;
    lastTick = now;
    if (dt > 0.0001) state.fps = static_cast<float>(0.9 * state.fps + 0.1 * (1.0 / dt));
    if (state.statusToastTimer > 0.0f) state.statusToastTimer -= static_cast<float>(dt);
    // Background selection and layer selection are exclusive: if another
    // path (undo insert, add layer, import) made a layer active again,
    // drop the Background highlight.
    if (state.canvasBgSelected && doc.hasActiveLayer()) {
        state.canvasBgSelected = false;
    }
    if (state.selectedImageLayerId == 0 && doc.activeArtboardIndex() < 0) {
        rememberLayerBeforeSelection();
    }
    if (state.selectedImageLayerId != 0 && !selectedImageLayer()) {
        state.selectedImageLayerId = 0;
        restoreLayerBeforeSelection();
    }

    // Crash-safe periodic autosave every 60s when running interactively. Skip it when
    // nothing changed or while a pointer gesture is active, so it never stalls a stroke.
    if (captureDir.empty()) {
        autosaveAccum += dt;
        if (autosaveAccum >= 60.0 && !pointerBusy && !wetCommitPending &&
            doc.revision() != lastAutosaveRevision &&
            !hasLiftedSelection && !isMovingSelection && !isScalingSelection &&
            xformFrameId == 0) {
            autosaveAccum = 0.0;
            saveDocTo(autosavePath);
            persistSession();
        }
    }

    return now;
}

void CanvasApp::presentFrame() {
    std::string capturePath;
    if (!captureDir.empty()) {
        if (captureFrame == 2) {
            capturePath = (fs::path(captureDir) / "build_studio.bmp").string();
        } else if (captureFrame == 4) {
            state.rightDockTab = 2; // Layers & Background Color
        } else if (captureFrame == 6) {
            capturePath = (fs::path(captureDir) / "build_layers_paper.bmp").string();
        } else if (captureFrame == 8) {
            state.zenMode = true;
        } else if (captureFrame == 10) {
            capturePath = (fs::path(captureDir) / "build_zen.bmp").string();
        } else if (captureFrame == 11) {
            state.camera.x = 0.0f;
            state.camera.y = -40.0f;
            state.camera.zoom = 4.4f; // preserves the old 8.0 framing (was 8.0 with the 0.55 base scale)
        } else if (captureFrame == 13) {
            capturePath = (fs::path(captureDir) / "build_zoomed_pencil.bmp").string();
        } else if (captureFrame == 14) {
            // Frame tool: the right panel swaps Layers for the drawing
            // frame-size picker (seed one saved custom size for the shot;
            // capture mode never persists the session).
            state.camera.reset();
            state.activeTool = canvas::ToolKind::Frame;
            state.showRightDock = true;
            doc.addArtboard("Drawing page", -350, -225, 700, 450); // placed frame: grabbable
            canvas::addFrameBackgroundLayer(doc, doc.artboards().back(),
                canvas::RGBA16F::fromLinear(canvas::srgbToLinear(0.82f),
                                            canvas::srgbToLinear(0.88f),
                                            canvas::srgbToLinear(1.0f), 1.0f));
            canvas::addCustomFrameSize(state.customFrameSizes,
                                       canvas::makeCustomFrameSizePreset("Sketchbook spread", 4200, 2970));
        } else if (captureFrame == 15) {
            capturePath = (fs::path(captureDir) / "build_frame_picker.bmp").string();
        } else if (captureFrame == 16) {
            // Creation focus: picker closes, camera fits the new frame
            // (surroundings dimmed by the selected-frame overlay).
            state.showRightDock = false;
            if (!doc.artboards().empty()) fitFrameToViewport(doc.artboards().back());
        } else if (captureFrame == 17) {
            capturePath = (fs::path(captureDir) / "build_frame_focused.bmp").string();
        } else if (captureFrame == 18) {
            // Frame selected under Select: Layers panel shows the frame
            // section (Background swatch + Delete, no Export controls).
            state.activeTool = canvas::ToolKind::Select;
            state.showRightDock = true;
        } else if (captureFrame == 19) {
            capturePath = (fs::path(captureDir) / "build_frame_panel.bmp").string();
        } else if (captureFrame >= 20) {
            running = false;
        }
        captureFrame++;
    }

    // Removed background: preview the transparent canvas as mid-grey (so both
    // dark and white ink stay visible); exports above keep real transparency.
    const float bgRGBA[4] = {
        state.showCanvasBg ? state.canvasBgSRGB[0] : 0.62f,
        state.showCanvasBg ? state.canvasBgSRGB[1] : 0.62f,
        state.showCanvasBg ? state.canvasBgSRGB[2] : 0.62f,
        1.0f};
    // GPU compositing is used for documents whose layers the fixed-function
    // pipelines can express (Normal/Multiply/Screen/Add, no clipping mask,
    // no fill opacity, no layer styles, no solo). Everything else renders
    // through the CPU compositor. Image drags always use the GPU path so
    // the drag itself never stalls on CPU blending.
    const bool needsCpu = doc.needsCpuComposite();
    const bool useGpuLayers = imageGpuPreview || selectionGpuPreview || xformFrameId != 0 || !needsCpu;

    std::vector<canvas::GPULayerView> layers;
    const canvas::SparseTileGrid* composited = nullptr;
    if (useGpuLayers) {
        for (const auto& l : doc.layers()) {
            if (!l || !l->visible || l->opacity <= 0.001f) continue;
            const bool selectionHost = selectionGpuPreview && l->id == liftedSelectionLayerId;
            if (l->grid.tileCount() == 0 && !selectionHost) continue;
            canvas::GPULayerView view;
            view.layerId = l->id;
            view.grid = &l->grid;
            view.opacity = l->opacity;
            view.visible = true;
            view.blendMode = static_cast<int>(l->blendMode);
            if (imageGpuPreview && xformImageLayerId == l->id) {
                view.pivotX = imageGpuBaseX;
                view.pivotY = imageGpuBaseY;
                view.scaleX = std::max(0.01f, l->imageData.width / imageGpuBaseW);
                view.scaleY = std::max(0.01f, l->imageData.height / imageGpuBaseH);
                view.offsetX = l->imageData.x - imageGpuBaseX;
                view.offsetY = l->imageData.y - imageGpuBaseY;
            }
            if (xformFrameId != 0 && l->frameId == xformFrameId) {
                view.offsetX += static_cast<float>(pendingFrameDx);
                view.offsetY += static_cast<float>(pendingFrameDy);
            }
            layers.push_back(view);
            if (selectionHost) {
                canvas::GPULayerView preview;
                preview.layerId = selectionGpuLayerId;
                preview.grid = &selectionGpuGrid;
                preview.opacity = l->opacity;
                preview.visible = true;
                preview.blendMode = static_cast<int>(l->blendMode);
                preview.pivotX = static_cast<float>(state.selection.x) +
                                 static_cast<float>(state.selection.w) * 0.5f;
                preview.pivotY = static_cast<float>(state.selection.y) +
                                 static_cast<float>(state.selection.h) * 0.5f;
                preview.scaleX = std::max(0.01f, state.transformScale);
                preview.scaleY = preview.scaleX;
                preview.offsetX = state.transformDX;
                preview.offsetY = state.transformDY;
                layers.push_back(preview);
            }
        }
    }
    if (!useGpuLayers) {
        composited = &doc.compositeGrid();
        layers.push_back({999999ULL, composited, 1.0f, true});
    }

    // Keep per-layer GPU tiles warm while the CPU fallback is active, so the first GPU
    // frame never has to upload every tile at once.
    std::vector<canvas::GPULayerView> uploadLayers;
    const std::vector<canvas::GPULayerView>* uploadPtr = nullptr;
    if (!useGpuLayers) {
        for (const auto& l : doc.layers()) {
            if (!l || !l->visible || l->opacity <= 0.001f || l->grid.tileCount() == 0) continue;
            canvas::GPULayerView view;
            view.layerId = l->id;
            view.grid = &l->grid;
            view.opacity = l->opacity;
            view.visible = true;
            uploadLayers.push_back(view);
        }
        uploadPtr = &uploadLayers;
    }
    // Live stroke preview: drawn by the GPU while the dabs are still only
    // recorded. Also drains a pending commit a few dabs per frame after the
    // pointer lifts, so release never freezes on a long huge-brush stroke.
    if (wetCommitPending && doc.hasActiveLayer()) {
        canvas::BrushSettings effBrush = state.brush;
        if (penEraserTipActive) effBrush.eraser = true;
        canvas::Layer& layer = doc.activeLayer();
        canvas::ClipRect clip = doc.activeClipRect();
        auto onTouch = [&](const canvas::TileKey& tk) { doc.snapshotTileBeforeEdit(tk); };
        brushEngine.commitDeferredDabs(layer.grid, effBrush, layer.alphaLock, clip, onTouch, 2);
        if (brushEngine.pendingDeferredDabs() == 0) {
            wetCommitPending = false;
            brushEngine.endDeferredStroke();
            renderer.clearStrokePreview();
            doc.commitTransaction();
            doc.markAllCompositeDirty();
        }
    }
    if (brushEngine.deferringDabs() && doc.hasActiveLayer()) {
        std::vector<canvas::StrokePreviewDab> dabs;
        const auto& src = brushEngine.previewDabs();
        dabs.reserve(src.size());
        for (const auto& p : src) {
            canvas::StrokePreviewDab d;
            d.x = p.x;
            d.y = p.y;
            d.radius = p.radius;
            d.cosA = p.cosA;
            d.sinA = p.sinA;
            d.roundness = p.roundness;
            d.hardness = p.hardness;
            d.alpha = p.alpha;
            dabs.push_back(d);
        }
        const canvas::BrushSettings& b = state.brush;
        renderer.setStrokePreview(std::move(dabs), doc.activeLayer().id,
                                  b.eraser || penEraserTipActive, b.colorR, b.colorG, b.colorB);
    }

    renderer.renderFrame(window, state.camera, layers, bgRGBA, capturePath, uploadPtr);
}

} // namespace canvas::app
