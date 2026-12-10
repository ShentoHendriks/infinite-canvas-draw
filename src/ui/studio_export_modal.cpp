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

void drawExportModal(StudioState& state, Document& doc, StudioActions& actions) {
if (state.showExportModal) {
    ImGui::OpenPopup("Export##Modal");
}
ImGui::SetNextWindowSize(ImVec2(340.0f, 0.0f), ImGuiCond_Always);
ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 12.0f));
ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
if (ImGui::BeginPopupModal("Export##Modal", &state.showExportModal,
                           ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings)) {
    ImGui::TextDisabled("SOURCE");
    const bool hasFrame = (doc.activeArtboardIndex() >= 0 &&
                           doc.activeArtboardIndex() < static_cast<int>(doc.artboards().size()));
    if (!hasFrame && state.exportSource == 2) state.exportSource = 0;

    ImGui::RadioButton("Full Canvas", &state.exportSource, 0);
    ImGui::SameLine();
    ImGui::RadioButton("Current Viewport", &state.exportSource, 1);
    if (hasFrame) {
        ImGui::SameLine();
        ImGui::RadioButton("Frame", &state.exportSource, 2);
    }

    ImGui::Spacing();
    ImGui::TextDisabled("FORMAT");
    const char* fmts[] = {"PNG (Lossless)", "JPG (Quality)", "PDF (Document)"};
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::Combo("##ModalExportFmt", &state.exportFormatIdx, fmts, 3);

    ImGui::Spacing();
    ImGui::TextDisabled("UPSCALE");
    const char* scales[] = {"1x (Original)", "2x (200% Lanczos, sharpened)", "3x (300% Lanczos, sharpened)", "4x (400% Lanczos, sharpened)"};
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::Combo("##ModalExportScale", &state.exportScaleIdx, scales, 4);

    if (state.exportFormatIdx == 1) {
        ImGui::Spacing();
        ImGui::TextDisabled("QUALITY");
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::SliderInt("##ModalExportQuality", &state.exportQuality, 10, 100, "%d%%");
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    const float btnW = (ImGui::GetContentRegionAvail().x - 8.0f) * 0.5f;
    if (ImGui::Button("Cancel", ImVec2(btnW, 28.0f))) {
        state.showExportModal = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.145f, 0.388f, 0.922f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.231f, 0.510f, 0.965f, 1.0f));
    if (ImGui::Button("Export...", ImVec2(btnW, 28.0f))) {
        const ExportImageFormat fmtCode = (state.exportFormatIdx == 1)
            ? ExportImageFormat::JPEG
            : (state.exportFormatIdx == 2 ? ExportImageFormat::PDF : ExportImageFormat::PNG8);
        actions.exportFormat = fmtCode;
        actions.exportQuality = state.exportQuality;
        actions.exportScale = std::clamp(state.exportScaleIdx + 1, 1, 4);
        if (state.exportSource == 1) {
            actions.wantExportViewport = true;
        } else if (state.exportSource == 2 && hasFrame) {
            actions.wantExportArtboard = true;
        } else {
            actions.wantExportFullCanvas = true;
        }
        state.showExportModal = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::PopStyleColor(2);
    ImGui::EndPopup();
}
ImGui::PopStyleVar(2);

}

} // namespace canvas
