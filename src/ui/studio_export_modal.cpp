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
    const bool hasAnyFrame = !doc.artboards().empty();
    if (!hasAnyFrame && state.exportSource == 2) state.exportSource = 0;

    int targetFrameIdx = state.exportFrameIdx;
    if (targetFrameIdx < 0 || targetFrameIdx >= static_cast<int>(doc.artboards().size())) {
        if (doc.activeArtboardIndex() >= 0 &&
            doc.activeArtboardIndex() < static_cast<int>(doc.artboards().size())) {
            targetFrameIdx = doc.activeArtboardIndex();
        } else if (state.selectedFrameId != 0) {
            for (size_t i = 0; i < doc.artboards().size(); ++i) {
                if (doc.artboards()[i].id == state.selectedFrameId) {
                    targetFrameIdx = static_cast<int>(i);
                    break;
                }
            }
        }
        if ((targetFrameIdx < 0 || targetFrameIdx >= static_cast<int>(doc.artboards().size())) && hasAnyFrame) {
            targetFrameIdx = 0;
        }
        state.exportFrameIdx = targetFrameIdx;
    }

    ImGui::RadioButton("Full Canvas", &state.exportSource, 0);
    ImGui::SameLine();
    ImGui::RadioButton("Current Viewport", &state.exportSource, 1);
    if (hasAnyFrame) {
        ImGui::SameLine();
        ImGui::RadioButton("Frame", &state.exportSource, 2);
    }

    if (state.exportSource == 2 && hasAnyFrame && targetFrameIdx >= 0) {
        ImGui::Spacing();
        ImGui::TextDisabled("FRAME");
        const auto& curAb = doc.artboards()[static_cast<size_t>(targetFrameIdx)];
        char previewBuf[160];
        std::snprintf(previewBuf, sizeof(previewBuf), "%s (%d x %d)",
                      curAb.name.c_str(), curAb.width, curAb.height);
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo("##ModalExportFrame", previewBuf)) {
            for (size_t i = 0; i < doc.artboards().size(); ++i) {
                const auto& ab = doc.artboards()[i];
                char itemBuf[160];
                std::snprintf(itemBuf, sizeof(itemBuf), "%s (%d x %d)##expFrame_%zu",
                              ab.name.c_str(), ab.width, ab.height, i);
                const bool sel = (static_cast<int>(i) == targetFrameIdx);
                if (ImGui::Selectable(itemBuf, sel)) {
                    targetFrameIdx = static_cast<int>(i);
                    state.exportFrameIdx = targetFrameIdx;
                }
                if (sel) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
    }

    ImGui::Spacing();
    ImGui::TextDisabled("FORMAT");
    const char* fmts[] = {"PNG (Lossless)", "JPG (Quality)", "PDF (Document)"};
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::Combo("##ModalExportFmt", &state.exportFormatIdx, fmts, 3);

    ImGui::Spacing();
    ImGui::TextDisabled("SCALE");
    const char* scales[] = {"1x (Native)", "2x (200% Native)", "3x (300% Native)", "4x (400% Native)"};
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::Combo("##ModalExportScale", &state.exportScaleIdx, scales, 4);

    const int scale = std::clamp(state.exportScaleIdx + 1, 1, 4);
    int64_t baseW = 0, baseH = 0;
    bool hasBounds = false;
    if (state.exportSource == 1) {
        const ImGuiIO& io = ImGui::GetIO();
        const double vpW = static_cast<double>(io.DisplaySize.x) * static_cast<double>(io.DisplayFramebufferScale.x);
        const double vpH = static_cast<double>(io.DisplaySize.y) * static_cast<double>(io.DisplayFramebufferScale.y);
        const double camScale = std::max(1e-6, static_cast<double>(state.camera.physicalScale()));
        baseW = std::max<int64_t>(1, static_cast<int64_t>(std::llround(vpW / camScale)));
        baseH = std::max<int64_t>(1, static_cast<int64_t>(std::llround(vpH / camScale)));
        hasBounds = true;
    } else if (state.exportSource == 2 && hasAnyFrame && targetFrameIdx >= 0) {
        const auto& ab = doc.artboards()[static_cast<size_t>(targetFrameIdx)];
        baseW = ab.width;
        baseH = ab.height;
        hasBounds = (baseW > 0 && baseH > 0);
    } else {
        int32_t minX = 0, minY = 0, maxX = 0, maxY = 0;
        if (doc.computeDocumentBounds(minX, minY, maxX, maxY)) {
            baseW = static_cast<int64_t>(maxX) - static_cast<int64_t>(minX);
            baseH = static_cast<int64_t>(maxY) - static_cast<int64_t>(minY);
            hasBounds = (baseW > 0 && baseH > 0);
        }
    }
    const int64_t outW = baseW * scale;
    const int64_t outH = baseH * scale;
    const bool exceedsLimit = hasBounds &&
        (outW > kMaxExportDim || outH > kMaxExportDim ||
         static_cast<uint64_t>(outW) * static_cast<uint64_t>(outH) > kMaxExportPixels);
    if (hasBounds) {
        ImGui::TextDisabled("Output: %lld x %lld px",
                            static_cast<long long>(outW), static_cast<long long>(outH));
        if (exceedsLimit) {
            ImGui::TextColored(ImVec4(0.95f, 0.42f, 0.35f, 1.0f),
                               "Exceeds max export limit (%d px / 256 MP)", kMaxExportDim);
        }
    } else {
        ImGui::TextDisabled("Output: Canvas is empty");
    }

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
    ImGui::BeginDisabled(exceedsLimit);
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.145f, 0.388f, 0.922f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.231f, 0.510f, 0.965f, 1.0f));
    if (ImGui::Button("Export...", ImVec2(btnW, 28.0f))) {
        const ExportImageFormat fmtCode = (state.exportFormatIdx == 1)
            ? ExportImageFormat::JPEG
            : (state.exportFormatIdx == 2 ? ExportImageFormat::PDF : ExportImageFormat::PNG8);
        actions.exportFormat = fmtCode;
        actions.exportQuality = state.exportQuality;
        actions.exportScale = scale;
        if (state.exportSource == 1) {
            actions.wantExportViewport = true;
        } else if (state.exportSource == 2 && hasAnyFrame && targetFrameIdx >= 0) {
            actions.exportArtboardIdx = targetFrameIdx;
            actions.wantExportArtboard = true;
        } else {
            actions.wantExportFullCanvas = true;
        }
        state.showExportModal = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::PopStyleColor(2);
    ImGui::EndDisabled();
    ImGui::EndPopup();
}
ImGui::PopStyleVar(2);

}

} // namespace canvas
