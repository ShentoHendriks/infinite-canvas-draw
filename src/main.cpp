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
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlgpu3.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

// Minimal graphite sketch helper ONLY used for --capture-demo automated screenshot verification
static void paintCaptureDemoPencilSketch(canvas::Document& doc, canvas::BrushEngine& engine) {
    doc.resetAll();
    canvas::ClipRect noClip{};
    canvas::BrushSettings pencil;
    pencil.tip = canvas::BrushTipKind::GraphitePencil;
    pencil.size = 10.0f;
    pencil.hardness = 0.55f;
    pencil.opacity = 0.92f;
    pencil.flow = 0.62f;
    pencil.spacing = 0.06f;
    pencil.colorR = canvas::srgbToLinear(0.14f);
    pencil.colorG = canvas::srgbToLinear(0.15f);
    pencil.colorB = canvas::srgbToLinear(0.17f);

    for (int i = 0; i <= 80; ++i) {
        float t = static_cast<float>(i) / 80.0f;
        float a = -2.4f + 4.4f * t;
        float p = 0.25f + 0.75f * std::sin(t * 3.14159265f);
        canvas::StrokeSample s{std::cos(a) * 180.0f, std::sin(a) * 105.0f, p, 0.2f, 0.1f};
        if (i == 0) engine.beginStroke(s);
        engine.strokeTo(doc.activeLayer().grid, pencil, s, false, noClip);
    }
    engine.endStroke();
    doc.markAllCompositeDirty();
}

struct HitTestContext {
    canvas::StudioState* state = nullptr;
};

static SDL_HitTestResult SDLCALL atelierHitTest(SDL_Window* win, const SDL_Point* area, void* data) {
    auto* ctx = static_cast<HitTestContext*>(data);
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

    if (ctx && ctx->state && area->y >= 0 && area->y < 40) {
        if (static_cast<float>(area->x) >= ctx->state->headerDragMinX &&
            static_cast<float>(area->x) <= ctx->state->headerDragMaxX) {
            return SDL_HITTEST_DRAGGABLE;
        }
    }
    return SDL_HITTEST_NORMAL;
}

