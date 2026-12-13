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

bool CanvasApp::isPenRecentlyActive(Uint64 nowNs)
{
    return penInContact || (lastPenEventNs != 0 && nowNs >= lastPenEventNs && (nowNs - lastPenEventNs) < 250'000'000ULL);
}

void CanvasApp::stampWithSymmetry(const canvas::StrokeSample& s, bool isFirst)
{
    if (!doc.hasActiveLayer()) return;
    canvas::Layer& layer = doc.activeLayer();
    canvas::ClipRect clip = doc.activeClipRect();
    canvas::BrushSettings effBrush = state.brush;
    if (penEraserTipActive) effBrush.eraser = true;
    auto onTouch = [&](const canvas::TileKey& tk) { doc.snapshotTileBeforeEdit(tk); };
    // GPU compute stamping: collect resolved dabs (resolution side effects
    // identical to CPU stamping), then dispatch them into tile textures.
    // CPU pixels stay stale until download at stroke end / sync points.
    const bool gpuStamp = renderer.computeStampSupported();
    std::vector<canvas::BrushEngine::ResolvedDab> dabs;
    if (gpuStamp) {
        brushEngine.setDabSink([&](const canvas::BrushEngine::ResolvedDab& rd) { dabs.push_back(rd); });
    }
    if (state.symmetry.mode == canvas::SymmetryMode::None) {
        if (isFirst) {
            brushEngine.beginStroke(s);
            brushEngine.stampDab(layer.grid, effBrush, s.x, s.y, s.pressure, s.tiltX, s.tiltY,
                                 layer.alphaLock, clip, onTouch, s.barrelRad, s.hasBarrel, s.wheel, s.hasWheel);
        } else {
            brushEngine.strokeTo(layer.grid, effBrush, s, layer.alphaLock, clip, onTouch);
        }
    } else {
        if (isFirst) {
            lastSymSample = {s.x, s.y};
            for (const auto& p : state.symmetry.mirrorPoints(s.x, s.y)) {
                brushEngine.stampDab(layer.grid, effBrush, p.x, p.y, s.pressure, s.tiltX, s.tiltY,
                                     layer.alphaLock, clip, onTouch, s.barrelRad, s.hasBarrel, s.wheel, s.hasWheel);
            }
        } else {
            float dx = s.x - lastSymSample.x;
            float dy = s.y - lastSymSample.y;
            float dist = std::sqrt(dx * dx + dy * dy);
            float step = std::max(1.0f, effBrush.size * std::clamp(effBrush.spacing, 0.05f, 1.0f));
            int n = std::max(1, static_cast<int>(std::ceil(dist / step)));
            for (int i = 1; i <= n; ++i) {
                float t = static_cast<float>(i) / static_cast<float>(n);
                float ix = lastSymSample.x + dx * t;
                float iy = lastSymSample.y + dy * t;
                for (const auto& p : state.symmetry.mirrorPoints(ix, iy)) {
                    brushEngine.stampDab(layer.grid, effBrush, p.x, p.y, s.pressure, s.tiltX, s.tiltY,
                                         layer.alphaLock, clip, onTouch, s.barrelRad, s.hasBarrel, s.wheel, s.hasWheel);
                }
            }
            lastSymSample = {s.x, s.y};
        }
    }
    if (gpuStamp) {
        brushEngine.setDabSink(nullptr);
        if (!dabs.empty()) {
            if (!pendingGpuDabs_.empty() && pendingGpuLayerId_ != layer.id) {
                flushPendingGpuDabs();
            }
            pendingGpuLayerId_ = layer.id;
            pendingGpuDabs_.insert(pendingGpuDabs_.end(), dabs.begin(), dabs.end());
            if (pendingGpuDabs_.size() >= 64) {
                flushPendingGpuDabs();
            }
        }
    }
}

