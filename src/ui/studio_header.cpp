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

void drawStudioHeader(StudioState& state, Document& doc, StudioActions& actions) {
    ImGuiIO& io = ImGui::GetIO();

// Slim custom dark frameless titlebar (28px)
const float headerH = 28.0f;
ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
ImGui::SetNextWindowSize(ImVec2(io.DisplaySize.x, headerH), ImGuiCond_Always);
ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 2.0f));
ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(100.0f, headerH));
ImGuiWindowFlags hdrFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                            ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
if (ImGui::Begin("##AtelierHeader", nullptr, hdrFlags)) {
    ImDrawList* hdl = ImGui::GetWindowDrawList();
    hdl->AddLine(ImVec2(0.0f, headerH - 1.0f), ImVec2(io.DisplaySize.x, headerH - 1.0f),
                 IM_COL32(54, 52, 63, 210), 1.0f);

    ImVec2 logoPos(15.0f, headerH * 0.5f);
    ui::drawAtelierLogo(hdl, logoPos, 17.0f, 1.0f);

    const float textH = ImGui::GetTextLineHeight();
    ImGui::SetCursorPos(ImVec2(30.0f, (headerH - textH) * 0.5f));
    ImGui::TextUnformatted("Atelier");

    std::string docName = (state.projectPath[0] != '\0')
        ? std::filesystem::path(state.projectPath).stem().string()
        : "Untitled";
    if (docName.empty()) docName = "Untitled";

    char centerBuf[320];
    std::snprintf(centerBuf, sizeof(centerBuf), "%s%s (%.0f%%)",
                  docName.c_str(), doc.isUnsaved() ? "*" : "", state.camera.zoom * 100.0f);

    const float centerTextW = ImGui::CalcTextSize(centerBuf).x;
    const float btnW = 36.0f;
    const float btnH = headerH;
    const float controlsW = btnW * 3.0f;
    const float rightStartX = std::max(120.0f, io.DisplaySize.x - controlsW);

    // Exit Frame (and the red Delete Frame beside it) live in the
    // titlebar (never on the canvas) while a frame is selected; reserve
    // their widths left of the window controls.
    const int hdrAbIdx = doc.activeArtboardIndex();
    const bool hdrHasFrame = (hdrAbIdx >= 0 &&
                              hdrAbIdx < static_cast<int>(doc.artboards().size()));
    const float exitBtnW = hdrHasFrame ? (ImGui::CalcTextSize("Exit Frame").x + 20.0f) : 0.0f;
    const float deleteBtnW = hdrHasFrame ? (ImGui::CalcTextSize("Delete Frame").x + 20.0f) : 0.0f;
    const float reserveRight = hdrHasFrame ? (deleteBtnW + exitBtnW + 12.0f) : 0.0f;

    const float centerX = std::clamp((io.DisplaySize.x - centerTextW) * 0.5f,
                                     92.0f, std::max(92.0f, rightStartX - reserveRight - centerTextW - 12.0f));

    ImGui::SetCursorPos(ImVec2(centerX, (headerH - textH) * 0.5f));
    ImGui::TextUnformatted(centerBuf);

    if (hdrHasFrame) {
        const auto& hdrAb = doc.artboards()[static_cast<size_t>(hdrAbIdx)];
        const float exitBtnH = 20.0f;
        const float exitBtnX = rightStartX - exitBtnW - 6.0f;
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
        // Delete Frame: red, immediately left of Exit Frame. Direct doc
        // call mirrors the old Layers-panel button (undoable via
        // deleteFrameRecorded); the reset/toast mirrors the Del key path.
        ImGui::SetCursorPos(ImVec2(exitBtnX - deleteBtnW - 6.0f, (headerH - exitBtnH) * 0.5f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.55f, 0.14f, 0.14f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.78f, 0.22f, 0.20f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.44f, 0.11f, 0.11f, 1.0f));
        if (ImGui::Button("Delete Frame", ImVec2(deleteBtnW, exitBtnH))) {
            if (doc.deleteFrameRecorded(static_cast<size_t>(hdrAbIdx))) {
                doc.markModified();
                state.selectedImageLayerId = 0;
                state.lastLayerBeforeSelection = 0;
                state.renamingFrameIdx = -1;
                state.showToast("Deleted frame and contents");
            }
        }
        ImGui::PopStyleColor(3);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Delete %s (%dx%d) and its contents (undoable)",
                              hdrAb.name.c_str(), hdrAb.width, hdrAb.height);
        }
        ImGui::SetCursorPos(ImVec2(exitBtnX, (headerH - exitBtnH) * 0.5f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.17f, 0.20f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.216f, 0.557f, 0.941f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.16f, 0.48f, 0.88f, 1.0f));
        if (ImGui::Button("Exit Frame", ImVec2(exitBtnW, exitBtnH))) {
            actions.wantExitFrame = true;
        }
        ImGui::PopStyleColor(3);
        ImGui::PopStyleVar();
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s (%dx%d) — press to exit (Esc works too)",
                              hdrAb.name.c_str(), hdrAb.width, hdrAb.height);
        }
    }

    state.headerDragMinX = 28.0f;
    state.headerDragMaxX = rightStartX - reserveRight;

    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
    ImGui::SetCursorPos(ImVec2(rightStartX, 0.0f));
    if (ui::studioIconButton("WinMin", ui::StudioIcon::Minimize, ImVec2(btnW, btnH), false, "Minimize", false, 13.0f)) {
        actions.wantMinimize = true;
    }
    ImGui::SameLine(0, 0);
    if (ui::studioIconButton("WinMax", state.isMaximized ? ui::StudioIcon::Restore : ui::StudioIcon::Maximize,
                             ImVec2(btnW, btnH), false, state.isMaximized ? "Restore" : "Maximize", false, 13.0f)) {
        actions.wantToggleMaximize = true;
    }
    ImGui::SameLine(0, 0);
    if (ui::studioIconButton("WinClose", ui::StudioIcon::Close, ImVec2(btnW, btnH), false, "Close", true, 13.0f)) {
        actions.wantClose = true;
    }
    ImGui::PopStyleVar();
}
ImGui::End();
ImGui::PopStyleVar(4);

}

