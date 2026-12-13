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

void CanvasApp::moveCanvasPointer(float sx, float sy, bool /*fromPen*/)
{
    float dx = sx - lastPointerScreen.x;
    float dy = sy - lastPointerScreen.y;
    lastPointerScreen = {sx, sy};
    const float fb = getFbScale();
    const canvas::Vec2 vp = vpPhys();
    state.cursorCanvasPos = state.camera.screenToCanvas({sx * fb, sy * fb}, vp);
    if (isZooming) {
        float factor = std::pow(1.007f, dx);
        state.camera.zoomAtScreenPoint(factor, {state.zoomAnchorScreen.x * fb, state.zoomAnchorScreen.y * fb}, vp);
    } else if (isPanning) {
        state.camera.panByScreenDelta({dx * fb, dy * fb});
    } else if (isPainting) {
        canvas::StrokeSample s{state.cursorCanvasPos.x, state.cursorCanvasPos.y,
                               state.lastPressure, state.lastTiltX, state.lastTiltY,
                               state.lastBarrelRad, state.hasBarrel,
                               state.lastWheel, state.hasWheel};
        stampWithSymmetry(s, false);
    } else if (selectDragMode != SelectDragMode::None) {
        const float dcx = state.cursorCanvasPos.x - selectDragOriginCanvas.x;
        const float dcy = state.cursorCanvasPos.y - selectDragOriginCanvas.y;
        const bool shiftHeld = (SDL_GetModState() & SDL_KMOD_SHIFT) != 0;
        float nx = selectOrigX, ny = selectOrigY, nw = selectOrigW, nh = selectOrigH;
        if (selectDragMode == SelectDragMode::Move) {
            nx = selectOrigX + dcx;
            ny = selectOrigY + dcy;
        } else if (selectDragMode == SelectDragMode::Handle) {
            const bool leftEdge   = (selectHandleIdx == 0 || selectHandleIdx == 6 || selectHandleIdx == 7);
            const bool rightEdge  = (selectHandleIdx == 2 || selectHandleIdx == 3 || selectHandleIdx == 4);
            const bool topEdge    = (selectHandleIdx == 0 || selectHandleIdx == 1 || selectHandleIdx == 2);
            const bool bottomEdge = (selectHandleIdx == 4 || selectHandleIdx == 5 || selectHandleIdx == 6);
            if (leftEdge) {
                const float maxDx = selectOrigW - 16.0f;
                const float clampedDx = std::min(dcx, maxDx);
                nx = selectOrigX + clampedDx;
                nw = selectOrigW - clampedDx;
            } else if (rightEdge) {
                nw = std::max(16.0f, selectOrigW + dcx);
            }
            if (topEdge) {
                const float maxDy = selectOrigH - 16.0f;
                const float clampedDy = std::min(dcy, maxDy);
                ny = selectOrigY + clampedDy;
                nh = selectOrigH - clampedDy;
            } else if (bottomEdge) {
                nh = std::max(16.0f, selectOrigH + dcy);
            }

            if (shiftHeld && selectOrigW > 1.0f && selectOrigH > 1.0f) {
                const float aspect = selectOrigW / selectOrigH;
                const bool horizOnly = (selectHandleIdx == 3 || selectHandleIdx == 7);
                const bool vertOnly  = (selectHandleIdx == 1 || selectHandleIdx == 5);
                if (horizOnly) {
                    nh = std::max(16.0f, nw / aspect);
                    nw = nh * aspect;
                    ny = selectOrigY + (selectOrigH - nh) * 0.5f;
                } else if (vertOnly) {
                    nw = std::max(16.0f, nh * aspect);
                    nh = nw / aspect;
                    nx = selectOrigX + (selectOrigW - nw) * 0.5f;
                } else {
                    const float scaleX = nw / selectOrigW;
                    const float scaleY = nh / selectOrigH;
                    const float s = (std::abs(scaleX - 1.0f) >= std::abs(scaleY - 1.0f)) ? scaleX : scaleY;
                    nw = std::max(16.0f, selectOrigW * s);
                    nh = std::max(16.0f, selectOrigH * s);
                    if (nw < 16.0f) { nw = 16.0f; nh = nw / aspect; }
                    if (nh < 16.0f) { nh = 16.0f; nw = nh * aspect; }
                    if (leftEdge) nx = (selectOrigX + selectOrigW) - nw;
                    if (topEdge)  ny = (selectOrigY + selectOrigH) - nh;
                }
            }
        }
        if (selectTargetIsFrame) {
            int abIdx = -1;
            if (xformFrameId != 0) {
                for (size_t i = 0; i < doc.artboards().size(); ++i) {
                    if (doc.artboards()[i].id == xformFrameId) {
                        abIdx = static_cast<int>(i);
                        break;
                    }
                }
            }
            if (abIdx < 0) abIdx = doc.activeArtboardIndex();
            if (abIdx < 0) abIdx = selectedFrameIndex();
            if (abIdx >= 0 && abIdx < static_cast<int>(doc.artboards().size())) {
                auto& ab = doc.artboards()[static_cast<size_t>(abIdx)];
                int32_t newX = static_cast<int32_t>(std::round(nx));
                int32_t newY = static_cast<int32_t>(std::round(ny));
                {
                    // Keep the dragged frame's center inside the usable
                    // viewport: it can be pushed to the edge, never lost.
                    const float fbScale = getFbScale();
                    float li = 0.0f, ri = 0.0f, ti = 0.0f;
                    usableViewportInset(li, ri, ti);
                    const canvas::Vec2 center{static_cast<float>(newX) + nw * 0.5f,
                                              static_cast<float>(newY) + nh * 0.5f};
                    const canvas::Vec2 cs = state.camera.canvasToScreen(center, vp);
                    const float cMinX = li * fbScale;
                    const float cMaxX = std::max(cMinX, (io.DisplaySize.x - ri) * fbScale);
                    const float cMinY = ti * fbScale;
                    const float cMaxY = std::max(cMinY, io.DisplaySize.y * fbScale);
                    const float clX = std::clamp(cs.x, cMinX, cMaxX);
                    const float clY = std::clamp(cs.y, cMinY, cMaxY);
                    if (clX != cs.x || clY != cs.y) {
                        const canvas::Vec2 a = state.camera.screenToCanvas(cs, vp);
                        const canvas::Vec2 b = state.camera.screenToCanvas({clX, clY}, vp);
                        newX = static_cast<int32_t>(std::round(static_cast<float>(newX) + (b.x - a.x)));
                        newY = static_cast<int32_t>(std::round(static_cast<float>(newY) + (b.y - a.y)));
                    }
                }
                const int32_t frameDx = newX - ab.x;
                const int32_t frameDy = newY - ab.y;
                ab.x = newX;
                ab.y = newY;
                ab.width = std::clamp(static_cast<int32_t>(std::round(nw)), 16, 16384);
                ab.height = std::clamp(static_cast<int32_t>(std::round(nh)), 16, 16384);
                if (frameDx != 0 || frameDy != 0) {
                    // The renderer offsets the frame's layers live; commit the real translation
                    // once on release so layer data and undo stay exact.
                    pendingFrameDx += frameDx;
                    pendingFrameDy += frameDy;
                }
                doc.markModified();
                doc.markModified();
            }
        } else if (canvas::Layer* imgLayer = selectedImageLayer()) {
            auto& img = imgLayer->imageData;
            img.x = nx;
            img.y = ny;
            img.width = nw;
            img.height = nh;
            doc.markModified();
        }
    } else if (isMovingSelection) {
        state.transformDX = selectionMoveStartDX + (state.cursorCanvasPos.x - selectionMoveStart.x);
        state.transformDY = selectionMoveStartDY + (state.cursorCanvasPos.y - selectionMoveStart.y);
    } else if (isScalingSelection) {
        const bool hasX = (selectionScaleHandle != 1 && selectionScaleHandle != 5);
        const bool hasY = (selectionScaleHandle != 3 && selectionScaleHandle != 7);
        float factorX = 1.0f, factorY = 1.0f;
        if (hasX && selScaleOrigW > 0.5f) {
            factorX = std::abs(state.cursorCanvasPos.x - selScaleAnchorX) / selScaleOrigW;
        }
        if (hasY && selScaleOrigH > 0.5f) {
            factorY = std::abs(state.cursorCanvasPos.y - selScaleAnchorY) / selScaleOrigH;
        }
        float factor = 1.0f;
        if (hasX && hasY) factor = std::max(factorX, factorY);
        else if (hasX) factor = factorX;
        else if (hasY) factor = factorY;
        const float startScale = std::max(0.05f, selScaleStartScale);
        const float newScale = std::clamp(startScale * factor, 0.05f, 8.0f);
        const float ratio = newScale / startScale;
        const float newCx = selScaleAnchorX + (selScaleOrigCenterX - selScaleAnchorX) * ratio;
        const float newCy = selScaleAnchorY + (selScaleOrigCenterY - selScaleAnchorY) * ratio;
        const float baseCx = static_cast<float>(state.selection.x) + static_cast<float>(state.selection.w) * 0.5f;
        const float baseCy = static_cast<float>(state.selection.y) + static_cast<float>(state.selection.h) * 0.5f;
        state.transformScale = newScale;
        state.transformDX = newCx - baseCx;
        state.transformDY = newCy - baseCy;
    } else if (magicFillTuningActive) {
        updateMagicFillDrag(sx, sy);
    } else if (state.isDraggingPreview) {
        state.dragEndCanvas = state.cursorCanvasPos;
        if (state.activeTool == canvas::ToolKind::SelectLasso) {
            state.pendingLasso.push_back(state.cursorCanvasPos);
        } else if (state.activeTool == canvas::ToolKind::MagicFill) {
            if (state.pendingLasso.empty() ||
                std::hypot(state.cursorCanvasPos.x - state.pendingLasso.back().x,
                           state.cursorCanvasPos.y - state.pendingLasso.back().y) >= 1.5f) {
                state.pendingLasso.push_back(state.cursorCanvasPos);
            }
        }
    }
}