void CanvasApp::beginCanvasPointer(float sx, float sy, bool isMiddleButton, bool isLeftOrPen, bool /*fromPen*/,
                                   int clickCount)
{
    lastPointerScreen = {sx, sy};
    const float fb = getFbScale();
    canvas::Vec2 cp = state.camera.screenToCanvas({sx * fb, sy * fb}, vpPhys());
    state.cursorCanvasPos = cp;
    if (ctrlHeld && spaceHeld && isLeftOrPen) {
        isZooming = true;
        state.zoomAnchorScreen = {sx, sy};
        state.isScrubZooming = true;
    } else if (isMiddleButton || spaceHeld || state.activeTool == canvas::ToolKind::Pan) {
        isPanning = true;
    } else if (isLeftOrPen) {
        const bool activeLayerIsImage = doc.hasActiveLayer() && doc.activeLayer().imageData.isImageLayer;
        const bool isPaintTool = state.activeTool == canvas::ToolKind::Brush ||
                                 state.activeTool == canvas::ToolKind::Eraser ||
                                 state.activeTool == canvas::ToolKind::Fill ||
                                 state.activeTool == canvas::ToolKind::MagicFill ||
                                 state.activeTool == canvas::ToolKind::Line ||
                                 state.activeTool == canvas::ToolKind::Rect ||
                                 state.activeTool == canvas::ToolKind::Ellipse;
        if (!doc.hasActiveLayer() && isPaintTool) {
            state.showToast(doc.layers().empty()
                                ? "No layer to draw on — add a layer with + in the Layers panel"
                                : "No layer selected — click a layer to draw on it");
        } else if (activeLayerIsImage && isPaintTool) {
            // Image layers keep their source pixels for move/scale, so painting into them is disabled.
            state.showToast("Image layer: use Select (V) to move it, or add a layer to draw");
        } else if (state.activeTool == canvas::ToolKind::Brush || state.activeTool == canvas::ToolKind::Eraser) {
            beginBrushStroke(cp);
        } else if (state.activeTool == canvas::ToolKind::Eyedropper) {
            beginEyedropper(cp);
        } else if (state.activeTool == canvas::ToolKind::Fill) {
            beginFill(cp);
        } else if (state.activeTool == canvas::ToolKind::Text) {
            beginTextLayer(cp);
        } else if (state.activeTool == canvas::ToolKind::Select) {
            beginSelectTool(cp, sx, sy, fb, clickCount);
        } else if (state.activeTool == canvas::ToolKind::SelectRect ||
                   state.activeTool == canvas::ToolKind::Transform) {
            beginTransformTool(cp, sx, sy, fb);
        } else if (state.activeTool == canvas::ToolKind::Frame) {
            beginFrameTool(cp, fb, clickCount);
        } else if (state.activeTool == canvas::ToolKind::MagicFill) {
            beginMagicFill(cp, sx, sy);
        } else if (state.activeTool == canvas::ToolKind::Line ||
                   state.activeTool == canvas::ToolKind::Rect ||
                   state.activeTool == canvas::ToolKind::Ellipse ||
                   state.activeTool == canvas::ToolKind::SelectLasso) {
            beginShapeDrag(cp);
        }
    }
    pointerBusy = isPainting || isPanning || isZooming || isMovingSelection || isScalingSelection ||
                  state.isDraggingPreview || magicFillTuningActive || (selectDragMode != SelectDragMode::None);
}

void CanvasApp::beginBrushStroke(const canvas::Vec2& cp)
{
    isPainting = true;
    bool effEraser = state.brush.eraser || penEraserTipActive;
    doc.beginTransaction(effEraser ? "Erase" : "Brush Stroke");
    canvas::StrokeSample s{cp.x, cp.y, state.lastPressure, state.lastTiltX, state.lastTiltY,
                           state.lastBarrelRad, state.hasBarrel,
                           state.lastWheel, state.hasWheel};
    stampWithSymmetry(s, true);
}

