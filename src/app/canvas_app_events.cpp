#include "app/canvas_app.hpp"
#include "app/clipboard.hpp"
#include "app/platform_dialogs.hpp"
#include "imgui_impl_sdl3.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace canvas::app {

namespace fs = std::filesystem;

void CanvasApp::dispatchEvent(const SDL_Event& ev) {
    const Uint64 evNow = SDL_GetTicksNS();
    if (ev.type == SDL_EVENT_MOUSE_MOTION ||
        ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
        ev.type == SDL_EVENT_MOUSE_BUTTON_UP) {
        SDL_MouseID mwhich = (ev.type == SDL_EVENT_MOUSE_MOTION) ? ev.motion.which : ev.button.which;
        if (mwhich == SDL_TOUCH_MOUSEID) {
            return;
        }
        if (mwhich != SDL_PEN_MOUSEID && isPenRecentlyActive(evNow)) {
            // Ignore OS-promoted mouse echo while stylus is active so cursor never jumps
            return;
        }
    }

    ImGui_ImplSDL3_ProcessEvent(&ev);

    if (ev.type == SDL_EVENT_QUIT) {
    cancelActiveSelectionEdit();
    cancelFrameMove();
    running = false;
    } else if (ev.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
    endCanvasPointer(true, true);
    penInContact = false;
    spaceHeld = false;
    ctrlHeld = false;
    } else if (ev.type == SDL_EVENT_KEY_DOWN && !io.WantTextInput) {
        onKeyDown(ev);
    } else if (ev.type == SDL_EVENT_KEY_UP) {
        onKeyUp(ev);
    } else if (ev.type == SDL_EVENT_MOUSE_WHEEL && !io.WantCaptureMouse) {
        onMouseWheel(ev);
    } else if (ev.type == SDL_EVENT_PEN_MOTION) {
        onPenMotion(ev);
    } else if (ev.type == SDL_EVENT_PEN_AXIS) {
        onPenAxis(ev);
    } else if (ev.type == SDL_EVENT_PEN_DOWN) {
        onPenDown(ev);
    } else if (ev.type == SDL_EVENT_PEN_UP) {
        onPenUp(ev);
    } else if (ev.type == SDL_EVENT_PEN_PROXIMITY_OUT) {
        onPenProximityOut(ev);
    } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
        onMouseButtonDown(ev);
    } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_UP) {
        onMouseButtonUp(ev);
    } else if (ev.type == SDL_EVENT_MOUSE_MOTION) {
        onMouseMotion(ev);
    }
}

