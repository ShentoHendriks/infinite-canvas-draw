#pragma once
#include "core/brush_engine.hpp"
#include "imgui.h"
#include <array>
#include <memory>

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
    float pressureGamma;
    std::shared_ptr<const BrushTipBitmap> customTip;
    bool pencil = false; // pencil-category hint for custom-tip presets
    float pressureOpacityMin = 0.08f;
    float pressureOpacityMax = 1.0f;
    float pressureSizeMin = 0.18f;
    float pressureSizeMax = 1.0f;
    bool blendByDarken = false;
    float angleDeg = 0.0f;
    float roundness = 1.0f;
    float randomRotation = 0.0f;
    float sizeJitter = 0.0f;
    bool pressureSize = true;
    bool pressureOpacity = true;
    // Pen/ink-category hint for custom-tip presets (e.g. Ballpoint Pen). Kept last so the
    // positional initializers above stay valid.
    bool ink = false;
    // Photoshop texture pattern (e.g. Ballpoint Pen's paper grain), installed from the ABR.
    std::shared_ptr<const BrushTextureBitmap> texture;
    float textureDepthPct = 0.0f;
    float textureMinDepthPct = 0.0f;
    int textureDepthControl = 0;
    float textureDepthJitterPct = 0.0f;
    int textureFadeSteps = 25;
    int textureBlendMode = 0;
    float textureBrightness = 0.0f;
    float textureContrast = 0.0f;
    bool textureInvert = false;
    bool textureEachTip = false;
    // Per-brush pressure sensitivity curve (see BrushSettings).
    bool pressureCurveActive = false;
    std::array<std::array<float, 2>, 5> pressureCurve = {{
        {0.0f, 0.0f}, {0.25f, 0.25f}, {0.5f, 0.5f}, {0.75f, 0.75f}, {1.0f, 1.0f}}};
};

inline std::array<BrushPreset, 10>& mutableStudioBrushPresets() noexcept {
    static std::array<BrushPreset, 10> kPresets = {{
        {"HB Sketch",   BrushTipKind::GraphitePencil,  10.0f, 0.55f, 0.97f, 0.90f, 0.10f, 0.00f, 0.16f, false, 1.20f,
         {}, true, 0.04f, 1.00f, 0.15f, 1.00f, true},
        {"6B Soft",     BrushTipKind::Graphite6B,      22.0f, 0.32f, 0.95f, 0.82f, 0.08f, 0.02f, 0.18f, false, 1.00f},
        {"0.5 Mech",    BrushTipKind::GraphiteMech,     5.0f, 0.82f, 0.98f, 0.92f, 0.08f, 0.00f, 0.24f, false, 1.08f},
        {"Inker",       BrushTipKind::HardRound,       12.0f, 0.95f, 1.00f, 1.00f, 0.08f, 0.00f, 0.40f, false, 1.00f},
        {"Airbrush",    BrushTipKind::SoftRound,      110.0f, 0.08f, 0.55f, 0.35f, 0.10f, 0.00f, 0.20f, false, 1.00f},
        {"Charcoal",    BrushTipKind::Charcoal,        42.0f, 0.65f, 0.92f, 0.75f, 0.12f, 0.08f, 0.25f, false, 1.10f},
        {"Calligraphy", BrushTipKind::FlatCalligraphy, 28.0f, 0.88f, 1.00f, 0.95f, 0.08f, 0.00f, 0.35f, false, 1.00f},
        {"Hard Eraser", BrushTipKind::HardRound,       32.0f, 0.98f, 1.00f, 1.00f, 0.08f, 0.00f, 0.18f, true,  1.00f},
        {"Soft Eraser", BrushTipKind::SoftRound,       64.0f, 0.25f, 0.88f, 0.72f, 0.10f, 0.00f, 0.15f, true,  1.00f},
        // Appended last (index 9) so existing preset indices in saved projects stay valid.
        // The bundled Photoshop .abr tip + dynamics replace these fallback values at startup.
        {"Ballpoint Pen", BrushTipKind::HardRound,     10.0f, 0.95f, 1.00f, 1.00f, 0.05f, 0.00f, 0.00f, false, 1.00f,
         {}, false, 0.05f, 1.00f, 0.66f, 1.00f, false, 0.0f, 1.0f, 0.0f, 0.0f, true, true, true},
    }};
    return kPresets;
}

inline const std::array<BrushPreset, 10>& studioBrushPresets() noexcept {
    return mutableStudioBrushPresets();
}

