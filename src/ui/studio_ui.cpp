#include "ui/studio_ui.hpp"
#include "ui/studio_internal.hpp"
#include "features/brush_presets.hpp"
#include "imgui.h"
#include <algorithm>
#include <cmath>

namespace canvas {

bool isPointOverStudioChrome(float x,
                             float y,
                             const StudioState& state,
                             float displayW,
                             float /*displayH*/) noexcept {
    if (y <= 58.0f || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) return true;
    const float toolRailW = state.showLeftToolBar ? 40.0f : 0.0f;
    if (state.showLeftToolBar && x <= toolRailW) return true;
    if (state.activeTool != ToolKind::Frame && state.showLeftSubSidebar &&
        x <= (toolRailW + state.leftSubSidebarWidth + 4.0f)) return true;
    if (state.activeTool != ToolKind::Frame && !state.showLeftSubSidebar &&
        x <= (toolRailW + 28.0f) && y <= 92.0f) return true;
    if (state.showRightDock && x >= (displayW - state.layersPanelWidth - 4.0f)) return true;
    if (!state.showRightDock && x >= (displayW - 44.0f) && y >= 62.0f && y <= 104.0f) return true;
    return false;
}

void activateStudioPreset(StudioState& state, int presetIdx) {
    const auto& presets = features::studioBrushPresets();
    if (presetIdx < 0 || presetIdx >= static_cast<int>(presets.size())) return;
    if (!state.customPresetsInitialized) {
        for (size_t i = 0; i < presets.size(); ++i) {
            state.customPresetBrushes[i] = state.brush;
            features::applyPresetToBrush(presets[i], state.customPresetBrushes[i]);
        }
        state.customPresetsInitialized = true;
    }
    const float cr = state.brush.colorR;
    const float cg = state.brush.colorG;
    const float cb = state.brush.colorB;
    state.brush = state.customPresetBrushes[presetIdx];
    // Eraser-ness comes from the preset definition, never the stored copy,
    // so the Eraser rail button / E key always activates the Eraser tool.
    state.brush.eraser = presets[static_cast<size_t>(presetIdx)].eraser;
    state.brush.colorR = cr;
    state.brush.colorG = cg;
    state.brush.colorB = cb;
    state.activePresetIdx = presetIdx;
    state.activeImportedBrushIdx = -1;
    state.customBrushMode = false;
    state.showLeftSubSidebar = true;
    state.activeTool = state.brush.eraser ? ToolKind::Eraser : ToolKind::Brush;
}

void renderStudioUI(StudioState& state,
                    Document& doc,
                    size_t gpuTiles,
                    StudioActions& actions) {
    (void)gpuTiles;
    ImGuiIO& io = ImGui::GetIO();
    drawCanvasOverlays(state, doc, io.DisplaySize);
    drawStudioHeader(state, doc, actions);
    drawStudioMenuBar(state, doc, actions);
    drawStudioToolRail(state);
    drawStudioSubSidebar(state);
    drawStudioLayersPanel(state, doc, actions);
    drawLayerStyleModal(state, doc);
    drawExportModal(state, doc, actions);
    drawSelectionTransformBar(state, doc, actions);
    drawBrushEditor(state);
    drawPenCalibration(state);
}

} // namespace canvas