void CanvasApp::beginEyedropper(const canvas::Vec2& cp)
{
    syncAllGpuStaleTiles();
    float r, g, b, a;
    doc.sampleCompositedLinear(static_cast<int32_t>(std::floor(cp.x)),
                               static_cast<int32_t>(std::floor(cp.y)), r, g, b, a);
    if (a > 0.01f) {
        state.colorSRGB[0] = canvas::linearToSrgb(r);
        state.colorSRGB[1] = canvas::linearToSrgb(g);
        state.colorSRGB[2] = canvas::linearToSrgb(b);
        state.syncColorFromSRGB();
        state.recordColorHistory(state.colorSRGB);
        ImGui::ColorConvertRGBtoHSV(state.colorSRGB[0], state.colorSRGB[1], state.colorSRGB[2],
                                    state.colorHue, state.colorSat, state.colorVal);
        state.colorHue *= 360.0f;
        state.showToast("Sampled color");
    }
}

void CanvasApp::beginFill(const canvas::Vec2& cp)
{
    size_t n = canvas::floodFill(doc, static_cast<int32_t>(std::floor(cp.x)),
                                 static_cast<int32_t>(std::floor(cp.y)),
                                 state.brush.colorR, state.brush.colorG, state.brush.colorB,
                                 state.brush.opacity, state.fillTolerance);
    state.showToast("Filled " + std::to_string(n) + " px");
}

void CanvasApp::beginTextLayer(const canvas::Vec2& cp)
{
    auto& tl = doc.addLayer("Text Layer");
    const int abIdx = doc.activeArtboardIndex();
    if (abIdx >= 0 && abIdx < static_cast<int>(doc.artboards().size())) {
        tl.frameId = doc.artboards()[static_cast<size_t>(abIdx)].id;
    }
    tl.textData.isTextLayer = true;
    tl.textData.text = "Studio Note";
    tl.textData.x = cp.x;
    tl.textData.y = cp.y;
    tl.textData.fontSize = 42.0f;
    tl.textData.colorSRGB[0] = state.colorSRGB[0];
    tl.textData.colorSRGB[1] = state.colorSRGB[1];
    tl.textData.colorSRGB[2] = state.colorSRGB[2];
    canvas::rasterizeTextLayer(tl);
    doc.recordLayerAdded(doc.layers().size() - 1);
    doc.markAllCompositeDirty();
    state.showToast("Created editable text layer");
}