void CanvasApp::onKeyDown(const SDL_Event& ev) {
    ctrlHeld = (ev.key.mod & SDL_KMOD_CTRL) != 0;
    const bool shiftHeld = (ev.key.mod & SDL_KMOD_SHIFT) != 0;
    const bool altHeld = (ev.key.mod & SDL_KMOD_ALT) != 0;
    if (ctrlHeld && ev.key.key == SDLK_Z) {
        if (performUndo()) state.showToast("Undo");
    } else if (ctrlHeld && ev.key.key == SDLK_Y) {
        if (performRedo()) state.showToast("Redo");
    } else if (ctrlHeld && ev.key.key == SDLK_N) {
        doc.resetAll();
        doc.markSaved();
        renderer.clearAllTileTextures();
        state.selection.clear();
        state.selectedImageLayerId = 0;
        state.lastLayerBeforeSelection = 0;
        std::snprintf(state.projectPath, sizeof(state.projectPath), "Untitled.icdraw");
        state.hasNamedProject = false;
    } else if (ctrlHeld && ev.key.key == SDLK_O) {
        std::string chosen = showOpenICDrawDialog();
        if (!chosen.empty() && loadDocFrom(chosen)) {
            std::snprintf(state.projectPath, sizeof(state.projectPath), "%s", chosen.c_str());
            state.hasNamedProject = true;
            state.addRecentFile(chosen);
            doc.markSaved();
            renderer.clearAllTileTextures();
            persistSession();
        }
    } else if (ctrlHeld && ev.key.key == SDLK_W) {
        doc.resetAll();
        doc.markSaved();
        renderer.clearAllTileTextures();
        state.selection.clear();
        state.selectedImageLayerId = 0;
        state.lastLayerBeforeSelection = 0;
        std::snprintf(state.projectPath, sizeof(state.projectPath), "Untitled.icdraw");
        state.hasNamedProject = false;
    } else if (shiftHeld && altHeld && ev.key.key == SDLK_S) {
        std::string chosen = showSaveICDrawDialog(state.projectPath);
        if (!chosen.empty() && saveDocTo(chosen)) {
            std::snprintf(state.projectPath, sizeof(state.projectPath), "%s", chosen.c_str());
            state.hasNamedProject = true;
            state.addRecentFile(chosen);
            doc.markSaved();
            persistSession();
        }
    } else if (ctrlHeld && ev.key.key == SDLK_S) {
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
    } else if (ctrlHeld && shiftHeld && ev.key.key == SDLK_E) {
        const int targetAb = (doc.activeArtboardIndex() >= 0) ? doc.activeArtboardIndex() : selectedFrameIndex();
        if (targetAb >= 0) {
            state.exportSource = 2;
            state.exportFrameIdx = targetAb;
        }
        state.showExportModal = true;
    } else if (ctrlHeld && ev.key.key == SDLK_V) {
        const canvas::Vec2 center = state.camera.screenToCanvas({vpPhys().x * 0.5f, vpPhys().y * 0.5f}, vpPhys());
        rememberLayerBeforeSelection();
        if (pasteImageFromClipboard(doc,
                                    static_cast<int32_t>(std::round(center.x)),
                                    static_cast<int32_t>(std::round(center.y)))) {
            doc.recordLayerAdded(doc.layers().size() - 1);
            doc.setActiveArtboardIndex(-1);
            state.selectedFrameId = 0;
            state.selectedImageLayerId = doc.activeLayer().id;
            state.activeTool = canvas::ToolKind::Select;
            state.showRightDock = true;
            state.showToast("Pasted image from clipboard");
        } else {
            state.showToast("No image found in clipboard");
        }
    } else if (ev.key.key == SDLK_DELETE || ev.key.key == SDLK_BACKSPACE) {
        const int abIdx = (doc.activeArtboardIndex() >= 0) ? doc.activeArtboardIndex() : selectedFrameIndex();
        if (abIdx >= 0 && abIdx < static_cast<int>(doc.artboards().size())) {
            doc.deleteFrameRecorded(static_cast<size_t>(abIdx));
            doc.markModified();
            state.selectedImageLayerId = 0;
            state.selectedFrameId = 0;
            state.lastLayerBeforeSelection = 0;
            state.renamingFrameIdx = -1;
            state.showToast("Deleted frame and contents");
        } else if (doc.hasActiveLayer()) {
            doc.deleteLayerRecorded(doc.activeLayerIndex());
            doc.markModified();
            state.selectedImageLayerId = 0;
            state.lastLayerBeforeSelection = 0;
            state.renamingLayerIdx = -1;
            state.showToast("Deleted selected layer");
        }
    } else if (ev.key.key == SDLK_TAB) state.zenMode = !state.zenMode;
    else if (ev.key.key == SDLK_V) state.activeTool = canvas::ToolKind::Select;
    else if (ev.key.key == SDLK_F) {
        state.activeTool = canvas::ToolKind::Frame;
        state.showRightDock = true; // the Frame picker replaces the Layers panel
    }
    // Preset-tool shortcuts behave exactly like the rail buttons
    // (activateStudioPreset): pick the group's last-used preset, keep the
    // foreground color, leave Custom Brushes, open the sub-sidebar.
    // B = Pencil (as the rail tooltip promises), A = Brush, P = Pen, E = Eraser.
    else if (!ctrlHeld && !altHeld && ev.key.key == SDLK_B) canvas::activateStudioPreset(state, state.lastPencilPresetIdx);
    else if (!ctrlHeld && !altHeld && ev.key.key == SDLK_A) canvas::activateStudioPreset(state, state.lastBrushPresetIdx);
    else if (!ctrlHeld && !altHeld && ev.key.key == SDLK_P) canvas::activateStudioPreset(state, state.lastPenPresetIdx);
    else if (!ctrlHeld && !altHeld && ev.key.key == SDLK_E) canvas::activateStudioPreset(state, state.lastEraserPresetIdx);
    else if (ev.key.key == SDLK_I) state.activeTool = canvas::ToolKind::Eyedropper;
    else if (shiftHeld && ev.key.key == SDLK_G) state.activeTool = canvas::ToolKind::MagicFill;
    else if (ev.key.key == SDLK_G) state.activeTool = canvas::ToolKind::Fill;
    else if (ev.key.key == SDLK_L) state.activeTool = canvas::ToolKind::Line;
    else if (ev.key.key == SDLK_U) state.activeTool = canvas::ToolKind::Rect;
    else if (ev.key.key == SDLK_O) state.activeTool = canvas::ToolKind::Ellipse;
    else if (ev.key.key == SDLK_M) state.activeTool = canvas::ToolKind::SelectRect;
    else if (ev.key.key == SDLK_W) state.activeTool = canvas::ToolKind::SelectLasso;
    else if (ev.key.key == SDLK_T) state.activeTool = canvas::ToolKind::Transform;
    else if (ev.key.key == SDLK_X) state.activeTool = canvas::ToolKind::Text;
    else if (ev.key.key == SDLK_ESCAPE && magicFillTuningActive) {
        cancelMagicFill();
        pointerBusy = false;
    }
    else if (ev.key.key == SDLK_ESCAPE && (isMovingSelection || isScalingSelection || hasLiftedSelection)) {
        isMovingSelection = false;
        isScalingSelection = false;
        selectionScaleHandle = -1;
        state.transformDX = state.transformDY = state.transformRotDeg = 0.0f;
        state.transformScale = 1.0f;
        cancelSelectionLift();
    }
    else if (ev.key.key == SDLK_ESCAPE && xformFrameId != 0) {
        cancelFrameMove();
        selectDragMode = SelectDragMode::None;
        selectHandleIdx = -1;
    }
    else if (ev.key.key == SDLK_ESCAPE && doc.activeArtboardIndex() >= 0) {
        exitFrame();
    }
    else if (ev.key.key == SDLK_ESCAPE && state.selectedFrameId != 0) {
        state.selectedFrameId = 0;
        restoreLayerBeforeSelection();
    }
    else if (shiftHeld && ev.key.key == SDLK_0) state.camera.reset();
    else if (ctrlHeld && ev.key.key == SDLK_0) {
        // Fit the entered/selected frame to the viewport (every frame when
        // none is selected; reset the view when there are none).
        const int abIdx = (doc.activeArtboardIndex() >= 0) ? doc.activeArtboardIndex() : selectedFrameIndex();
        if (abIdx >= 0 && abIdx < static_cast<int>(doc.artboards().size())) {
            fitFrameToViewport(doc.artboards()[static_cast<size_t>(abIdx)]);
        } else if (!doc.artboards().empty()) {
            int32_t x0 = INT32_MAX, y0 = INT32_MAX, x1 = INT32_MIN, y1 = INT32_MIN;
            for (const auto& ab : doc.artboards()) {
                x0 = std::min(x0, ab.x);
                y0 = std::min(y0, ab.y);
                x1 = std::max(x1, ab.x + ab.width);
                y1 = std::max(y1, ab.y + ab.height);
            }
            fitRectToViewport(static_cast<float>(x0 + x1) * 0.5f,
                              static_cast<float>(y0 + y1) * 0.5f,
                              static_cast<float>(x1 - x0),
                              static_cast<float>(y1 - y0));
        } else {
            state.camera.reset();
        }
    }
    else if (ev.key.key == SDLK_0 || ev.key.key == SDLK_1) {
        // 100% actual size around the viewport center; keeps pan position, rotation and flips.
        state.camera.setZoomAtViewportCenter(1.0f, vpPhys());
    }
    else if (ev.key.key == SDLK_H) state.camera.flipX = !state.camera.flipX;
    else if (ev.key.key == SDLK_Q) state.camera.rotation -= 0.261799f;
    else if (ev.key.key == SDLK_R) state.camera.rotation += 0.261799f;
    else if (ev.key.key == SDLK_SPACE) spaceHeld = true;
    else if (ev.key.key == SDLK_LEFTBRACKET) state.brush.size = std::max(1.0f, state.brush.size * 0.85f);
    else if (ev.key.key == SDLK_RIGHTBRACKET) state.brush.size = std::min(3000.0f, state.brush.size * 1.15f);
}