int main(int argc, char** argv) {
    std::string captureDir;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--capture-demo" && i + 1 < argc) {
            captureDir = argv[++i];
        }
    }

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

    std::string sysFont = canvas::findDefaultSystemFont();
    if (!sysFont.empty()) {
        io.Fonts->AddFontFromFileTTF(sysFont.c_str(), 15.5f);
    }

    canvas::StudioState state;
    state.syncColorFromSRGB();
    canvas::applyStudioTheme(state.theme);

    HitTestContext hitTestCtx{&state};
    SDL_SetWindowHitTest(window, atelierHitTest, &hitTestCtx);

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
    if (!captureDir.empty()) {
        paintCaptureDemoPencilSketch(doc, brushEngine);
    }

    bool running = true;
    bool isPainting = false;
    bool isPanning = false;
    bool spaceHeld = false;
    int captureFrame = 0;
    double autosaveAccum = 0.0;
    Uint64 lastTick = SDL_GetTicksNS();

    if (!captureDir.empty()) {
        fs::create_directories(captureDir);
    }

    bool penEraserTipActive = false;
    canvas::Vec2 lastSymSample{0.0f, 0.0f};
    auto stampWithSymmetry = [&](const canvas::StrokeSample& s, bool isFirst) {
        canvas::Layer& layer = doc.activeLayer();
        canvas::ClipRect clip = doc.activeClipRect();
        canvas::BrushSettings effBrush = state.brush;
        if (penEraserTipActive) effBrush.eraser = true;
        auto onTouch = [&](const canvas::TileKey& tk) { doc.snapshotTileBeforeEdit(tk); };
        if (state.symmetry.mode == canvas::SymmetryMode::None) {
            if (isFirst) {
                brushEngine.beginStroke(s);
                brushEngine.stampDab(layer.grid, effBrush, s.x, s.y, s.pressure, s.tiltX, s.tiltY,
                                     layer.alphaLock, clip, onTouch);
            } else {
                brushEngine.strokeTo(layer.grid, effBrush, s, layer.alphaLock, clip, onTouch);
            }
        } else {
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

    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            ImGui_ImplSDL3_ProcessEvent(&ev);
            if (ev.type == SDL_EVENT_QUIT) {
                running = false;
            } else if (ev.type == SDL_EVENT_KEY_DOWN && !io.WantTextInput) {
                bool ctrl = (ev.key.mod & SDL_KMOD_CTRL) != 0;
                if (ctrl && ev.key.key == SDLK_Z) {
                    if (doc.undo()) state.showToast("Undo");
                } else if (ctrl && ev.key.key == SDLK_Y) {
                    if (doc.redo()) state.showToast("Redo");
                } else if (ctrl && ev.key.key == SDLK_S) {
                    if (canvas::atomicAutosaveICDraw(doc, state.camera, state.projectPath)) {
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
                else if (ev.key.key == SDLK_H) state.camera.flipX = !state.camera.flipX;
                else if (ev.key.key == SDLK_Q) state.camera.rotation -= 0.261799f;
                else if (ev.key.key == SDLK_R) state.camera.rotation += 0.261799f;
                else if (ev.key.key == SDLK_SPACE) spaceHeld = true;
                else if (ev.key.key == SDLK_LEFTBRACKET) state.brush.size = std::max(1.0f, state.brush.size * 0.85f);
                else if (ev.key.key == SDLK_RIGHTBRACKET) state.brush.size = std::min(180.0f, state.brush.size * 1.15f);
            } else if (ev.type == SDL_EVENT_KEY_UP) {
                if (ev.key.key == SDLK_SPACE) spaceHeld = false;
            } else if (ev.type == SDL_EVENT_MOUSE_WHEEL && !io.WantCaptureMouse) {
                float factor = (ev.wheel.y > 0) ? 1.12f : (1.0f / 1.12f);
                float mx, my;
                SDL_GetMouseState(&mx, &my);
                state.camera.zoomAtScreenPoint(factor, {mx, my}, {io.DisplaySize.x, io.DisplaySize.y});
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && !io.WantCaptureMouse) {
                if (ev.button.which != SDL_PEN_MOUSEID) {
                    state.lastPressure = 1.0f;
                    state.lastTiltX = 0.0f;
                    state.lastTiltY = 0.0f;
                    penEraserTipActive = false;
                }
                canvas::Vec2 cp = state.camera.screenToCanvas({ev.button.x, ev.button.y}, {io.DisplaySize.x, io.DisplaySize.y});
                if (ev.button.button == SDL_BUTTON_MIDDLE || spaceHeld || state.activeTool == canvas::ToolKind::Pan) {
                    isPanning = true;
                } else if (ev.button.button == SDL_BUTTON_LEFT) {
                    if (state.activeTool == canvas::ToolKind::Brush || state.activeTool == canvas::ToolKind::Eraser) {
                        isPainting = true;
                        doc.beginTransaction(state.brush.eraser ? "Erase" : "Brush Stroke");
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
                        size_t n = canvas::floodFill(doc, static_cast<int32_t>(std::floor(cp.x)),
                                                     static_cast<int32_t>(std::floor(cp.y)),
                                                     state.brush.colorR, state.brush.colorG, state.brush.colorB,
                                                     state.brush.opacity, state.fillTolerance);
                        state.showToast("Filled " + std::to_string(n) + " px");
                    } else if (state.activeTool == canvas::ToolKind::Text) {
                        auto& tl = doc.addLayer("Text Layer");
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
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                if (ev.button.button == SDL_BUTTON_LEFT) {
                    if (isPainting) {
                        isPainting = false;
                        brushEngine.endStroke();
                        doc.commitTransaction();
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
                            state.selection.setRect(static_cast<int32_t>(std::floor(state.dragStartCanvas.x)),
                                                    static_cast<int32_t>(std::floor(state.dragStartCanvas.y)),
                                                    static_cast<int32_t>(std::ceil(state.dragEndCanvas.x)),
                                                    static_cast<int32_t>(std::ceil(state.dragEndCanvas.y)));
                        } else if (state.activeTool == canvas::ToolKind::SelectLasso) {
                            state.selection.setLasso(state.pendingLasso);
                        }
                    }
                }
                if (ev.button.button == SDL_BUTTON_MIDDLE || isPanning) {
                    isPanning = false;
                }
            } else if (ev.type == SDL_EVENT_MOUSE_MOTION) {
                state.cursorCanvasPos = state.camera.screenToCanvas({ev.motion.x, ev.motion.y}, {io.DisplaySize.x, io.DisplaySize.y});
                if (isPanning) {
                    state.camera.panByScreenDelta({ev.motion.xrel, ev.motion.yrel});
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
            } else if (ev.type == SDL_EVENT_PEN_DOWN || ev.type == SDL_EVENT_PEN_UP) {
                penEraserTipActive = (ev.ptouch.pen_state & SDL_PEN_INPUT_ERASER_TIP) != 0;
            } else if (ev.type == SDL_EVENT_PEN_MOTION) {
                penEraserTipActive = (ev.pmotion.pen_state & SDL_PEN_INPUT_ERASER_TIP) != 0;
            } else if (ev.type == SDL_EVENT_PEN_AXIS) {
                if (ev.paxis.axis == SDL_PEN_AXIS_PRESSURE) state.lastPressure = std::clamp(ev.paxis.value, 0.05f, 1.0f);
                else if (ev.paxis.axis == SDL_PEN_AXIS_XTILT) state.lastTiltX = ev.paxis.value / 90.0f;
                else if (ev.paxis.axis == SDL_PEN_AXIS_YTILT) state.lastTiltY = ev.paxis.value / 90.0f;
            }
        }

        Uint64 now = SDL_GetTicksNS();
        double dt = static_cast<double>(now - lastTick) / 1e9;
        lastTick = now;
        if (dt > 0.0001) state.fps = static_cast<float>(0.9 * state.fps + 0.1 * (1.0 / dt));
        if (state.statusToastTimer > 0.0f) state.statusToastTimer -= static_cast<float>(dt);

        // Crash-safe periodic autosave every 60s when running interactively
        if (captureDir.empty()) {
            autosaveAccum += dt;
            if (autosaveAccum >= 60.0) {
                autosaveAccum = 0.0;
                canvas::atomicAutosaveICDraw(doc, state.camera, ".autosave.icdraw");
            }
        }

        ImGui_ImplSDLGPU3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();

        canvas::StudioActions actions;
        canvas::renderStudioUI(state, doc, renderer.uploadedTileCount(), actions);

        if (actions.wantNewDoc) {
            doc.resetAll();
            renderer.clearAllTileTextures();
            state.selection.clear();
            state.showToast("New infinite canvas");
        }
        if (actions.wantUndo && doc.undo()) state.showToast("Undo");
        if (actions.wantRedo && doc.redo()) state.showToast("Redo");
        if (actions.wantSaveProject) {
            if (canvas::atomicAutosaveICDraw(doc, state.camera, state.projectPath)) {
                state.showToast(std::string("Saved ") + state.projectPath);
            } else {
                state.showToast(std::string("Error saving ") + state.projectPath);
            }
        }
        if (actions.wantLoadProject) {
            if (canvas::loadProjectICDraw(doc, state.camera, state.projectPath)) {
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
            } else if (captureFrame >= 11) {
                running = false;
            }
            captureFrame++;
        }

        const canvas::SparseTileGrid& composited = doc.compositeGrid();
        const float bgRGBA[4] = {state.canvasBgSRGB[0], state.canvasBgSRGB[1], state.canvasBgSRGB[2], 1.0f};
        std::vector<canvas::GPULayerView> layers = {{999999ULL, &composited, 1.0f, true}};
        renderer.renderFrame(window, state.camera, layers, bgRGBA, capturePath);
    }

    renderer.shutdown();
    ImGui::DestroyContext();
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
