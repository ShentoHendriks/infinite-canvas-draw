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

void drawLayerStyleModal(StudioState& state, Document& doc) {
if (state.showLayerStyle) {
    ImGui::OpenPopup("LayerStyleModal");
}
ImGui::SetNextWindowSize(ImVec2(360.0f, 560.0f), ImGuiCond_Always);
ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 12.0f));
ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
if (ImGui::BeginPopupModal("LayerStyleModal", &state.showLayerStyle,
                           ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings)) {
    Layer* styleLayer = doc.findLayerById(state.layerStyleLayerId);
    if (!styleLayer) {
        ImGui::TextDisabled("The layer no longer exists.");
    } else {
        auto& fx = styleLayer->effects;
        bool changed = false;
        auto fxSlider = [&](const char* label, float& v, float mn, float mx, const char* fmt = "%.2f") {
            ImGui::SetNextItemWidth(170.0f);
            if (ImGui::SliderFloat(label, &v, mn, mx, fmt)) changed = true;
        };
        auto fxColor = [&](const char* label, float c[3]) {
            ImGui::SetNextItemWidth(170.0f);
            if (ImGui::ColorEdit3(label, c, ImGuiColorEditFlags_NoInputs)) changed = true;
        };
        auto fxSection = [&](const char* title, bool& enabled) {
            if (ImGui::Checkbox(("##fxOn_" + std::string(title)).c_str(), &enabled)) changed = true;
            ImGui::SameLine();
            return ImGui::CollapsingHeader(title);
        };

        ImGui::Text("Layer Style: %s", styleLayer->name.c_str());
        ImGui::Separator();
        if (ImGui::BeginChild("##FxScroll", ImVec2(0.0f, -34.0f), false)) {
            if (fxSection("Drop Shadow", fx.dropShadow.enabled)) {
                fxSlider("Opacity##dsOp", fx.dropShadow.opacity, 0.0f, 1.0f);
                fxSlider("X##dsX", fx.dropShadow.offsetX, -150.0f, 150.0f, "%.0f");
                fxSlider("Y##dsY", fx.dropShadow.offsetY, -150.0f, 150.0f, "%.0f");
                fxSlider("Blur##dsBlur", fx.dropShadow.blur, 0.0f, 60.0f, "%.0f");
                fxSlider("Spread##dsSpread", fx.dropShadow.spread, 0.0f, 1.0f);
                fxColor("Color##dsCol", fx.dropShadow.colorSRGB);
            }
            if (fxSection("Inner Shadow", fx.innerShadow.enabled)) {
                fxSlider("Opacity##isOp", fx.innerShadow.opacity, 0.0f, 1.0f);
                fxSlider("X##isX", fx.innerShadow.offsetX, -150.0f, 150.0f, "%.0f");
                fxSlider("Y##isY", fx.innerShadow.offsetY, -150.0f, 150.0f, "%.0f");
                fxSlider("Blur##isBlur", fx.innerShadow.blur, 0.0f, 60.0f, "%.0f");
                fxColor("Color##isCol", fx.innerShadow.colorSRGB);
            }
            if (fxSection("Outer Glow", fx.outerGlow.enabled)) {
                fxSlider("Opacity##ogOp", fx.outerGlow.opacity, 0.0f, 1.0f);
                fxSlider("Blur##ogBlur", fx.outerGlow.blur, 0.0f, 60.0f, "%.0f");
                fxSlider("Spread##ogSpread", fx.outerGlow.spread, 0.0f, 1.0f);
                fxColor("Color##ogCol", fx.outerGlow.colorSRGB);
            }
            if (fxSection("Inner Glow", fx.innerGlow.enabled)) {
                fxSlider("Opacity##igOp", fx.innerGlow.opacity, 0.0f, 1.0f);
                fxSlider("Blur##igBlur", fx.innerGlow.blur, 0.0f, 60.0f, "%.0f");
                fxSlider("Spread##igSpread", fx.innerGlow.spread, 0.0f, 1.0f);
                fxColor("Color##igCol", fx.innerGlow.colorSRGB);
            }
            if (fxSection("Stroke", fx.stroke.enabled)) {
                const char* posNames[] = {"Outside", "Center", "Inside"};
                const int posIdx = static_cast<int>(fx.stroke.position);
                ImGui::SetNextItemWidth(170.0f);
                if (ImGui::BeginCombo("Position##stPos", posNames[posIdx])) {
                    for (int i = 0; i < 3; ++i) {
                        if (ImGui::Selectable(posNames[i], i == posIdx)) {
                            fx.stroke.position = static_cast<StrokeSettings::Position>(i);
                            changed = true;
                        }
                    }
                    ImGui::EndCombo();
                }
                fxSlider("Width##stW", fx.stroke.width, 0.0f, 40.0f, "%.1f");
                fxSlider("Opacity##stOp", fx.stroke.opacity, 0.0f, 1.0f);
                fxColor("Color##stCol", fx.stroke.colorSRGB);
            }
            if (fxSection("Color Overlay", fx.colorOverlay.enabled)) {
                fxSlider("Opacity##coOp", fx.colorOverlay.opacity, 0.0f, 1.0f);
                fxColor("Color##coCol", fx.colorOverlay.colorSRGB);
            }
            if (fxSection("Gradient Overlay", fx.gradientOverlay.enabled)) {
                fxSlider("Opacity##grOp", fx.gradientOverlay.opacity, 0.0f, 1.0f);
                fxSlider("Angle##grAng", fx.gradientOverlay.angleDeg, 0.0f, 360.0f, "%.0f");
                fxColor("From##grC1", fx.gradientOverlay.color1SRGB);
                fxColor("To##grC2", fx.gradientOverlay.color2SRGB);
            }
            if (fxSection("Bevel && Emboss", fx.bevel.enabled)) {
                fxSlider("Opacity##bvOp", fx.bevel.opacity, 0.0f, 1.0f);
                fxSlider("Size##bvSize", fx.bevel.size, 0.0f, 40.0f, "%.1f");
                fxSlider("Depth##bvDepth", fx.bevel.strength, 0.0f, 2.0f);
                fxSlider("Angle##bvAng", fx.bevel.angleDeg, 0.0f, 360.0f, "%.0f");
                fxColor("Highlight##bvHi", fx.bevel.highlightSRGB);
                fxColor("Shadow##bvSh", fx.bevel.shadowSRGB);
            }
        }
        ImGui::EndChild();
        if (changed) {
            doc.markAllCompositeDirty();
            doc.markModified();
        }
        if (ImGui::Button("Close", ImVec2(-1.0f, 26.0f))) {
            state.showLayerStyle = false;
            ImGui::CloseCurrentPopup();
        }
    }
    if (!styleLayer) {
        if (ImGui::Button("Close", ImVec2(-1.0f, 26.0f))) {
            state.showLayerStyle = false;
            ImGui::CloseCurrentPopup();
        }
    }
}
ImGui::PopStyleVar(2);

// Export Modal (File -> Export...)
}

} // namespace canvas