void CanvasApp::onKeyUp(const SDL_Event& ev) {
    ctrlHeld = (ev.key.mod & SDL_KMOD_CTRL) != 0;
    if (ev.key.key == SDLK_SPACE) spaceHeld = false;
}

void CanvasApp::onMouseWheel(const SDL_Event& ev) {
    float factor = (ev.wheel.y > 0) ? 1.12f : (1.0f / 1.12f);
    float mx = state.cursorScreenPos.x, my = state.cursorScreenPos.y;
    if (!state.hasCursorPos) SDL_GetMouseState(&mx, &my);
    const float fb = getFbScale();
    state.camera.zoomAtScreenPoint(factor, {mx * fb, my * fb}, vpPhys());
}

void CanvasApp::onPenMotion(const SDL_Event& ev) {
    lastPenEventNs = SDL_GetTicksNS();
    penEraserTipActive = (ev.pmotion.pen_state & SDL_PEN_INPUT_ERASER_TIP) != 0;
    state.cursorScreenPos = {ev.pmotion.x, ev.pmotion.y};
    state.hasCursorPos = true;
    moveCanvasPointer(ev.pmotion.x, ev.pmotion.y, true);
}

void CanvasApp::onPenAxis(const SDL_Event& ev) {
    lastPenEventNs = SDL_GetTicksNS();
    if (ev.paxis.axis == SDL_PEN_AXIS_PRESSURE) {
        state.penRawPressure = std::clamp(ev.paxis.value, 0.01f, 1.0f);
        state.hasPenPressure = true;
        state.lastPressure = canvas::mapCalibratedPressure(state.penCalibration,
                                                           state.penRawPressure);
        // Live learning: record raw pressure from real painting strokes.
        if (penInContact && isPainting) {
            state.penUsageSamples.push_back(state.penRawPressure);
            ++state.penUsageCount;
            if (state.penUsageSamples.size() >= 4096) {
                state.penUsageSamples.erase(state.penUsageSamples.begin(),
                                            state.penUsageSamples.begin() + 2048);
            }
        }
    }
    else if (ev.paxis.axis == SDL_PEN_AXIS_XTILT) state.lastTiltX = ev.paxis.value / 90.0f;
    else if (ev.paxis.axis == SDL_PEN_AXIS_YTILT) state.lastTiltY = ev.paxis.value / 90.0f;
    else if (ev.paxis.axis == SDL_PEN_AXIS_ROTATION) {
        // Barrel rotation in degrees (-180..180 clockwise); store radians.
        state.lastBarrelRad = ev.paxis.value * 3.14159265f / 180.0f;
        state.hasBarrel = true;
    }
    else if (ev.paxis.axis == SDL_PEN_AXIS_SLIDER) {
        state.lastWheel = std::clamp(ev.paxis.value, 0.0f, 1.0f);
        state.hasWheel = true;
    }
}

