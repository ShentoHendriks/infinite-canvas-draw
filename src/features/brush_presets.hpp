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

inline const std::array<BrushPreset, 6>& studioBrushPresets() noexcept {
    static const std::array<BrushPreset, 6> kPresets = {{
        {"Inker",       BrushTipKind::HardRound,       10.0f, 0.95f, 1.00f, 1.00f, 0.08f, 0.00f, 0.45f, false},
        {"Airbrush",    BrushTipKind::SoftRound,       72.0f, 0.08f, 0.55f, 0.35f, 0.10f, 0.00f, 0.20f, false},
        {"Charcoal",    BrushTipKind::Charcoal,        34.0f, 0.65f, 0.92f, 0.75f, 0.12f, 0.08f, 0.25f, false},
        {"Calligraphy", BrushTipKind::FlatCalligraphy, 26.0f, 0.88f, 1.00f, 0.95f, 0.08f, 0.00f, 0.40f, false},
        {"Speckle",     BrushTipKind::SpeckleGrain,    44.0f, 0.30f, 0.85f, 0.60f, 0.25f, 0.65f, 0.10f, false},
        {"Soft Eraser", BrushTipKind::SoftRound,       48.0f, 0.25f, 0.85f, 0.70f, 0.12f, 0.00f, 0.15f, true},
    }};
    return kPresets;
}

inline void renderBrushPresetsShelf(BrushSettings& brush, bool& isEraserTool) {
    ImGui::TextDisabled("Studio Presets");
    const auto& presets = studioBrushPresets();
    for (size_t i = 0; i < presets.size(); ++i) {
        if (i % 3 != 0) ImGui::SameLine();
        if (ImGui::Button(presets[i].name, ImVec2(80.0f, 22.0f))) {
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
        }
    }
}

} // namespace canvas::features
