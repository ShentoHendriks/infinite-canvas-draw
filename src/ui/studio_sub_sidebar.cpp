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

void drawStudioSubSidebar(StudioState& state) {
    ImGuiIO& io = ImGui::GetIO();
    const float topChromeH = kStudioTopChromeH;
    const float toolRailW = studioToolRailW(state);
    const float leftH = studioLeftH(io);

if (!state.showLeftSubSidebar || state.activeTool == ToolKind::Frame) {
    if (state.activeTool != ToolKind::Frame) {
    // Flush tab in the corner where the tool rail meets the top chrome:
    // square and edge-to-edge (no floating chip on the canvas), same panel
    // background as the rail/sidebar it reopens.
    ImGui::SetNextWindowPos(ImVec2(toolRailW, topChromeH), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(28.0f, 28.0f), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(3.0f, 3.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGuiWindowFlags expFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                                ImGuiWindowFlags_NoScrollbar;
    if (ImGui::Begin("##CSPExpandBtn", nullptr, expFlags)) {
        if (ui::studioIconButton("OpenCSP", ui::StudioIcon::CollapseRight, ImVec2(22.0f, 22.0f),
                                 false, "Expand Tool Sidebar", false, 15.0f)) {
            state.showLeftSubSidebar = true;
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
    }
} else {
    state.leftSubSidebarWidth = std::clamp(state.leftSubSidebarWidth, 196.0f, 340.0f);
    const float sbX = toolRailW;
    const float sbW = state.leftSubSidebarWidth;
    ImGui::SetNextWindowPos(ImVec2(sbX, topChromeH), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(sbW, leftH), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 6.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f, 4.0f));
    ImGuiWindowFlags sbFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                               ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                               ImGuiWindowFlags_NoScrollbar;
    if (ImGui::Begin("##CSPSubSidebar", nullptr, sbFlags)) {
        ImDrawList* sbdl = ImGui::GetWindowDrawList();

        // Right-edge resize handle
        ImGui::SetCursorScreenPos(ImVec2(sbX + sbW - 5.0f, topChromeH));
        ImGui::InvisibleButton("##CSPResizeEdge", ImVec2(5.0f, leftH));
        const bool sbResHov = ImGui::IsItemHovered();
        const bool sbResAct = ImGui::IsItemActive();
        if (sbResHov || sbResAct) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        if (sbResAct && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
            state.leftSubSidebarWidth = std::clamp(io.MousePos.x - sbX, 196.0f, 340.0f);
        }
        sbdl->AddLine(ImVec2(sbX + sbW - 1.0f, topChromeH), ImVec2(sbX + sbW - 1.0f, topChromeH + leftH),
                      (sbResHov || sbResAct) ? IM_COL32(120, 175, 255, 220) : IM_COL32(54, 52, 63, 210),
                      (sbResHov || sbResAct) ? 2.0f : 1.0f);

        // Top collapse bar
        ImGui::SetCursorPos(ImVec2(8.0f, 4.0f));
        ImGui::TextUnformatted(state.customBrushMode ? "Custom Brushes" : "Sub Tool");
        ImGui::SetCursorPos(ImVec2(sbW - 31.0f, 2.0f));
        if (ui::studioIconButton("HideCSP", ui::StudioIcon::CollapseLeft, ImVec2(22.0f, 22.0f),
                                 false, "Collapse Sidebar", false, 14.0f)) {
            state.showLeftSubSidebar = false;
        }

        ImGui::BeginChild("##CSPScrollBody", ImVec2(sbW - 16.0f, leftH - 30.0f), false);
        const float innerW = ImGui::GetContentRegionAvail().x;
        const auto& presets = features::studioBrushPresets();

        // --- 1. SUB TOOL PRESET LIST (filtered to active tool group only) ---
        if (!state.customBrushMode) {
            static StrokePreviewCache sPresetCaches[16];
            const bool activePresetPencil =
                (state.activePresetIdx >= 0 &&
                 state.activePresetIdx < static_cast<int>(presets.size()) &&
                 presets[state.activePresetIdx].pencil);
            const bool showPencils = (state.activeTool == ToolKind::Brush &&
                                      (isGraphiteTip(state.brush.tip) || activePresetPencil));
            const bool activePresetInk =
                (state.activePresetIdx >= 0 &&
                 state.activePresetIdx < static_cast<int>(presets.size()) &&
                 presets[state.activePresetIdx].ink);
            const bool showPens    = (state.activeTool == ToolKind::Brush &&
                                      (activePresetInk ||
                                       state.brush.tip == BrushTipKind::HardRound || state.brush.tip == BrushTipKind::FlatCalligraphy));
            const bool showBrushes = (state.activeTool == ToolKind::Brush && !showPencils && !showPens);
            const bool showErasers = (state.activeTool == ToolKind::Eraser);

            int shownCount = 0;
            for (size_t i = 0; i < presets.size(); ++i) {
                const auto& pr = presets[i];
                const bool prPencil = !pr.eraser && (pr.pencil || isGraphiteTip(pr.tip));
                const bool prPen    = !pr.eraser && (pr.ink || pr.tip == BrushTipKind::HardRound || pr.tip == BrushTipKind::FlatCalligraphy);
                const bool prBrush  = !pr.eraser && !prPencil && !prPen;
                const bool prEraser = pr.eraser;

                const bool match = (showPencils && prPencil) ||
                                   (showPens    && prPen)    ||
                                   (showBrushes && prBrush)  ||
                                   (showErasers && prEraser);
                if (!match) continue;
                shownCount++;

                bool selected = (state.activePresetIdx == static_cast<int>(i));
                ImVec2 rMin = ImGui::GetCursorScreenPos();
                const float rowH = 30.0f;
                ImDrawList* dl = ImGui::GetWindowDrawList();
                ImU32 bg = selected ? IM_COL32(55, 142, 240, 165) : IM_COL32(58, 58, 58, 255);
                dl->AddRectFilled(rMin, ImVec2(rMin.x + innerW, rMin.y + rowH), bg, 4.0f);

                // Preview the brush the row actually applies (the user's edited
                // copy when initialized) with every painted field, not a subset:
                // texture, pressure ranges, blend mode and curve all change the stroke.
                BrushSettings pbs;
                features::applyPresetToBrush(pr, pbs);
                if (state.customPresetsInitialized) pbs = state.customPresetBrushes[i];
                drawTexturedSCurve(dl, ImVec2(rMin.x + 6.0f, rMin.y + 4.0f), 84, 22,
                                   pbs, IM_COL32(236, 240, 248, 240), sPresetCaches[i % 16]);

                const float ty = rMin.y + (rowH - ImGui::GetTextLineHeight()) * 0.5f;
                dl->AddText(ImVec2(rMin.x + 96.0f, ty), IM_COL32(238, 240, 246, 250), pr.name);

                ImGui::SetCursorScreenPos(rMin);
                std::string btnId = std::string("##PresetRow_") + std::to_string(i);
                if (ImGui::InvisibleButton(btnId.c_str(), ImVec2(innerW, rowH))) {
                    const float cr = state.brush.colorR;
                    const float cg = state.brush.colorG;
                    const float cb = state.brush.colorB;
                    state.brush = state.customPresetBrushes[i];
                    state.brush.eraser = pr.eraser;
                    state.brush.colorR = cr;
                    state.brush.colorG = cg;
                    state.brush.colorB = cb;
                    state.activeTool = state.brush.eraser ? ToolKind::Eraser : ToolKind::Brush;
                    state.activePresetIdx = static_cast<int>(i);
                    state.activeImportedBrushIdx = -1;
                    state.customBrushMode = false;
                    if (prEraser) state.lastEraserPresetIdx = static_cast<int>(i);
                    else if (prPencil) state.lastPencilPresetIdx = static_cast<int>(i);
                    else if (prPen) state.lastPenPresetIdx = static_cast<int>(i);
                    else state.lastBrushPresetIdx = static_cast<int>(i);
                }
                if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                    state.showBrushEditor = true;
                    state.brushEditorPresetIdx = static_cast<int>(i);
                    state.brushEditorImportedIdx = -1;
                }
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("Left-click to select Â· Right-click to edit brush");
                }
            }
            if (shownCount == 0) {
                ImGui::TextDisabled("Active tool has no sub-presets");
            }
        }

        // --- IMPORTED BRUSHES: shown only in Custom Brushes, nowhere else ---
        if (state.customBrushMode) {
        ImGui::Spacing();
        ImGui::Separator();
        // Imported Photoshop (.abr) / Clip Studio (.sut) / Procreate (.brush) tips.
        // Importing lives in File > Import Brushes... (not duplicated here).
        {
            ImGui::Spacing();
            ImGui::TextDisabled("ONLY YOUR CUSTOM BRUSHES");
            if (state.importedBrushes.empty()) {
                ImGui::TextDisabled("No custom brushes yet - import one below.");
            } else {
                static StrokePreviewCache sImportedCaches[32];
                int moveFrom = -1, moveTo = -1, deleteIdx = -1;
                for (size_t i = 0; i < state.importedBrushes.size(); ++i) {
                    auto& imp = state.importedBrushes[i];
                    const int idx = static_cast<int>(i);
                    const bool selected = (state.activeImportedBrushIdx == idx);
                    ImVec2 rMin = ImGui::GetCursorScreenPos();
                    const float rowH = 30.0f;
                    ImDrawList* dl = ImGui::GetWindowDrawList();
                    ImU32 rowBg = selected ? IM_COL32(55, 142, 240, 165) : IM_COL32(58, 58, 58, 255);
                    dl->AddRectFilled(rMin, ImVec2(rMin.x + innerW, rMin.y + rowH), rowBg, 4.0f);

                    // Use the same textured S-curve preview as the built-in brushes.
                    drawTexturedSCurve(dl, ImVec2(rMin.x + 6.0f, rMin.y + 4.0f), 84, 22,
                                       imp.settings, IM_COL32(236, 240, 248, 240),
                                       sImportedCaches[i % 32]);

                    if (state.renamingImportedBrushIdx == idx) {
                        ImGui::SetCursorScreenPos(ImVec2(rMin.x + 96.0f,
                            rMin.y + (rowH - ImGui::GetFrameHeight()) * 0.5f));
                        ImGui::SetNextItemWidth(innerW - 100.0f);
                        if (state.focusImportedBrushRename) {
                            ImGui::SetKeyboardFocusHere();
                            state.focusImportedBrushRename = false;
                        }
                        const bool commit = ImGui::InputText("##RenameImportedBrush",
                            state.renameImportedBrushBuf, sizeof(state.renameImportedBrushBuf),
                            ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
                        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                            state.renamingImportedBrushIdx = -1;
                        } else if (commit || (!ImGui::IsItemActive() && ImGui::IsMouseClicked(ImGuiMouseButton_Left))) {
                            std::string trimmed = state.renameImportedBrushBuf;
                            while (!trimmed.empty() && (trimmed.back() == ' ' || trimmed.back() == '\t')) trimmed.pop_back();
                            const size_t firstNonWs = trimmed.find_first_not_of(" \t");
                            if (firstNonWs == std::string::npos) {
                                trimmed = "Brush " + std::to_string(idx + 1);
                            } else if (firstNonWs > 0) {
                                trimmed = trimmed.substr(firstNonWs);
                            }
                            if (imp.name != trimmed) {
                                imp.name = std::move(trimmed);
                                state.brushLibraryDirty = true;
                            }
                            state.renamingImportedBrushIdx = -1;
                        }
                    } else {
                        const float ty = rMin.y + (rowH - ImGui::GetTextLineHeight()) * 0.5f;
                        dl->AddText(ImVec2(rMin.x + 96.0f, ty), IM_COL32(238, 240, 246, 250),
                                    imp.name.c_str());

                        ImGui::SetCursorScreenPos(rMin);
                        const std::string rowId = "##ImportedBrushRow" + std::to_string(i);
                        ImGui::PushStyleColor(ImGuiCol_Header, IM_COL32(0, 0, 0, 0));
                        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, IM_COL32(0, 0, 0, 0));
                        ImGui::PushStyleColor(ImGuiCol_HeaderActive, IM_COL32(0, 0, 0, 0));
                        const bool rowClicked = ImGui::Selectable(
                            rowId.c_str(), selected, ImGuiSelectableFlags_AllowOverlap,
                            ImVec2(innerW, rowH));
                        ImGui::PopStyleColor(3);
                        if (rowClicked) {
                            const float cr = state.brush.colorR;
                            const float cg = state.brush.colorG;
                            const float cb = state.brush.colorB;
                            state.brush = imp.settings;
                            state.brush.colorR = cr;
                            state.brush.colorG = cg;
                            state.brush.colorB = cb;
                            state.brush.eraser = false;
                            state.activeTool = ToolKind::Brush;
                            state.activePresetIdx = -1;
                            state.activeImportedBrushIdx = idx;
                            state.showToast("Selected " + imp.name);
                        }
                        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                            state.renamingImportedBrushIdx = idx;
                            std::snprintf(state.renameImportedBrushBuf,
                                          sizeof(state.renameImportedBrushBuf), "%s", imp.name.c_str());
                            state.focusImportedBrushRename = true;
                        }
                        if (ImGui::BeginPopupContextItem(("##ImportedBrushCtx" + std::to_string(i)).c_str())) {
                            if (ImGui::MenuItem("Edit brushâ€¦")) {
                                state.showBrushEditor = true;
                                state.brushEditorPresetIdx = -1;
                                state.brushEditorImportedIdx = idx;
                            }
                            if (ImGui::MenuItem("Rename")) {
                                state.renamingImportedBrushIdx = idx;
                                std::snprintf(state.renameImportedBrushBuf,
                                              sizeof(state.renameImportedBrushBuf), "%s", imp.name.c_str());
                                state.focusImportedBrushRename = true;
                            }
                            ImGui::Separator();
                            if (ImGui::MenuItem("Move Up", nullptr, false, idx > 0)) {
                                moveFrom = idx;
                                moveTo = idx - 1;
                            }
                            if (ImGui::MenuItem("Move Down", nullptr, false,
                                    idx + 1 < static_cast<int>(state.importedBrushes.size()))) {
                                moveFrom = idx;
                                moveTo = idx + 1;
                            }
                            ImGui::Separator();
                            if (ImGui::MenuItem("Delete")) deleteIdx = idx;
                            ImGui::EndPopup();
                        }
                    }
                }

                if (moveFrom >= 0 && moveTo >= 0) {
                    std::swap(state.importedBrushes[static_cast<size_t>(moveFrom)],
                              state.importedBrushes[static_cast<size_t>(moveTo)]);
                    if (state.activeImportedBrushIdx == moveFrom) {
                        state.activeImportedBrushIdx = moveTo;
                    } else if (state.activeImportedBrushIdx == moveTo) {
                        state.activeImportedBrushIdx = moveFrom;
                    }
                    state.brushLibraryDirty = true;
                }

                if (deleteIdx >= 0 && deleteIdx < static_cast<int>(state.importedBrushes.size())) {
                    auto& victim = state.importedBrushes[static_cast<size_t>(deleteIdx)];
                    if (!victim.iconFile.empty()) {
                        state.pendingBrushFileRemove.push_back(victim.iconFile);
                    }
                    for (const auto& tipFile : victim.tipFiles) {
                        if (!tipFile.empty()) state.pendingBrushFileRemove.push_back(tipFile);
                    }
                    if (!victim.textureFile.empty()) {
                        state.pendingBrushFileRemove.push_back(victim.textureFile);
                    }
                    state.importedBrushes.erase(state.importedBrushes.begin() + deleteIdx);
                    if (state.activeImportedBrushIdx == deleteIdx) {
                        state.activeImportedBrushIdx = -1;
                    } else if (state.activeImportedBrushIdx > deleteIdx) {
                        --state.activeImportedBrushIdx;
                    }
                    if (state.renamingImportedBrushIdx == deleteIdx) {
                        state.renamingImportedBrushIdx = -1;
                    }
                    state.brushLibraryDirty = true;
                }
            }
        }
        } // end imported brushes (Custom Brushes only)

        drawStudioToolProperty(state);

        ImGui::EndChild();
    }
    ImGui::End();
    ImGui::PopStyleVar(4);
}
}

} // namespace canvas
