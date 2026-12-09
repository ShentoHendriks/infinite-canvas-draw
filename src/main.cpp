#include "core/brush_engine.hpp"
#include "core/camera.hpp"
#include "core/color_space.hpp"
#include "core/document.hpp"
#include "core/half_float.hpp"
#include "core/text_renderer.hpp"
#include "core/tools_engine.hpp"
#include "gpu/gpu_renderer.hpp"
#include "io/project_io.hpp"
#include "ui/studio_theme.hpp"
#include "ui/studio_ui.hpp"

#include <SDL3/SDL.h>
#include "imgui.h"
#include "imgui_freetype.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlgpu3.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commdlg.h>
#endif

namespace fs = std::filesystem;

// Minimal graphite sketch helper ONLY used for --capture-demo automated screenshot verification
static void paintCaptureDemoPencilSketch(canvas::Document& doc, canvas::BrushEngine& engine) {
    doc.resetAll();
    canvas::ClipRect noClip{};
    canvas::BrushSettings pencil; // Default 300-DPI HB Sketch (GraphitePencil, darker #141519)

    // Side-by-side comparison strokes of the 3 unique pencil textures at y=-160..+20 (for 800% zoomed view & studio view)
    const canvas::BrushTipKind tips[3] = {
        canvas::BrushTipKind::GraphitePencil,
        canvas::BrushTipKind::Graphite6B,
        canvas::BrushTipKind::GraphiteMech
    };
    const float xs[3] = {-75.0f, 0.0f, 75.0f};
    for (int col = 0; col < 3; ++col) {
        canvas::BrushSettings pb = pencil;
        pb.tip = tips[col];
        pb.size = (col == 1) ? 16.0f : (col == 2 ? 7.0f : 11.0f);
        for (int i = 0; i <= 40; ++i) {
            float t = static_cast<float>(i) / 40.0f;
            float p = 0.20f + 0.72f * std::sin(t * 3.14159265f);
            canvas::StrokeSample s{xs[col] + std::sin(t * 6.283f) * 3.0f, -135.0f + t * 185.0f, p, 0.1f, 0.05f};
            if (i == 0) engine.beginStroke(s);
            engine.strokeTo(doc.activeLayer().grid, pb, s, false, noClip);
        }
        engine.endStroke();
    }

    // Four horizontal pressure-ramp strokes showing tonal progression (0.12 -> 0.35 -> 0.65 -> 0.95)
    const float pressures[4] = {0.12f, 0.35f, 0.65f, 0.95f};
    for (int row = 0; row < 4; ++row) {
        float y = 200.0f + static_cast<float>(row) * 70.0f;
        float p = pressures[row];
        for (int i = 0; i <= 50; ++i) {
            float t = static_cast<float>(i) / 50.0f;
            canvas::StrokeSample s{-560.0f + t * 1120.0f, y, p, 0.1f, 0.05f};
            if (i == 0) engine.beginStroke(s);
            engine.strokeTo(doc.activeLayer().grid, pencil, s, false, noClip);
        }
        engine.endStroke();
    }

    // Dynamic-pressure expressive tapered arc (0.08 -> 0.95 -> 0.08) at 300-DPI scale
    for (int i = 0; i <= 100; ++i) {
        float t = static_cast<float>(i) / 100.0f;
        float a = -2.5f + 4.6f * t;
        float p = 0.08f + 0.87f * std::sin(t * 3.14159265f);
        canvas::StrokeSample s{std::cos(a) * 460.0f, -120.0f + std::sin(a) * 260.0f, p, 0.2f, 0.1f};
        if (i == 0) engine.beginStroke(s);
        engine.strokeTo(doc.activeLayer().grid, pencil, s, false, noClip);
    }
    engine.endStroke();
    doc.markAllCompositeDirty();
}

struct HitTestContext {
    canvas::StudioState* state = nullptr;
    bool* pointerBusy = nullptr;
};

