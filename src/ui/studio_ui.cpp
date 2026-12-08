#include "ui/studio_ui.hpp"
#include "core/half_float.hpp"
#include "imgui.h"
#include <cmath>
#include <cstdio>

namespace canvas {

static void drawInfiniteStudioBackdrop(const Camera& cam, ImVec2 vpSize, bool showGrid) {
    ImDrawList* bg = ImGui::GetBackgroundDrawList();
    if (!showGrid) return;

    // Subtle infinite drafting dot grid
    float baseSpacing = 64.0f;
    while (baseSpacing * cam.zoom < 24.0f) baseSpacing *= 2.0f;
    while (baseSpacing * cam.zoom > 128.0f) baseSpacing *= 0.5f;

    Vec2 vp{vpSize.x, vpSize.y};
    Vec2 tl = cam.screenToCanvas({0.0f, 0.0f}, vp);
    Vec2 tr = cam.screenToCanvas({vpSize.x, 0.0f}, vp);
    Vec2 bl = cam.screenToCanvas({0.0f, vpSize.y}, vp);
    Vec2 br = cam.screenToCanvas({vpSize.x, vpSize.y}, vp);

    float minX = std::min({tl.x, tr.x, bl.x, br.x});
    float maxX = std::max({tl.x, tr.x, bl.x, br.x});
    float minY = std::min({tl.y, tr.y, bl.y, br.y});
    float maxY = std::max({tl.y, tr.y, bl.y, br.y});

    int32_t x0 = static_cast<int32_t>(std::floor(minX / baseSpacing));
    int32_t x1 = static_cast<int32_t>(std::ceil(maxX / baseSpacing));
    int32_t y0 = static_cast<int32_t>(std::floor(minY / baseSpacing));
    int32_t y1 = static_cast<int32_t>(std::ceil(maxY / baseSpacing));

    // Cap dots to avoid overload at extreme zoom
    if ((x1 - x0) * (y1 - y0) <= 6000) {
        ImU32 dotCol = IM_COL32(140, 152, 175, 42);
        ImU32 axisCol = IM_COL32(245, 158, 11, 70);
        for (int32_t gy = y0; gy <= y1; ++gy) {
            for (int32_t gx = x0; gx <= x1; ++gx) {
                Vec2 sp = cam.canvasToScreen({gx * baseSpacing, gy * baseSpacing}, {vpSize.x, vpSize.y});
                bool isOrigin = (gx == 0 && gy == 0);
                bg->AddCircleFilled(ImVec2(sp.x, sp.y), isOrigin ? 3.5f : 1.3f, isOrigin ? axisCol : dotCol);
            }
        }
    }
}

void renderStudioUI(StudioState& state,
                    const SparseTileGrid& grid,
                    size_t gpuTiles,
                    bool& wantClearCanvas) {
    ImGuiIO& io = ImGui::GetIO();
    drawInfiniteStudioBackdrop(state.camera, io.DisplaySize, state.showGrid);

    if (state.zenMode) {
        // Minimal floating Zen pill in bottom-right
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 170.0f, io.DisplaySize.y - 42.0f), ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(0.65f);
        ImGuiWindowFlags zenFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                    ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                    ImGuiWindowFlags_NoNav;
        if (ImGui::Begin("##ZenPill", nullptr, zenFlags)) {
            ImGui::TextDisabled("ZEN MODE  [Tab]");
        }
        ImGui::End();
        return;
    }

    // Transparent full-viewport dockspace so canvas shows through the center
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::SetNextWindowViewport(vp->ID);
    ImGuiWindowFlags hostFlags = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar |
                                 ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
                                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus |
                                 ImGuiWindowFlags_NoNavFocus | ImGuiWindowFlags_NoBackground;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##StudioDockHost", nullptr, hostFlags);
    ImGui::PopStyleVar();
    ImGui::DockSpace(ImGui::GetID("StudioDockSpace"), ImVec2(0, 0), ImGuiDockNodeFlags_PassthruCentralNode);
    ImGui::End();

