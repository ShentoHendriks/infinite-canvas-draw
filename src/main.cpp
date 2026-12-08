#include "core/brush_engine.hpp"
#include "core/camera.hpp"
#include "core/half_float.hpp"
#include "core/sparse_tile_grid.hpp"
#include "gpu/gpu_renderer.hpp"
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

static void paintDemoComposition(canvas::SparseTileGrid& grid, canvas::BrushEngine& engine) {
    canvas::ClipRect noClip{};
    // Sweep expressive strokes across negative and positive infinite coordinates
    auto drawArc = [&](float cx, float cy, float rx, float ry, float a0, float a1,
                       float r, float g, float b, float size, canvas::BrushTipKind tip) {
        canvas::BrushSettings bs;
        bs.size = size;
        bs.hardness = 0.55f;
        bs.opacity = 0.92f;
        bs.flow = 0.78f;
        bs.spacing = 0.12f;
        bs.tip = tip;
        bs.colorR = canvas::srgbToLinear(r);
        bs.colorG = canvas::srgbToLinear(g);
        bs.colorB = canvas::srgbToLinear(b);

        const int steps = 90;
        for (int i = 0; i <= steps; ++i) {
            float t = static_cast<float>(i) / static_cast<float>(steps);
            float a = a0 + (a1 - a0) * t;
            float p = 0.25f + 0.75f * std::sin(t * 3.14159265f);
            canvas::StrokeSample s{cx + std::cos(a) * rx, cy + std::sin(a) * ry, p, 0.0f, 0.0f};
            if (i == 0) engine.beginStroke(s);
            engine.strokeTo(grid, bs, s, false, noClip);
        }
        engine.endStroke();
    };

    // Luminous nebula / drafting ribbon spanning (-360..+360, -240..+240)
    drawArc(0.0f, 0.0f, 310.0f, 160.0f, -2.6f, 0.9f, 0.14f, 0.42f, 0.88f, 64.0f, canvas::BrushTipKind::SoftRound);
    drawArc(-30.0f, 15.0f, 260.0f, 125.0f, -2.2f, 1.3f, 0.96f, 0.62f, 0.05f, 38.0f, canvas::BrushTipKind::Charcoal);
    drawArc(20.0f, -25.0f, 180.0f, 110.0f, -0.5f, 3.4f, 0.98f, 0.85f, 0.45f, 22.0f, canvas::BrushTipKind::FlatCalligraphy);
    drawArc(-140.0f, -80.0f, 95.0f, 95.0f, 0.0f, 6.28f, 0.95f, 0.32f, 0.22f, 18.0f, canvas::BrushTipKind::SpeckleGrain);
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

    SDL_WindowFlags winFlags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    SDL_Window* window = SDL_CreateWindow("Infinite Canvas Studio (C++20 / RGBA16F)", 1440, 900, winFlags);
    if (!window) {
        std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    // Locate compiled shaders next to executable
    fs::path exeDir = fs::path(argv[0]).parent_path();
    std::string shaderDir = (exeDir / "shaders").string();
    if (!fs::exists(shaderDir)) {
        shaderDir = "build/shaders";
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.IniFilename = nullptr; // Keep workspace clean of imgui.ini

    // Load crisp system font on Windows if available
    if (fs::exists("C:/Windows/Fonts/segoeui.ttf")) {
        io.Fonts->AddFontFromFileTTF("C:/Windows/Fonts/segoeui.ttf", 16.0f);
    }

    canvas::StudioState state;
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

    canvas::SparseTileGrid grid(2048);
    canvas::BrushEngine brushEngine;
    canvas::ClipRect noClip{};

    // Seed initial demo stroke so first frame is immediately alive
    paintDemoComposition(grid, brushEngine);

    bool running = true;
    bool isPainting = false;
    bool isPanning = false;
    bool spaceHeld = false;
    int captureFrame = 0;
    Uint64 lastTick = SDL_GetTicksNS();

    if (!captureDir.empty()) {
        fs::create_directories(captureDir);
    }

    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            ImGui_ImplSDL3_ProcessEvent(&ev);
            if (ev.type == SDL_EVENT_QUIT) {
                running = false;
            } else if (ev.type == SDL_EVENT_KEY_DOWN && !io.WantTextInput) {
                if (ev.key.key == SDLK_TAB) state.zenMode = !state.zenMode;
                else if (ev.key.key == SDLK_B) { state.activeTool = canvas::ToolKind::Brush; state.brush.eraser = false; }
                else if (ev.key.key == SDLK_E) { state.activeTool = canvas::ToolKind::Eraser; state.brush.eraser = true; }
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
                if (ev.button.button == SDL_BUTTON_MIDDLE || spaceHeld || state.activeTool == canvas::ToolKind::Pan) {
                    isPanning = true;
                } else if (ev.button.button == SDL_BUTTON_LEFT) {
                    isPainting = true;
                    canvas::Vec2 cp = state.camera.screenToCanvas({ev.button.x, ev.button.y}, {io.DisplaySize.x, io.DisplaySize.y});
                    canvas::StrokeSample s{cp.x, cp.y, state.lastPressure, 0.0f, 0.0f};
                    brushEngine.beginStroke(s);
                    brushEngine.strokeTo(grid, state.brush, s, false, noClip);
                }
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                if (ev.button.button == SDL_BUTTON_LEFT) {
                    isPainting = false;
                    brushEngine.endStroke();
                }
                if (ev.button.button == SDL_BUTTON_MIDDLE || isPanning) {
                    isPanning = false;
                }
            } else if (ev.type == SDL_EVENT_MOUSE_MOTION) {
                state.cursorCanvasPos = state.camera.screenToCanvas({ev.motion.x, ev.motion.y}, {io.DisplaySize.x, io.DisplaySize.y});
                if (isPanning) {
                    state.camera.panByScreenDelta({ev.motion.xrel, ev.motion.yrel});
                } else if (isPainting && !io.WantCaptureMouse) {
                    canvas::StrokeSample s{state.cursorCanvasPos.x, state.cursorCanvasPos.y, state.lastPressure, 0.0f, 0.0f};
                    brushEngine.strokeTo(grid, state.brush, s, false, noClip);
                }
            } else if (ev.type == SDL_EVENT_PEN_AXIS) {
                if (ev.paxis.axis == SDL_PEN_AXIS_PRESSURE) {
                    state.lastPressure = std::clamp(ev.paxis.value, 0.05f, 1.0f);
                }
            }
        }

        Uint64 now = SDL_GetTicksNS();
        double dt = static_cast<double>(now - lastTick) / 1e9;
        lastTick = now;
        if (dt > 0.0001) state.fps = static_cast<float>(0.9 * state.fps + 0.1 * (1.0 / dt));

        ImGui_ImplSDLGPU3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();

        bool wantClear = false;
        canvas::renderStudioUI(state, grid, renderer.uploadedTileCount(), wantClear);
        if (wantClear) {
            grid.clear();
            renderer.clearAllTileTextures();
        }

        ImGui::Render();

        std::string capturePath;
        if (!captureDir.empty()) {
            if (captureFrame == 2) {
                capturePath = (fs::path(captureDir) / "core_studio.bmp").string();
            } else if (captureFrame == 4) {
                state.zenMode = true;
            } else if (captureFrame == 6) {
                capturePath = (fs::path(captureDir) / "core_zen.bmp").string();
            } else if (captureFrame >= 7) {
                running = false;
            }
            captureFrame++;
        }

        const float bgRGBA[4] = {0.067f, 0.075f, 0.090f, 1.0f};
        std::vector<canvas::GPULayerView> layers = {{1, &grid, 1.0f, true}};
        renderer.renderFrame(window, state.camera, layers, bgRGBA, capturePath);
    }

    renderer.shutdown();
    ImGui::DestroyContext();
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