void CanvasApp::onPenDown(const SDL_Event& ev) {
    const Uint64 nowNs = SDL_GetTicksNS();
    lastPenEventNs = nowNs;
    penInContact = true;
    penEraserTipActive = (ev.ptouch.pen_state & SDL_PEN_INPUT_ERASER_TIP) != 0;
    state.cursorScreenPos = {ev.ptouch.x, ev.ptouch.y};
    state.hasCursorPos = true;
    int clicks = 1;
    if (lastPenDownNs != 0 && nowNs >= lastPenDownNs &&
        (nowNs - lastPenDownNs) <= 400'000'000ULL &&
        std::hypot(ev.ptouch.x - lastPenDownScreen.x, ev.ptouch.y - lastPenDownScreen.y) <= 8.0f) {
        clicks = 2;
        lastPenDownNs = 0;
    } else {
        lastPenDownNs = nowNs;
        lastPenDownScreen = {ev.ptouch.x, ev.ptouch.y};
    }
    if (!io.WantCaptureMouse &&
        !canvas::isPointOverStudioChrome(ev.ptouch.x, ev.ptouch.y, state, io.DisplaySize.x, io.DisplaySize.y)) {
        beginCanvasPointer(ev.ptouch.x, ev.ptouch.y, false, true, true, clicks);
    }
}

