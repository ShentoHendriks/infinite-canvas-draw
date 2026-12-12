#include "core/brush_engine.hpp"
#include "core/brush_library.hpp"
#include "features/brush_import.hpp"
#include "features/brush_presets.hpp"
#include "core/camera.hpp"
#include "core/color_space.hpp"
#include "core/document.hpp"
#include "core/half_float.hpp"
#include "core/text_renderer.hpp"
#include "core/tools_engine.hpp"
#include "gpu/gpu_renderer.hpp"
#include "io/project_io.hpp"
#include "ui/atelier_logo.hpp"
#include "ui/studio_theme.hpp"
#include "app/canvas_app.hpp"
#include "app/platform_dialogs.hpp"
#include "app/clipboard.hpp"
#include "app/capture_demo.hpp"
#include "app/brush_diagnostics.hpp"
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
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#endif

namespace fs = std::filesystem;

// Minimal graphite sketch helper ONLY used for --capture-demo automated screenshot verification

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

    // Never intercept top-right window control buttons (Min / Max / Close) as resize edges
    if (area->y >= 0 && area->y < 28 && area->x >= (w - 112)) {
        return SDL_HITTEST_NORMAL;
    }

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


// Headless brush diagnostics: --brush-dump <file> prints the imported settings;
// --brush-sheet <file> <out.png> [brushIdx] paints pressure/direction/tilt test
// strokes with the imported brush and exports a PNG for visual comparison.

