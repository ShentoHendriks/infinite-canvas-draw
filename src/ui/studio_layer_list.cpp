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

void drawLayerList(StudioState& state, Document& doc, StudioActions& actions, ImDrawList* pdl, bool frameToolActive, bool hasActiveFrame, uint64_t activeFrameId) {
    ImGuiIO& io = ImGui::GetIO();

        const bool hasFrameSection = hasActiveFrame || (state.selectedFrameId != 0 && !doc.artboards().empty());
        const float framePanelReserve = (hasFrameSection ? 64.0f : 0.0f) + 36.0f;
        if (!frameToolActive) {
        ImGui::BeginChild("##LayersScroll", ImVec2(0, -framePanelReserve), false);
        ImGui::Dummy(ImVec2(0.0f, 4.0f));
        if (doc.layers().empty()) ImGui::TextDisabled("No layers");

        // Show Frames in the Layers list (root view): single-click selects,
        // double-click enters/opens, right-click offers Open/Export/Delete.
        if (!hasActiveFrame && !doc.artboards().empty()) {
            int pendingDeleteFrameIdx = -1;
            for (size_t fi = 0; fi < doc.artboards().size(); ++fi) {
                const auto& ab = doc.artboards()[fi];
                const bool isSelectedFrame = (state.selectedFrameId != 0 && state.selectedFrameId == ab.id);
                ImGui::PushID(static_cast<int>(ab.id) + 100000);
                const float rowH = 30.0f;
                const float availW = ImGui::GetContentRegionAvail().x;
                ImVec2 rowStart = ImGui::GetCursorScreenPos();
                pdl = ImGui::GetWindowDrawList();

                ImGui::InvisibleButton("##FrameLayerRow", ImVec2(availW, rowH));
                const bool hov = ImGui::IsItemHovered();
                if (isSelectedFrame) {
                    pdl->AddRectFilled(rowStart, ImVec2(rowStart.x + availW, rowStart.y + rowH),
                                       IM_COL32(55, 82, 128, 195), 4.0f);
                } else if (hov) {
                    pdl->AddRectFilled(rowStart, ImVec2(rowStart.x + availW, rowStart.y + rowH),
                                       IM_COL32(48, 52, 66, 175), 4.0f);
                }
                if (hov) {
                    ImGui::SetTooltip("Click to select · Double-click to open frame");
                }
                if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    actions.wantEnterFrame = true;
                    actions.enterFrameIdx = static_cast<int>(fi);
                    state.renamingLayerIdx = -1;
                } else if (ImGui::IsItemClicked(ImGuiMouseButton_Left) ||
                           ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                    state.selectedFrameId = ab.id;
                    state.canvasBgSelected = false;
                    state.selectedImageLayerId = 0;
                    state.selection.clear();
                    state.renamingLayerIdx = -1;
                }
                if (ImGui::BeginPopupContextItem("##FrameRowCtx")) {
                    if (ImGui::MenuItem("Open Frame")) {
                        actions.wantEnterFrame = true;
                        actions.enterFrameIdx = static_cast<int>(fi);
                    }
                    if (ImGui::MenuItem("Export Frame...")) {
                        state.exportSource = 2;
                        state.exportFrameIdx = static_cast<int>(fi);
                        state.showExportModal = true;
                    }
                    ImGui::Separator();
                    if (ImGui::MenuItem("Delete Frame")) {
                        pendingDeleteFrameIdx = static_cast<int>(fi);
                    }
                    ImGui::EndPopup();
                }
                ui::drawStudioIcon(pdl, ImVec2(rowStart.x + 14.0f, rowStart.y + rowH * 0.5f),
                                   14.0f, ui::StudioIcon::Frame, IM_COL32(96, 165, 250, 235));
                const float textY = rowStart.y + (rowH - ImGui::GetTextLineHeight()) * 0.5f;
                pdl->AddText(ImVec2(rowStart.x + 30.0f, textY), IM_COL32(238, 240, 244, 245), ab.name.c_str());
                char dimTxt[32];
                std::snprintf(dimTxt, sizeof(dimTxt), "%dx%d", ab.width, ab.height);
                const float dimW = ImGui::CalcTextSize(dimTxt).x;
                pdl->AddText(ImVec2(rowStart.x + availW - dimW - 6.0f, textY),
                             IM_COL32(148, 163, 184, 170), dimTxt);
                ImGui::PopID();
            }
            if (pendingDeleteFrameIdx >= 0 &&
                pendingDeleteFrameIdx < static_cast<int>(doc.artboards().size())) {
                if (doc.deleteFrameRecorded(static_cast<size_t>(pendingDeleteFrameIdx))) {
                    doc.markModified();
                    state.selectedFrameId = 0;
                    state.selectedImageLayerId = 0;
                    state.lastLayerBeforeSelection = 0;
                    state.renamingFrameIdx = -1;
                    state.showToast("Deleted frame and contents");
                }
            }
            ImGui::Separator();
        }

        const size_t nLayers = doc.layers().size();
        const float fbScale = std::max(1.0f, io.DisplayFramebufferScale.x);
        const Vec2 vpPhys{io.DisplaySize.x * fbScale, io.DisplaySize.y * fbScale};

        // Right-click menu actions are deferred until after the row loop so
        // duplicate/delete/move cannot invalidate the row being drawn.
        int pendingLayerAction = 0; // 1 duplicate, 2 delete, 3 move
        size_t pendingLayerIdx = 0;
        size_t pendingLayerDest = 0;
        auto selectLayerRow = [&](size_t li) {
            if (li >= doc.layers().size()) return;
            state.canvasBgSelected = false;
            Layer& l = *doc.layers()[li];
            if (l.imageData.isImageLayer) {
                if (state.selectedImageLayerId == 0 &&
                    (state.lastLayerBeforeSelection == 0 || doc.activeArtboardIndex() < 0)) {
                    const Layer* cur = doc.activeLayerPtr();
                    if (cur && !cur->imageData.isImageLayer) {
                        state.lastLayerBeforeSelection = cur->id;
                    }
                }
                doc.setActiveLayerIndex(li);
                doc.setActiveArtboardIndex(-1);
                state.selection.clear();
                state.selectedImageLayerId = l.id;
            } else {
                doc.setActiveLayerIndex(li);
                state.selectedImageLayerId = 0;
                state.lastLayerBeforeSelection = 0;
            }
        };

        for (size_t rev = 0; rev < nLayers; ++rev) {
            const size_t idx = nLayers - 1 - rev;
            auto& layer = doc.layers()[idx];
            if (hasActiveFrame && layer->frameId != activeFrameId) {
                continue;
            }
            const bool isActive = (idx == doc.activeLayerIndex()) && !state.canvasBgSelected;

            ImGui::PushID(static_cast<int>(layer->id));
            const float rowH = 38.0f;
            const float availW = ImGui::GetContentRegionAvail().x;
            ImVec2 rowStart = ImGui::GetCursorScreenPos();

            // Minimalistic flat row highlight
            pdl = ImGui::GetWindowDrawList();
            if (isActive) {
                pdl->AddRectFilled(rowStart, ImVec2(rowStart.x + availW, rowStart.y + rowH),
                                   IM_COL32(58, 62, 76, 210), 4.0f);
            } else if (ImGui::IsMouseHoveringRect(rowStart, ImVec2(rowStart.x + availW, rowStart.y + rowH))) {
                pdl->AddRectFilled(rowStart, ImVec2(rowStart.x + availW, rowStart.y + rowH),
                                   IM_COL32(44, 47, 58, 150), 4.0f);
            }

            // Lucide Eye visibility toggle button
            ImGui::SetCursorScreenPos(ImVec2(rowStart.x + 2.0f, rowStart.y + (rowH - 22.0f) * 0.5f));
            if (ImGui::InvisibleButton("##VisBtn", ImVec2(22.0f, 22.0f))) {
                if (ImGui::IsKeyDown(ImGuiKey_LeftAlt) || ImGui::IsKeyDown(ImGuiKey_RightAlt)) {
                    // Photoshop convention: Alt-click the eye solos the layer.
                    doc.soloLayerId = (doc.soloLayerId == layer->id) ? 0 : layer->id;
                    doc.markAllCompositeDirty();
                } else {
                    layer->visible = !layer->visible;
                    doc.markAllCompositeDirty();
                    doc.markModified();
                }
            }
            const bool eyeHov = ImGui::IsItemHovered();
            ImVec2 ec(rowStart.x + 13.0f, rowStart.y + rowH * 0.5f);
            const bool soloOther = (doc.soloLayerId != 0 && doc.soloLayerId != layer->id);
            ImU32 eyeCol = layer->visible
                ? ((doc.soloLayerId == layer->id || eyeHov) ? IM_COL32(96, 165, 250, 255)
                    : soloOther ? IM_COL32(110, 118, 140, 170) : IM_COL32(215, 218, 228, 225))
                : IM_COL32(105, 108, 120, 145);
            ui::drawStudioIcon(pdl, ec, 14.0f, layer->visible ? ui::StudioIcon::Eye : ui::StudioIcon::EyeOff, eyeCol);
            if (eyeHov) ImGui::SetTooltip(layer->visible ? "Hide Layer (Alt-click: Solo)" : "Show Layer (Alt-click: Solo)");

            // Clipped layers indent like Photoshop's clipping-mask group.
            const float clipIndent = (layer->clipped && idx > 0) ? 14.0f : 0.0f;

            // Viewport thumbnail preview with checkerboard background
            const float thumbW = 34.0f;
            const float thumbH = 28.0f;
            ImVec2 thMin(rowStart.x + 30.0f + clipIndent, rowStart.y + (rowH - thumbH) * 0.5f);
            ImVec2 thMax(thMin.x + thumbW, thMin.y + thumbH);
            {
                constexpr int kCols = 34;
                constexpr int kRows = 28;
                // Checkerboard background (4x4px checks)
                const int chkStep = 4;
                for (int y = 0; y < kRows; y += chkStep) {
                    for (int x = 0; x < kCols; x += chkStep) {
                        ImU32 chk = (((y / chkStep) + (x / chkStep)) & 1)
                            ? IM_COL32(204, 206, 214, 255)
                            : IM_COL32(236, 238, 244, 255);
                        pdl->AddRectFilled(
                            ImVec2(thMin.x + x, thMin.y + y),
                            ImVec2(std::min(thMax.x, thMin.x + x + chkStep),
                                   std::min(thMax.y, thMin.y + y + chkStep)),
                            chk);
                    }
                }

                // Project visible tiles into the 34x28 thumbnail buffer (stride 4px so thin strokes aren't missed)
                if (layer->grid.tileCount() > 0 && vpPhys.x > 1.0f && vpPhys.y > 1.0f) {
                    struct ThumbCell {
                        float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
                        float maxA = 0.0f;
                        int count = 0;
                    };
                    ThumbCell cells[kCols * kRows];
                    const float scaleX = static_cast<float>(kCols) / vpPhys.x;
                    const float scaleY = static_cast<float>(kRows) / vpPhys.y;
                    // Scale sampling stride with zoom so a 34x28 thumbnail never scans millions
                    // of pixels per frame when zoomed out over thousands of tiles.
                    const float canvasPxPerCell = 1.0f / std::max(1e-5f, state.camera.physicalScale() * std::min(scaleX, scaleY));
                    const int pxStep = std::clamp(static_cast<int>(canvasPxPerCell * 0.25f), 4, 64);

                    layer->grid.forEachAllTiles([&](const TileKey& tk, const std::vector<RGBA16F>& pixels) {
                        const float x0 = static_cast<float>(tk.tx * kTileSize);
                        const float y0 = static_cast<float>(tk.ty * kTileSize);
                        const float x1 = x0 + static_cast<float>(kTileSize);
                        const float y1 = y0 + static_cast<float>(kTileSize);
                        Vec2 c0 = state.camera.canvasToScreen({x0, y0}, vpPhys);
                        Vec2 c1 = state.camera.canvasToScreen({x1, y0}, vpPhys);
                        Vec2 c2 = state.camera.canvasToScreen({x1, y1}, vpPhys);
                        Vec2 c3 = state.camera.canvasToScreen({x0, y1}, vpPhys);
                        float minSx = std::min({c0.x, c1.x, c2.x, c3.x});
                        float maxSx = std::max({c0.x, c1.x, c2.x, c3.x});
                        float minSy = std::min({c0.y, c1.y, c2.y, c3.y});
                        float maxSy = std::max({c0.y, c1.y, c2.y, c3.y});
                        if (maxSx < 0.0f || minSx >= vpPhys.x || maxSy < 0.0f || minSy >= vpPhys.y) {
                            return;
                        }

                        for (int ly = 0; ly < kTileSize; ly += pxStep) {
                            const RGBA16F* row = &pixels[static_cast<size_t>(ly) * kTileSize];
                            for (int lx = 0; lx < kTileSize; lx += pxStep) {
                                const RGBA16F& px = row[lx];
                                if (px.a == 0) continue;
                                float lr, lg, lb, la;
                                px.toLinear(lr, lg, lb, la);
                                if (la <= 0.01f) continue;
                                Vec2 sp = state.camera.canvasToScreen(
                                    {x0 + static_cast<float>(lx) + 0.5f,
                                     y0 + static_cast<float>(ly) + 0.5f}, vpPhys);
                                int cx = static_cast<int>(std::floor(sp.x * scaleX));
                                int cy = static_cast<int>(std::floor(sp.y * scaleY));
                                if (cx < 0 || cx >= kCols || cy < 0 || cy >= kRows) continue;
                                ThumbCell& cell = cells[cy * kCols + cx];
                                cell.r += lr * la;
                                cell.g += lg * la;
                                cell.b += lb * la;
                                cell.a += la;
                                cell.maxA = std::max(cell.maxA, la);
                                cell.count++;
                            }
                        }
                    });

                    for (int y = 0; y < kRows; ++y) {
                        for (int x = 0; x < kCols; ++x) {
                            const ThumbCell& cell = cells[y * kCols + x];
                            if (cell.count == 0 || cell.a <= 0.001f) continue;
                            float lr = cell.r / cell.a;
                            float lg = cell.g / cell.a;
                            float lb = cell.b / cell.a;
                            float avgA = cell.a / static_cast<float>(cell.count);
                            float visA = std::clamp(std::max(avgA, cell.maxA * 0.75f), 0.0f, 1.0f);
                            int sr = static_cast<int>(std::clamp(linearToSrgb(lr), 0.0f, 1.0f) * 255.0f);
                            int sg = static_cast<int>(std::clamp(linearToSrgb(lg), 0.0f, 1.0f) * 255.0f);
                            int sb = static_cast<int>(std::clamp(linearToSrgb(lb), 0.0f, 1.0f) * 255.0f);
                            int sa = static_cast<int>(visA * 255.0f);
                            pdl->AddRectFilled(
                                ImVec2(thMin.x + x, thMin.y + y),
                                ImVec2(thMin.x + x + 1, thMin.y + y + 1),
                                IM_COL32(sr, sg, sb, sa));
                        }
                    }
                }
                pdl->AddRect(thMin, thMax, IM_COL32(115, 118, 130, 210), 2.0f, 0, 1.0f);
            }

            // Photoshop row badges: clipping arrow, fx (styles), alpha lock.
            if (clipIndent > 0.0f) {
                const float ax = thMin.x - 7.0f;
                const float ay0 = rowStart.y + 5.0f;
                const float ay1 = rowStart.y + rowH - 5.0f;
                const ImU32 arrowCol = IM_COL32(150, 170, 205, 220);
                pdl->AddLine(ImVec2(ax, ay0), ImVec2(ax, ay1), arrowCol, 1.5f);
                pdl->AddLine(ImVec2(ax, ay1), ImVec2(thMin.x - 1.0f, ay1), arrowCol, 1.5f);
                pdl->AddTriangleFilled(ImVec2(thMin.x - 1.0f, ay1),
                                       ImVec2(thMin.x - 6.0f, ay1 - 2.5f),
                                       ImVec2(thMin.x - 6.0f, ay1 + 2.5f), arrowCol);
            }
            if (layer->effects.anyEnabled()) {
                const ImVec2 bMin(thMax.x - 16.0f, thMax.y - 11.0f);
                const ImVec2 bMax(thMax.x - 1.0f, thMax.y - 1.0f);
                pdl->AddRectFilled(bMin, bMax, IM_COL32(55, 142, 240, 240), 2.0f);
                if (ImFont* font = ImGui::GetFont()) {
                    pdl->AddText(font, 9.0f, ImVec2(bMin.x + 3.0f, bMin.y + 1.0f),
                                 IM_COL32(255, 255, 255, 255), "fx");
                }
            }
            if (layer->alphaLock) {
                const ImVec2 c(thMin.x + 5.0f, thMin.y + 5.0f);
                pdl->AddCircleFilled(c, 3.0f, IM_COL32(245, 176, 65, 240));
                pdl->AddCircle(c, 3.0f, IM_COL32(20, 20, 20, 200), 12, 1.0f);
            }

            // Name / Rename / Select / Drag-and-Drop region
            const float nameX = thMax.x + 10.0f;
            const float nameW = std::max(40.0f, availW - (nameX - rowStart.x) - 6.0f);
            ImGui::SetCursorScreenPos(ImVec2(nameX, rowStart.y + 4.0f));
            if (state.renamingLayerIdx == static_cast<int>(idx)) {
                ImGui::SetCursorScreenPos(ImVec2(nameX, rowStart.y + (rowH - ImGui::GetFrameHeight()) * 0.5f));
                ImGui::SetNextItemWidth(nameW);
                if (state.focusLayerRename) {
                    ImGui::SetKeyboardFocusHere();
                    state.focusLayerRename = false;
                }
                bool commit = ImGui::InputText("##RenameInput", state.renameLayerBuf, sizeof(state.renameLayerBuf),
                                               ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
                if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                    state.renamingLayerIdx = -1;
                } else if (commit || (!ImGui::IsItemActive() && ImGui::IsMouseClicked(ImGuiMouseButton_Left))) {
                    std::string trimmed = state.renameLayerBuf;
                    while (!trimmed.empty() && (trimmed.back() == ' ' || trimmed.back() == '\t')) trimmed.pop_back();
                    size_t firstNonWs = trimmed.find_first_not_of(" \t");
                    if (firstNonWs == std::string::npos) {
                        trimmed = "Layer " + std::to_string(idx + 1);
                    } else if (firstNonWs > 0) {
                        trimmed = trimmed.substr(firstNonWs);
                    }
                    if (layer->name != trimmed) {
                        layer->name = std::move(trimmed);
                        doc.markModified();
                    }
                    state.renamingLayerIdx = -1;
                }
            } else {
                ImGui::SetCursorScreenPos(ImVec2(rowStart.x + 30.0f, rowStart.y));
                ImGui::InvisibleButton("##LayerRow", ImVec2(std::max(40.0f, availW - 30.0f), rowH));
                if (ImGui::IsItemClicked(ImGuiMouseButton_Left) ||
                    ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                    selectLayerRow(idx);
                }
                if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    state.renamingLayerIdx = static_cast<int>(idx);
                    std::snprintf(state.renameLayerBuf, sizeof(state.renameLayerBuf), "%s", layer->name.c_str());
                    state.focusLayerRename = true;
                }

                if (ImGui::BeginPopupContextItem("##LayerCtx")) {
                    if (ImGui::MenuItem("Duplicate Layer")) {
                        pendingLayerAction = 1;
                        pendingLayerIdx = idx;
                    }
                    if (ImGui::MenuItem("Rename")) {
                        state.renamingLayerIdx = static_cast<int>(idx);
                        std::snprintf(state.renameLayerBuf, sizeof(state.renameLayerBuf), "%s", layer->name.c_str());
                        state.focusLayerRename = true;
                    }
                    ImGui::Separator();
                    if (ImGui::MenuItem(layer->clipped ? "Release Clipping Mask" : "Create Clipping Mask",
                                        nullptr, layer->clipped, idx > 0)) {
                        layer->clipped = !layer->clipped;
                        doc.markAllCompositeDirty();
                        doc.markModified();
                    }
                    if (ImGui::MenuItem("Layer Style...")) {
                        state.layerStyleLayerId = layer->id;
                        state.showLayerStyle = true;
                    }
                    if (ImGui::MenuItem("Lock Transparent Pixels", nullptr, layer->alphaLock)) {
                        layer->alphaLock = !layer->alphaLock;
                        doc.markModified();
                    }
                    if (ImGui::MenuItem("Solo Layer", nullptr, doc.soloLayerId == layer->id)) {
                        doc.soloLayerId = (doc.soloLayerId == layer->id) ? 0 : layer->id;
                        doc.markAllCompositeDirty();
                    }
                    if (ImGui::BeginMenu("Blend Mode")) {
                        int gc = 0;
                        const BlendMenuGroup* groups = blendMenuGroups(gc);
                        for (int g = 0; g < gc; ++g) {
                            if (groups[g].name[0] != '\0') ImGui::SeparatorText(groups[g].name);
                            for (int i = 0; i < groups[g].count; ++i) {
                                const BlendMenuItem& item = groups[g].items[i];
                                if (ImGui::MenuItem(item.label, nullptr, layer->blendMode == item.mode)) {
                                    layer->blendMode = item.mode;
                                    doc.markAllCompositeDirty();
                                    doc.markModified();
                                }
                            }
                        }
                        ImGui::EndMenu();
                    }
                    ImGui::Separator();
                    if (ImGui::MenuItem(layer->visible ? "Hide Layer" : "Show Layer")) {
                        layer->visible = !layer->visible;
                        doc.markAllCompositeDirty();
                        doc.markModified();
                    }
                    if (ImGui::MenuItem("Bring to Front", nullptr, false, idx + 1 < nLayers)) {
                        pendingLayerAction = 3;
                        pendingLayerIdx = idx;
                        pendingLayerDest = nLayers - 1;
                    }
                    if (ImGui::MenuItem("Send to Back", nullptr, false, idx > 0)) {
                        pendingLayerAction = 3;
                        pendingLayerIdx = idx;
                        pendingLayerDest = 0;
                    }
                    ImGui::Separator();
                    if (ImGui::MenuItem("Delete Layer")) {
                        pendingLayerAction = 2;
                        pendingLayerIdx = idx;
                    }
                    ImGui::EndPopup();
                }

                // Drag-and-Drop source (no floating preview tooltip)
                if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID | ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
                    size_t srcIdx = idx;
                    ImGui::SetDragDropPayload("ATELIER_LAYER_IDX", &srcIdx, sizeof(srcIdx));
                    ImGui::EndDragDropSource();
                }

                // Drag-and-Drop target with top/bottom insertion line indicator (hide default ImGui yellow box)
                ImGui::PushStyleColor(ImGuiCol_DragDropTarget, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
                if (ImGui::BeginDragDropTarget()) {
                    const bool dropAbove = (io.MousePos.y < (rowStart.y + rowH * 0.5f));
                    const float lineY = dropAbove ? (rowStart.y - 1.5f) : (rowStart.y + rowH + 2.0f);
                    const ImU32 lineCol = IM_COL32(120, 175, 255, 255);
                    pdl->AddLine(ImVec2(rowStart.x + 2.0f, lineY),
                                 ImVec2(rowStart.x + availW - 2.0f, lineY), lineCol, 2.5f);
                    pdl->AddCircleFilled(ImVec2(rowStart.x + 4.0f, lineY), 3.5f, lineCol);
                    pdl->AddCircleFilled(ImVec2(rowStart.x + availW - 4.0f, lineY), 3.5f, lineCol);

                    if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ATELIER_LAYER_IDX")) {
                        if (payload->DataSize == sizeof(size_t)) {
                            size_t srcIdx = *static_cast<const size_t*>(payload->Data);
                            size_t dstIdx = idx;
                            if (dropAbove) {
                                dstIdx = (srcIdx < idx) ? idx : std::min(nLayers - 1, idx + 1);
                            } else {
                                dstIdx = (srcIdx < idx) ? (idx - 1) : idx;
                            }
                            if (doc.moveLayer(srcIdx, dstIdx)) {
                                doc.markModified();
                                state.renamingLayerIdx = -1;
                            }
                        }
                    }
                    ImGui::EndDragDropTarget();
                }
                ImGui::PopStyleColor();

                // Render layer name text (dimmed when hidden). When the layer
                // carries non-default bitmap settings, a small subline shows
                // them (blend mode / opacity / fill / clipped), Photoshop-style.
                const bool hasSub = layer->blendMode != BlendMode::Normal ||
                                    layer->opacity < 0.999f || layer->fillOpacity < 0.999f || layer->clipped;
                const float textY = hasSub
                    ? (rowStart.y + 4.0f)
                    : (rowStart.y + (rowH - ImGui::GetTextLineHeight()) * 0.5f);
                ImU32 nameCol = layer->visible ? IM_COL32(238, 240, 244, 245) : IM_COL32(130, 132, 142, 185);
                pdl->AddText(ImVec2(nameX, textY), nameCol, layer->name.c_str());
                if (hasSub) {
                    char subBuf[96];
                    std::snprintf(subBuf, sizeof(subBuf), "%s", blendMenuLabel(layer->blendMode));
                    if (layer->opacity < 0.999f) {
                        char extra[32];
                        std::snprintf(extra, sizeof(extra), " %d%%", static_cast<int>(std::lround(layer->opacity * 100.0f)));
                        std::strncat(subBuf, extra, sizeof(subBuf) - std::strlen(subBuf) - 1);
                    }
                    if (layer->fillOpacity < 0.999f) {
                        char extra[40];
                        std::snprintf(extra, sizeof(extra), " Fill %d%%", static_cast<int>(std::lround(layer->fillOpacity * 100.0f)));
                        std::strncat(subBuf, extra, sizeof(subBuf) - std::strlen(subBuf) - 1);
                    }
                    if (layer->clipped) std::strncat(subBuf, " Clipped", sizeof(subBuf) - std::strlen(subBuf) - 1);
                    if (ImFont* font = ImGui::GetFont()) {
                        pdl->AddText(font, 10.5f, ImVec2(nameX, rowStart.y + 20.0f),
                                     IM_COL32(140, 148, 165, 200), subBuf);
                    }
                }
            }

            ImGui::SetCursorScreenPos(ImVec2(rowStart.x, rowStart.y + rowH + 4.0f));
            ImGui::Dummy(ImVec2(0.0f, 0.0f));
            ImGui::PopID();
        }

        if (pendingLayerAction == 1 && pendingLayerIdx < doc.layers().size()) {
            const uint64_t origId = doc.layers()[pendingLayerIdx]->id;
            if (doc.duplicateLayerRecorded(pendingLayerIdx)) {
                doc.markModified();
                state.renamingLayerIdx = -1;
                if (state.selectedImageLayerId == origId) {
                    state.selectedImageLayerId = doc.activeLayer().id;
                }
            }
        } else if (pendingLayerAction == 2 && pendingLayerIdx < doc.layers().size()) {
            if (doc.deleteLayerRecorded(pendingLayerIdx)) {
                doc.markModified();
                state.selectedImageLayerId = 0;
                state.lastLayerBeforeSelection = 0;
                state.renamingLayerIdx = -1;
            }
        } else if (pendingLayerAction == 3 && pendingLayerIdx < doc.layers().size()) {
            if (doc.moveLayer(pendingLayerIdx, pendingLayerDest)) {
                doc.markModified();
                state.renamingLayerIdx = -1;
            }
        }

        // Background row at bottom of layer stack (one click selects/outlines
        // the swatch, double-click opens the color picker; right-click for
        // Hide/Show; eye toggles visibility)
        {
            const float rowH = 38.0f;
            const float availW = ImGui::GetContentRegionAvail().x;
            ImVec2 rowStart = ImGui::GetCursorScreenPos();
            pdl = ImGui::GetWindowDrawList();
            if (state.canvasBgSelected) {
                pdl->AddRectFilled(rowStart, ImVec2(rowStart.x + availW, rowStart.y + rowH),
                                   IM_COL32(58, 62, 76, 210), 4.0f);
            }

            // Square color swatch matching layer thumbnail proportions
            const float swW = 34.0f;
            const float swH = 26.0f;
            ImVec2 swMin(rowStart.x + 30.0f, rowStart.y + (rowH - swH) * 0.5f);
            ImVec2 swMax(swMin.x + swW, swMin.y + swH);
            if (state.showCanvasBg) {
                ImU32 bgCol = IM_COL32(
                    static_cast<int>(std::clamp(state.canvasBgSRGB[0], 0.0f, 1.0f) * 255.0f),
                    static_cast<int>(std::clamp(state.canvasBgSRGB[1], 0.0f, 1.0f) * 255.0f),
                    static_cast<int>(std::clamp(state.canvasBgSRGB[2], 0.0f, 1.0f) * 255.0f),
                    255);
                pdl->AddRectFilled(swMin, swMax, bgCol, 2.0f);
            } else {
                // Checkerboard swatch: the background is removed (transparent).
                for (float cy = swMin.y; cy < swMax.y; cy += 6.5f) {
                    for (float cx = swMin.x; cx < swMax.x; cx += 6.5f) {
                        const bool light = (static_cast<int>((cx - swMin.x) / 6.5f) +
                                            static_cast<int>((cy - swMin.y) / 6.5f)) % 2 == 0;
                        pdl->AddRectFilled(
                            ImVec2(cx, cy),
                            ImVec2(std::min(swMax.x, cx + 6.5f), std::min(swMax.y, cy + 6.5f)),
                            light ? IM_COL32(236, 238, 244, 255) : IM_COL32(196, 198, 208, 255));
                    }
                }
            }
            pdl->AddRect(swMin, swMax, IM_COL32(140, 142, 154, 210), 2.0f, 0, 1.0f);
            if (state.canvasBgSelected) {
                pdl->AddRect(ImVec2(swMin.x - 2.0f, swMin.y - 2.0f),
                             ImVec2(swMax.x + 2.0f, swMax.y + 2.0f),
                             IM_COL32(96, 165, 250, 255), 3.0f, 0, 1.5f);
            }

            const float textY = rowStart.y + (rowH - ImGui::GetTextLineHeight()) * 0.5f;
            pdl->AddText(ImVec2(swMax.x + 10.0f, textY),
                         state.showCanvasBg ? IM_COL32(220, 222, 230, 235)
                                            : IM_COL32(130, 132, 142, 185),
                         "Background");

            // Eye visibility toggle, matching the layer rows: eye off hides
            // the background (transparent canvas), eye on shows the color.
            ImGui::SetCursorScreenPos(ImVec2(rowStart.x + 2.0f, rowStart.y + (rowH - 22.0f) * 0.5f));
            if (ImGui::InvisibleButton("##BgVisBtn", ImVec2(22.0f, 22.0f))) {
                state.showCanvasBg = !state.showCanvasBg;
                doc.markModified();
            }
            const bool bgEyeHov = ImGui::IsItemHovered();
            ui::drawStudioIcon(pdl, ImVec2(rowStart.x + 13.0f, rowStart.y + rowH * 0.5f), 14.0f,
                               state.showCanvasBg ? ui::StudioIcon::Eye : ui::StudioIcon::EyeOff,
                               state.showCanvasBg
                                   ? (bgEyeHov ? IM_COL32(96, 165, 250, 255) : IM_COL32(215, 218, 228, 225))
                                   : IM_COL32(105, 108, 120, 145));
            if (bgEyeHov) {
                ImGui::SetTooltip(state.showCanvasBg ? "Hide Background" : "Show Background");
            }

            ImGui::SetCursorScreenPos(ImVec2(rowStart.x + 30.0f, rowStart.y));
            ImGui::InvisibleButton("##BackgroundRow", ImVec2(std::max(40.0f, availW - 30.0f), rowH));
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip(state.showCanvasBg ? "Click to select - double-click to change background color"
                                                     : "Click to select - double-click to add it back and change color");
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    state.canvasBgSelected = true;
                    doc.clearActiveLayer(); // selecting Background deselects every layer
                    state.selectedImageLayerId = 0;
                    state.lastLayerBeforeSelection = 0;
                    if (!state.showCanvasBg) {
                        state.showCanvasBg = true;
                        doc.markModified();
                    }
                    ImGui::OpenPopup("BgColorPickerPopup");
                } else if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
                    state.canvasBgSelected = true;
                    doc.clearActiveLayer();
                    state.selectedImageLayerId = 0;
                    state.lastLayerBeforeSelection = 0;
                }
            }

            bool openBgPicker = false;
            if (ImGui::BeginPopupContextItem("##BackgroundCtx")) {
                state.canvasBgSelected = true;
                doc.clearActiveLayer();
                state.selectedImageLayerId = 0;
                state.lastLayerBeforeSelection = 0;
                if (ImGui::MenuItem("Change Color...", nullptr, false, state.showCanvasBg)) {
                    openBgPicker = true;
                }
                ImGui::Separator();
                if (ImGui::MenuItem(state.showCanvasBg ? "Hide Background" : "Show Background")) {
                    state.showCanvasBg = !state.showCanvasBg;
                    doc.markModified();
                }
                ImGui::EndPopup();
            }
            if (openBgPicker) ImGui::OpenPopup("BgColorPickerPopup");

            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 10.0f));
            if (ImGui::BeginPopup("BgColorPickerPopup")) {
                ImGui::TextUnformatted("Background Color");
                ImGui::Spacing();
                ImGui::SetNextItemWidth(220.0f);
                ImGui::ColorPicker3("##BgColorPicker", state.canvasBgSRGB,
                                    ImGuiColorEditFlags_NoSidePreview |
                                    ImGuiColorEditFlags_DisplayRGB |
                                    ImGuiColorEditFlags_DisplayHex);
                ImGui::EndPopup();
            }
            ImGui::PopStyleVar();

            ImGui::SetCursorScreenPos(ImVec2(rowStart.x, rowStart.y + rowH));
            ImGui::Dummy(ImVec2(0.0f, 0.0f));
        }
        ImGui::EndChild();
        } // if (!frameToolActive) layers list
}

} // namespace canvas
