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

void drawFramePicker(StudioState& state, StudioActions& actions, ImDrawList* pdl, bool frameToolActive) {
        if (frameToolActive) {
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, 4.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 4.0f));
            if (ImGui::BeginChild("##FramePickerScroll", ImVec2(0.0f, 0.0f), false)) {

            // One picker row: name left, grey "W x H" right, hover fill,
            // hairline underneath. Saved custom rows get a remove button.
            auto frameSizeRow = [&](const char* id, const std::string& name, int w, int h,
                                    bool deletable, int customIdx) {
                ImGui::PushID(id);
                const float availW = ImGui::GetContentRegionAvail().x;
                const float rowH = 28.0f;
                const float rowW = availW - (deletable ? 28.0f : 0.0f);
                ImVec2 rowStart = ImGui::GetCursorScreenPos();
                ImGui::InvisibleButton("##FrameSizeRow", ImVec2(rowW, rowH));
                const bool hov = ImGui::IsItemHovered();
                const bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
                if (hov) {
                    pdl->AddRectFilled(rowStart, ImVec2(rowStart.x + rowW, rowStart.y + rowH),
                                       IM_COL32(48, 52, 66, 175), 4.0f);
                }
                const float textY = rowStart.y + (rowH - ImGui::GetTextLineHeight()) * 0.5f;
                pdl->AddText(ImVec2(rowStart.x + 8.0f, textY), IM_COL32(230, 232, 238, 255),
                             name.c_str());
                char dims[40];
                std::snprintf(dims, sizeof(dims), "%d \xC3\x97 %d", w, h);
                const ImVec2 dimsSz = ImGui::CalcTextSize(dims);
                pdl->AddText(ImVec2(rowStart.x + rowW - 8.0f - dimsSz.x, textY),
                             IM_COL32(140, 144, 156, 255), dims);
                pdl->AddLine(ImVec2(rowStart.x, rowStart.y + rowH),
                             ImVec2(rowStart.x + availW, rowStart.y + rowH),
                             IM_COL32(60, 62, 72, 120));
                bool delClicked = false;
                if (deletable) {
                    ImGui::SameLine(0.0f, 3.0f);
                    ImGui::SetCursorPosY(ImGui::GetCursorPos().y + 2.0f);
                    if (ImGui::Button("x", ImVec2(24.0f, 24.0f))) delClicked = true;
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remove saved size");
                }
                ImGui::PopID();
                if (delClicked) {
                    if (removeCustomFrameSize(state.customFrameSizes,
                                              static_cast<size_t>(customIdx))) {
                        state.frameSizesDirty = true;
                        state.showToast("Removed saved size");
                    }
                    return;
                }
                if (clicked) {
                    actions.wantCreateFrame = true;
                    actions.newFrameW = w;
                    actions.newFrameH = h;
                    actions.newFrameName = name;
                }
            };

            auto segButton = [&](const char* label, bool selected) {
                if (selected) {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.216f, 0.557f, 0.941f, 1.0f));
                }
                const bool clicked = ImGui::Button(label);
                if (selected) ImGui::PopStyleColor();
                return clicked;
            };

            // Print controls: DPI + orientation apply to Paper and Photo.
            ImGui::TextDisabled("Resolution");
            ImGui::SameLine();
            if (segButton("150 DPI", state.framePaperDpi == 150)) {
                state.framePaperDpi = 150;
                state.frameSizesDirty = true;
            }
            ImGui::SameLine();
            if (segButton("300 DPI", state.framePaperDpi == 300)) {
                state.framePaperDpi = 300;
                state.frameSizesDirty = true;
            }
            ImGui::TextDisabled("Orientation");
            ImGui::SameLine();
            if (segButton("Portrait", !state.framePaperLandscape)) {
                state.framePaperLandscape = false;
                state.frameSizesDirty = true;
            }
            ImGui::SameLine();
            if (segButton("Landscape", state.framePaperLandscape)) {
                state.framePaperLandscape = true;
                state.frameSizesDirty = true;
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Applies to Paper and Photo sizes below");
            }
            ImGui::Spacing();

            ImGui::SetNextItemOpen(true, ImGuiCond_Once);
            if (ImGui::CollapsingHeader("Paper")) {
                int specCount = 0;
                const PaperSpec* specs = paperSpecs(specCount);
                for (int i = 0; i < specCount; ++i) {
                    const FrameSizePreset pr =
                        paperFramePreset(specs[i], state.framePaperDpi, state.framePaperLandscape);
                    frameSizeRow(("paper_" + std::to_string(i)).c_str(), pr.name, pr.width,
                                 pr.height, false, -1);
                }
            }

            if (ImGui::CollapsingHeader("Photo")) {
                int specCount = 0;
                const PhotoSpec* specs = photoSpecs(specCount);
                for (int i = 0; i < specCount; ++i) {
                    const FrameSizePreset pr =
                        photoFramePreset(specs[i], state.framePaperDpi, state.framePaperLandscape);
                    frameSizeRow(("photo_" + std::to_string(i)).c_str(), pr.name, pr.width,
                                 pr.height, false, -1);
                }
            }

            if (ImGui::CollapsingHeader("Canvas")) {
                int specCount = 0;
                const CanvasRatioSpec* specs = canvasRatioSpecs(specCount);
                for (int i = 0; i < specCount; ++i) {
                    const FrameSizePreset pr = canvasFramePreset(specs[i]);
                    frameSizeRow(("canvas_" + std::to_string(i)).c_str(), pr.name, pr.width,
                                 pr.height, false, -1);
                }
                ImGui::TextDisabled("Canvas ratios at a 3000px longer side.");
            }

            ImGui::SetNextItemOpen(true, ImGuiCond_Once);
            if (ImGui::CollapsingHeader("Custom")) {
                if (state.customFrameSizes.empty()) {
                    ImGui::TextDisabled("No saved sizes yet.");
                } else {
                    for (size_t i = 0; i < state.customFrameSizes.size(); ++i) {
                        const FrameSizePreset& pr = state.customFrameSizes[i];
                        frameSizeRow(("custom_" + std::to_string(i)).c_str(), pr.name, pr.width,
                                     pr.height, true, static_cast<int>(i));
                    }
                }
                ImGui::Spacing();
                ImGui::TextDisabled("CUSTOM SIZE");
                ImGui::SetNextItemWidth(-1.0f);
                ImGui::InputTextWithHint("##CustomFrameName", "Name (optional)",
                                         state.customFrameName, sizeof(state.customFrameName));
                const float availForm = ImGui::GetContentRegionAvail().x;
                const float swapW = 54.0f;
                const float dimW = std::max(40.0f, (availForm - swapW - 26.0f) * 0.5f);
                ImGui::SetNextItemWidth(dimW);
                ImGui::InputInt("##CustomFrameW", &state.customFrameW, 0, 0);
                ImGui::SameLine();
                ImGui::TextUnformatted("x");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(dimW);
                ImGui::InputInt("##CustomFrameH", &state.customFrameH, 0, 0);
                ImGui::SameLine();
                if (ImGui::Button("Swap", ImVec2(swapW, 0.0f))) {
                    std::swap(state.customFrameW, state.customFrameH);
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Swap width and height");
                state.customFrameW = std::clamp(state.customFrameW, kMinFrameSize, kMaxFrameSize);
                state.customFrameH = std::clamp(state.customFrameH, kMinFrameSize, kMaxFrameSize);

                const std::string customName = state.customFrameName;
                const FrameSizePreset customSize =
                    makeCustomFrameSizePreset(customName, state.customFrameW, state.customFrameH);
                const float halfBtnW = (availForm - 4.0f) * 0.5f;
                if (ImGui::Button("Save Size", ImVec2(halfBtnW, 26.0f))) {
                    if (addCustomFrameSize(state.customFrameSizes, customSize)) {
                        state.frameSizesDirty = true;
                        state.showToast("Saved size " + customSize.name);
                    } else {
                        state.showToast("That size is already saved");
                    }
                }
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("Keep this size here for next time");
                }
                ImGui::SameLine();
                if (ImGui::Button("Create Frame", ImVec2(halfBtnW, 26.0f))) {
                    // Creating from a custom size also saves it for next time.
                    if (addCustomFrameSize(state.customFrameSizes, customSize)) {
                        state.frameSizesDirty = true;
                    }
                    actions.wantCreateFrame = true;
                    actions.newFrameW = state.customFrameW;
                    actions.newFrameH = state.customFrameH;
                    actions.newFrameName = customName;
                }
            }

            ImGui::Spacing();
            ImGui::TextDisabled("Drag empty canvas to draw a frame.\nDrag a frame to move it; drag its\nedge to resize it.");
            }
            ImGui::EndChild();
            ImGui::PopStyleVar(2);
        }
}

} // namespace canvas