static SDL_HitTestResult SDLCALL atelierHitTest(SDL_Window* win, const SDL_Point* area, void* data) {
    auto* ctx = static_cast<HitTestContext*>(data);
    if (ctx && ctx->pointerBusy && *ctx->pointerBusy) {
        return SDL_HITTEST_NORMAL;
    }
    int w = 0, h = 0;
    SDL_GetWindowSize(win, &w, &h);
    const bool maximized = (SDL_GetWindowFlags(win) & SDL_WINDOW_MAXIMIZED) != 0;

    if (!maximized) {
        constexpr int kEdge = 7;
        const bool left   = area->x < kEdge;
        const bool right  = area->x >= (w - kEdge);
        const bool top    = area->y < kEdge;
        const bool bottom = area->y >= (h - kEdge);

        if (top && left)     return SDL_HITTEST_RESIZE_TOPLEFT;
        if (top && right)    return SDL_HITTEST_RESIZE_TOPRIGHT;
        if (bottom && left)  return SDL_HITTEST_RESIZE_BOTTOMLEFT;
        if (bottom && right) return SDL_HITTEST_RESIZE_BOTTOMRIGHT;
        if (left)            return SDL_HITTEST_RESIZE_LEFT;
        if (right)           return SDL_HITTEST_RESIZE_RIGHT;
        if (top)             return SDL_HITTEST_RESIZE_TOP;
        if (bottom)          return SDL_HITTEST_RESIZE_BOTTOM;
    }

    if (ctx && ctx->state && area->y >= 0 && area->y < 28) {
        if (static_cast<float>(area->x) >= ctx->state->headerDragMinX &&
            static_cast<float>(area->x) <= ctx->state->headerDragMaxX) {
            return SDL_HITTEST_DRAGGABLE;
        }
    }
    return SDL_HITTEST_NORMAL;
}

static std::string showOpenICDrawDialog() {
#ifdef _WIN32
    char fileBuf[512] = {};
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = "Atelier Canvas (*.icdraw)\0*.icdraw\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = sizeof(fileBuf);
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameA(&ofn)) {
        return std::string(fileBuf);
    }
#endif
    return {};
}

static std::string showSaveICDrawDialog(const char* currentPath) {
#ifdef _WIN32
    char fileBuf[512] = {};
    if (currentPath && currentPath[0] != '\0') {
        std::snprintf(fileBuf, sizeof(fileBuf), "%s", currentPath);
    }
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = "Atelier Canvas (*.icdraw)\0*.icdraw\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = sizeof(fileBuf);
    ofn.lpstrDefExt = "icdraw";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetSaveFileNameA(&ofn)) {
        return std::string(fileBuf);
    }
#else
    (void)currentPath;
#endif
    return {};
}

