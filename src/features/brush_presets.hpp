#pragma once
#include "core/brush_engine.hpp"
#include "imgui.h"
#include <array>

namespace canvas::features {

struct BrushPreset {
    const char* name;
    BrushTipKind tip;
    float size;
    float hardness;
    float opacity;
    float flow;
    float spacing;
    float scatter;
    float stabilizer;
    bool eraser;
};

inline const std::array<BrushPreset, 8>& studioBrushPresets() noexcept {
    static const std::array<BrushPreset, 8> kPresets = {{
        {"HB Sketch",   BrushTipKind::GraphitePencil,   7.0f, 0.58f, 0.94f, 0.54f, 0.07f, 0.00f, 0.22f, false},
        {"6B Soft",     BrushTipKind::GraphitePencil,  18.0f, 0.35f, 0.90f, 0.48f, 0.06f, 0.04f, 0.25f, false},
        {"0.5 Mech",    BrushTipKind::GraphitePencil,   3.0f, 0.85f, 0.98f, 0.78f, 0.06f, 0.00f, 0.35f, false},
        {"Inker",       BrushTipKind::HardRound,       10.0f, 0.95f, 1.00f, 1.00f, 0.08f, 0.00f, 0.45f, false},
        {"Airbrush",    BrushTipKind::SoftRound,       72.0f, 0.08f, 0.55f, 0.35f, 0.10f, 0.00f, 0.20f, false},
        {"Charcoal",    BrushTipKind::Charcoal,        34.0f, 0.65f, 0.92f, 0.75f, 0.12f, 0.08f, 0.25f, false},
        {"Calligraphy", BrushTipKind::FlatCalligraphy, 24.0f, 0.88f, 1.00f, 0.95f, 0.08f, 0.00f, 0.40f, false},
        {"Soft Eraser", BrushTipKind::SoftRound,       44.0f, 0.25f, 0.88f, 0.72f, 0.10f, 0.00f, 0.15f, true},
    }};
    return kPresets;
}

inline void renderBrushPresetsShelf(BrushSettings& brush, bool& isEraserTool, int& activePresetIdx) {
    ImGui::TextDisabled("STUDIO BRUSHES");
    const auto& presets = studioBrushPresets();
    float availW = ImGui::GetContentRegionAvail().x;
    float btnW = std::max(90.0f, (availW - ImGui::GetStyle().ItemSpacing.x) * 0.5f);
    for (size_t i = 0; i < presets.size(); ++i) {
        if (i % 2 != 0) ImGui::SameLine();
        bool selected = (static_cast<int>(i) == activePresetIdx);
        if (selected) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.706f, 0.325f, 0.035f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.98f, 0.98f, 0.99f, 1.0f));
        }
        if (ImGui::Button(presets[i].name, ImVec2(btnW, 25.0f))) {
            brush.tip = presets[i].tip;
            brush.size = presets[i].size;
            brush.hardness = presets[i].hardness;
            brush.opacity = presets[i].opacity;
            brush.flow = presets[i].flow;
            brush.spacing = presets[i].spacing;
            brush.scatter = presets[i].scatter;
            brush.stabilizer = presets[i].stabilizer;
            brush.eraser = presets[i].eraser;
            isEraserTool = presets[i].eraser;
            activePresetIdx = static_cast<int>(i);
        }
        if (selected) ImGui::PopStyleColor(2);
    }
}

} // namespace canvas::features