void CanvasApp::beginSelectTool(const canvas::Vec2& cp, float sx, float sy, float fb, int clickCount)
{
    selectDragMode = SelectDragMode::None;
    selectHandleIdx = -1;

    float bx = 0.0f, by = 0.0f, bw = 0.0f, bh = 0.0f;
    bool isFrame = false;
    const bool hasBox = getSelectedBox(bx, by, bw, bh, isFrame);
    auto currentFrameIdx = [&]() -> int {
        const int activeIdx = doc.activeArtboardIndex();
        if (activeIdx >= 0 && activeIdx < static_cast<int>(doc.artboards().size())) return activeIdx;
        return selectedFrameIndex();
    };

    // 1. Handles of the current selection always win, so resizing never accidentally selects something else.
    if (hasBox) {
        const canvas::Vec2 vp = vpPhys();
        auto c2sScreen = [&](float cx, float cy) -> canvas::Vec2 {
            canvas::Vec2 p = state.camera.canvasToScreen({cx, cy}, vp);
            return {p.x / fb, p.y / fb};
        };
        const canvas::Vec2 handles[8] = {
            c2sScreen(bx, by),
            c2sScreen(bx + bw * 0.5f, by),
            c2sScreen(bx + bw, by),
            c2sScreen(bx + bw, by + bh * 0.5f),
            c2sScreen(bx + bw, by + bh),
            c2sScreen(bx + bw * 0.5f, by + bh),
            c2sScreen(bx, by + bh),
            c2sScreen(bx, by + bh * 0.5f)
        };
        for (int hi = 0; hi < 8; ++hi) {
            if (std::abs(sx - handles[hi].x) <= 8.0f && std::abs(sy - handles[hi].y) <= 8.0f) {
                selectDragMode = SelectDragMode::Handle;
                selectHandleIdx = hi;
                selectTargetIsFrame = isFrame;
                selectDragOriginCanvas = cp;
                selectOrigX = bx; selectOrigY = by; selectOrigW = bw; selectOrigH = bh;
                if (isFrame) {
                    const int abIdx = currentFrameIdx();
                    if (abIdx >= 0 && abIdx < static_cast<int>(doc.artboards().size())) {
                        xformFrameBefore = doc.artboards()[static_cast<size_t>(abIdx)];
                        xformFrameId = xformFrameBefore.id;
                        state.selectedImageLayerId = 0;
                    }
                } else if (canvas::Layer* imgLayer = selectedImageLayer()) {
                    const auto& img = imgLayer->imageData;
                    xformImageLayerId = imgLayer->id;
                    xformImgBeforeX = img.x; xformImgBeforeY = img.y;
                    xformImgBeforeW = img.width; xformImgBeforeH = img.height;
                    beginImageGpuPreview(img);
                }
                break;
            }
        }
    }

    // 2. Images are hit-tested regardless of the active layer or frame, so they are always selectable.
    if (selectDragMode == SelectDragMode::None && doc.activeArtboardIndex() < 0) {
        for (size_t i = doc.layers().size(); i > 0; --i) {
            const auto& l = doc.layers()[i - 1];
            if (!l->visible || !l->imageData.isImageLayer) continue;
            const auto& img = l->imageData;
            if (cp.x >= img.x && cp.x <= img.x + img.width &&
                cp.y >= img.y && cp.y <= img.y + img.height) {
                rememberLayerBeforeSelection();
                state.selection.clear();
                doc.setActiveArtboardIndex(-1);
                state.selectedFrameId = 0;
                doc.setActiveLayerIndex(i - 1);
                state.selectedImageLayerId = l->id;
                selectDragMode = SelectDragMode::Move;
                selectTargetIsFrame = false;
                selectDragOriginCanvas = cp;
                selectOrigX = img.x; selectOrigY = img.y;
                selectOrigW = img.width; selectOrigH = img.height;
                xformImageLayerId = l->id;
                xformImgBeforeX = img.x; xformImgBeforeY = img.y;
                xformImgBeforeW = img.width; xformImgBeforeH = img.height;
                beginImageGpuPreview(img);
                state.showRightDock = true;
                break;
            }
        }
    }

    // 3. Click inside the current frame/image box: double-click enters a selected frame;
    // single-click moves the box.
    if (selectDragMode == SelectDragMode::None && hasBox &&
        cp.x >= bx && cp.x <= bx + bw && cp.y >= by && cp.y <= by + bh) {
        if (isFrame && clickCount >= 2 && doc.activeArtboardIndex() < 0) {
            const int abIdx = currentFrameIdx();
            if (abIdx >= 0) enterFrame(abIdx);
            return;
        }
        selectDragMode = SelectDragMode::Move;
        selectTargetIsFrame = isFrame;
        selectDragOriginCanvas = cp;
        selectOrigX = bx; selectOrigY = by; selectOrigW = bw; selectOrigH = bh;
        if (isFrame) {
            const int abIdx = currentFrameIdx();
            if (abIdx >= 0 && abIdx < static_cast<int>(doc.artboards().size())) {
                xformFrameBefore = doc.artboards()[static_cast<size_t>(abIdx)];
                xformFrameId = xformFrameBefore.id;
                state.selectedImageLayerId = 0;
            }
        } else if (canvas::Layer* imgLayer = selectedImageLayer()) {
            const auto& img = imgLayer->imageData;
            xformImageLayerId = imgLayer->id;
            xformImgBeforeX = img.x; xformImgBeforeY = img.y;
            xformImgBeforeW = img.width; xformImgBeforeH = img.height;
            beginImageGpuPreview(img);
        }
    }

    // 4. Frames are hit-tested on the root canvas: single-click selects (and can drag),
    // double-click enters/opens the frame.
    if (selectDragMode == SelectDragMode::None && doc.activeArtboardIndex() < 0) {
        bool hit = false;
        for (size_t i = doc.artboards().size(); i > 0; --i) {
            const auto& ab = doc.artboards()[i - 1];
            if (cp.x >= ab.x && cp.x <= ab.x + ab.width &&
                cp.y >= ab.y && cp.y <= ab.y + ab.height) {
                const int hitIdx = static_cast<int>(i - 1);
                if (clickCount >= 2) {
                    enterFrame(hitIdx);
                } else {
                    selectFrame(hitIdx);
                    selectDragMode = SelectDragMode::Move;
                    selectTargetIsFrame = true;
                    selectDragOriginCanvas = cp;
                    selectOrigX = static_cast<float>(ab.x);
                    selectOrigY = static_cast<float>(ab.y);
                    selectOrigW = static_cast<float>(ab.width);
                    selectOrigH = static_cast<float>(ab.height);
                    xformFrameBefore = ab;
                    xformFrameId = ab.id;
                }
                hit = true;
                break;
            }
        }
        if (!hit) {
            state.selectedFrameId = 0;
            state.selectedImageLayerId = 0;
            restoreLayerBeforeSelection();
        }
    }
}

