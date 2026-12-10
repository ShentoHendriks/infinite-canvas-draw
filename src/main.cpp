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

static std::string showExportFileDialog(const char* defaultName, canvas::ExportImageFormat exportFmt) {
#ifdef _WIN32
    const char* defExt = "png";
    const char* filter = "PNG Image (*.png)\0*.png\0All Files (*.*)\0*.*\0";
    if (exportFmt == canvas::ExportImageFormat::JPEG) {
        defExt = "jpg";
        filter = "JPEG Image (*.jpg;*.jpeg)\0*.jpg;*.jpeg\0All Files (*.*)\0*.*\0";
    } else if (exportFmt == canvas::ExportImageFormat::PDF) {
        defExt = "pdf";
        filter = "PDF Document (*.pdf)\0*.pdf\0All Files (*.*)\0*.*\0";
    }
    char fileBuf[1024] = {};
    if (defaultName && defaultName[0] != '\0') {
        std::snprintf(fileBuf, sizeof(fileBuf), "%s.%s", defaultName, defExt);
    } else {
        std::snprintf(fileBuf, sizeof(fileBuf), "export.%s", defExt);
    }
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = sizeof(fileBuf);
    ofn.lpstrDefExt = defExt;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetSaveFileNameA(&ofn)) {
        return std::string(fileBuf);
    }
#else
    (void)defaultName;
    (void)exportFmt;
#endif
    return {};
}

static std::string showBrushImportDialog() {
#ifdef _WIN32
    char fileBuf[1024] = {};
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter =
        "Brush files (*.abr;*.sut;*.brush;*.brushset;*.png;*.jpg;*.webp)\0*.abr;*.sut;*.brush;*.brushset;*.png;*.jpg;*.jpeg;*.webp\0"
        "Photoshop Brushes (*.abr)\0*.abr\0"
        "Clip Studio Brushes (*.sut)\0*.sut\0"
        "Procreate Brushes (*.brush;*.brushset)\0*.brush;*.brushset\0"
        "Brush tip images (*.png;*.jpg;*.webp)\0*.png;*.jpg;*.jpeg;*.webp\0"
        "All Files (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = sizeof(fileBuf);
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameA(&ofn)) return std::string(fileBuf);
#endif
    return {};
}