    // Top Command Bar
    ImGui::SetNextWindowPos(ImVec2(14.0f, 12.0f), ImGuiCond_FirstUseEver);
    ImGuiWindowFlags barFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoResize;
    if (ImGui::Begin("Command Bar", nullptr, barFlags)) {
        ImGui::TextUnformatted("INFINITE CANVAS");
        ImGui::SameLine(0, 14);
        ImGui::TextDisabled("|  RGBA16F  |  %s", state.gpuDriver.c_str());
        ImGui::SameLine(0, 16);
        if (ImGui::Button("Reset View (0)")) state.camera.reset();
        ImGui::SameLine();
        if (ImGui::Button("Flip H (H)")) state.camera.flipX = !state.camera.flipX;
        ImGui::SameLine();
        if (ImGui::Button("Grid")) state.showGrid = !state.showGrid;
        ImGui::SameLine();
        if (ImGui::Button("Zen (Tab)")) state.zenMode = true;
        ImGui::SameLine();
        if (ImGui::Button("Clear")) wantClearCanvas = true;
    }
    ImGui::End();

    // Left Tool Strip
    ImGui::SetNextWindowPos(ImVec2(14.0f, 64.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(132.0f, 220.0f), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Tools")) {
        auto toolBtn = [&](const char* label, ToolKind k) {
            bool active = (state.activeTool == k);
            if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_SliderGrab));
            if (ImGui::Button(label, ImVec2(-1.0f, 32.0f))) {
                state.activeTool = k;
                state.brush.eraser = (k == ToolKind::Eraser);
            }
            if (active) ImGui::PopStyleColor();
        };
        toolBtn("Brush  [B]", ToolKind::Brush);
        toolBtn("Eraser [E]", ToolKind::Eraser);
        toolBtn("Pan    [Space]", ToolKind::Pan);
        ImGui::Separator();
        int tIdx = static_cast<int>(state.theme);
        if (ImGui::Combo("Theme", &tIdx, "Obsidian\0Graphite\0")) {
            state.theme = static_cast<StudioThemeKind>(tIdx);
            applyStudioTheme(state.theme);
        }
    }
    ImGui::End();

    // Right Brush & Color Panel
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 284.0f, 64.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(270.0f, 440.0f), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Brush & Color")) {
        if (ImGui::ColorPicker3("##ColorWheel", state.colorSRGB,
                                ImGuiColorEditFlags_PickerHueWheel | ImGuiColorEditFlags_NoSidePreview |
                                ImGuiColorEditFlags_NoSmallPreview | ImGuiColorEditFlags_NoInputs)) {
            state.brush.colorR = srgbToLinear(state.colorSRGB[0]);
            state.brush.colorG = srgbToLinear(state.colorSRGB[1]);
            state.brush.colorB = srgbToLinear(state.colorSRGB[2]);
        }
        ImGui::Separator();
        int tipIdx = static_cast<int>(state.brush.tip);
        if (ImGui::Combo("Tip", &tipIdx, "Soft Round\0Hard Round\0Charcoal\0Calligraphy\0Speckle\0")) {
            state.brush.tip = static_cast<BrushTipKind>(tipIdx);
        }
        ImGui::SliderFloat("Size", &state.brush.size, 1.0f, 180.0f, "%.0f px");
        ImGui::SliderFloat("Hardness", &state.brush.hardness, 0.0f, 1.0f, "%.2f");
        ImGui::SliderFloat("Opacity", &state.brush.opacity, 0.05f, 1.0f, "%.2f");
        ImGui::SliderFloat("Flow", &state.brush.flow, 0.05f, 1.0f, "%.2f");
        ImGui::SliderFloat("Spacing", &state.brush.spacing, 0.05f, 0.8f, "%.2f");
        ImGui::SliderFloat("Stabilizer", &state.brush.stabilizer, 0.0f, 0.9f, "%.2f");
    }
    ImGui::End();

    // Bottom Telemetry HUD
    ImGui::SetNextWindowPos(ImVec2(14.0f, io.DisplaySize.y - 42.0f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.85f);
    ImGuiWindowFlags hudFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                ImGuiWindowFlags_NoNav;
    if (ImGui::Begin("##StatusHUD", nullptr, hudFlags)) {
        ImGui::Text("Pos: (%.0f, %.0f)  |  Zoom: %.0f%%  |  Rot: %.0f deg  |  Tiles: %zu RAM / %zu GPU  |  %.0f FPS",
                    state.cursorCanvasPos.x, state.cursorCanvasPos.y,
                    state.camera.zoom * 100.0f,
                    state.camera.rotation * 57.29578f,
                    grid.tileCount(), gpuTiles, state.fps);
    }
    ImGui::End();
}

} // namespace canvas