void CanvasApp::onPenUp(const SDL_Event& ev) {
    lastPenEventNs = SDL_GetTicksNS();
    penInContact = false;
    penEraserTipActive = (ev.ptouch.pen_state & SDL_PEN_INPUT_ERASER_TIP) != 0;
    endCanvasPointer(true, false);
}

void CanvasApp::onPenProximityOut(const SDL_Event& /*ev*/) {
    penInContact = false;
    endCanvasPointer(true, false);
}

void CanvasApp::onMouseButtonDown(const SDL_Event& ev) {
    if (ev.button.which != SDL_PEN_MOUSEID && !isPenRecentlyActive(SDL_GetTicksNS())) {
        state.cursorScreenPos = {ev.button.x, ev.button.y};
        state.hasCursorPos = true;
        if (!io.WantCaptureMouse &&
            !canvas::isPointOverStudioChrome(ev.button.x, ev.button.y, state, io.DisplaySize.x, io.DisplaySize.y)) {
            if (ev.button.button == SDL_BUTTON_RIGHT && magicFillTuningActive) {
                cancelMagicFill();
                pointerBusy = false;
                return;
            }
            state.lastPressure = 1.0f;
            state.lastTiltX = 0.0f;
            state.lastTiltY = 0.0f;
            penEraserTipActive = false;
            beginCanvasPointer(ev.button.x, ev.button.y,
                               ev.button.button == SDL_BUTTON_MIDDLE,
                               ev.button.button == SDL_BUTTON_LEFT, false,
                               static_cast<int>(ev.button.clicks));
        }
    }
}

void CanvasApp::onMouseButtonUp(const SDL_Event& ev) {
    if (ev.button.which != SDL_PEN_MOUSEID && !isPenRecentlyActive(SDL_GetTicksNS())) {
        endCanvasPointer(ev.button.button == SDL_BUTTON_LEFT,
                         ev.button.button == SDL_BUTTON_MIDDLE);
    }
}

void CanvasApp::onMouseMotion(const SDL_Event& ev) {
    if (ev.motion.which != SDL_PEN_MOUSEID && !isPenRecentlyActive(SDL_GetTicksNS())) {
        state.cursorScreenPos = {ev.motion.x, ev.motion.y};
        state.hasCursorPos = true;
        moveCanvasPointer(ev.motion.x, ev.motion.y, false);
    }
}

} // namespace canvas::app