void CanvasApp::beginTransformTool(const canvas::Vec2& cp, float sx, float sy, float fb)
{
    bool started = false;
    if (state.selection.active && !state.selection.mask.empty() &&
        state.selection.lassoPoints.empty()) {
        const float baseCx = static_cast<float>(state.selection.x) +
                             static_cast<float>(state.selection.w) * 0.5f;
        const float baseCy = static_cast<float>(state.selection.y) +
                             static_cast<float>(state.selection.h) * 0.5f;
        const float startCx = baseCx + state.transformDX;
        const float startCy = baseCy + state.transformDY;
        const float startHw = static_cast<float>(state.selection.w) * 0.5f * state.transformScale;
        const float startHh = static_cast<float>(state.selection.h) * 0.5f * state.transformScale;
        const float rot = state.transformRotDeg * 3.14159265f / 180.0f;
        const float cR = std::cos(rot), sR = std::sin(rot);
        auto selToScreen = [&](float lx, float ly) -> canvas::Vec2 {
            canvas::Vec2 p = state.camera.canvasToScreen(
                {startCx + lx * cR - ly * sR, startCy + lx * sR + ly * cR}, vpPhys());
            return {p.x / fb, p.y / fb};
        };
        const canvas::Vec2 hs[8] = {
            selToScreen(-startHw, -startHh),
            selToScreen(0.0f, -startHh),
            selToScreen(startHw, -startHh),
            selToScreen(startHw, 0.0f),
            selToScreen(startHw, startHh),
            selToScreen(0.0f, startHh),
            selToScreen(-startHw, startHh),
            selToScreen(-startHw, 0.0f)
        };
        int hitHandle = -1;
        for (int hi = 0; hi < 8; ++hi) {
            if (std::abs(sx - hs[hi].x) <= 8.0f && std::abs(sy - hs[hi].y) <= 8.0f) {
                hitHandle = hi;
                break;
            }
        }
        if (hitHandle >= 0) {
            if (startSelectionLift()) {
                isScalingSelection = true;
                selectionScaleHandle = hitHandle;
                selScaleOrigCenterX = startCx;
                selScaleOrigCenterY = startCy;
                selScaleOrigW = static_cast<float>(state.selection.w) * state.transformScale;
                selScaleOrigH = static_cast<float>(state.selection.h) * state.transformScale;
                selScaleStartScale = state.transformScale;
                const float ax[8] = {startCx + startHw, startCx, startCx - startHw, startCx - startHw,
                                     startCx - startHw, startCx, startCx + startHw, startCx + startHw};
                const float ay[8] = {startCy + startHh, startCy + startHh, startCy + startHh, startCy,
                                     startCy - startHh, startCy - startHh, startCy - startHh, startCy};
                selScaleAnchorX = ax[hitHandle];
                selScaleAnchorY = ay[hitHandle];
                state.transformDX = startCx - baseCx;
                state.transformDY = startCy - baseCy;
            } else {
                state.showToast("No paintable pixels on the active layer (use Select for images)");
                state.selection.clear();
            }
            started = true;
        } else if (cp.x >= state.selection.x && cp.x <= state.selection.x + state.selection.w &&
                   cp.y >= state.selection.y && cp.y <= state.selection.y + state.selection.h) {
            // Drag inside an existing selection to move the active layer's pixels.
            if (startSelectionLift()) {
                isMovingSelection = true;
                selectionMoveStart = cp;
                selectionMoveStartDX = state.transformDX;
                selectionMoveStartDY = state.transformDY;
            } else {
                state.showToast("No paintable pixels on the active layer (use Select for images)");
                state.selection.clear();
            }
            started = true;
        }
    }
    if (!started) {
        state.transformDX = state.transformDY = state.transformRotDeg = 0.0f;
        state.transformScale = 1.0f;
        state.isDraggingPreview = true;
        state.dragStartCanvas = cp;
        state.dragEndCanvas = cp;
        state.pendingLasso.clear();
        state.pendingLasso.push_back(cp);
    }
}