namespace canvas::app {

CanvasApp::CanvasApp(Document& doc_, StudioState& state_, BrushEngine& brushEngine_,
                       GPURenderer& renderer_, SDL_Window* window_, ImGuiIO& io_,
                       std::string& captureDir_, const std::filesystem::path& exeDir_,
                       const std::string& brushLibraryDir_, const std::string& sessionPath_,
                       const std::string& autosavePath_, uint32_t& nextBrushId_)
    : doc(doc_), state(state_), brushEngine(brushEngine_), renderer(renderer_),
      window(window_), io(io_), captureDir(captureDir_), exeDir(exeDir_),
      brushLibraryDir(brushLibraryDir_), sessionPath(sessionPath_),
      autosavePath(autosavePath_), nextBrushId(nextBrushId_) {}

int runCanvasApp(int argc, char** argv) {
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
    {
        constexpr int kIconSize = 256;
        std::vector<uint8_t> iconPixels = canvas::ui::rasterizeAtelierLogo(kIconSize, true);
        if (!iconPixels.empty()) {
            SDL_Surface* iconSurface = SDL_CreateSurfaceFrom(
                kIconSize, kIconSize, SDL_PIXELFORMAT_RGBA32, iconPixels.data(), kIconSize * 4);
            if (iconSurface) {
                SDL_SetWindowIcon(window, iconSurface);
                SDL_DestroySurface(iconSurface);
            }
        }
    }

    fs::path exeDir = fs::path(argv[0]).parent_path();
    std::string shaderDir = (exeDir / "shaders").string();
    if (!fs::exists(shaderDir)) shaderDir = "build/shaders";

    // Install the bundled ABR as the default HB Sketch pencil preset.
    {
        std::string hbAbr = (exeDir / "assets" / "brushes" / "hb_sketch.abr").string();
        if (!fs::exists(hbAbr)) hbAbr = "assets/brushes/hb_sketch.abr";
        if (fs::exists(hbAbr)) {
            auto abr = canvas::features::importBrushFile(hbAbr);
            if (!abr.empty()) {
                canvas::BrushSettings hb = abr[0].settings;
                hb.size = 10.0f;
                hb.opacity = 1.0f;
                hb.flow = 1.0f;
                hb.spacing = 0.08f;
                hb.angleDeg = 25.0f;
                hb.roundness = 0.57f;
                hb.randomRotation = 0.09f;
                hb.scatter = 0.45f;
                hb.sizeJitter = 0.12f;
                hb.pressureSize = true;
                hb.pressureOpacity = true;
                hb.pressureGamma = 0.95f;
                // Curve (x^0.95): near-linear response — calibrated mid-range pressure
                // lands mid-weight, and only a firm press reaches full darkness/size.
                hb.pressureCurveActive = true;
                for (int i = 0; i < 5; ++i) {
                    const float cx = i * 0.25f;
                    hb.pressureCurve[i][0] = cx;
                    hb.pressureCurve[i][1] = std::pow(cx, 0.95f);
                }
                hb.pressureOpacityMin = 0.05f;
                hb.pressureOpacityMax = 1.0f;
                hb.pressureSizeMin = 0.25f;
                hb.pressureSizeMax = 1.0f;
                hb.blendByDarken = true;
                hb.stabilizer = 0.50f; // uniform 50% stabilization default (all brushes)
                canvas::features::installPresetTip(0, hb, true);
            }
        }
    }

    // Install the bundled Photoshop ABR as the Ballpoint Pen ink preset (index 9) exactly
    // as authored: the importer now maps its size/flow/opacity dynamics (Pen Pressure),
    // 66% minimum diameter, and smoothing value (0) onto the brush settings.
    {
        std::string bpAbr = (exeDir / "assets" / "brushes" / "ballpoint_pen.abr").string();
        if (!fs::exists(bpAbr)) bpAbr = "assets/brushes/ballpoint_pen.abr";
        if (fs::exists(bpAbr)) {
            auto abr = canvas::features::importBrushFile(bpAbr);
            if (!abr.empty()) {
                canvas::BrushSettings bp = abr[0].settings;
                // Gentle curve (x^1.15): mid pressure stays mid-weight; only a firm
                // press reaches full ballpoint darkness. Adjustable in the editor.
                bp.pressureCurveActive = true;
                for (int i = 0; i < 5; ++i) {
                    const float cx = i * 0.25f;
                    bp.pressureCurve[i][0] = cx;
                    bp.pressureCurve[i][1] = std::pow(cx, 1.15f);
                }
                bp.stabilizer = 0.50f; // uniform 50% stabilization default (all brushes)
                canvas::features::installPresetTip(9, bp, false, true);
            }
        }
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.IniFilename = nullptr;

    float displayScale = SDL_GetWindowDisplayScale(window);
    if (displayScale <= 0.0f) displayScale = 1.0f;
    const float baseFontPx = 13.0f; // compact type (Photoshop/PhotoCraft Pro ~12px)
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

    fs::path bundledLucide = exeDir / "assets" / "fonts" / "lucide.ttf";
    if (!fs::exists(bundledLucide)) bundledLucide = fs::path("assets/fonts/lucide.ttf");
    if (fs::exists(bundledLucide)) {
        static const ImWchar lucideRanges[] = { 0xE000, 0xF8FF, 0 };
        ImFontConfig iconCfg;
        iconCfg.MergeMode = true;
        iconCfg.PixelSnapH = true;
        iconCfg.OversampleH = 2;
        iconCfg.OversampleV = 2;
        iconCfg.GlyphMinAdvanceX = rasterFontPx;
        iconCfg.GlyphOffset = ImVec2(0.0f, std::round(1.0f * displayScale));
        iconCfg.RasterizerMultiply = 0.86f;
        iconCfg.FontLoaderFlags = ImGuiFreeTypeLoaderFlags_LightHinting;
        io.Fonts->AddFontFromFileTTF(bundledLucide.string().c_str(), std::round(13.5f * displayScale), &iconCfg, lucideRanges);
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

    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--bench-gpu-dab") {
            const int benchExit = runGpuDabBench(renderer);
            renderer.shutdown();
            ImGui::DestroyContext();
            SDL_DestroyWindow(window);
            SDL_Quit();
            return benchExit;
        }
        if (std::string(argv[i]) == "--test-gpu-stroke" && i + 1 < argc) {
            const int exitCode = runGpuStrokeSmoke(renderer, window, argv[++i]);
            renderer.shutdown();
            ImGui::DestroyContext();
            SDL_DestroyWindow(window);
            SDL_Quit();
            return exitCode;
        }
        if (std::string(argv[i]) == "--bench-project" && i + 2 < argc) {
            const std::string projPath = argv[++i];
            const std::string outDir = argv[++i];
            const int exitCode = runProjectBench(renderer, window, projPath, outDir);
            renderer.shutdown();
            ImGui::DestroyContext();
            SDL_DestroyWindow(window);
            SDL_Quit();
            return exitCode;
        }
    }

    // Global brush library: imported brushes live outside projects so every project sees them.
    const std::string brushLibraryDir = canvas::defaultBrushLibraryDir(exeDir.string());
    uint32_t nextBrushId = 1;
    {
        std::vector<canvas::BrushLibraryEntry> library;
        if (canvas::loadBrushLibrary(brushLibraryDir, library)) {
            for (auto& entry : library) {
                if (entry.id + 1 > nextBrushId) nextBrushId = entry.id + 1;
                state.importedBrushes.push_back(std::move(entry));
            }
        }
    }

    canvas::Document doc(std::numeric_limits<size_t>::max(), 100);
    canvas::BrushEngine brushEngine;
    const std::string sessionPath = (exeDir / ".atelier_state.json").string();
    const std::string autosavePath = (exeDir / ".autosave.icdraw").string();
    CanvasApp app(doc, state, brushEngine, renderer, window, io, captureDir, exeDir,
                       brushLibraryDir, sessionPath, autosavePath, nextBrushId);
    HitTestContext hitTestCtx{&state, &app.pointerBusy};
    SDL_SetWindowHitTest(window, atelierHitTest, &hitTestCtx);

    if (!captureDir.empty()) {
        fs::create_directories(captureDir);
    }

    if (!captureDir.empty()) {
        paintCaptureDemoPencilSketch(doc, brushEngine);
    } else {
        canvas::AtelierSessionState session;
        if (canvas::loadAtelierSession(session, sessionPath)) {
            state.recentFiles = std::move(session.recentFiles);
            state.penCalibration = session.penCalibration;
            state.penCalibrationOptOut = session.penCalOptOut;
            state.penUsageCount = session.penUsageCount;
            state.customFrameSizes = std::move(session.customFrameSizes);
            state.framePaperDpi = session.framePaperDpi;
            state.framePaperLandscape = session.framePaperLandscape;
        }
        // Reopen at the size/placement the user left the app (was: always a fresh
        // 1440x900 window, so the canvas felt lower-resolution on every launch).
        if (session.hasWindowRect) {
            int winW = session.windowW;
            int winH = session.windowH;
            SDL_Rect disp{};
            if (SDL_GetDisplayBounds(SDL_GetPrimaryDisplay(), &disp)) {
                winW = std::clamp(winW, 640, std::max(640, disp.w));
                winH = std::clamp(winH, 400, std::max(400, disp.h));
                SDL_SetWindowSize(window, winW, winH);
                if (session.windowX >= disp.x && session.windowX < disp.x + disp.w - 80 &&
                    session.windowY >= disp.y && session.windowY < disp.y + disp.h - 40) {
                    SDL_SetWindowPosition(window, session.windowX, session.windowY);
                }
            } else {
                SDL_SetWindowSize(window, winW, winH);
            }
            if (session.windowMaximized) SDL_MaximizeWindow(window);
        }
        if (fs::exists(autosavePath) && app.loadDocFrom(autosavePath)) {
            std::snprintf(state.projectPath, sizeof(state.projectPath), "%s", session.lastProjectPath.c_str());
            state.hasNamedProject = session.hasNamedProject;
            if (session.wasUnsaved) {
                doc.markUnsaved();
            } else {
                doc.markSaved();
            }
        }
    }




    // Remember the editing layer the first time an image/frame selection starts, and put it back
    // when the user clicks empty canvas to deselect.
























    // Usable viewport insets (logical px): tool rail + sub-sidebar (hidden
    // under the Frame tool), right dock, and the top chrome strip.

    // Fit a canvas rect into the usable viewport (window minus tool rail,
    // sub-sidebar, right dock, and top chrome), centered in what remains,
    // upright (rotation/flips cleared so the rect aligns with the screen).

    // Create a frame with its own background (paper) layer under any adopted
    // overlapping content, as one undoable step. Returns the frame index.




    while (app.running) {
        app.ctrlHeld = (SDL_GetModState() & SDL_KMOD_CTRL) != 0;
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            app.dispatchEvent(ev);
        }
        const Uint64 now = app.updateBeforeFrame();

        ImGui_ImplSDLGPU3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        if (state.hasCursorPos && app.isPenRecentlyActive(now)) {
            io.AddMousePosEvent(state.cursorScreenPos.x, state.cursorScreenPos.y);
        }
        ImGui::NewFrame();

        canvas::StudioActions actions;
        canvas::renderStudioUI(state, doc, renderer.uploadedTileCount(), actions);
        app.handleStudioActions(actions);
        state.isMaximized = (SDL_GetWindowFlags(window) & SDL_WINDOW_MAXIMIZED) != 0;
        ImGui::Render();
        app.presentFrame();
    }

    if (captureDir.empty()) {
        app.saveDocTo(autosavePath);
        app.persistSession();
    }

    renderer.shutdown();
    ImGui::DestroyContext();
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}

} // namespace canvas::app
