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

void drawStudioLayersPanel(StudioState& state, Document& doc, StudioActions& actions) {
    ImGuiIO& io = ImGui::GetIO();
    const float topChromeH = kStudioTopChromeH;

if (!state.showRightDock) {
    const float tabSz = 32.0f;
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - tabSz - 8.0f, topChromeH + 8.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(tabSz, tabSz), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(1.0f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(tabSz, tabSz));
    ImGuiWindowFlags tabFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                                ImGuiWindowFlags_NoScrollbar;
    if (ImGui::Begin("##LayersExpandTab", nullptr, tabFlags)) {
        if (ui::studioIconButton("ExpandLayersBtn", ui::StudioIcon::Layers,
                                 ImVec2(tabSz - 2.0f, tabSz - 2.0f), false, "Show Layers", false, 15.0f)) {
            state.showRightDock = true;
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
} else {
    state.layersPanelWidth = std::clamp(state.layersPanelWidth, 180.0f,
                                        std::max(220.0f, io.DisplaySize.x * 0.45f));
    const float panelX = io.DisplaySize.x - state.layersPanelWidth;
    const float panelH = std::max(120.0f, io.DisplaySize.y - topChromeH);

    ImGui::SetNextWindowPos(ImVec2(panelX, topChromeH), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(state.layersPanelWidth, panelH), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
    ImGuiWindowFlags panelFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                  ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin("##AtelierLayersPanel", nullptr, panelFlags)) {
        ImDrawList* pdl = ImGui::GetWindowDrawList();

        // Left-edge resize handle
        ImGui::SetCursorScreenPos(ImVec2(panelX, topChromeH));
        ImGui::InvisibleButton("##LayersResizeEdge", ImVec2(6.0f, panelH));
        const bool resizeHovered = ImGui::IsItemHovered();
        const bool resizeActive = ImGui::IsItemActive();
        if (resizeHovered || resizeActive) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        }
        if (resizeActive && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
            state.layersPanelWidth = std::clamp(
                io.DisplaySize.x - io.MousePos.x,
                180.0f, std::max(220.0f, io.DisplaySize.x * 0.45f));
        }
        pdl->AddLine(ImVec2(panelX, topChromeH), ImVec2(panelX, topChromeH + panelH),
                     (resizeHovered || resizeActive) ? IM_COL32(120, 175, 255, 220) : IM_COL32(54, 52, 63, 210),
                     (resizeHovered || resizeActive) ? 2.0f : 1.0f);

        const int activeAbIdx = doc.activeArtboardIndex();
        const bool hasActiveFrame = (activeAbIdx >= 0 && activeAbIdx < static_cast<int>(doc.artboards().size()));
        const uint64_t activeFrameId = hasActiveFrame ? doc.artboards()[static_cast<size_t>(activeAbIdx)].id : 0;
        int targetAbIdx = hasActiveFrame ? activeAbIdx : -1;
        if (targetAbIdx < 0 && state.selectedFrameId != 0) {
            for (size_t i = 0; i < doc.artboards().size(); ++i) {
                if (doc.artboards()[i].id == state.selectedFrameId) {
                    targetAbIdx = static_cast<int>(i);
                    break;
                }
            }
        }
        const bool hasTargetFrame = (targetAbIdx >= 0 && targetAbIdx < static_cast<int>(doc.artboards().size()));
        // With the Frame tool active the panel is a frame-size picker only:
        // no layer inspector, layer list, or layer actions (switch back to a
        // drawing/select tool to see Layers again).
        const bool frameToolActive = (state.activeTool == ToolKind::Frame);

        // Panel header: Frame picker title / Layers (or Frame name) + Add / Bin / Collapse
        if (frameToolActive) {
            ImGui::SetCursorPos(ImVec2(12.0f, 10.0f));
            ImGui::TextUnformatted("Frame");
        } else if (hasActiveFrame) {
            if (ui::studioIconButton("BackToAllLayers", ui::StudioIcon::ArrowLeft, ImVec2(22.0f, 22.0f),
                                     false, "Show All Canvas Layers", false, 13.0f)) {
                actions.wantExitFrame = true;
                state.renamingFrameIdx = -1;
            }
            ImGui::SameLine(0, 4);
            auto& ab = doc.artboards()[static_cast<size_t>(activeAbIdx)];
            if (state.renamingFrameIdx == activeAbIdx) {
                ImGui::SetNextItemWidth(std::max(60.0f, state.layersPanelWidth - 130.0f));
                if (state.focusFrameRename) {
                    ImGui::SetKeyboardFocusHere();
                    state.focusFrameRename = false;
                }
                if (ImGui::InputText("##RenameFrameInput", state.renameFrameBuf, sizeof(state.renameFrameBuf),
                                     ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll)) {
                    if (state.renameFrameBuf[0] != '\0') {
                        ab.name = state.renameFrameBuf;
                        doc.markModified();
                    }
                    state.renamingFrameIdx = -1;
                }
                if (!ImGui::IsItemActive() && (ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsMouseClicked(ImGuiMouseButton_Left))) {
                    state.renamingFrameIdx = -1;
                }
            } else {
                ImGui::Text("%s", ab.name.c_str());
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("Double-click to rename Frame (%dx%d)", ab.width, ab.height);
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                        state.renamingFrameIdx = activeAbIdx;
                        std::snprintf(state.renameFrameBuf, sizeof(state.renameFrameBuf), "%s", ab.name.c_str());
                        state.focusFrameRename = true;
                    }
                }
            }
        } else {
            ImGui::SetCursorPos(ImVec2(12.0f, 10.0f));
            ImGui::TextUnformatted("Layers");
        }

        const float hdrBtnSz = 22.0f;
        const float hdrRightX = state.layersPanelWidth - (hdrBtnSz * 3.0f + 14.0f);
        ImGui::SetCursorPos(ImVec2(std::max(80.0f, hdrRightX), 6.0f));

        // + Add / Delete Layer (scoped to active frame if one is selected);
        // hidden while the Frame picker is showing.
        if (!frameToolActive) {
            if (ui::studioIconButton("AddLayer", ui::StudioIcon::Plus, ImVec2(hdrBtnSz, hdrBtnSz), false, "Add Layer", false, 14.0f)) {
                char newName[64];
                std::snprintf(newName, sizeof(newName), "Layer %zu", doc.layers().size() + 1);
                Layer& created = doc.addLayer(newName);
                created.frameId = activeFrameId;
                doc.recordLayerAdded(doc.layers().size() - 1);
                state.canvasBgSelected = false;
                state.selectedImageLayerId = 0;
                state.lastLayerBeforeSelection = 0;
                doc.markModified();
                state.renamingLayerIdx = -1;
            }

            ImGui::SameLine(0, 2);
            const bool canDel = doc.hasActiveLayer();
            if (!canDel) ImGui::BeginDisabled();
            if (ui::studioIconButton("DelLayer", ui::StudioIcon::Trash, ImVec2(hdrBtnSz, hdrBtnSz), false,
                                     canDel ? "Delete Active Layer"
                                            : (doc.layers().empty() ? "No layer to delete" : "No layer selected"),
                                     true, 14.0f)) {
                if (doc.deleteLayerRecorded(doc.activeLayerIndex())) {
                    doc.markModified();
                    state.canvasBgSelected = false;
                    state.selectedImageLayerId = 0;
                    state.lastLayerBeforeSelection = 0;
                    state.renamingLayerIdx = -1;
                }
            }
            if (!canDel) ImGui::EndDisabled();
        }

        if (frameToolActive) {
            ImGui::SetCursorPos(ImVec2(std::max(80.0f, hdrRightX) + (hdrBtnSz + 2.0f) * 2.0f, 6.0f));
        } else {
            ImGui::SameLine(0, 2);
        }
        if (ui::studioIconButton("CollapseLayers", ui::StudioIcon::CollapseRight, ImVec2(hdrBtnSz, hdrBtnSz),
                                 false, frameToolActive ? "Collapse Frame Panel" : "Collapse Layers Panel", false, 14.0f)) {
            state.showRightDock = false;
            state.renamingLayerIdx = -1;
        }

        ImGui::SetCursorPosY(34.0f);
        ImGui::Separator();

        // Photoshop-style active-layer inspector: blend mode, opacity, fill,
        // clipping mask, layer styles (fx), transparent-pixel lock, solo.
        {
            Layer* act = doc.activeLayerPtr();
            const size_t actIdx = doc.hasActiveLayer() ? doc.activeLayerIndex() : 0;
            if (act && !state.canvasBgSelected && !frameToolActive) {
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, 3.0f));
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 4.0f));
                const float availInspector = ImGui::GetContentRegionAvail().x;
                ImGui::SetNextItemWidth(availInspector * 0.46f);
                if (ImGui::BeginCombo("##BlendModeCombo", blendMenuLabel(act->blendMode))) {
                    int gc = 0;
                    const BlendMenuGroup* groups = blendMenuGroups(gc);
                    for (int g = 0; g < gc; ++g) {
                        if (groups[g].name[0] != '\0') ImGui::SeparatorText(groups[g].name);
                        for (int i = 0; i < groups[g].count; ++i) {
                            const BlendMenuItem& item = groups[g].items[i];
                            const bool sel = (act->blendMode == item.mode);
                            if (ImGui::Selectable(item.label, sel)) {
                                act->blendMode = item.mode;
                                doc.markAllCompositeDirty();
                                doc.markModified();
                            }
                            if (sel) ImGui::SetItemDefaultFocus();
                        }
                    }
                    ImGui::EndCombo();
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Blend Mode");
                ImGui::SameLine();
                float opPct = act->opacity * 100.0f;
                ImGui::SetNextItemWidth(availInspector * 0.50f);
                if (ImGui::SliderFloat("##LayerOpacity", &opPct, 0.0f, 100.0f, "Op %.0f%%")) {
                    act->opacity = std::clamp(opPct * 0.01f, 0.0f, 1.0f);
                    doc.markAllCompositeDirty();
                    doc.markModified();
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Layer Opacity");
                float fillPct = act->fillOpacity * 100.0f;
                ImGui::SetNextItemWidth(availInspector * 0.46f);
                if (ImGui::SliderFloat("##LayerFill", &fillPct, 0.0f, 100.0f, "Fill %.0f%%")) {
                    act->fillOpacity = std::clamp(fillPct * 0.01f, 0.0f, 1.0f);
                    doc.markAllCompositeDirty();
                    doc.markModified();
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Fill Opacity (content only; styles keep full opacity)");
                ImGui::SameLine();
                const bool canClip = actIdx > 0;
                ImGui::BeginDisabled(!canClip);
                if (ImGui::Button(act->clipped ? "Clip: On" : "Clip", ImVec2(availInspector * 0.50f, 0.0f))) {
                    act->clipped = !act->clipped;
                    doc.markAllCompositeDirty();
                    doc.markModified();
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip(canClip ? "Clipping Mask: clip this layer to the layer below"
                                                                     : "Bottom layer has nothing to clip to");
                ImGui::EndDisabled();

                const float btnW = (availInspector - 12.0f) / 3.0f;
                const bool fxOn = act->effects.anyEnabled();
                if (fxOn) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.216f, 0.557f, 0.941f, 1.0f));
                if (ImGui::Button("fx Style...", ImVec2(btnW, 0.0f))) {
                    state.layerStyleLayerId = act->id;
                    state.showLayerStyle = true;
                }
                if (fxOn) ImGui::PopStyleColor();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Layer Style (drop shadow, glow, stroke, overlays, bevel)");
                ImGui::SameLine();
                if (act->alphaLock) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.216f, 0.557f, 0.941f, 1.0f));
                if (ImGui::Button("Lock Alpha", ImVec2(btnW, 0.0f))) {
                    act->alphaLock = !act->alphaLock;
                    doc.markModified();
                }
                if (act->alphaLock) ImGui::PopStyleColor();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Lock Transparent Pixels");
                ImGui::SameLine();
                const bool soloOn = (doc.soloLayerId == act->id);
                if (soloOn) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.216f, 0.557f, 0.941f, 1.0f));
                if (ImGui::Button("Solo", ImVec2(btnW, 0.0f))) {
                    doc.soloLayerId = soloOn ? 0 : act->id;
                    doc.markAllCompositeDirty();
                }
                if (soloOn) ImGui::PopStyleColor();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Solo this layer (Alt-click the eye does the same)");
                ImGui::PopStyleVar(2);
            }
        }

        // Drawing frame-size picker (Figma-style collapsible list) shown
        // instead of Layers while the Frame tool is active: paper and
        // photo print sizes at the chosen DPI, common canvas ratios, and
        // the user's own saved custom sizes. Clicking a row creates the
        // frame at the center of the view.
        drawFramePicker(state, actions, pdl, frameToolActive);


        // Transform Inspector when Select tool has a Frame or Image Layer active
        const bool hasSelImage = (!hasTargetFrame && state.selectedImageLayerId != 0 &&
            [&]() {
                for (const auto& l : doc.layers()) {
                    if (l && l->id == state.selectedImageLayerId && l->imageData.isImageLayer) return true;
                }
                return false;
            }());
        if (state.activeTool == ToolKind::Select && (hasTargetFrame || hasSelImage)) {
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, 3.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 4.0f));
            ImGui::TextDisabled(hasTargetFrame ? "FRAME TRANSFORM" : "IMAGE TRANSFORM");
            const float halfW = std::max(46.0f, (ImGui::GetContentRegionAvail().x - 8.0f) * 0.5f);
            if (hasTargetFrame) {
                auto& ab = doc.artboards()[static_cast<size_t>(targetAbIdx)];
                const Artboard beforeAb = ab;
                int fx = ab.x, fy = ab.y, fw = ab.width, fh = ab.height;
                bool ch = false;
                ImGui::SetNextItemWidth(halfW);
                ch |= ImGui::InputInt("X##SelX", &fx, 0, 0);
                ImGui::SameLine();
                ImGui::SetNextItemWidth(halfW);
                ch |= ImGui::InputInt("Y##SelY", &fy, 0, 0);
                ImGui::SetNextItemWidth(halfW);
                ch |= ImGui::InputInt("W##SelW", &fw, 0, 0);
                ImGui::SameLine();
                ImGui::SetNextItemWidth(halfW);
                ch |= ImGui::InputInt("H##SelH", &fh, 0, 0);
                if (ch) {
                    const int32_t dx = fx - ab.x;
                    const int32_t dy = fy - ab.y;
                    ab.x = fx;
                    ab.y = fy;
                    ab.width = std::clamp(fw, 16, 16384);
                    ab.height = std::clamp(fh, 16, 16384);
                    if (dx != 0 || dy != 0) {
                        doc.translateFrameContents(ab.id, dx, dy);
                    }
                    doc.recordFrameTransform(ab.id, beforeAb, ab, dx, dy);
                    if (ab.width != beforeAb.width || ab.height != beforeAb.height) {
                        refillFrameBackground(doc, ab);
                    }
                    doc.markModified();
                }
            } else {
                Layer* selLayer = nullptr;
                for (auto& l : doc.layers()) {
                    if (l && l->id == state.selectedImageLayerId) { selLayer = l.get(); break; }
                }
                if (!selLayer) selLayer = doc.activeLayerPtr();
                if (selLayer) {
                auto& layer = *selLayer;
                auto& img = layer.imageData;
                const float beforeX = img.x, beforeY = img.y, beforeW = img.width, beforeH = img.height;
                int ix = static_cast<int>(std::round(img.x));
                int iy = static_cast<int>(std::round(img.y));
                int iw = static_cast<int>(std::round(img.width));
                int ih = static_cast<int>(std::round(img.height));
                bool ch = false;
                ImGui::SetNextItemWidth(halfW);
                ch |= ImGui::InputInt("X##ImgX", &ix, 0, 0);
                ImGui::SameLine();
                ImGui::SetNextItemWidth(halfW);
                ch |= ImGui::InputInt("Y##ImgY", &iy, 0, 0);
                ImGui::SetNextItemWidth(halfW);
                ch |= ImGui::InputInt("W##ImgW", &iw, 0, 0);
                ImGui::SameLine();
                ImGui::SetNextItemWidth(halfW);
                ch |= ImGui::InputInt("H##ImgH", &ih, 0, 0);
                if (ch) {
                    img.x = static_cast<float>(ix);
                    img.y = static_cast<float>(iy);
                    img.width = static_cast<float>(std::clamp(iw, 16, 16384));
                    img.height = static_cast<float>(std::clamp(ih, 16, 16384));
                    canvas::rasterizeImageLayer(layer);
                    doc.recordImageTransform(layer.id, beforeX, beforeY, beforeW, beforeH,
                                             img.x, img.y, img.width, img.height);
                    doc.markAllCompositeDirty();
                    doc.markModified();
                }
                }
            }
            ImGui::PopStyleVar(2);
            ImGui::Separator();
        }

        // Minimalistic layer list (top-most layer at top). Hidden while
        // the Frame picker is showing above.
        drawLayerList(state, doc, actions, pdl, frameToolActive, hasActiveFrame, activeFrameId);


        // Photoshop-style bottom action bar for the active layer.
        if (!frameToolActive) {
            ImGui::Separator();
            Layer* act = doc.activeLayerPtr();
            const bool hasAct = act != nullptr && !state.canvasBgSelected;
            const size_t actIdx = doc.hasActiveLayer() ? doc.activeLayerIndex() : 0;
            const float availBar = ImGui::GetContentRegionAvail().x;
            const float btnW = (availBar - 16.0f) / 5.0f;
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f, 3.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 4.0f));
            if (ImGui::Button("+ Layer##BottomAdd", ImVec2(btnW, 0.0f))) {
                char newName[64];
                std::snprintf(newName, sizeof(newName), "Layer %zu", doc.layers().size() + 1);
                Layer& created = doc.addLayer(newName);
                created.frameId = activeFrameId;
                doc.recordLayerAdded(doc.layers().size() - 1);
                state.canvasBgSelected = false;
                state.selectedImageLayerId = 0;
                state.lastLayerBeforeSelection = 0;
                doc.markModified();
                state.renamingLayerIdx = -1;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Add Layer");
            ImGui::SameLine();
            ImGui::BeginDisabled(!hasAct || actIdx == 0);
            if (hasAct && act->clipped) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.216f, 0.557f, 0.941f, 1.0f));
            if (ImGui::Button("Clip##BottomClip", ImVec2(btnW, 0.0f))) {
                act->clipped = !act->clipped;
                doc.markAllCompositeDirty();
                doc.markModified();
            }
            if (hasAct && act->clipped) ImGui::PopStyleColor();
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Toggle Clipping Mask (clip active layer to the one below)");
            ImGui::SameLine();
            ImGui::BeginDisabled(!hasAct);
            if (hasAct && act->effects.anyEnabled()) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.216f, 0.557f, 0.941f, 1.0f));
            if (ImGui::Button("fx##BottomFx", ImVec2(btnW, 0.0f))) {
                state.layerStyleLayerId = act->id;
                state.showLayerStyle = true;
            }
            if (hasAct && act->effects.anyEnabled()) ImGui::PopStyleColor();
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Layer Style...");
            ImGui::SameLine();
            ImGui::BeginDisabled(!hasAct);
            if (hasAct && act->alphaLock) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.216f, 0.557f, 0.941f, 1.0f));
            if (ImGui::Button("Lock##BottomLock", ImVec2(btnW, 0.0f))) {
                act->alphaLock = !act->alphaLock;
                doc.markModified();
            }
            if (hasAct && act->alphaLock) ImGui::PopStyleColor();
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Lock Transparent Pixels on active layer");
            ImGui::SameLine();
            ImGui::BeginDisabled(!hasAct);
            if (ImGui::Button("Delete##BottomDel", ImVec2(btnW, 0.0f))) {
                if (doc.deleteLayerRecorded(doc.activeLayerIndex())) {
                    doc.markModified();
                    state.canvasBgSelected = false;
                    state.selectedImageLayerId = 0;
                    state.lastLayerBeforeSelection = 0;
                    state.renamingLayerIdx = -1;
                }
            }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Delete Active Layer");
            ImGui::PopStyleVar(2);
        }

        // Frame section at the bottom when a Frame is selected or entered
        if (hasTargetFrame && !frameToolActive) {
            const auto& ab = doc.artboards()[static_cast<size_t>(targetAbIdx)];
            ImGui::Separator();
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, 4.0f));

            // Frame background (paper) layer: swatch opens a color picker
            // that recolors the layer (one undo step per picker session);
            // frames without one get an Add button.
            {
                Layer* bgLayer = findFrameBackgroundLayer(doc, ab.id);
                ImGui::TextUnformatted("Background");
                ImGui::SameLine();
                if (bgLayer) {
                    float cr = 1.0f, cg = 1.0f, cb = 1.0f, ca = 1.0f;
                    bgLayer->grid.getPixel(ab.x + ab.width / 2, ab.y + ab.height / 2)
                        .toLinear(cr, cg, cb, ca);
                    const float sr = ca > 0.0f ? linearToSrgb(cr) : 1.0f;
                    const float sg = ca > 0.0f ? linearToSrgb(cg) : 1.0f;
                    const float sb = ca > 0.0f ? linearToSrgb(cb) : 1.0f;
                    if (ImGui::ColorButton("##FrameBgSwatch", ImVec4(sr, sg, sb, 1.0f),
                                           ImGuiColorEditFlags_None, ImVec2(30.0f, 0.0f))) {
                        state.frameBgPickerSRGB[0] = sr;
                        state.frameBgPickerSRGB[1] = sg;
                        state.frameBgPickerSRGB[2] = sb;
                        state.frameBgEditLayerId = bgLayer->id;
                        doc.beginMultiLayerTransaction("Frame Background");
                        state.frameBgPickerOpen = true;
                        ImGui::OpenPopup("FrameBgPickerPopup");
                    }
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("Set frame background color");
                    }
                    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 10.0f));
                    if (ImGui::BeginPopup("FrameBgPickerPopup")) {
                        ImGui::TextUnformatted("Frame Background");
                        ImGui::Spacing();
                        ImGui::SetNextItemWidth(220.0f);
                        if (ImGui::ColorPicker3("##FrameBgPicker", state.frameBgPickerSRGB,
                                                ImGuiColorEditFlags_NoSidePreview |
                                                ImGuiColorEditFlags_DisplayRGB |
                                                ImGuiColorEditFlags_DisplayHex)) {
                            Layer* edit = doc.findLayerById(state.frameBgEditLayerId);
                            if (edit && edit->isFrameBackground && edit->frameId == ab.id) {
                                const RGBA16F col = RGBA16F::fromLinear(
                                    srgbToLinear(state.frameBgPickerSRGB[0]),
                                    srgbToLinear(state.frameBgPickerSRGB[1]),
                                    srgbToLinear(state.frameBgPickerSRGB[2]), 1.0f);
                                fillLayerRectWithColor(doc, *edit, ab.x, ab.y, ab.width,
                                                       ab.height, col);
                                doc.markModified();
                            }
                        }
                        ImGui::EndPopup();
                    } else if (state.frameBgPickerOpen) {
                        doc.commitMultiLayerTransaction();
                        state.frameBgPickerOpen = false;
                        state.frameBgEditLayerId = 0;
                        doc.markModified();
                    }
                    ImGui::PopStyleVar();
                } else {
                    if (ImGui::Button("Add##FrameBgAdd", ImVec2(64.0f, 0.0f))) {
                        const float sr0 = state.showCanvasBg ? state.canvasBgSRGB[0] : 1.0f;
                        const float sg0 = state.showCanvasBg ? state.canvasBgSRGB[1] : 1.0f;
                        const float sb0 = state.showCanvasBg ? state.canvasBgSRGB[2] : 1.0f;
                        const uint64_t prevActiveId = doc.hasActiveLayer()
                            ? doc.activeLayerPtr()->id : 0;
                        Layer* created = addFrameBackgroundLayer(doc, ab, RGBA16F::fromLinear(
                            srgbToLinear(sr0), srgbToLinear(sg0), srgbToLinear(sb0), 1.0f));
                        if (created) {
                            for (size_t li = 0; li < doc.layers().size(); ++li) {
                                if (doc.layers()[li] && doc.layers()[li]->id == created->id) {
                                    doc.recordLayerAdded(li);
                                    break;
                                }
                            }
                            // Adding the background must not steal the active layer.
                            for (size_t li = 0; li < doc.layers().size(); ++li) {
                                if (doc.layers()[li] && doc.layers()[li]->id == prevActiveId) {
                                    doc.setActiveLayerIndex(li);
                                    break;
                                }
                            }
                            doc.markModified();
                            state.showToast("Added frame background");
                        }
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Add a background layer for this frame");
                }
                ImGui::SameLine();
                if (ImGui::Button("Export Frame...", ImVec2(-1.0f, 0.0f))) {
                    state.exportSource = 2;
                    state.exportFrameIdx = targetAbIdx;
                    state.showExportModal = true;
                }
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("Export %s (%dx%d)", ab.name.c_str(), ab.width, ab.height);
                }
            }

            ImGui::PopStyleVar();
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
}

// Layer Style (fx) modal: Photoshop-style effect stack for one layer.
}

} // namespace canvas