void CanvasApp::beginFrameTool(const canvas::Vec2& cp, float fb, int clickCount)
{
    // Grabbing an existing frame selects and moves/resizes it instead of
    // creating another one: inside the frame moves it, on its border resizes
    // it. Double-clicking inside an existing frame enters it. Only a drag
    // that starts off every frame creates a new frame.
    const float borderCanvas = 8.0f * fb / std::max(state.camera.physicalScale(), 1e-4f);
    canvas::FrameHit frameHit;
    const int hitIdx = canvas::hitTestFrame(doc.artboards(), cp.x, cp.y, borderCanvas, frameHit);
    if (hitIdx >= 0) {
        if (clickCount >= 2 && frameHit.kind == canvas::FrameHitKind::Inside && doc.activeArtboardIndex() < 0) {
            enterFrame(hitIdx);
            return;
        }
        selectFrame(hitIdx);
        const canvas::Artboard& ab = doc.artboards()[static_cast<size_t>(hitIdx)];
        xformFrameBefore = ab;
        xformFrameId = ab.id;
        selectTargetIsFrame = true;
        selectDragOriginCanvas = cp;
        selectOrigX = static_cast<float>(ab.x);
        selectOrigY = static_cast<float>(ab.y);
        selectOrigW = static_cast<float>(ab.width);
        selectOrigH = static_cast<float>(ab.height);
        if (frameHit.kind == canvas::FrameHitKind::Border) {
            selectDragMode = SelectDragMode::Handle;
            selectHandleIdx = frameHit.handleIdx;
        } else {
            selectDragMode = SelectDragMode::Move;
            selectHandleIdx = -1;
        }
        state.selectedImageLayerId = 0;
    } else {
        state.isDraggingPreview = true;
        state.dragStartCanvas = cp;
        state.dragEndCanvas = cp;
        state.pendingLasso.clear();
        state.pendingLasso.push_back(cp);
    }
}

void CanvasApp::beginShapeDrag(const canvas::Vec2& cp)
{
    state.isDraggingPreview = true;
    state.dragStartCanvas = cp;
    state.dragEndCanvas = cp;
    state.pendingLasso.clear();
    state.pendingLasso.push_back(cp);
}

bool CanvasApp::getSelectedBox(float& bx, float& by, float& bw, float& bh, bool& isFrame)
{
    int abIdx = doc.activeArtboardIndex();
    if (abIdx < 0 || abIdx >= static_cast<int>(doc.artboards().size())) {
        abIdx = selectedFrameIndex();
    }
    if (abIdx >= 0 && abIdx < static_cast<int>(doc.artboards().size())) {
        const auto& ab = doc.artboards()[static_cast<size_t>(abIdx)];
        bx = static_cast<float>(ab.x);
        by = static_cast<float>(ab.y);
        bw = static_cast<float>(ab.width);
        bh = static_cast<float>(ab.height);
        isFrame = true;
        return true;
    }
    if (canvas::Layer* imgLayer = selectedImageLayer()) {
        const auto& img = imgLayer->imageData;
        bx = img.x;
        by = img.y;
        bw = img.width;
        bh = img.height;
        isFrame = false;
        return true;
    }
    return false;
}




} // namespace canvas::app
