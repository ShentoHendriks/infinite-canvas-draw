#include "ui/studio_internal.hpp"
#include "imgui.h"
#include "ui/studio_icons.hpp"
#include "ui/studio_theme.hpp"
#include "features/brush_presets.hpp"
#include "ui/atelier_logo.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace canvas {

void drawStudioToolRail(StudioState& state) {
    ImGuiIO& io = ImGui::GetIO();
    const float headerH = kStudioHeaderH;
    const float menuH = kStudioMenuH;

// Resizable, collapsible right-side Layers panel
const float topChromeH = headerH + menuH;

// =========================================================================
// CSP LEFT TOOL ICON BAR (38px wide) + COLLAPSIBLE SUB-SIDEBAR
// =========================================================================
const float toolRailW = state.showLeftToolBar ? 40.0f : 0.0f;
const float leftH = std::max(160.0f, io.DisplaySize.y - topChromeH);
if (state.showLeftToolBar) {
    ImGui::SetNextWindowPos(ImVec2(0.0f, topChromeH), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(toolRailW, leftH), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4.0f, 6.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 3.0f));
    ImGuiWindowFlags railFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                 ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                                 ImGuiWindowFlags_NoScrollbar;
    if (ImGui::Begin("##CSPToolRail", nullptr, railFlags)) {
        ImDrawList* rdl = ImGui::GetWindowDrawList();
        rdl->AddLine(ImVec2(toolRailW - 1.0f, topChromeH), ImVec2(toolRailW - 1.0f, topChromeH + leftH),
                     IM_COL32(54, 52, 63, 210), 1.0f);

        const auto& presets = features::studioBrushPresets();
        if (!state.customPresetsInitialized) {
            for (size_t i = 0; i < presets.size(); ++i) {
                state.customPresetBrushes[i] = state.brush;
                features::applyPresetToBrush(presets[i], state.customPresetBrushes[i]);
            }
            state.customPresetsInitialized = true;
            if (state.activePresetIdx >= 0 && state.activePresetIdx < static_cast<int>(presets.size())) {
                // Adopt the preset's tip (e.g. the installed HB Sketch pencil) as the default.
                state.brush = state.customPresetBrushes[state.activePresetIdx];
            }
        }
        // Keep active preset's customized settings synced (including [ / ] size shortcuts).
        // The eraser flag always comes from the preset definition: B/E keys and the
        // rail transparent toggle flip state.brush.eraser live, and copying that into
        // the stored slot would turn the eraser presets into brushes (the Eraser rail
        // button would then open the Brush tool instead of the eraser).
        if (state.activePresetIdx >= 0 && state.activePresetIdx < static_cast<int>(presets.size())) {
            state.customPresetBrushes[state.activePresetIdx] = state.brush;
            state.customPresetBrushes[state.activePresetIdx].eraser =
                presets[static_cast<size_t>(state.activePresetIdx)].eraser;
        }
        // Same for the active custom/imported brush: the sidebar sliders, the
        // size grid and [ / ] shortcuts edit state.brush, so write those edits
        // back to its library entry and persist on change. The entry's authored
        // color and non-eraser flag are kept: foreground color is global, and
        // the rail's transparent toggle must not turn a custom brush into an eraser.
        if (state.activeImportedBrushIdx >= 0 &&
            state.activeImportedBrushIdx < static_cast<int>(state.importedBrushes.size())) {
            auto& impSettings =
                state.importedBrushes[static_cast<size_t>(state.activeImportedBrushIdx)].settings;
            const bool edited =
                std::abs(impSettings.size - state.brush.size) > 0.001f ||
                std::abs(impSettings.opacity - state.brush.opacity) > 0.0001f ||
                std::abs(impSettings.hardness - state.brush.hardness) > 0.0001f ||
                std::abs(impSettings.stabilizer - state.brush.stabilizer) > 0.0001f ||
                std::abs(impSettings.spacing - state.brush.spacing) > 0.0001f ||
                std::abs(impSettings.textureDepthPct - state.brush.textureDepthPct) > 0.001f;
            if (edited) {
                const float cr = impSettings.colorR;
                const float cg = impSettings.colorG;
                const float cb = impSettings.colorB;
                const bool eraser = impSettings.eraser;
                impSettings = state.brush;
                impSettings.colorR = cr;
                impSettings.colorG = cg;
                impSettings.colorB = cb;
                impSettings.eraser = eraser;
                state.brushLibraryDirty = true;
            }
        }
        auto switchToPreset = [&](int targetIdx) {
            activateStudioPreset(state, targetIdx);
        };

        auto toolBtn = [&](const char* id, ui::StudioIcon icon, ToolKind k, const char* tip) {
            bool active = (state.activeTool == k);
            if (ui::studioIconButton(id, icon, ImVec2(30.0f, 30.0f), active, tip)) {
                state.activeTool = k;
                if (k == ToolKind::Frame) state.showRightDock = true; // picker replaces Layers
                state.brush.eraser = (k == ToolKind::Eraser);
                state.customBrushMode = false;
            }
        };

        toolBtn("T_Select",     ui::StudioIcon::Select,     ToolKind::Select,      "Select (V)");
        toolBtn("T_Transform",  ui::StudioIcon::Transform,  ToolKind::Transform,   "Transform (T)");
        toolBtn("T_SelRect",    ui::StudioIcon::SelectRect, ToolKind::SelectRect,  "Rectangle Select (M)");
        toolBtn("T_Lasso",      ui::StudioIcon::Lasso,      ToolKind::SelectLasso, "Lasso Select (W)");
        toolBtn("T_Eyedrop",    ui::StudioIcon::Eyedropper, ToolKind::Eyedropper,  "Eyedropper (I)");
        toolBtn("T_Frame",      ui::StudioIcon::Frame,      ToolKind::Frame,       "Frame (F)");
        ImGui::Separator();

        // Pen, Pencil, and Brush each have their own distinct Lucide icon
        auto drawPresetToolBtn = [&](const char* id, ui::StudioIcon icon, int presetIdx, int cat, bool isActive, const char* tip) {
            if (ui::studioIconButton(id, icon, ImVec2(30.0f, 30.0f), isActive, tip)) {
                switchToPreset(presetIdx);
                state.subToolCategory = cat;
            }
        };
        const bool importedActive = (state.activeImportedBrushIdx >= 0);
        const bool brushMode =
            (state.activeTool == ToolKind::Brush && !state.brush.eraser && !importedActive);
        const bool activePresetInk =
            (state.activePresetIdx >= 0 &&
             state.activePresetIdx < static_cast<int>(presets.size()) &&
             presets[state.activePresetIdx].ink);
        const bool isPenActive = brushMode &&
            (activePresetInk ||
             state.brush.tip == BrushTipKind::HardRound ||
             state.brush.tip == BrushTipKind::FlatCalligraphy);
        const bool activePresetPencil =
            (state.activePresetIdx >= 0 &&
             state.activePresetIdx < static_cast<int>(presets.size()) &&
             presets[state.activePresetIdx].pencil);
        const bool isPencilActive =
            brushMode && (isGraphiteTip(state.brush.tip) || activePresetPencil);
        const bool isBrushActive = brushMode && !isPenActive && !isPencilActive;

        drawPresetToolBtn("T_Pen",    ui::StudioIcon::Pen,    state.lastPenPresetIdx,    2, isPenActive,    "Pen / Ink (P)");
        drawPresetToolBtn("T_Pencil", ui::StudioIcon::Pencil, state.lastPencilPresetIdx, 0, isPencilActive, "Pencil (B)");
        drawPresetToolBtn("T_Brush",  ui::StudioIcon::Brush,  state.lastBrushPresetIdx,  1, isBrushActive,  "Brush (A)");

        // Imported / custom brushes, directly below the standard brush.
        {
            const bool customActive = state.customBrushMode || importedActive;
            if (ui::studioIconButton("T_CustomBrush", ui::StudioIcon::CustomBrush,
                                     ImVec2(30.0f, 30.0f), customActive,
                                     "Custom brushes")) {
                state.customBrushMode = !state.customBrushMode;
                state.showLeftSubSidebar = true;
                if (state.customBrushMode && !state.importedBrushes.empty()) {
                    int target = state.activeImportedBrushIdx;
                    if (target < 0 || target >= static_cast<int>(state.importedBrushes.size())) {
                        target = 0;
                    }
                    auto& imp = state.importedBrushes[static_cast<size_t>(target)];
                    const float cr = state.brush.colorR;
                    const float cg = state.brush.colorG;
                    const float cb = state.brush.colorB;
                    state.brush = imp.settings;
                    state.brush.colorR = cr;
                    state.brush.colorG = cg;
                    state.brush.colorB = cb;
                    state.brush.eraser = false;
                    state.activeTool = ToolKind::Brush;
                    state.activePresetIdx = -1;
                    state.activeImportedBrushIdx = target;
                }
            }
        }

        if (ui::studioIconButton("T_Eraser", ui::StudioIcon::Eraser, ImVec2(30.0f, 30.0f),
                                 state.activeTool == ToolKind::Eraser, "Eraser (E)")) {
            switchToPreset(state.lastEraserPresetIdx);
        }
        toolBtn("T_Fill",       ui::StudioIcon::Bucket,     ToolKind::Fill,        "Fill (G)");
        toolBtn("T_MagicFill",  ui::StudioIcon::MagicFill,  ToolKind::MagicFill,   "Magic Fill (Shift+G)");
        toolBtn("T_Line",       ui::StudioIcon::Line,       ToolKind::Line,        "Line (L)");
        toolBtn("T_Rect",       ui::StudioIcon::Rect,       ToolKind::Rect,        "Rectangle (U)");
        toolBtn("T_Ellipse",    ui::StudioIcon::Ellipse,    ToolKind::Ellipse,     "Ellipse (O)");
        toolBtn("T_Text",       ui::StudioIcon::Text,       ToolKind::Text,        "Text (X)");

        // Bottom Primary / Secondary / Transparent swatches (larger for visibility)
        const float swAreaY = topChromeH + leftH - 60.0f;
        if (ImGui::GetCursorScreenPos().y < swAreaY) {
            ImGui::SetCursorScreenPos(ImVec2(4.0f, swAreaY));
            ImVec2 bgPos(15.0f, swAreaY + 11.0f);
            ImVec2 fgPos(4.0f, swAreaY + 1.0f);
            ImU32 secCol = IM_COL32(
                static_cast<int>(std::clamp(state.secondaryColorSRGB[0], 0.0f, 1.0f) * 255.0f),
                static_cast<int>(std::clamp(state.secondaryColorSRGB[1], 0.0f, 1.0f) * 255.0f),
                static_cast<int>(std::clamp(state.secondaryColorSRGB[2], 0.0f, 1.0f) * 255.0f), 255);
            ImU32 priCol = IM_COL32(
                static_cast<int>(std::clamp(state.colorSRGB[0], 0.0f, 1.0f) * 255.0f),
                static_cast<int>(std::clamp(state.colorSRGB[1], 0.0f, 1.0f) * 255.0f),
                static_cast<int>(std::clamp(state.colorSRGB[2], 0.0f, 1.0f) * 255.0f), 255);
            rdl->AddRectFilled(bgPos, ImVec2(bgPos.x + 20.0f, bgPos.y + 20.0f), secCol, 3.0f);
            rdl->AddRect(bgPos, ImVec2(bgPos.x + 20.0f, bgPos.y + 20.0f), IM_COL32(140, 142, 154, 220), 3.0f);
            rdl->AddRectFilled(fgPos, ImVec2(fgPos.x + 20.0f, fgPos.y + 20.0f), priCol, 3.0f);
            rdl->AddRect(fgPos, ImVec2(fgPos.x + 20.0f, fgPos.y + 20.0f), IM_COL32(220, 224, 234, 240), 3.0f);
            if (ImGui::InvisibleButton("##RailColorSwap", ImVec2(32.0f, 32.0f))) {
                for (int c = 0; c < 3; ++c) std::swap(state.colorSRGB[c], state.secondaryColorSRGB[c]);
                state.syncColorFromSRGB();
                ImGui::ColorConvertRGBtoHSV(state.colorSRGB[0], state.colorSRGB[1], state.colorSRGB[2],
                                            state.colorHue, state.colorSat, state.colorVal);
                state.colorHue *= 360.0f;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Swap Foreground / Background Color");

            // Transparent / Eraser toggle bar
            ImVec2 trMin(5.0f, swAreaY + 37.0f);
            for (int c = 0; c < 7; ++c) {
                ImU32 chk = (c & 1) ? IM_COL32(190, 192, 200, 255) : IM_COL32(236, 238, 244, 255);
                rdl->AddRectFilled(ImVec2(trMin.x + c * 4.2f, trMin.y),
                                   ImVec2(trMin.x + (c + 1) * 4.2f, trMin.y + 10.0f), chk);
            }
            rdl->AddRect(trMin, ImVec2(trMin.x + 30.0f, trMin.y + 10.0f),
                         state.brush.eraser ? IM_COL32(59, 130, 246, 255) : IM_COL32(120, 122, 134, 210), 1.0f);
            ImGui::SetCursorScreenPos(trMin);
            if (ImGui::InvisibleButton("##RailTranspBtn", ImVec2(30.0f, 12.0f))) {
                state.brush.eraser = !state.brush.eraser;
                state.activeTool = state.brush.eraser ? ToolKind::Eraser : ToolKind::Brush;
                if (state.brush.eraser) {
                    // Eraser presets live in Sub Tool: open them there.
                    state.customBrushMode = false;
                    state.showLeftSubSidebar = true;
                }
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Toggle Transparent / Eraser (E)");
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(4);
}

// The brush Sub Tool sidebar is hidden while the Frame tool is active:
// frame creation needs only the picker in the right panel and the canvas.
}

} // namespace canvas