static bool pasteImageFromClipboard(canvas::Document& doc, int32_t centerX, int32_t centerY) {
#ifdef _WIN32
    if (!OpenClipboard(nullptr)) return false;

    bool pasted = false;
    if (IsClipboardFormatAvailable(CF_DIB)) {
        HANDLE hDib = GetClipboardData(CF_DIB);
        if (hDib) {
            const uint8_t* ptr = static_cast<const uint8_t*>(GlobalLock(hDib));
            if (ptr) {
                const SIZE_T totalBytes = GlobalSize(hDib);
                if (totalBytes >= sizeof(BITMAPINFOHEADER)) {
                    const auto* bih = reinterpret_cast<const BITMAPINFOHEADER*>(ptr);
                    const int32_t w = bih->biWidth;
                    const int32_t h = std::abs(bih->biHeight);
                    const bool topDown = (bih->biHeight < 0);
                    const uint16_t bpp = bih->biBitCount;
                    if (w > 0 && h > 0 && (bpp == 24 || bpp == 32) &&
                        (bih->biCompression == BI_RGB || bih->biCompression == BI_BITFIELDS)) {
                        size_t offset = bih->biSize;
                        if (bih->biCompression == BI_BITFIELDS && bih->biSize == sizeof(BITMAPINFOHEADER)) {
                            offset += 12; // 3 DWORD channel masks
                        } else if (bih->biClrUsed > 0) {
                            offset += static_cast<size_t>(bih->biClrUsed) * 4u;
                        }
                        const size_t stride = ((static_cast<size_t>(w) * bpp + 31u) / 32u) * 4u;
                        if (offset + stride * static_cast<size_t>(h) <= totalBytes) {
                            const uint8_t* pixels = ptr + offset;
                            std::vector<uint8_t> rgba(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
                            bool anyNonZeroAlpha = false;
                            if (bpp == 32) {
                                for (int32_t y = 0; y < h; ++y) {
                                    const int32_t srcY = topDown ? y : (h - 1 - y);
                                    const uint8_t* row = pixels + static_cast<size_t>(srcY) * stride;
                                    for (int32_t x = 0; x < w; ++x) {
                                        if (row[x * 4 + 3] != 0) { anyNonZeroAlpha = true; break; }
                                    }
                                    if (anyNonZeroAlpha) break;
                                }
                            }
                            for (int32_t y = 0; y < h; ++y) {
                                const int32_t srcY = topDown ? y : (h - 1 - y);
                                const uint8_t* row = pixels + static_cast<size_t>(srcY) * stride;
                                for (int32_t x = 0; x < w; ++x) {
                                    const size_t di = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4u;
                                    if (bpp == 32) {
                                        rgba[di + 0] = row[x * 4 + 2];
                                        rgba[di + 1] = row[x * 4 + 1];
                                        rgba[di + 2] = row[x * 4 + 0];
                                        rgba[di + 3] = anyNonZeroAlpha ? row[x * 4 + 3] : 255;
                                    } else {
                                        rgba[di + 0] = row[x * 3 + 2];
                                        rgba[di + 1] = row[x * 3 + 1];
                                        rgba[di + 2] = row[x * 3 + 0];
                                        rgba[di + 3] = 255;
                                    }
                                }
                            }
                            pasted = canvas::importImageFromMemoryAsLayer(
                                doc, rgba.data(), w, h, centerX - w / 2, centerY - h / 2, "Pasted Image");
                        }
                    }
                }
                GlobalUnlock(hDib);
            }
        }
    } else if (IsClipboardFormatAvailable(CF_HDROP)) {
        HDROP hDrop = static_cast<HDROP>(GetClipboardData(CF_HDROP));
        if (hDrop) {
            UINT count = DragQueryFileA(hDrop, 0xFFFFFFFF, nullptr, 0);
            for (UINT i = 0; i < count; ++i) {
                char filePath[1024] = {};
                if (DragQueryFileA(hDrop, i, filePath, sizeof(filePath)) > 0) {
                    if (canvas::importImageAsLayer(doc, filePath, centerX, centerY)) {
                        // Re-center image layer around viewport center
                        auto& layer = doc.activeLayer();
                        if (layer.imageData.isImageLayer) {
                            layer.imageData.x = static_cast<float>(centerX) - layer.imageData.width * 0.5f;
                            layer.imageData.y = static_cast<float>(centerY) - layer.imageData.height * 0.5f;
                            canvas::rasterizeImageLayer(layer);
                            doc.markAllCompositeDirty();
                        }
                        pasted = true;
                        break;
                    }
                }
            }
        }
    }

    CloseClipboard();
    return pasted;
#else
    (void)doc; (void)centerX; (void)centerY;
    return false;
#endif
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
                hb.pressureGamma = 1.3f;
                // Gentler sensitivity curve (sampled x^1.3): gamma 1.8 crushed light/mid
                // pressures into a dried-out line that needed a hard press.
                hb.pressureCurveActive = true;
                for (int i = 0; i < 5; ++i) {
                    const float cx = i * 0.25f;
                    hb.pressureCurve[i][0] = cx;
                    hb.pressureCurve[i][1] = std::pow(cx, 1.3f);
                }
                hb.pressureOpacityMin = 0.05f;
                hb.pressureOpacityMax = 1.0f;
                hb.pressureSizeMin = 0.25f;
                hb.pressureSizeMax = 1.0f;
                hb.blendByDarken = true;
                hb.stabilizer = 0.10f; // HB's hand-tuned feel (its ABR smoothing is off)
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
                // Mild sensitivity boost (x^0.85) so normal handwriting pressure lays a
                // proper ballpoint line without pressing hard; adjustable in the editor.
                bp.pressureCurveActive = true;
                for (int i = 0; i < 5; ++i) {
                    const float cx = i * 0.25f;
                    bp.pressureCurve[i][0] = cx;
                    bp.pressureCurve[i][1] = std::pow(cx, 0.85f);
                }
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
    auto exportToolState = [&]() -> canvas::ProjectToolState {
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
        ts.colorHue = state.colorHue;
        ts.colorSat = state.colorSat;
        ts.colorVal = state.colorVal;
        if (state.customPresetsInitialized) {
            ts.customPresetBrushes.assign(std::begin(state.customPresetBrushes),
                                          std::end(state.customPresetBrushes));
        }
        ts.colorHistory = state.colorHistory;
        return ts;
    };
    auto importToolState = [&](const canvas::ProjectToolState& ts) {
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
    };
    uint64_t lastAutosaveRevision = ~0ull;
    auto saveDocTo = [&](const std::string& path) -> bool {
        canvas::ProjectToolState ts = exportToolState();
        const bool ok = canvas::atomicAutosaveICDraw(doc, state.camera, path, &ts);
        if (ok) lastAutosaveRevision = doc.revision();
        return ok;
    };
    auto loadDocFrom = [&](const std::string& path) -> bool {
        canvas::ProjectToolState ts;
        if (!canvas::loadProjectICDraw(doc, state.camera, path, &ts)) return false;
        importToolState(ts);
        state.selectedImageLayerId = 0;
        state.lastLayerBeforeSelection = 0;
        lastAutosaveRevision = doc.revision();
        return true;
    };

    if (!captureDir.empty()) {
        paintCaptureDemoPencilSketch(doc, brushEngine);
    } else {
        canvas::AtelierSessionState session;
        if (canvas::loadAtelierSession(session, sessionPath)) {
            state.recentFiles = std::move(session.recentFiles);
        }
        if (fs::exists(autosavePath) && loadDocFrom(autosavePath)) {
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
    bool isMovingSelection = false;
    bool isScalingSelection = false;
    int selectionScaleHandle = -1;
    float selScaleAnchorX = 0.0f, selScaleAnchorY = 0.0f;
    float selScaleOrigCenterX = 0.0f, selScaleOrigCenterY = 0.0f;
    float selScaleOrigW = 1.0f, selScaleOrigH = 1.0f;
    float selScaleStartScale = 1.0f;
    std::vector<canvas::RGBA16F> liftedSelectionPixels;
    uint64_t liftedSelectionLayerId = 0;
    bool hasLiftedSelection = false;
    canvas::SparseTileGrid selectionGpuGrid{4096};
    uint64_t selectionGpuLayerId = 0;
    bool selectionGpuPreview = false;
    std::vector<canvas::TileKey> selectionPreviewTiles;
    std::unordered_map<canvas::TileKey, std::unique_ptr<canvas::Tile>, canvas::TileKeyHash>
        selectionPreviewBaseTiles;
    bool selectionPreviewDirty = false;
    bool imagePreviewDirty = false;
    int32_t imagePendingShiftX = 0;
    int32_t imagePendingShiftY = 0;
    bool imageGpuPreview = false;
    float imageGpuBaseX = 0.0f, imageGpuBaseY = 0.0f;
    float imageGpuBaseW = 1.0f, imageGpuBaseH = 1.0f;
    std::vector<uint64_t> hiddenFramePreviewLayers;
    bool selectionBeforeActive = false;
    int32_t selectionBeforeRect[4] = {0, 0, 0, 0};
    canvas::Vec2 selectionMoveStart{0.0f, 0.0f};
    float selectionMoveStartDX = 0.0f;
    float selectionMoveStartDY = 0.0f;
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
    enum class SelectDragMode { None, Move, Handle };
    SelectDragMode selectDragMode = SelectDragMode::None;
    bool selectTargetIsFrame = false;
    int selectHandleIdx = -1;
    canvas::Vec2 selectDragOriginCanvas{0.0f, 0.0f};
    float selectOrigX = 0.0f, selectOrigY = 0.0f, selectOrigW = 0.0f, selectOrigH = 0.0f;
    bool savedImgVisBeforePreview = true;
    uint64_t pendingFrameTranslateId = 0;
    int32_t pendingFrameDx = 0;
    int32_t pendingFrameDy = 0;
    uint64_t xformImageLayerId = 0;
    float xformImgBeforeX = 0.0f, xformImgBeforeY = 0.0f;
    float xformImgBeforeW = 0.0f, xformImgBeforeH = 0.0f;
    uint64_t xformFrameId = 0;
    canvas::Artboard xformFrameBefore{};
    int32_t xformFrameDx = 0;
    int32_t xformFrameDy = 0;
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

    auto selectedImageLayer = [&]() -> canvas::Layer* {
        if (state.selectedImageLayerId == 0) return nullptr;
        for (auto& l : doc.layers()) {
            if (l && l->id == state.selectedImageLayerId && l->imageData.isImageLayer) return l.get();
        }
        return nullptr;
    };

    // Remember the editing layer the first time an image/frame selection starts, and put it back
    // when the user clicks empty canvas to deselect.
    auto rememberLayerBeforeSelection = [&]() {
        if (state.selectedImageLayerId != 0) return;
        if (doc.layers().empty()) return;
        const auto& current = doc.activeLayer();
        if (current.imageData.isImageLayer) return;
        if (state.lastLayerBeforeSelection == 0 || doc.activeArtboardIndex() < 0) {
            state.lastLayerBeforeSelection = current.id;
        }
    };

    auto restoreLayerBeforeSelection = [&]() {
        if (state.lastLayerBeforeSelection == 0) return;
        const uint64_t targetId = state.lastLayerBeforeSelection;
        state.lastLayerBeforeSelection = 0;
        for (size_t i = 0; i < doc.layers().size(); ++i) {
            if (doc.layers()[i] && doc.layers()[i]->id == targetId) {
                doc.setActiveLayerIndex(i);
                return;
            }
        }
    };

    auto deselectImageAndRestoreLayer = [&]() {
        if (state.selectedImageLayerId == 0) return;
        state.selectedImageLayerId = 0;
        restoreLayerBeforeSelection();
    };

    auto beginSelectionPreview = [&]() {
        if (!hasLiftedSelection || state.selection.w <= 0 || state.selection.h <= 0) return;
        // The lifted pixels are already removed from the active layer, so drawing the preview
        // shows the move/scale in real time without duplicating the source.
        if (static_cast<int64_t>(state.selection.w) * state.selection.h > 8000000) return;
        const canvas::Layer& active = doc.activeLayer();
        std::vector<uint8_t> rgba;
        if (!canvas::buildLiftedPreviewRGBA8(liftedSelectionPixels, state.selection.w, state.selection.h,
                                             active.opacity, rgba)) return;
        SDL_GPUTexture* tex = renderer.uploadPreviewRGBA8(
            rgba.data(), state.selection.w, state.selection.h);
        if (tex) {
            state.isLiveSelectionPreview = true;
            state.liveSelectionTex = tex;
        }
    };

    auto endSelectionPreview = [&]() {
        state.isLiveSelectionPreview = false;
        state.liveSelectionTex = nullptr;
    };

    auto restoreSelectionPreviewTiles = [&]() {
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
    };

    auto rebuildSelectionPreview = [&](float dx, float dy, float scale) {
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
    };

    auto startSelectionLift = [&]() -> bool {
        if (doc.layers().empty()) return false;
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
    };

    auto cancelSelectionLift = [&]() {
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
    };

    auto beginFramePreview = [&](const canvas::Artboard& ab) {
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
    };

    auto endFramePreview = [&]() {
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
    };

    auto cancelFrameMove = [&]() {
        if (xformFrameId != 0) {
            for (auto& ab : doc.artboards()) {
                if (ab.id == xformFrameId) { ab = xformFrameBefore; break; }
            }
        }
        xformFrameId = 0;
        pendingFrameTranslateId = 0;
        pendingFrameDx = 0;
        pendingFrameDy = 0;
    };

    auto cancelImageTransform = [&]() {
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
    };

    auto markCanvasRectDirty = [&](float x, float y, float w, float h) {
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
    };

    auto beginImageGpuPreview = [&](const canvas::ImageLayerData& img) {
        imageGpuPreview = true;
        imageGpuBaseX = img.x;
        imageGpuBaseY = img.y;
        imageGpuBaseW = std::max(1.0f, img.width);
        imageGpuBaseH = std::max(1.0f, img.height);
    };

    struct SelectionSnapshot {
        bool beforeActive = false;
        int32_t before[4] = {0, 0, 0, 0};
        bool afterActive = false;
        int32_t after[4] = {0, 0, 0, 0};
    };
    std::vector<SelectionSnapshot> selectionUndoSnapshots;
    std::vector<SelectionSnapshot> selectionRedoSnapshots;

    auto isSelectionTransformLabel = [](const std::string& label) {
        return label == "Move Selection" || label == "Transform Selection";
    };

    auto captureSelectionRect = [&](int32_t out[4]) {
        out[0] = state.selection.x;
        out[1] = state.selection.y;
        out[2] = state.selection.w;
        out[3] = state.selection.h;
    };

    auto applySelectionSnapshot = [&](const SelectionSnapshot& snap, bool before) {
        state.transformDX = state.transformDY = state.transformRotDeg = 0.0f;
        state.transformScale = 1.0f;
        const bool active = before ? snap.beforeActive : snap.afterActive;
        const int32_t* r = before ? snap.before : snap.after;
        if (active) {
            state.selection.setRect(r[0], r[1], r[0] + r[2], r[1] + r[3]);
        } else {
            state.selection.clear();
        }
    };

    auto recordSelectionSnapshot = [&](bool beforeActive, const int32_t before[4]) {
        SelectionSnapshot snap;
        snap.beforeActive = beforeActive;
        for (int i = 0; i < 4; ++i) snap.before[i] = before[i];
        snap.afterActive = state.selection.active;
        captureSelectionRect(snap.after);
        selectionUndoSnapshots.push_back(snap);
        selectionRedoSnapshots.clear();
    };

    auto cancelActiveSelectionEdit = [&]() {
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
    };

    auto performUndo = [&]() -> bool {
        cancelActiveSelectionEdit();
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
    };

    auto performRedo = [&]() -> bool {
        cancelActiveSelectionEdit();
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
            const bool activeLayerIsImage = !doc.layers().empty() && doc.activeLayer().imageData.isImageLayer;
            const bool isPaintTool = state.activeTool == canvas::ToolKind::Brush ||
                                     state.activeTool == canvas::ToolKind::Eraser ||
                                     state.activeTool == canvas::ToolKind::Fill ||
                                     state.activeTool == canvas::ToolKind::Line ||
                                     state.activeTool == canvas::ToolKind::Rect ||
                                     state.activeTool == canvas::ToolKind::Ellipse;
            if (activeLayerIsImage && isPaintTool) {
                // Image layers keep their source pixels for move/scale, so painting into them is disabled.
                state.showToast("Image layer: use Select (V) to move it, or add a layer to draw");
            } else if (state.activeTool == canvas::ToolKind::Brush || state.activeTool == canvas::ToolKind::Eraser) {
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
                    state.recordColorHistory(state.colorSRGB);
                    ImGui::ColorConvertRGBtoHSV(state.colorSRGB[0], state.colorSRGB[1], state.colorSRGB[2],
                                                state.colorHue, state.colorSat, state.colorVal);
                    state.colorHue *= 360.0f;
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
                doc.recordLayerAdded(doc.layers().size() - 1);
                doc.markAllCompositeDirty();
                state.showToast("Created editable text layer");
            } else if (state.activeTool == canvas::ToolKind::Select) {
                selectDragMode = SelectDragMode::None;
                selectHandleIdx = -1;
                auto getSelectedBox = [&](float& bx, float& by, float& bw, float& bh, bool& isFrame) -> bool {
                    const int abIdx = doc.activeArtboardIndex();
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
                };

                float bx = 0.0f, by = 0.0f, bw = 0.0f, bh = 0.0f;
                bool isFrame = false;
                const bool hasBox = getSelectedBox(bx, by, bw, bh, isFrame);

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
                                const int abIdx = doc.activeArtboardIndex();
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
                if (selectDragMode == SelectDragMode::None) {
                    for (size_t i = doc.layers().size(); i > 0; --i) {
                        const auto& l = doc.layers()[i - 1];
                        if (!l->visible || !l->imageData.isImageLayer) continue;
                        const auto& img = l->imageData;
                        if (cp.x >= img.x && cp.x <= img.x + img.width &&
                            cp.y >= img.y && cp.y <= img.y + img.height) {
                            rememberLayerBeforeSelection();
                            state.selection.clear();
                            doc.setActiveArtboardIndex(-1);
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

                // 3. Move the current frame/image when clicking inside its own box.
                if (selectDragMode == SelectDragMode::None && hasBox &&
                    cp.x >= bx && cp.x <= bx + bw && cp.y >= by && cp.y <= by + bh) {
                    selectDragMode = SelectDragMode::Move;
                    selectTargetIsFrame = isFrame;
                    selectDragOriginCanvas = cp;
                    selectOrigX = bx; selectOrigY = by; selectOrigW = bw; selectOrigH = bh;
                    if (isFrame) {
                        const int abIdx = doc.activeArtboardIndex();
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

                // 4. Frames are also hit-tested regardless of the active layer.
                if (selectDragMode == SelectDragMode::None) {
                    bool hit = false;
                    for (size_t i = doc.artboards().size(); i > 0; --i) {
                        const auto& ab = doc.artboards()[i - 1];
                        if (cp.x >= ab.x && cp.x <= ab.x + ab.width &&
                            cp.y >= ab.y && cp.y <= ab.y + ab.height) {
                            rememberLayerBeforeSelection();
                            deselectImageAndRestoreLayer();
                            state.selection.clear();
                            doc.setActiveArtboardIndex(static_cast<int>(i - 1));
                            selectDragMode = SelectDragMode::Move;
                            selectTargetIsFrame = true;
                            selectDragOriginCanvas = cp;
                            selectOrigX = static_cast<float>(ab.x);
                            selectOrigY = static_cast<float>(ab.y);
                            selectOrigW = static_cast<float>(ab.width);
                            selectOrigH = static_cast<float>(ab.height);
                            xformFrameBefore = ab;
                            xformFrameId = ab.id;
                            state.selectedImageLayerId = 0;
                            state.showRightDock = true;
                            hit = true;
                            break;
                        }
                    }
                    if (!hit) {
                        doc.setActiveArtboardIndex(-1);
                        state.selectedImageLayerId = 0;
                        restoreLayerBeforeSelection();
                    }
                }
            } else if (state.activeTool == canvas::ToolKind::SelectRect ||
                       state.activeTool == canvas::ToolKind::Transform) {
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
            } else if (state.activeTool == canvas::ToolKind::Line ||
                       state.activeTool == canvas::ToolKind::Rect ||
                       state.activeTool == canvas::ToolKind::Ellipse ||
                       state.activeTool == canvas::ToolKind::SelectLasso ||
                       state.activeTool == canvas::ToolKind::Frame) {
                state.isDraggingPreview = true;
                state.dragStartCanvas = cp;
                state.dragEndCanvas = cp;
                state.pendingLasso.clear();
                state.pendingLasso.push_back(cp);
            }
        }
        pointerBusy = isPainting || isPanning || isZooming || isMovingSelection || isScalingSelection || state.isDraggingPreview || (selectDragMode != SelectDragMode::None);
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
                        const float sx = nw / selectOrigW;
                        const float sy = nh / selectOrigH;
                        const float s = (std::abs(sx - 1.0f) >= std::abs(sy - 1.0f)) ? sx : sy;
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
                const int abIdx = doc.activeArtboardIndex();
                if (abIdx >= 0 && abIdx < static_cast<int>(doc.artboards().size())) {
                    auto& ab = doc.artboards()[static_cast<size_t>(abIdx)];
                    const int32_t newX = static_cast<int32_t>(std::round(nx));
                    const int32_t newY = static_cast<int32_t>(std::round(ny));
                    const int32_t dx = newX - ab.x;
                    const int32_t dy = newY - ab.y;
                    ab.x = newX;
                    ab.y = newY;
                    ab.width = std::clamp(static_cast<int32_t>(std::round(nw)), 16, 16384);
                    ab.height = std::clamp(static_cast<int32_t>(std::round(nh)), 16, 16384);
                    if (dx != 0 || dy != 0) {
                        // The renderer offsets the frame's layers live; commit the real translation
                        // once on release so layer data and undo stay exact.
                        pendingFrameDx += dx;
                        pendingFrameDy += dy;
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
                if (!state.brush.eraser && !penEraserTipActive) {
                    state.recordColorHistory(state.colorSRGB);
                }
                doc.commitTransaction();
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
                        auto& ab = doc.addArtboard(fname, static_cast<int32_t>(std::round(minX)),
                                                   static_cast<int32_t>(std::round(minY)), w, h);
                        doc.adoptOverlappingLayersToFrame(ab);
                        doc.recordFrameAdded(doc.artboards().size() - 1);
                        state.selectedImageLayerId = 0;
                        doc.markModified();
                        state.showRightDock = true;
                        state.showToast(std::string("Created ") + fname);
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
                        doc.setActiveArtboardIndex(hitIdx);
                        if (hitIdx >= 0) {
                            state.showRightDock = true;
                        }
                    }
                }
            }
        }
        if (isMiddleButton || isPanning) {
            isPanning = false;
        }
        pointerBusy = isPainting || isPanning || isZooming || isMovingSelection || isScalingSelection || state.isDraggingPreview || (selectDragMode != SelectDragMode::None);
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
                cancelActiveSelectionEdit();
                cancelFrameMove();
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
                    state.showExportModal = true;
                } else if (ctrlHeld && ev.key.key == SDLK_V) {
                    const canvas::Vec2 center = state.camera.screenToCanvas({vpPhys().x * 0.5f, vpPhys().y * 0.5f}, vpPhys());
                    rememberLayerBeforeSelection();
                    if (pasteImageFromClipboard(doc,
                                                static_cast<int32_t>(std::round(center.x)),
                                                static_cast<int32_t>(std::round(center.y)))) {
                        doc.recordLayerAdded(doc.layers().size() - 1);
                        doc.setActiveArtboardIndex(-1);
                        state.selectedImageLayerId = doc.activeLayer().id;
                        state.activeTool = canvas::ToolKind::Select;
                        state.showRightDock = true;
                        state.showToast("Pasted image from clipboard");
                    } else {
                        state.showToast("No image found in clipboard");
                    }
                } else if (ev.key.key == SDLK_DELETE || ev.key.key == SDLK_BACKSPACE) {
                    const int abIdx = doc.activeArtboardIndex();
                    if (abIdx >= 0 && abIdx < static_cast<int>(doc.artboards().size())) {
                        doc.deleteFrameRecorded(static_cast<size_t>(abIdx));
                        doc.markModified();
                        state.selectedImageLayerId = 0;
                        state.lastLayerBeforeSelection = 0;
                        state.renamingFrameIdx = -1;
                        state.showToast("Deleted frame and contents");
                    } else if (!doc.layers().empty()) {
                        doc.deleteLayerRecorded(doc.activeLayerIndex());
                        doc.markModified();
                        state.selectedImageLayerId = 0;
                        state.lastLayerBeforeSelection = 0;
                        state.renamingLayerIdx = -1;
                        state.showToast("Deleted selected layer");
                    }
                } else if (ev.key.key == SDLK_TAB) state.zenMode = !state.zenMode;
                else if (ev.key.key == SDLK_V) state.activeTool = canvas::ToolKind::Select;
                else if (ev.key.key == SDLK_F) state.activeTool = canvas::ToolKind::Frame;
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
                else if (shiftHeld && ev.key.key == SDLK_0) state.camera.reset();
                else if (ev.key.key == SDLK_0 || ev.key.key == SDLK_1) {
                    // 100% actual size around the viewport center; keeps pan position, rotation and flips.
                    state.camera.setZoomAtViewportCenter(1.0f, vpPhys());
                }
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
            if (autosaveAccum >= 60.0 && !pointerBusy &&
                doc.revision() != lastAutosaveRevision &&
                !hasLiftedSelection && !isMovingSelection && !isScalingSelection &&
                xformFrameId == 0) {
                autosaveAccum = 0.0;
                saveDocTo(autosavePath);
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
        if (actions.wantCreateFrame) {
            const canvas::Vec2 center = state.camera.screenToCanvas({vpPhys().x * 0.5f, vpPhys().y * 0.5f}, vpPhys());
            const int32_t fx = static_cast<int32_t>(std::round(center.x - actions.newFrameW * 0.5f));
            const int32_t fy = static_cast<int32_t>(std::round(center.y - actions.newFrameH * 0.5f));
            std::string fname = actions.newFrameName.empty()
                ? ("Frame " + std::to_string(doc.artboards().size() + 1))
                : actions.newFrameName;
            rememberLayerBeforeSelection();
            auto& ab = doc.addArtboard(fname, fx, fy, actions.newFrameW, actions.newFrameH);
            doc.adoptOverlappingLayersToFrame(ab);
            doc.recordFrameAdded(doc.artboards().size() - 1);
            state.selectedImageLayerId = 0;
            doc.markModified();
            state.showRightDock = true;
            state.showToast("Created " + fname);
        }
        if (actions.wantExportArtboard) {
            const int abIdx = doc.activeArtboardIndex();
            if (abIdx >= 0 && abIdx < static_cast<int>(doc.artboards().size())) {
                const auto& ab = doc.artboards()[static_cast<size_t>(abIdx)];
                std::string outPath = showExportFileDialog(ab.name.c_str(), actions.exportFormat);
                if (!outPath.empty()) {
                    if (canvas::exportArtboardImage(doc, static_cast<size_t>(abIdx), outPath,
                                                    actions.exportFormat, actions.exportQuality,
                                                    state.canvasBgSRGB, actions.exportScale)) {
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
                                                state.canvasBgSRGB, actions.exportScale)) count++;
            }
            state.showToast(count > 0 ? ("Exported " + std::to_string(count) + " artboards") : "No artboards to export");
        }
        if (actions.wantExportFullCanvas) {
            std::string outPath = showExportFileDialog("canvas", actions.exportFormat);
            if (!outPath.empty()) {
                if (canvas::exportFullCanvasImage(doc, outPath, actions.exportFormat,
                                                  actions.exportQuality, state.canvasBgSRGB, actions.exportScale)) {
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
                                                state.canvasBgSRGB, outPath,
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
                    const int firstNew = static_cast<int>(state.importedBrushes.size());
                    for (auto& brush : imported) {
                        canvas::BrushLibraryEntry entry;
                        entry.id = nextBrushId++;
                        entry.name = std::move(brush.name);
                        entry.settings = std::move(brush.settings);
                        canvas::persistBrushFiles(brushLibraryDir, entry);
                        state.importedBrushes.push_back(std::move(entry));
                    }
                    canvas::saveBrushLibrary(brushLibraryDir, state.importedBrushes);
                    const float cr = state.brush.colorR;
                    const float cg = state.brush.colorG;
                    const float cb = state.brush.colorB;
                    if (firstNew >= 0 && firstNew < static_cast<int>(state.importedBrushes.size())) {
                        state.brush = state.importedBrushes[static_cast<size_t>(firstNew)].settings;
                        state.brush.colorR = cr;
                        state.brush.colorG = cg;
                        state.brush.colorB = cb;
                        state.brush.eraser = false;
                        state.activeTool = canvas::ToolKind::Brush;
                        state.activePresetIdx = -1;
                        state.activeImportedBrushIdx = firstNew;
                    }
                    state.showToast("Imported " + std::to_string(imported.size()) + " brush(es)");
                }
            }
        }
        if (actions.wantImportImage) {
            rememberLayerBeforeSelection();
            if (canvas::importImageAsLayer(doc, state.importPath, 0, 0)) {
                doc.recordLayerAdded(doc.layers().size() - 1);
                doc.setActiveArtboardIndex(-1);
                state.selectedImageLayerId = doc.activeLayer().id;
                state.showToast("Imported image layer");
            } else {
                state.showToast(std::string("Import failed: ") + state.importPath);
            }
        }
        if (actions.wantApplyTransform && state.selection.active) {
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
            cancelActiveSelectionEdit();
            cancelFrameMove();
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

        const float bgRGBA[4] = {state.canvasBgSRGB[0], state.canvasBgSRGB[1], state.canvasBgSRGB[2], 1.0f};
        bool hasOverlay = false;
        for (const auto& l : doc.layers()) {
            if (l && l->visible && l->opacity > 0.001f && l->blendMode == canvas::BlendMode::Overlay) {
                hasOverlay = true;
                break;
            }
        }
        // GPU compositing is used for normal documents; Overlay needs the CPU compositor.
        // Image drags always use the GPU path so the drag itself never stalls on CPU blending.
        const bool useGpuLayers = imageGpuPreview || selectionGpuPreview || xformFrameId != 0 || !hasOverlay;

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
        renderer.renderFrame(window, state.camera, layers, bgRGBA, capturePath, uploadPtr);
    }

    if (captureDir.empty()) {
        saveDocTo(autosavePath);
        persistSession();
    }

    renderer.shutdown();
    ImGui::DestroyContext();
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