// Installs a custom tip into a studio preset (used for the bundled HB Sketch pencil and
// the Ballpoint Pen ink brush). inkCategory marks the preset as a pen/ink brush even though
// the custom-tip engine path uses SoftRound internally.
inline void installPresetTip(int index, const BrushSettings& src, bool pencilCategory,
                             bool inkCategory = false) {
    auto& presets = mutableStudioBrushPresets();
    if (index < 0 || index >= static_cast<int>(presets.size())) return;
    BrushPreset& p = presets[static_cast<size_t>(index)];
    p.customTip = src.customTip;
    p.tip = BrushTipKind::SoftRound; // use the custom-tip engine path
    p.pencil = pencilCategory;
    p.ink = inkCategory;
    p.size = src.size;
    p.hardness = src.hardness;
    p.opacity = src.opacity;
    p.flow = src.flow;
    p.spacing = src.spacing;
    p.scatter = src.scatter;
    p.stabilizer = src.stabilizer;
    p.pressureGamma = src.pressureGamma;
    p.pressureOpacityMin = src.pressureOpacityMin;
    p.pressureOpacityMax = src.pressureOpacityMax;
    p.pressureSizeMin = src.pressureSizeMin;
    p.pressureSizeMax = src.pressureSizeMax;
    p.blendByDarken = src.blendByDarken;
    p.angleDeg = src.angleDeg;
    p.roundness = src.roundness;
    p.randomRotation = src.randomRotation;
    p.sizeJitter = src.sizeJitter;
    p.pressureSize = src.pressureSize;
    p.pressureOpacity = src.pressureOpacity;
    p.texture = src.texture;
    p.textureDepthPct = src.textureDepthPct;
    p.textureMinDepthPct = src.textureMinDepthPct;
    p.textureDepthControl = src.textureDepthControl;
    p.textureDepthJitterPct = src.textureDepthJitterPct;
    p.textureFadeSteps = src.textureFadeSteps;
    p.textureBlendMode = src.textureBlendMode;
    p.textureBrightness = src.textureBrightness;
    p.textureContrast = src.textureContrast;
    p.textureInvert = src.textureInvert;
    p.textureEachTip = src.textureEachTip;
    p.pressureCurveActive = src.pressureCurveActive;
    p.pressureCurve = src.pressureCurve;
}

inline void applyPresetToBrush(const BrushPreset& p, BrushSettings& brush) noexcept {
    brush.customTip = p.customTip;
    brush.tip = p.tip;
    brush.size = p.size;
    brush.hardness = p.hardness;
    brush.opacity = p.opacity;
    brush.flow = p.flow;
    brush.spacing = p.spacing;
    brush.scatter = p.scatter;
    brush.stabilizer = p.stabilizer;
    brush.eraser = p.eraser;
    brush.pressureGamma = p.pressureGamma;
    brush.pressureOpacityMin = p.pressureOpacityMin;
    brush.pressureOpacityMax = p.pressureOpacityMax;
    brush.pressureSizeMin = p.pressureSizeMin;
    brush.pressureSizeMax = p.pressureSizeMax;
    brush.blendByDarken = p.blendByDarken;
    brush.angleDeg = p.angleDeg;
    brush.roundness = p.roundness;
    brush.randomRotation = p.randomRotation;
    brush.sizeJitter = p.sizeJitter;
    brush.pressureSize = p.pressureSize;
    brush.pressureOpacity = p.pressureOpacity;
    brush.texture = p.texture;
    brush.textureDepthPct = p.textureDepthPct;
    brush.textureMinDepthPct = p.textureMinDepthPct;
    brush.textureDepthControl = p.textureDepthControl;
    brush.textureDepthJitterPct = p.textureDepthJitterPct;
    brush.textureFadeSteps = p.textureFadeSteps;
    brush.textureBlendMode = p.textureBlendMode;
    brush.textureBrightness = p.textureBrightness;
    brush.textureContrast = p.textureContrast;
    brush.textureInvert = p.textureInvert;
    brush.textureEachTip = p.textureEachTip;
    brush.pressureCurveActive = p.pressureCurveActive;
    brush.pressureCurve = p.pressureCurve;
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
            brush.customTip = presets[i].customTip;
            brush.tip = presets[i].tip;
            brush.size = presets[i].size;
            brush.hardness = presets[i].hardness;
            brush.opacity = presets[i].opacity;
            brush.flow = presets[i].flow;
            brush.spacing = presets[i].spacing;
            brush.scatter = presets[i].scatter;
            brush.stabilizer = presets[i].stabilizer;
            brush.eraser = presets[i].eraser;
            brush.pressureGamma = presets[i].pressureGamma;
            isEraserTool = presets[i].eraser;
            activePresetIdx = static_cast<int>(i);
        }
        if (selected) ImGui::PopStyleColor(2);
    }
}

} // namespace canvas::features