void drawStudioMenuBar(StudioState& state, Document& doc, StudioActions& actions) {
    ImGuiIO& io = ImGui::GetIO();
    const float headerH = kStudioHeaderH;

// Spacious menu bar directly below the 28px titlebar (File only)
const float menuH = 30.0f;
ImGui::SetNextWindowPos(ImVec2(0.0f, headerH), ImGuiCond_Always);
ImGui::SetNextWindowSize(ImVec2(io.DisplaySize.x, menuH), ImGuiCond_Always);
ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 4.0f));
ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, 6.0f));
ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(100.0f, menuH));
ImGuiWindowFlags menuWinFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                                ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                                ImGuiWindowFlags_MenuBar;
if (ImGui::Begin("##AtelierMenuBar", nullptr, menuWinFlags)) {
    ImDrawList* mdl = ImGui::GetWindowDrawList();
    mdl->AddLine(ImVec2(0.0f, headerH + menuH - 1.0f), ImVec2(io.DisplaySize.x, headerH + menuH - 1.0f),
                 IM_COL32(54, 52, 63, 180), 1.0f);
    if (ImGui::BeginMenuBar()) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 8.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(12.0f, 7.0f));
        if (ImGui::BeginMenu("File")) {
            if (ImGui::MenuItem("New...", "Ctrl+N")) {
                actions.wantNewDoc = true;
            }
            if (ImGui::MenuItem("Open...", "Ctrl+O")) {
                actions.wantOpenDialog = true;
            }
            if (ImGui::BeginMenu("Recent (F)")) {
                if (state.recentFiles.empty()) {
                    ImGui::MenuItem("(No recent files)", nullptr, false, false);
                } else {
                    for (size_t ri = 0; ri < state.recentFiles.size(); ++ri) {
                        const auto& path = state.recentFiles[ri];
                        std::string label = std::filesystem::path(path).filename().string();
                        if (label.empty()) label = path;
                        std::string itemLabel = label + "##recent_" + std::to_string(ri);
                        if (ImGui::MenuItem(itemLabel.c_str())) {
                            actions.wantOpenRecentPath = path;
                        }
                        if (ImGui::IsItemHovered()) {
                            ImGui::SetTooltip("%s", path.c_str());
                        }
                    }
                }
                ImGui::EndMenu();
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Close", "Ctrl+W")) {
                actions.wantCloseDoc = true;
            }
            if (ImGui::MenuItem("Save", "Ctrl+S")) {
                actions.wantSaveProject = true;
            }
            if (ImGui::MenuItem("Save as...", "Shift+Alt+S")) {
                actions.wantSaveAsDialog = true;
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Import Brushes...")) {
                actions.wantImportBrushes = true;
            }
            if (ImGui::MenuItem("Calibrate Sensitivity...")) {
                state.showPenCalibration = true;
            }
            if (ImGui::MenuItem("Export...", "Ctrl+Shift+E")) {
                state.showExportModal = true;
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Edit")) {
            if (ImGui::MenuItem("Undo", "Ctrl+Z", false, doc.canUndo())) {
                actions.wantUndo = true;
            }
            if (ImGui::MenuItem("Redo", "Ctrl+Y", false, doc.canRedo())) {
                actions.wantRedo = true;
            }
            ImGui::EndMenu();
        }
        ImGui::PopStyleVar(2);
        ImGui::EndMenuBar();
    }
}
ImGui::End();
ImGui::PopStyleVar(5);

}

} // namespace canvas
