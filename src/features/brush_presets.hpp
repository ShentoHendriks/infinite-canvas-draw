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
    // Rotation controllers + extended dynamics (see BrushSettings).
    bool barrelAngle = false;
    bool initialDirection = false;
    float directionRotation = 0.0f;
    int angleFadeSteps = 0;
    int angleSweep = 0;
    float angleSweepMin = 0.0f;
    std::shared_ptr<const BrushTipBitmap> dualTip;
    float dualSize = 0.0f;
    float dualAngleDeg = 0.0f;
    float dualRoundness = 1.0f;
    int dualBlendMode = 0;
    bool tiltSize = false;
    bool tiltRoundness = false;
    float roundnessMin = 1.0f;
    float taperInPx = 0.0f;
    float taperRatio = 0.3f;
    float taperOutPx = 0.0f;
    float taperOutRatio = 0.3f;
    bool patternSequential = false;
};

inline std::array<BrushPreset, 10>& mutableStudioBrushPresets() noexcept {
    static std::array<BrushPreset, 10> kPresets = {{
        {"HB Sketch",   BrushTipKind::GraphitePencil,  10.0f, 0.55f, 0.97f, 0.90f, 0.10f, 0.00f, 0.50f, false, 0.875f,
         {}, true, 0.04f, 1.00f, 0.15f, 1.00f, true},
        {"6B Soft",     BrushTipKind::Graphite6B,      22.0f, 0.32f, 0.95f, 0.82f, 0.08f, 0.02f, 0.50f, false, 1.25f},
        {"0.5 Mech",    BrushTipKind::GraphiteMech,     5.0f, 0.82f, 0.98f, 0.92f, 0.08f, 0.00f, 0.50f, false, 1.10f},
        {"Inker",       BrushTipKind::HardRound,       12.0f, 0.95f, 1.00f, 1.00f, 0.08f, 0.00f, 0.50f, false, 1.25f},
        {"Airbrush",    BrushTipKind::SoftRound,      110.0f, 0.08f, 0.55f, 0.35f, 0.10f, 0.00f, 0.50f, false, 1.25f},
        {"Charcoal",    BrushTipKind::Charcoal,        42.0f, 0.65f, 0.92f, 0.75f, 0.12f, 0.08f, 0.50f, false, 1.0625f},
        {"Calligraphy", BrushTipKind::FlatCalligraphy, 28.0f, 0.88f, 1.00f, 0.95f, 0.08f, 0.00f, 0.50f, false, 1.25f},
        {"Hard Eraser", BrushTipKind::HardRound,       32.0f, 0.98f, 1.00f, 1.00f, 0.08f, 0.00f, 0.50f, true,  1.25f},
        {"Soft Eraser", BrushTipKind::SoftRound,       64.0f, 0.25f, 0.88f, 0.72f, 0.10f, 0.00f, 0.50f, true,  1.25f},
        // Appended last (index 9) so existing preset indices in saved projects stay valid.
        // The bundled Photoshop .abr tip + dynamics replace these fallback values at startup.
        {"Ballpoint Pen", BrushTipKind::HardRound,     10.0f, 0.95f, 1.00f, 1.00f, 0.05f, 0.00f, 0.50f, false, 1.25f,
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
    p.barrelAngle = src.barrelAngle;
    p.initialDirection = src.initialDirection;
    p.directionRotation = src.directionRotation;
    p.angleFadeSteps = src.angleFadeSteps;
    p.angleSweep = src.angleSweep;
    p.angleSweepMin = src.angleSweepMin;
    p.dualTip = src.dualTip;
    p.dualSize = src.dualSize;
    p.dualAngleDeg = src.dualAngleDeg;
    p.dualRoundness = src.dualRoundness;
    p.dualBlendMode = src.dualBlendMode;
    p.tiltSize = src.tiltSize;
    p.tiltRoundness = src.tiltRoundness;
    p.roundnessMin = src.roundnessMin;
    p.taperInPx = src.taperInPx;
    p.taperRatio = src.taperRatio;
    p.taperOutPx = src.taperOutPx;
    p.taperOutRatio = src.taperOutRatio;
    p.patternSequential = src.patternSequential;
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
    brush.barrelAngle = p.barrelAngle;
    brush.initialDirection = p.initialDirection;
    brush.directionRotation = p.directionRotation;
    brush.angleFadeSteps = p.angleFadeSteps;
    brush.angleSweep = p.angleSweep;
    brush.angleSweepMin = p.angleSweepMin;
    brush.dualTip = p.dualTip;
    brush.dualSize = p.dualSize;
    brush.dualAngleDeg = p.dualAngleDeg;
    brush.dualRoundness = p.dualRoundness;
    brush.dualBlendMode = p.dualBlendMode;
    brush.tiltSize = p.tiltSize;
    brush.tiltRoundness = p.tiltRoundness;
    brush.roundnessMin = p.roundnessMin;
    brush.taperInPx = p.taperInPx;
    brush.taperRatio = p.taperRatio;
    brush.taperOutPx = p.taperOutPx;
    brush.taperOutRatio = p.taperOutRatio;
    brush.patternSequential = p.patternSequential;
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
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.149f, 0.502f, 0.922f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.98f, 0.98f, 0.99f, 1.0f));
        }
        if (ImGui::Button(presets[i].name, ImVec2(btnW, 25.0f))) {
            applyPresetToBrush(presets[i], brush);
            isEraserTool = presets[i].eraser;
            activePresetIdx = static_cast<int>(i);
        }
        if (selected) ImGui::PopStyleColor(2);
    }
}

} // namespace canvas::features
