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

void drawSelectionTransformBar(StudioState& state, Document& doc, StudioActions& actions) {
    ImGuiIO& io = ImGui::GetIO();

// Floating selection transform bar (move is also available by dragging inside the selection)
if (state.selection.active) {
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y - 42.0f),
                            ImGuiCond_Always, ImVec2(0.5f, 1.0f));
    ImGui::SetNextWindowBgAlpha(0.94f);
    const ImGuiWindowFlags selFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                      ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                      ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoScrollbar;
    if (ImGui::Begin("##SelectionTransformBar", nullptr, selFlags)) {
        ImGui::TextDisabled("SELECTION");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(58.0f);
        ImGui::DragFloat("X##SelTX", &state.transformDX, 0.5f, -20000.0f, 20000.0f, "%.0f");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(58.0f);
        ImGui::DragFloat("Y##SelTY", &state.transformDY, 0.5f, -20000.0f, 20000.0f, "%.0f");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(58.0f);
        ImGui::DragFloat("Scale##SelTS", &state.transformScale, 0.005f, 0.05f, 8.0f, "%.2f");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(58.0f);
        ImGui::DragFloat("Rot##SelTR", &state.transformRotDeg, 0.5f, -180.0f, 180.0f, "%.0f");
        ImGui::SameLine();
        if (ImGui::Button("Apply")) {
            actions.wantApplyTransform = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Deselect")) {
            state.selection.clear();
            state.transformDX = state.transformDY = state.transformRotDeg = 0.0f;
            state.transformScale = 1.0f;
        }
    }
    ImGui::End();
}

const bool overUI =
    io.WantCaptureMouse ||
    (state.hasCursorPos && isPointOverStudioChrome(state.cursorScreenPos.x, state.cursorScreenPos.y,
                                                   state, io.DisplaySize.x, io.DisplaySize.y));

auto cursorForHandle = [](int idx) -> ImGuiMouseCursor {
    switch (idx) {
        case 0: case 4: return ImGuiMouseCursor_ResizeNWSE;
        case 1: case 5: return ImGuiMouseCursor_ResizeNS;
        case 2: case 6: return ImGuiMouseCursor_ResizeNESW;
        case 3: case 7: return ImGuiMouseCursor_ResizeEW;
        default: return ImGuiMouseCursor_ResizeAll;
    }
};

const bool selectionTool = (state.activeTool == ToolKind::SelectRect ||
                            state.activeTool == ToolKind::Transform ||
                            state.activeTool == ToolKind::SelectLasso);
const int activeHandle = (state.selectionActiveHandle >= 0)
    ? state.selectionActiveHandle : state.transformBoxActiveHandle;
if (state.selectionDragging || state.transformBoxDragging ||
    (state.isDraggingPreview && selectionTool)) {
    ImGui::SetMouseCursor(activeHandle >= 0 ? cursorForHandle(activeHandle)
                                            : ImGuiMouseCursor_ResizeAll);
}
bool insideSelection = false;
bool insideTransformBox = false;
if (!overUI) {
    const float fbScale = std::max(1.0f, io.DisplayFramebufferScale.x);
    const Vec2 vp{io.DisplaySize.x * fbScale, io.DisplaySize.y * fbScale};
    const Vec2 cp = state.camera.screenToCanvas(
        {io.MousePos.x * fbScale, io.MousePos.y * fbScale}, vp);
    if (state.selection.active && state.selection.w > 0 && state.selection.h > 0) {
        const float cx = static_cast<float>(state.selection.x) +
                         static_cast<float>(state.selection.w) * 0.5f + state.transformDX;
        const float cy = static_cast<float>(state.selection.y) +
                         static_cast<float>(state.selection.h) * 0.5f + state.transformDY;
        float lx = cp.x - cx;
        float ly = cp.y - cy;
        const float rot = -state.transformRotDeg * 3.14159265f / 180.0f;
        const float c = std::cos(rot), s = std::sin(rot);
        const float rx = lx * c - ly * s;
        const float ry = lx * s + ly * c;
        const float scale = std::max(0.05f, state.transformScale);
        insideSelection = std::abs(rx / scale) <= static_cast<float>(state.selection.w) * 0.5f &&
                          std::abs(ry / scale) <= static_cast<float>(state.selection.h) * 0.5f;
    }
    if (state.activeTool == ToolKind::Select) {
        const int abIdx = doc.activeArtboardIndex();
        if (abIdx >= 0 && abIdx < static_cast<int>(doc.artboards().size())) {
            const auto& ab = doc.artboards()[static_cast<size_t>(abIdx)];
            insideTransformBox = cp.x >= ab.x && cp.x <= ab.x + ab.width &&
                                 cp.y >= ab.y && cp.y <= ab.y + ab.height;
        } else if (state.selectedImageLayerId != 0) {
            for (const auto& l : doc.layers()) {
                if (l && l->id == state.selectedImageLayerId && l->imageData.isImageLayer) {
                    const auto& img = l->imageData;
                    insideTransformBox = cp.x >= img.x && cp.x <= img.x + img.width &&
                                         cp.y >= img.y && cp.y <= img.y + img.height;
                    break;
                }
            }
        }
    }

    const int hoverHandle = (state.selectionHoverHandle >= 0)
        ? state.selectionHoverHandle : state.transformBoxHoverHandle;
    if (hoverHandle >= 0) {
        ImGui::SetMouseCursor(cursorForHandle(hoverHandle));
    } else if (insideSelection && selectionTool) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    } else if (insideTransformBox && state.activeTool == ToolKind::Select) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    }
}

if (!overUI && state.activeTool != ToolKind::Select && !selectionTool) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_None);
    if (state.hasCursorPos) {
        drawCanvasCursor(state, ImVec2(state.cursorScreenPos.x, state.cursorScreenPos.y));
    }
}

// Status toast (e.g. "No imported brushes yet").
if (state.statusToastTimer > 0.0f && !state.statusToast.empty()) {
    const float alpha = std::clamp(state.statusToastTimer, 0.0f, 1.0f);
    ImDrawList* fg = ImGui::GetForegroundDrawList();
    const ImVec2 ts = ImGui::CalcTextSize(state.statusToast.c_str());
    const ImVec2 pos((ImGui::GetIO().DisplaySize.x - ts.x) * 0.5f,
                     ImGui::GetIO().DisplaySize.y - 58.0f);
    fg->AddRectFilled(ImVec2(pos.x - 10.0f, pos.y - 6.0f),
                      ImVec2(pos.x + ts.x + 10.0f, pos.y + ts.y + 6.0f),
                      IM_COL32(20, 20, 25, static_cast<int>(alpha * 225.0f)), 6.0f);
    fg->AddText(pos, IM_COL32(242, 241, 245, static_cast<int>(alpha * 255.0f)),
                state.statusToast.c_str());
}

}

} // namespace canvas