void CanvasApp::endCanvasPointer(bool isLeftOrPen, bool isMiddleButton)
{
    if (isLeftOrPen) {
        if (isZooming) {
            isZooming = false;
            state.isScrubZooming = false;
        }
        if (magicFillTuningActive) {
            commitMagicFill();
        }
        if (isPainting) {
            isPainting = false;
            // Stroke-end taper dabs flush inside endStroke; collect them for
            // GPU dispatch like the rest of the stroke, then download the
            // stamped tiles so commitTransaction clones the true after-state.
            const bool gpuStamp = renderer.computeStampSupported();
            std::vector<canvas::BrushEngine::ResolvedDab> tail;
            if (gpuStamp) {
                brushEngine.setDabSink([&](const canvas::BrushEngine::ResolvedDab& rd) { tail.push_back(rd); });
            }
            brushEngine.endStroke();
            if (gpuStamp) {
                brushEngine.setDabSink(nullptr);
                if (doc.hasActiveLayer()) {
                    canvas::Layer& layer = doc.activeLayer();
                    auto onTouch = [&](const canvas::TileKey& tk) { doc.snapshotTileBeforeEdit(tk); };
                    if (!tail.empty()) {
                        if (!pendingGpuDabs_.empty() && pendingGpuLayerId_ != layer.id) {
                            flushPendingGpuDabs();
                        }
                        pendingGpuLayerId_ = layer.id;
                        pendingGpuDabs_.insert(pendingGpuDabs_.end(), tail.begin(), tail.end());
                    }
                    flushPendingGpuDabs();
                    renderer.syncLayerTiles(layer.id, layer.grid);
                }
            }
            if (!state.brush.eraser && !penEraserTipActive) {
                state.recordColorHistory(state.colorSRGB);
            }
            doc.commitTransaction();
            // Live calibration: refine anchors from this stroke's raw
            // pressure distribution (rate-limited inside the algorithm).
            // Skipped entirely after an explicit reset (opt-out latch) so a
            // flattened calibration stays flat until recalibrated.
            const canvas::PenCalibration refined = state.penCalibrationOptOut
                ? state.penCalibration
                : canvas::refineCalibrationFromUsage(
                state.penCalibration, state.penUsageSamples, state.penUsageCount);
            if (!canvas::penCalibrationNearlyEqual(refined, state.penCalibration)) {
                state.penCalibration = refined;
                state.penCalibrationDirty = true;
                state.lastPressure = canvas::mapCalibratedPressure(state.penCalibration,
                                                                   state.penRawPressure);
            }
        }
        if (isMovingSelection || isScalingSelection || hasLiftedSelection) {
            const bool wasScaling = isScalingSelection;
            isMovingSelection = false;
            isScalingSelection = false;
            selectionScaleHandle = -1;

            const float dx = state.transformDX;
            const float dy = state.transformDY;
            const float scale = state.transformScale;
            const bool changed = wasScaling
                ? (std::abs(scale - 1.0f) > 0.001f)
                : (std::abs(dx) >= 0.5f || std::abs(dy) >= 0.5f);

            canvas::Layer* target = nullptr;
            for (auto& l : doc.layers()) {
                if (l && l->id == liftedSelectionLayerId) { target = l.get(); break; }
            }

            if (hasLiftedSelection && target && changed) {
                // Discard the fast preview and apply the final transform at full quality.
                restoreSelectionPreviewTiles();
                canvas::dropTransformedSelection(doc, *target, state.selection, liftedSelectionPixels,
                                                 dx, dy, wasScaling ? scale : 1.0f, 0.0f, false);
                selectionPreviewDirty = false;
                doc.commitTransaction();
                if (target->textData.isTextLayer) target->textData = canvas::TextLayerData{};

                if (wasScaling) {
                    const float baseCx = static_cast<float>(state.selection.x) +
                                         static_cast<float>(state.selection.w) * 0.5f;
                    const float baseCy = static_cast<float>(state.selection.y) +
                                         static_cast<float>(state.selection.h) * 0.5f;
                    const int32_t newW = std::max(1, static_cast<int32_t>(std::lround(state.selection.w * scale)));
                    const int32_t newH = std::max(1, static_cast<int32_t>(std::lround(state.selection.h * scale)));
                    const int32_t newX = static_cast<int32_t>(std::lround(baseCx + dx - newW * 0.5f));
                    const int32_t newY = static_cast<int32_t>(std::lround(baseCy + dy - newH * 0.5f));
                    state.selection.setRect(newX, newY, newX + newW, newY + newH);
                } else {
                    state.selection.x += static_cast<int32_t>(std::llround(dx));
                    state.selection.y += static_cast<int32_t>(std::llround(dy));
                }
                state.selectedImageLayerId = 0;
                doc.markAllCompositeDirty();
                doc.markModified();
                state.showToast(std::string(wasScaling ? "Scaled" : "Moved") + " selection on the active layer");
                recordSelectionSnapshot(selectionBeforeActive, selectionBeforeRect);
            } else if (hasLiftedSelection && target) {
                // Nothing moved: put the lifted pixels back and drop the empty transaction.
                restoreSelectionPreviewTiles();
                canvas::restoreLiftedSelection(doc, *target, state.selection, liftedSelectionPixels);
                doc.markAllCompositeDirty();
                state.selection.clear();
            } else if (hasLiftedSelection) {
                doc.cancelTransaction();
            }

            selectionPreviewTiles.clear();
            selectionPreviewBaseTiles.clear();
            selectionPreviewDirty = false;
            selectionGpuPreview = false;
            selectionGpuLayerId = 0;
            selectionGpuGrid.clear();
            hasLiftedSelection = false;
            liftedSelectionLayerId = 0;
            liftedSelectionPixels.clear();
            endSelectionPreview();
            state.transformDX = state.transformDY = state.transformRotDeg = 0.0f;
            state.transformScale = 1.0f;
        }
        if (selectDragMode != SelectDragMode::None) {
            if (selectTargetIsFrame && xformFrameId != 0) {
                if (pendingFrameDx != 0 || pendingFrameDy != 0) {
                    doc.translateFrameContents(xformFrameId, pendingFrameDx, pendingFrameDy);
                }
                for (const auto& ab : doc.artboards()) {
                    if (ab.id == xformFrameId) {
                        doc.recordFrameTransform(xformFrameId, xformFrameBefore, ab,
                                                 pendingFrameDx, pendingFrameDy);
                        if (ab.width != xformFrameBefore.width ||
                            ab.height != xformFrameBefore.height) {
                            canvas::refillFrameBackground(doc, ab);
                        }
                        break;
                    }
                }
            }
            pendingFrameTranslateId = 0;
            pendingFrameDx = 0;
            pendingFrameDy = 0;
            if (xformFrameId != 0) {
                doc.markAllCompositeDirty();
            }

            if (!selectTargetIsFrame && xformImageLayerId != 0 &&
                selectedImageLayer() && selectedImageLayer()->id == xformImageLayerId) {
                auto& layer = *selectedImageLayer();
                const bool resized = std::abs(layer.imageData.width - xformImgBeforeW) > 0.01f ||
                                     std::abs(layer.imageData.height - xformImgBeforeH) > 0.01f;
                markCanvasRectDirty(xformImgBeforeX, xformImgBeforeY, xformImgBeforeW, xformImgBeforeH);
                if (resized) {
                    canvas::rasterizeImageLayer(layer, false);
                } else {
                    const int32_t shiftX = static_cast<int32_t>(std::lround(layer.imageData.x)) -
                                           static_cast<int32_t>(std::lround(xformImgBeforeX));
                    const int32_t shiftY = static_cast<int32_t>(std::lround(layer.imageData.y)) -
                                           static_cast<int32_t>(std::lround(xformImgBeforeY));
                    if (shiftX != 0 || shiftY != 0) {
                        canvas::translateLayerGrid(layer, shiftX, shiftY);
                    }
                }
                markCanvasRectDirty(layer.imageData.x, layer.imageData.y,
                                    layer.imageData.width, layer.imageData.height);
                imageGpuPreview = false;
                imagePreviewDirty = false;
                imagePendingShiftX = 0;
                imagePendingShiftY = 0;
                doc.recordImageTransform(xformImageLayerId,
                                         xformImgBeforeX, xformImgBeforeY,
                                         xformImgBeforeW, xformImgBeforeH,
                                         layer.imageData.x, layer.imageData.y,
                                         layer.imageData.width, layer.imageData.height);
                doc.markModified();
            }
            xformFrameId = 0;
            xformImageLayerId = 0;
            selectDragMode = SelectDragMode::None;
            selectHandleIdx = -1;
        }
        if (state.isDraggingPreview) {
            state.isDraggingPreview = false;
            if (state.activeTool == canvas::ToolKind::Line) {
                canvas::rasterizeLine(doc, brushEngine, state.brush,
                                      state.dragStartCanvas.x, state.dragStartCanvas.y,
                                      state.dragEndCanvas.x, state.dragEndCanvas.y);
            } else if (state.activeTool == canvas::ToolKind::Rect) {
                canvas::rasterizeRect(doc, brushEngine, state.brush,
                                      state.dragStartCanvas.x, state.dragStartCanvas.y,
                                      state.dragEndCanvas.x, state.dragEndCanvas.y, state.shapeFilled);
            } else if (state.activeTool == canvas::ToolKind::Ellipse) {
                canvas::rasterizeEllipse(doc, brushEngine, state.brush,
                                         state.dragStartCanvas.x, state.dragStartCanvas.y,
                                         state.dragEndCanvas.x, state.dragEndCanvas.y, state.shapeFilled);
            } else if (state.activeTool == canvas::ToolKind::SelectRect) {
                const float ddx = state.dragEndCanvas.x - state.dragStartCanvas.x;
                const float ddy = state.dragEndCanvas.y - state.dragStartCanvas.y;
                const float dragPx = std::sqrt(ddx * ddx + ddy * ddy) *
                                     state.camera.physicalScale() / getFbScale();
                if (dragPx < 3.0f) {
                    state.selection.clear();
                } else {
                    state.selection.setRect(static_cast<int32_t>(std::floor(state.dragStartCanvas.x)),
                                            static_cast<int32_t>(std::floor(state.dragStartCanvas.y)),
                                            static_cast<int32_t>(std::ceil(state.dragEndCanvas.x)),
                                            static_cast<int32_t>(std::ceil(state.dragEndCanvas.y)));
                }
                state.transformDX = state.transformDY = state.transformRotDeg = 0.0f;
                state.transformScale = 1.0f;
            } else if (state.activeTool == canvas::ToolKind::SelectLasso) {
                state.selection.setLasso(state.pendingLasso);
                state.transformDX = state.transformDY = state.transformRotDeg = 0.0f;
                state.transformScale = 1.0f;
            } else if (state.activeTool == canvas::ToolKind::MagicFill) {
                commitMagicFill();
            } else if (state.activeTool == canvas::ToolKind::Frame) {
                const float minX = std::min(state.dragStartCanvas.x, state.dragEndCanvas.x);
                const float minY = std::min(state.dragStartCanvas.y, state.dragEndCanvas.y);
                const float maxX = std::max(state.dragStartCanvas.x, state.dragEndCanvas.x);
                const float maxY = std::max(state.dragStartCanvas.y, state.dragEndCanvas.y);
                const int w = static_cast<int>(std::round(maxX - minX));
                const int h = static_cast<int>(std::round(maxY - minY));
                if (w >= 16 && h >= 16) {
                    char fname[64];
                    std::snprintf(fname, sizeof(fname), "Frame %zu", doc.artboards().size() + 1);
                    rememberLayerBeforeSelection();
                    const size_t newIdx = createFrameWithBackground(fname,
                        static_cast<int32_t>(std::round(minX)),
                        static_cast<int32_t>(std::round(minY)), w, h);
                    state.selectedImageLayerId = 0;
                    state.showToast(std::string("Created ") + fname);
                    // Close the picker and focus on the new frame.
                    state.showRightDock = false;
                    fitFrameToViewport(doc.artboards()[newIdx]);
                } else {
                    const float cx = state.dragEndCanvas.x;
                    const float cy = state.dragEndCanvas.y;
                    int hitIdx = -1;
                    for (size_t i = doc.artboards().size(); i > 0; --i) {
                        const auto& ab = doc.artboards()[i - 1];
                        if (cx >= ab.x && cx <= ab.x + ab.width &&
                            cy >= ab.y && cy <= ab.y + ab.height) {
                            hitIdx = static_cast<int>(i - 1);
                            break;
                        }
                    }
                    if (hitIdx >= 0) {
                        selectFrame(hitIdx);
                    }
                    // A miss keeps the current entered frame (Exit/Esc leaves it).
                }
            }
        }
    }
    if (isMiddleButton || isPanning) {
        isPanning = false;
    }
    pointerBusy = isPainting || isPanning || isZooming || isMovingSelection || isScalingSelection ||
                  state.isDraggingPreview || magicFillTuningActive || (selectDragMode != SelectDragMode::None);
}

} // namespace canvas::app