int main(int argc, char** argv) {
    std::string captureDir;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--capture-demo" && i + 1 < argc) {
            captureDir = argv[++i];
        }
    }

    SDL_SetHint(SDL_HINT_PEN_TOUCH_EVENTS, "0");
    SDL_SetHint(SDL_HINT_MOUSE_AUTO_CAPTURE, "0");
    SDL_SetHint("SDL_BORDERLESS_WINDOWED_STYLE", "1");

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    SDL_WindowFlags winFlags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_BORDERLESS;
    SDL_Window* window = SDL_CreateWindow("Atelier", 1440, 900, winFlags);
    if (!window) {
        std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    fs::path exeDir = fs::path(argv[0]).parent_path();
    std::string shaderDir = (exeDir / "shaders").string();
    if (!fs::exists(shaderDir)) shaderDir = "build/shaders";

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.IniFilename = nullptr;

    float displayScale = SDL_GetWindowDisplayScale(window);
    if (displayScale <= 0.0f) displayScale = 1.0f;
    const float baseFontPx = 14.0f;
    const float rasterFontPx = std::round(baseFontPx * displayScale);

    ImFontConfig fontCfg;
    fontCfg.OversampleH = 2;
    fontCfg.OversampleV = 2;
    fontCfg.PixelSnapH = true;
    fontCfg.FontLoaderFlags = ImGuiFreeTypeLoaderFlags_LightHinting;

    fs::path bundledSFPro = exeDir / "assets" / "fonts" / "SF-Pro-Text-Regular.otf";
    std::string sysFont = fs::exists(bundledSFPro) ? bundledSFPro.string() : canvas::findDefaultSystemFont();
    if (!sysFont.empty()) {
        io.Fonts->AddFontFromFileTTF(sysFont.c_str(), rasterFontPx, &fontCfg);
    } else {
        io.Fonts->AddFontDefault(&fontCfg);
    }
    io.FontGlobalScale = 1.0f / displayScale;

    canvas::StudioState state;
    state.syncColorFromSRGB();
    canvas::applyStudioTheme(state.theme);

    canvas::GPURenderer renderer;
    if (!renderer.init(window, shaderDir)) {
        std::fprintf(stderr, "GPURenderer init failed.\n");
        ImGui::DestroyContext();
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    state.gpuDriver = renderer.driverName();

    canvas::Document doc(2048, 100);
    canvas::BrushEngine brushEngine;
    const std::string sessionPath = (exeDir / ".atelier_state.json").string();
    const std::string autosavePath = (exeDir / ".autosave.icdraw").string();
    auto persistSession = [&]() {
        canvas::AtelierSessionState s;
        s.recentFiles = state.recentFiles;
        s.lastProjectPath = state.projectPath;
        s.hasNamedProject = state.hasNamedProject;
        s.wasUnsaved = doc.isUnsaved();
        canvas::saveAtelierSession(s, sessionPath);
    };
    if (!captureDir.empty()) {
        paintCaptureDemoPencilSketch(doc, brushEngine);
    } else {
        canvas::AtelierSessionState session;
        if (canvas::loadAtelierSession(session, sessionPath)) {
            state.recentFiles = std::move(session.recentFiles);
        }
        if (fs::exists(autosavePath) && canvas::loadProjectICDraw(doc, state.camera, autosavePath, true)) {
            std::snprintf(state.projectPath, sizeof(state.projectPath), "%s", session.lastProjectPath.c_str());
            state.hasNamedProject = session.hasNamedProject;
            if (session.wasUnsaved) {
                doc.markUnsaved();
            } else {
                doc.markSaved();
            }
        }
    }

    bool running = true;
    bool isPainting = false;
    bool isPanning = false;
    bool isZooming = false;
    bool spaceHeld = false;
    bool ctrlHeld = false;
    bool penInContact = false;
    Uint64 lastPenEventNs = 0;
    canvas::Vec2 lastPointerScreen{0.0f, 0.0f};
    bool pointerBusy = false;
    int captureFrame = 0;
    double autosaveAccum = 0.0;
    Uint64 lastTick = SDL_GetTicksNS();

    HitTestContext hitTestCtx{&state, &pointerBusy};
    SDL_SetWindowHitTest(window, atelierHitTest, &hitTestCtx);

    if (!captureDir.empty()) {
        fs::create_directories(captureDir);
    }

    bool penEraserTipActive = false;
    canvas::Vec2 lastSymSample{0.0f, 0.0f};
    canvas::VectorStroke pendingStroke;
    bool hasPendingStroke = false;
    auto isPenRecentlyActive = [&](Uint64 nowNs) -> bool {
        return penInContact || (lastPenEventNs != 0 && nowNs >= lastPenEventNs && (nowNs - lastPenEventNs) < 250'000'000ULL);
    };

    auto stampWithSymmetry = [&](const canvas::StrokeSample& s, bool isFirst) {
        canvas::Layer& layer = doc.activeLayer();
        canvas::ClipRect clip = doc.activeClipRect();
        canvas::BrushSettings effBrush = state.brush;
        if (penEraserTipActive) effBrush.eraser = true;
        auto onTouch = [&](const canvas::TileKey& tk) { doc.snapshotTileBeforeEdit(tk); };
        if (state.symmetry.mode == canvas::SymmetryMode::None) {
            if (isFirst) {
                pendingStroke = canvas::VectorStroke{effBrush, layer.alphaLock, {s}};
                hasPendingStroke = true;
                brushEngine.beginStroke(s);
                brushEngine.stampDab(layer.grid, effBrush, s.x, s.y, s.pressure, s.tiltX, s.tiltY,
                                     layer.alphaLock, clip, onTouch);
            } else {
                if (hasPendingStroke) pendingStroke.samples.push_back(s);
                brushEngine.strokeTo(layer.grid, effBrush, s, layer.alphaLock, clip, onTouch);
            }
        } else {
            hasPendingStroke = false;
            doc.markActiveLayerRasterOnly();
            if (isFirst) {
                lastSymSample = {s.x, s.y};
                for (const auto& p : state.symmetry.mirrorPoints(s.x, s.y)) {
                    brushEngine.stampDab(layer.grid, effBrush, p.x, p.y, s.pressure, s.tiltX, s.tiltY,
                                         layer.alphaLock, clip, onTouch);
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
                                             layer.alphaLock, clip, onTouch);
                    }
                }
                lastSymSample = {s.x, s.y};
            }
        }
    };

    auto getFbScale = [&]() -> float {
        return (io.DisplayFramebufferScale.x > 0.0f) ? io.DisplayFramebufferScale.x : 1.0f;
    };
    auto vpPhys = [&]() -> canvas::Vec2 {
        const float s = getFbScale();
        return {io.DisplaySize.x * s, io.DisplaySize.y * s};
    };

    auto beginCanvasPointer = [&](float sx, float sy, bool isMiddleButton, bool isLeftOrPen, bool /*fromPen*/) {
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
            if (state.activeTool == canvas::ToolKind::Brush || state.activeTool == canvas::ToolKind::Eraser) {
                isPainting = true;
                bool effEraser = state.brush.eraser || penEraserTipActive;
                doc.beginTransaction(effEraser ? "Erase" : "Brush Stroke");
                canvas::StrokeSample s{cp.x, cp.y, state.lastPressure, state.lastTiltX, state.lastTiltY};
                stampWithSymmetry(s, true);
            } else if (state.activeTool == canvas::ToolKind::Eyedropper) {
                float r, g, b, a;
                doc.sampleCompositedLinear(static_cast<int32_t>(std::floor(cp.x)),
                                           static_cast<int32_t>(std::floor(cp.y)), r, g, b, a);
                if (a > 0.01f) {
                    state.colorSRGB[0] = canvas::linearToSrgb(r);
                    state.colorSRGB[1] = canvas::linearToSrgb(g);
                    state.colorSRGB[2] = canvas::linearToSrgb(b);
                    state.syncColorFromSRGB();
                    state.showToast("Sampled color");
                }
            } else if (state.activeTool == canvas::ToolKind::Fill) {
                doc.markActiveLayerRasterOnly();
                size_t n = canvas::floodFill(doc, static_cast<int32_t>(std::floor(cp.x)),
                                             static_cast<int32_t>(std::floor(cp.y)),
                                             state.brush.colorR, state.brush.colorG, state.brush.colorB,
                                             state.brush.opacity, state.fillTolerance);
                state.showToast("Filled " + std::to_string(n) + " px");
            } else if (state.activeTool == canvas::ToolKind::Text) {
                auto& tl = doc.addLayer("Text Layer");
                tl.hasRasterOnlyEdits = true;
                tl.textData.isTextLayer = true;
                tl.textData.text = "Studio Note";
                tl.textData.x = cp.x;
                tl.textData.y = cp.y;
                tl.textData.fontSize = 42.0f;
                tl.textData.colorSRGB[0] = state.colorSRGB[0];
                tl.textData.colorSRGB[1] = state.colorSRGB[1];
                tl.textData.colorSRGB[2] = state.colorSRGB[2];
                canvas::rasterizeTextLayer(tl);
                doc.markAllCompositeDirty();
                state.showToast("Created editable text layer");
            } else if (state.activeTool == canvas::ToolKind::Line ||
                       state.activeTool == canvas::ToolKind::Rect ||
                       state.activeTool == canvas::ToolKind::Ellipse ||
                       state.activeTool == canvas::ToolKind::SelectRect ||
                       state.activeTool == canvas::ToolKind::SelectLasso) {
                state.isDraggingPreview = true;
                state.dragStartCanvas = cp;
                state.dragEndCanvas = cp;
                state.pendingLasso.clear();
                state.pendingLasso.push_back(cp);
            }
        }
        pointerBusy = isPainting || isPanning || isZooming || state.isDraggingPreview;
    };

    auto moveCanvasPointer = [&](float sx, float sy, bool /*fromPen*/) {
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
                                   state.lastPressure, state.lastTiltX, state.lastTiltY};
            stampWithSymmetry(s, false);
        } else if (state.isDraggingPreview) {
            state.dragEndCanvas = state.cursorCanvasPos;
            if (state.activeTool == canvas::ToolKind::SelectLasso) {
                state.pendingLasso.push_back(state.cursorCanvasPos);
            }
        }
    };

    auto endCanvasPointer = [&](bool isLeftOrPen, bool isMiddleButton) {
        if (isLeftOrPen) {
            if (isZooming) {
                isZooming = false;
                state.isScrubZooming = false;
            }
            if (isPainting) {
                isPainting = false;
                brushEngine.endStroke();
                if (hasPendingStroke) {
                    doc.recordVectorStroke(std::move(pendingStroke));
                    hasPendingStroke = false;
                }
                doc.commitTransaction();
            }
            if (state.isDraggingPreview) {
                state.isDraggingPreview = false;
                if (state.activeTool == canvas::ToolKind::Line) {
                    doc.markActiveLayerRasterOnly();
                    canvas::rasterizeLine(doc, brushEngine, state.brush,
                                          state.dragStartCanvas.x, state.dragStartCanvas.y,
                                          state.dragEndCanvas.x, state.dragEndCanvas.y);
                } else if (state.activeTool == canvas::ToolKind::Rect) {
                    doc.markActiveLayerRasterOnly();
                    canvas::rasterizeRect(doc, brushEngine, state.brush,
                                          state.dragStartCanvas.x, state.dragStartCanvas.y,
                                          state.dragEndCanvas.x, state.dragEndCanvas.y, state.shapeFilled);
                } else if (state.activeTool == canvas::ToolKind::Ellipse) {
                    doc.markActiveLayerRasterOnly();
                    canvas::rasterizeEllipse(doc, brushEngine, state.brush,
                                             state.dragStartCanvas.x, state.dragStartCanvas.y,
                                             state.dragEndCanvas.x, state.dragEndCanvas.y, state.shapeFilled);
                } else if (state.activeTool == canvas::ToolKind::SelectRect) {
                    state.selection.setRect(static_cast<int32_t>(std::floor(state.dragStartCanvas.x)),
                                            static_cast<int32_t>(std::floor(state.dragStartCanvas.y)),
                                            static_cast<int32_t>(std::ceil(state.dragEndCanvas.x)),
                                            static_cast<int32_t>(std::ceil(state.dragEndCanvas.y)));
                } else if (state.activeTool == canvas::ToolKind::SelectLasso) {
                    state.selection.setLasso(state.pendingLasso);
                }
            }
        }
        if (isMiddleButton || isPanning) {
            isPanning = false;
        }
        pointerBusy = isPainting || isPanning || isZooming || state.isDraggingPreview;
    };

    while (running) {
        ctrlHeld = (SDL_GetModState() & SDL_KMOD_CTRL) != 0;
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            const Uint64 evNow = SDL_GetTicksNS();
            if (ev.type == SDL_EVENT_MOUSE_MOTION ||
                ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                ev.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                SDL_MouseID mwhich = (ev.type == SDL_EVENT_MOUSE_MOTION) ? ev.motion.which : ev.button.which;
                if (mwhich == SDL_TOUCH_MOUSEID) {
                    continue;
                }
                if (mwhich != SDL_PEN_MOUSEID && isPenRecentlyActive(evNow)) {
                    // Ignore OS-promoted mouse echo while stylus is active so cursor never jumps
                    continue;
                }
            }

            ImGui_ImplSDL3_ProcessEvent(&ev);

            if (ev.type == SDL_EVENT_QUIT) {
                running = false;
            } else if (ev.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
                endCanvasPointer(true, true);
                penInContact = false;
                spaceHeld = false;
                ctrlHeld = false;
            } else if (ev.type == SDL_EVENT_KEY_DOWN && !io.WantTextInput) {
                ctrlHeld = (ev.key.mod & SDL_KMOD_CTRL) != 0;
                const bool shiftHeld = (ev.key.mod & SDL_KMOD_SHIFT) != 0;
                const bool altHeld = (ev.key.mod & SDL_KMOD_ALT) != 0;
                if (ctrlHeld && ev.key.key == SDLK_Z) {
                    if (doc.undo()) state.showToast("Undo");
                } else if (ctrlHeld && ev.key.key == SDLK_Y) {
                    if (doc.redo()) state.showToast("Redo");
                } else if (ctrlHeld && ev.key.key == SDLK_N) {
                    doc.resetAll();
                    doc.markSaved();
                    renderer.clearAllTileTextures();
                    state.selection.clear();
                    std::snprintf(state.projectPath, sizeof(state.projectPath), "Untitled.icdraw");
                    state.hasNamedProject = false;
                } else if (ctrlHeld && ev.key.key == SDLK_O) {
                    std::string chosen = showOpenICDrawDialog();
                    if (!chosen.empty() && canvas::loadProjectICDraw(doc, state.camera, chosen, true)) {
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
                    std::snprintf(state.projectPath, sizeof(state.projectPath), "Untitled.icdraw");
                    state.hasNamedProject = false;
                } else if (shiftHeld && altHeld && ev.key.key == SDLK_S) {
                    std::string chosen = showSaveICDrawDialog(state.projectPath);
                    if (!chosen.empty() && canvas::atomicAutosaveICDraw(doc, state.camera, chosen)) {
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
                    if (!target.empty() && canvas::atomicAutosaveICDraw(doc, state.camera, target)) {
                        std::snprintf(state.projectPath, sizeof(state.projectPath), "%s", target.c_str());
                        state.hasNamedProject = true;
                        state.addRecentFile(target);
                        doc.markSaved();
                        persistSession();
                        state.showToast(std::string("Saved ") + state.projectPath);
                    }
                } else if (ev.key.key == SDLK_TAB) state.zenMode = !state.zenMode;
                else if (ev.key.key == SDLK_B) { state.activeTool = canvas::ToolKind::Brush; state.brush.eraser = false; }
                else if (ev.key.key == SDLK_E) { state.activeTool = canvas::ToolKind::Eraser; state.brush.eraser = true; }
                else if (ev.key.key == SDLK_I) state.activeTool = canvas::ToolKind::Eyedropper;
                else if (ev.key.key == SDLK_G) state.activeTool = canvas::ToolKind::Fill;
                else if (ev.key.key == SDLK_L) state.activeTool = canvas::ToolKind::Line;
                else if (ev.key.key == SDLK_U) state.activeTool = canvas::ToolKind::Rect;
                else if (ev.key.key == SDLK_O) state.activeTool = canvas::ToolKind::Ellipse;
                else if (ev.key.key == SDLK_M) state.activeTool = canvas::ToolKind::SelectRect;
                else if (ev.key.key == SDLK_W) state.activeTool = canvas::ToolKind::SelectLasso;
                else if (ev.key.key == SDLK_T) state.activeTool = canvas::ToolKind::Transform;
                else if (ev.key.key == SDLK_X) state.activeTool = canvas::ToolKind::Text;
                else if (ev.key.key == SDLK_0) state.camera.reset();
                else if (ev.key.key == SDLK_1) state.camera.setZoom(1.0f);
                else if (ev.key.key == SDLK_H) state.camera.flipX = !state.camera.flipX;
                else if (ev.key.key == SDLK_Q) state.camera.rotation -= 0.261799f;
                else if (ev.key.key == SDLK_R) state.camera.rotation += 0.261799f;
                else if (ev.key.key == SDLK_SPACE) spaceHeld = true;
                else if (ev.key.key == SDLK_LEFTBRACKET) state.brush.size = std::max(1.0f, state.brush.size * 0.85f);
                else if (ev.key.key == SDLK_RIGHTBRACKET) state.brush.size = std::min(240.0f, state.brush.size * 1.15f);
            } else if (ev.type == SDL_EVENT_KEY_UP) {
                ctrlHeld = (ev.key.mod & SDL_KMOD_CTRL) != 0;
                if (ev.key.key == SDLK_SPACE) spaceHeld = false;
            } else if (ev.type == SDL_EVENT_MOUSE_WHEEL && !io.WantCaptureMouse) {
                float factor = (ev.wheel.y > 0) ? 1.12f : (1.0f / 1.12f);
                float mx = state.cursorScreenPos.x, my = state.cursorScreenPos.y;
                if (!state.hasCursorPos) SDL_GetMouseState(&mx, &my);
                const float fb = getFbScale();
                state.camera.zoomAtScreenPoint(factor, {mx * fb, my * fb}, vpPhys());
            } else if (ev.type == SDL_EVENT_PEN_MOTION) {
                lastPenEventNs = evNow;
                penEraserTipActive = (ev.pmotion.pen_state & SDL_PEN_INPUT_ERASER_TIP) != 0;
                state.cursorScreenPos = {ev.pmotion.x, ev.pmotion.y};
                state.hasCursorPos = true;
                moveCanvasPointer(ev.pmotion.x, ev.pmotion.y, true);
            } else if (ev.type == SDL_EVENT_PEN_AXIS) {
                lastPenEventNs = evNow;
                if (ev.paxis.axis == SDL_PEN_AXIS_PRESSURE) state.lastPressure = std::clamp(ev.paxis.value, 0.01f, 1.0f);
                else if (ev.paxis.axis == SDL_PEN_AXIS_XTILT) state.lastTiltX = ev.paxis.value / 90.0f;
                else if (ev.paxis.axis == SDL_PEN_AXIS_YTILT) state.lastTiltY = ev.paxis.value / 90.0f;
            } else if (ev.type == SDL_EVENT_PEN_DOWN) {
                lastPenEventNs = evNow;
                penInContact = true;
                penEraserTipActive = (ev.ptouch.pen_state & SDL_PEN_INPUT_ERASER_TIP) != 0;
                state.cursorScreenPos = {ev.ptouch.x, ev.ptouch.y};
                state.hasCursorPos = true;
                if (!io.WantCaptureMouse &&
                    !canvas::isPointOverStudioChrome(ev.ptouch.x, ev.ptouch.y, state, io.DisplaySize.x, io.DisplaySize.y)) {
                    beginCanvasPointer(ev.ptouch.x, ev.ptouch.y, false, true, true);
                }
            } else if (ev.type == SDL_EVENT_PEN_UP) {
                lastPenEventNs = evNow;
                penInContact = false;
                penEraserTipActive = (ev.ptouch.pen_state & SDL_PEN_INPUT_ERASER_TIP) != 0;
                endCanvasPointer(true, false);
            } else if (ev.type == SDL_EVENT_PEN_PROXIMITY_OUT) {
                penInContact = false;
                endCanvasPointer(true, false);
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                if (ev.button.which != SDL_PEN_MOUSEID && !isPenRecentlyActive(evNow)) {
                    state.cursorScreenPos = {ev.button.x, ev.button.y};
                    state.hasCursorPos = true;
                    if (!io.WantCaptureMouse &&
                        !canvas::isPointOverStudioChrome(ev.button.x, ev.button.y, state, io.DisplaySize.x, io.DisplaySize.y)) {
                        state.lastPressure = 1.0f;
                        state.lastTiltX = 0.0f;
                        state.lastTiltY = 0.0f;
                        penEraserTipActive = false;
                        beginCanvasPointer(ev.button.x, ev.button.y,
                                           ev.button.button == SDL_BUTTON_MIDDLE,
                                           ev.button.button == SDL_BUTTON_LEFT, false);
                    }
                }
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                if (ev.button.which != SDL_PEN_MOUSEID && !isPenRecentlyActive(evNow)) {
                    endCanvasPointer(ev.button.button == SDL_BUTTON_LEFT,
                                     ev.button.button == SDL_BUTTON_MIDDLE);
                }
            } else if (ev.type == SDL_EVENT_MOUSE_MOTION) {
                if (ev.motion.which != SDL_PEN_MOUSEID && !isPenRecentlyActive(evNow)) {
                    state.cursorScreenPos = {ev.motion.x, ev.motion.y};
                    state.hasCursorPos = true;
                    moveCanvasPointer(ev.motion.x, ev.motion.y, false);
                }
            }
        }

        ctrlHeld = (SDL_GetModState() & SDL_KMOD_CTRL) != 0;
        state.isZoomShortcutHeld = (ctrlHeld && spaceHeld);
        state.isScrubZooming = isZooming;
        state.isPanShortcutHeld = (spaceHeld && !ctrlHeld);
        state.isPanningActive = isPanning;

        Uint64 now = SDL_GetTicksNS();
        double dt = static_cast<double>(now - lastTick) / 1e9;
        lastTick = now;
        if (dt > 0.0001) state.fps = static_cast<float>(0.9 * state.fps + 0.1 * (1.0 / dt));
        if (state.statusToastTimer > 0.0f) state.statusToastTimer -= static_cast<float>(dt);

        if (doc.hasPendingReplay()) {
            canvas::stepPendingReplay(doc, 8.0);
        }

        // Crash-safe periodic autosave every 60s when running interactively
        if (captureDir.empty()) {
            autosaveAccum += dt;
            if (autosaveAccum >= 60.0) {
                autosaveAccum = 0.0;
                canvas::atomicAutosaveICDraw(doc, state.camera, autosavePath);
                persistSession();
            }
        }

        ImGui_ImplSDLGPU3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        if (state.hasCursorPos && isPenRecentlyActive(now)) {
            io.AddMousePosEvent(state.cursorScreenPos.x, state.cursorScreenPos.y);
        }
        ImGui::NewFrame();

        canvas::StudioActions actions;
        canvas::renderStudioUI(state, doc, renderer.uploadedTileCount(), actions);

        if (actions.wantNewDoc || actions.wantCloseDoc) {
            doc.resetAll();
            doc.markSaved();
            renderer.clearAllTileTextures();
            state.selection.clear();
            std::snprintf(state.projectPath, sizeof(state.projectPath), "Untitled.icdraw");
            state.hasNamedProject = false;
            state.showToast(actions.wantNewDoc ? "New infinite canvas" : "Closed document");
        }
        if (actions.wantOpenDialog) {
            std::string chosen = showOpenICDrawDialog();
            if (!chosen.empty() && canvas::loadProjectICDraw(doc, state.camera, chosen, true)) {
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
            if (canvas::loadProjectICDraw(doc, state.camera, actions.wantOpenRecentPath, true)) {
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
        if (actions.wantUndo && doc.undo()) state.showToast("Undo");
        if (actions.wantRedo && doc.redo()) state.showToast("Redo");
        if (actions.wantSaveAsDialog) {
            std::string chosen = showSaveICDrawDialog(state.projectPath);
            if (!chosen.empty() && canvas::atomicAutosaveICDraw(doc, state.camera, chosen)) {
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
            if (!target.empty() && canvas::atomicAutosaveICDraw(doc, state.camera, target)) {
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
                renderer.clearAllTileTextures();
                state.showToast(std::string("Loaded ") + state.projectPath);
            } else {
                state.showToast(std::string("Error loading ") + state.projectPath);
            }
        }
        if (actions.wantExportArtboard) {
            if (doc.activeArtboardIndex() >= 0 &&
                canvas::exportArtboardImage(doc, static_cast<size_t>(doc.activeArtboardIndex()), state.exportPath, actions.exportFormat)) {
                state.showToast(std::string("Exported ") + state.exportPath);
            } else {
                state.showToast("Export artboard failed (select an artboard)");
            }
        }
        if (actions.wantExportAllArtboards) {
            const char* ext = (actions.exportFormat == canvas::ExportImageFormat::JPEG) ? ".jpg" :
                              (actions.exportFormat == canvas::ExportImageFormat::WebP) ? ".webp" : ".png";
            size_t count = 0;
            for (size_t i = 0; i < doc.artboards().size(); ++i) {
                std::string p = "artboard_" + std::to_string(i + 1) + ext;
                if (canvas::exportArtboardImage(doc, i, p, actions.exportFormat)) count++;
            }
            state.showToast(count > 0 ? ("Exported " + std::to_string(count) + " artboards") : "No artboards to export");
        }
        if (actions.wantExportFullCanvas) {
            if (canvas::exportFullCanvasImage(doc, state.exportPath, actions.exportFormat)) {
                state.showToast("Exported full canvas");
            } else {
                state.showToast("Export full canvas failed (canvas empty)");
            }
        }
        if (actions.wantImportImage) {
            if (canvas::importImageAsLayer(doc, state.importPath, 0, 0)) {
                state.showToast("Imported image layer");
            } else {
                state.showToast(std::string("Import failed: ") + state.importPath);
            }
        }
        if (actions.wantApplyTransform && state.selection.active) {
            canvas::transformSelection(doc, state.selection, state.transformDX, state.transformDY,
                                       state.transformScale, state.transformRotDeg * 3.14159265f / 180.0f);
            state.transformDX = state.transformDY = state.transformRotDeg = 0.0f;
            state.transformScale = 1.0f;
            state.selection.clear();
            state.showToast("Applied transform");
        }
        if (actions.wantRasterizeActiveText) {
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
            running = false;
        }
        state.isMaximized = (SDL_GetWindowFlags(window) & SDL_WINDOW_MAXIMIZED) != 0;

        ImGui::Render();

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
                state.camera.zoom = 8.0f;
            } else if (captureFrame == 13) {
                capturePath = (fs::path(captureDir) / "build_zoomed_pencil.bmp").string();
            } else if (captureFrame >= 14) {
                running = false;
            }
            captureFrame++;
        }

        const canvas::SparseTileGrid& composited = doc.compositeGrid();
        const float bgRGBA[4] = {state.canvasBgSRGB[0], state.canvasBgSRGB[1], state.canvasBgSRGB[2], 1.0f};
        std::vector<canvas::GPULayerView> layers = {{999999ULL, &composited, 1.0f, true}};
        renderer.renderFrame(window, state.camera, layers, bgRGBA, capturePath);
    }

    if (captureDir.empty()) {
        canvas::atomicAutosaveICDraw(doc, state.camera, autosavePath);
        persistSession();
    }

    renderer.shutdown();
    ImGui::DestroyContext();
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
