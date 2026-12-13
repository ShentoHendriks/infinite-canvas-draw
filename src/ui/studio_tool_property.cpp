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

void drawStudioToolProperty(StudioState& state) {
    ImGuiIO& io = ImGui::GetIO();
    // Sidebar-top locals recomputed at this section's entry (same child
    // window, cursor at the left edge: identical values).
    const float innerW = ImGui::GetContentRegionAvail().x;
    const auto& presets = features::studioBrushPresets();
        // --- 2-4. TOOL PROPERTY / BRUSH SIZE / COLOR WHEEL ---
        // Shown in BOTH Sub Tool and Custom Brushes so custom brushes keep
        // the full controls (sliders, size grid, color wheel + history).
        {
        ImGui::Spacing();
        ImGui::Separator();

        // --- 2. TOOL PROPERTY ---
        if (state.activeTool == ToolKind::MagicFill) {
            {
                ImVec2 hdrStart = ImGui::GetCursorScreenPos();
                const float hdrH = 22.0f;
                ImGui::SetCursorScreenPos(ImVec2(hdrStart.x, hdrStart.y + (hdrH - ImGui::GetTextLineHeight()) * 0.5f));
                ImGui::TextDisabled("Tool property");
                const bool modified =
                    state.magicFillMode != MagicFillMode::Tap ||
                    state.magicFillReferMode != MagicFillReferMode::OtherLayers ||
                    std::abs(state.magicFillTolerance - 0.15f) > 0.005f ||
                    state.magicFillCloseGap != 4 ||
                    state.magicFillExpand != 1 ||
                    !state.magicFillStopAtLineCenter;
                if (modified) {
                    ImGui::SetCursorScreenPos(ImVec2(hdrStart.x + innerW - 20.0f, hdrStart.y + 1.0f));
                    if (ui::studioIconButton("##ResetMagicFillProp", ui::StudioIcon::Reset, ImVec2(20.0f, 20.0f),
                                             false, "Reset to default", false, 13.0f)) {
                        state.magicFillMode = MagicFillMode::Tap;
                        state.magicFillReferMode = MagicFillReferMode::OtherLayers;
                        state.magicFillTolerance = 0.15f;
                        state.magicFillCloseGap = 4;
                        state.magicFillExpand = 1;
                        state.magicFillStopAtLineCenter = true;
                    }
                }
                ImGui::SetCursorScreenPos(ImVec2(hdrStart.x, hdrStart.y + hdrH + 2.0f));
                ImGui::Dummy(ImVec2(0.0f, 0.0f));
            }

            ImGui::TextDisabled("Mode");
            {
                const float gap = 3.0f;
                const float segW = (innerW - gap * 2.0f) / 3.0f;
                auto modeBtn = [&](const char* label, MagicFillMode m, const char* tip, bool sameLine) {
                    if (sameLine) ImGui::SameLine(0.0f, gap);
                    const bool active = (state.magicFillMode == m);
                    if (active) {
                        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.216f, 0.557f, 0.941f, 0.85f));
                        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.322f, 0.639f, 0.976f, 0.95f));
                    } else {
                        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.227f, 0.227f, 0.227f, 1.00f));
                        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.290f, 0.290f, 0.290f, 1.00f));
                    }
                    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
                    if (ImGui::Button(label, ImVec2(segW, 24.0f))) {
                        state.magicFillMode = m;
                    }
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
                        ImGui::SetTooltip("%s", tip);
                    }
                    ImGui::PopStyleVar();
                    ImGui::PopStyleColor(2);
                };
                modeBtn("Tap", MagicFillMode::Tap,
                        "Click to fill; press & drag left/right to live-tune tolerance.\nHold Shift + drag to scribble across regions.", false);
                modeBtn("Scribble", MagicFillMode::Scribble,
                        "Drag through multiple regions to fill them while protecting lineart.", true);
                modeBtn("Enclose", MagicFillMode::Enclose,
                        "Lasso around enclosed pockets to fill inside lineart.", true);
            }
            ImGui::Spacing();

            ImGui::TextDisabled("Reference");
            auto referOption = [&](const char* label, MagicFillReferMode mode) {
                const bool active = (state.magicFillReferMode == mode);
                if (active) {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.216f, 0.557f, 0.941f, 0.85f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.322f, 0.639f, 0.976f, 0.95f));
                } else {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.227f, 0.227f, 0.227f, 1.00f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.290f, 0.290f, 0.290f, 1.00f));
                }
                ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
                ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
                if (ImGui::Button(label, ImVec2(innerW, 24.0f))) {
                    state.magicFillReferMode = mode;
                }
                ImGui::PopStyleVar(2);
                ImGui::PopStyleColor(2);
            };
            referOption("All visible layers", MagicFillReferMode::OtherLayers);
            referOption("Editing layer only", MagicFillReferMode::EditingLayer);
            ImGui::Spacing();

            float tolPct = state.magicFillTolerance * 100.0f;
            if (minimalFilledSlider("Tolerance", &tolPct, 0.0f, 100.0f, innerW, "%.0f%%")) {
                state.magicFillTolerance = tolPct / 100.0f;
            }
            float gapF = static_cast<float>(state.magicFillCloseGap);
            if (minimalFilledSlider("Close Gap", &gapF, 0.0f, 20.0f, innerW, "%.0f px")) {
                state.magicFillCloseGap = static_cast<int>(std::round(gapF));
            }
            float expF = static_cast<float>(state.magicFillExpand);
            if (minimalFilledSlider("Expand", &expF, -4.0f, 6.0f, innerW, "%.0f px")) {
                state.magicFillExpand = static_cast<int>(std::round(expF));
            }
            float opPct = state.brush.opacity * 100.0f;
            if (minimalFilledSlider("Opacity", &opPct, 1.0f, 100.0f, innerW, "%.0f%%")) {
                state.brush.opacity = opPct / 100.0f;
            }
            ImGui::Spacing();
            ImGui::Checkbox("Stop at line center", &state.magicFillStopAtLineCenter);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
                ImGui::SetTooltip("Prevents Expand from bleeding through thin 1-2px lineart.");
            }
        } else {
        {
            ImVec2 hdrStart = ImGui::GetCursorScreenPos();
            const float hdrH = 22.0f;
            ImGui::SetCursorScreenPos(ImVec2(hdrStart.x, hdrStart.y + (hdrH - ImGui::GetTextLineHeight()) * 0.5f));
            ImGui::TextDisabled("Tool property");
            if (state.activePresetIdx >= 0 && state.activePresetIdx < static_cast<int>(presets.size())) {
                const auto& defP = presets[static_cast<size_t>(state.activePresetIdx)];
                const bool modified =
                    std::abs(state.brush.size - defP.size) > 0.05f ||
                    std::abs(state.brush.opacity - defP.opacity) > 0.005f ||
                    std::abs(state.brush.hardness - defP.hardness) > 0.005f ||
                    std::abs(state.brush.stabilizer - defP.stabilizer) > 0.005f ||
                    std::abs(state.brush.spacing - defP.spacing) > 0.002f ||
                    std::abs(state.brush.flow - defP.flow) > 0.005f ||
                    std::abs(state.brush.scatter - defP.scatter) > 0.005f ||
                    std::abs(state.brush.textureDepthPct - defP.textureDepthPct) > 0.05f;
                if (modified) {
                    ImGui::SetCursorScreenPos(ImVec2(hdrStart.x + innerW - 20.0f, hdrStart.y + 1.0f));
                    if (ui::studioIconButton("##ResetToolProp", ui::StudioIcon::Reset, ImVec2(20.0f, 20.0f),
                                             false, "Reset to default", false, 13.0f)) {
                        features::applyPresetToBrush(defP, state.brush);
                        state.customPresetBrushes[state.activePresetIdx] = state.brush;
                        state.activeImportedBrushIdx = -1;
                    }
                }
            }
            ImGui::SetCursorScreenPos(ImVec2(hdrStart.x, hdrStart.y + hdrH + 2.0f));
            ImGui::Dummy(ImVec2(0.0f, 0.0f));
        }
        {
            // Textured S-curve stroke preview banner (reflects selected color)
            static StrokePreviewCache sLivePreviewCache;
            ImVec2 bMin = ImGui::GetCursorScreenPos();
            const float bH = 34.0f;
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(bMin, ImVec2(bMin.x + innerW * 0.52f, bMin.y + bH), IM_COL32(204, 206, 214, 255), 3.0f);
            dl->AddRectFilled(ImVec2(bMin.x + innerW * 0.52f, bMin.y), ImVec2(bMin.x + innerW, bMin.y + bH), IM_COL32(42, 43, 50, 255), 3.0f);
            ImU32 strokePreviewCol = state.brush.eraser
                ? IM_COL32(180, 184, 196, 220)
                : IM_COL32(static_cast<int>(std::clamp(state.colorSRGB[0], 0.0f, 1.0f) * 255.0f),
                           static_cast<int>(std::clamp(state.colorSRGB[1], 0.0f, 1.0f) * 255.0f),
                           static_cast<int>(std::clamp(state.colorSRGB[2], 0.0f, 1.0f) * 255.0f),
                           255);
            drawTexturedSCurve(dl, ImVec2(bMin.x + 4.0f, bMin.y + 2.0f),
                               std::max(48, static_cast<int>(innerW) - 8), 30,
                               state.brush, strokePreviewCol, sLivePreviewCache);
            ImGui::Dummy(ImVec2(innerW, bH + 4.0f));

            minimalFilledSlider("Size", &state.brush.size, 0.7f, 3000.0f, innerW, "%.1f", true);
            float opPct = state.brush.opacity * 100.0f;
            if (minimalFilledSlider("Opacity", &opPct, 1.0f, 100.0f, innerW, "%.0f%%")) {
                state.brush.opacity = opPct / 100.0f;
            }
            float hardPct = state.brush.hardness * 100.0f;
            if (minimalFilledSlider("Hardness", &hardPct, 0.0f, 100.0f, innerW, "%.0f%%")) {
                state.brush.hardness = hardPct / 100.0f;
            }
            float stabPct = state.brush.stabilizer * 100.0f;
            if (minimalFilledSlider("Stabilize", &stabPct, 0.0f, 92.0f, innerW, "%.0f")) {
                state.brush.stabilizer = stabPct / 100.0f;
            }
            float spPct = state.brush.spacing * 100.0f;
            if (minimalFilledSlider("Spacing", &spPct, 4.0f, 150.0f, innerW, "%.0f%%")) {
                state.brush.spacing = spPct / 100.0f;
            }
            if (state.brush.texture) {
                float texPct = state.brush.textureDepthPct;
                if (minimalFilledSlider("Texture", &texPct, 0.0f, 100.0f, innerW, "%.0f%%")) {
                    state.brush.textureDepthPct = texPct;
                }
            }
            if (state.activePresetIdx >= 0 && state.activePresetIdx < static_cast<int>(presets.size())) {
                state.customPresetBrushes[state.activePresetIdx] = state.brush;
                // Keep the stored slot's eraser-ness from the definition (see rail sync).
                state.customPresetBrushes[state.activePresetIdx].eraser =
                    presets[static_cast<size_t>(state.activePresetIdx)].eraser;
            }
        }

        ImGui::Spacing();
        ImGui::Separator();

        if (state.activeTool != ToolKind::MagicFill) {
        // --- 3. BRUSH SIZE PRESET GRID ---
        ImGui::TextDisabled("Brush size");
        {
            static constexpr float kSizes[] = {
                0.7f, 1.0f, 1.5f, 2.0f, 2.5f, 3.0f,
                4.0f, 5.0f, 6.0f, 7.0f, 8.0f, 10.0f,
                12.0f, 15.0f, 17.0f, 20.0f, 25.0f, 30.0f,
                40.0f, 50.0f, 60.0f, 70.0f, 80.0f, 100.0f,
                120.0f, 150.0f, 170.0f, 200.0f, 250.0f, 300.0f
            };
            constexpr int kCols = 6;
            const float cellSz = std::floor((innerW - 5.0f) / static_cast<float>(kCols));
            ImDrawList* dl = ImGui::GetWindowDrawList();
            for (int si = 0; si < 30; ++si) {
                if (si % kCols != 0) ImGui::SameLine(0, 1.0f);
                float szVal = kSizes[si];
                bool isSel = std::abs(state.brush.size - szVal) < std::max(0.25f, szVal * 0.06f);
                ImVec2 cMin = ImGui::GetCursorScreenPos();
                ImVec2 cMax(cMin.x + cellSz, cMin.y + cellSz);
                ImU32 cellBg = isSel ? IM_COL32(55, 142, 240, 200) : IM_COL32(58, 58, 58, 255);
                dl->AddRectFilled(cMin, cMax, cellBg);
                dl->AddRect(cMin, cMax, IM_COL32(62, 62, 72, 180));

                float dotR = std::clamp(std::sqrt(szVal) * 0.85f, 1.0f, (cellSz - 12.0f) * 0.45f);
                dl->AddCircleFilled(ImVec2(cMin.x + cellSz * 0.5f, cMin.y + cellSz * 0.36f),
                                    dotR, IM_COL32(244, 245, 248, 250), 20);
                char numBuf[16];
                if (szVal < 3.0f && szVal != 1.0f && szVal != 2.0f) std::snprintf(numBuf, sizeof(numBuf), "%.1f", szVal);
                else std::snprintf(numBuf, sizeof(numBuf), "%.0f", szVal);
                ImVec2 tsz = ImGui::CalcTextSize(numBuf);
                dl->AddText(ImVec2(cMin.x + (cellSz - tsz.x) * 0.5f, cMax.y - tsz.y - 1.0f),
                            IM_COL32(228, 230, 236, 240), numBuf);

                ImGui::SetCursorScreenPos(cMin);
                std::string id = std::string("##SzCell_") + std::to_string(si);
                if (ImGui::InvisibleButton(id.c_str(), ImVec2(cellSz, cellSz))) {
                    state.brush.size = szVal;
                }
            }
        }
        }
        }

        ImGui::Spacing();
        ImGui::Separator();

        // --- 4. CSP COLOR WHEEL (HUE RING + SV SQUARE) ---
        ImGui::TextUnformatted("Color Wheel");
        {
            const float wheelSize = std::min(innerW, 176.0f);
            const float ringThick = 16.0f;
            const float outerR = wheelSize * 0.5f - 2.0f;
            const float innerR = outerR - ringThick;
            ImVec2 wOrigin = ImGui::GetCursorScreenPos();
            ImVec2 center(wOrigin.x + innerW * 0.5f, wOrigin.y + wheelSize * 0.5f);
            ImDrawList* dl = ImGui::GetWindowDrawList();

            // Draw seamless smooth hue ring using a single indexed triangle strip (no inter-segment seams)
            constexpr int kSegs = 120;
            const ImVec2 whiteUv = ImGui::GetFontTexUvWhitePixel();
            dl->PrimReserve(kSegs * 6, (kSegs + 1) * 2);
            const ImDrawIdx baseVtx = static_cast<ImDrawIdx>(dl->_VtxCurrentIdx);
            for (int i = 0; i <= kSegs; ++i) {
                float frac = static_cast<float>(i % kSegs) / static_cast<float>(kSegs);
                float ang = (static_cast<float>(i) / static_cast<float>(kSegs)) * 6.2831853f;
                float ca = std::cos(ang), sa = std::sin(ang);
                float r0, g0, b0;
                ImGui::ColorConvertHSVtoRGB(frac, 1.0f, 1.0f, r0, g0, b0);
                ImU32 col = IM_COL32(static_cast<int>(r0 * 255.0f),
                                     static_cast<int>(g0 * 255.0f),
                                     static_cast<int>(b0 * 255.0f), 255);
                dl->PrimWriteVtx(ImVec2(center.x + ca * innerR, center.y + sa * innerR), whiteUv, col);
                dl->PrimWriteVtx(ImVec2(center.x + ca * outerR, center.y + sa * outerR), whiteUv, col);
            }
            for (int i = 0; i < kSegs; ++i) {
                ImDrawIdx i0 = static_cast<ImDrawIdx>(baseVtx + i * 2);
                ImDrawIdx i1 = static_cast<ImDrawIdx>(baseVtx + i * 2 + 1);
                ImDrawIdx i2 = static_cast<ImDrawIdx>(baseVtx + (i + 1) * 2);
                ImDrawIdx i3 = static_cast<ImDrawIdx>(baseVtx + (i + 1) * 2 + 1);
                dl->PrimWriteIdx(i0); dl->PrimWriteIdx(i1); dl->PrimWriteIdx(i3);
                dl->PrimWriteIdx(i0); dl->PrimWriteIdx(i3); dl->PrimWriteIdx(i2);
            }
            dl->AddCircle(center, outerR, IM_COL32(54, 56, 66, 220), 96, 1.2f);
            dl->AddCircle(center, innerR, IM_COL32(54, 56, 66, 220), 96, 1.2f);

            // Inner SV square
            const float sqHalf = (innerR - 6.0f) * 0.70710678f;
            ImVec2 sqMin(center.x - sqHalf, center.y - sqHalf);
            ImVec2 sqMax(center.x + sqHalf, center.y + sqHalf);
            float hr, hg, hb;
            ImGui::ColorConvertHSVtoRGB(state.colorHue / 360.0f, 1.0f, 1.0f, hr, hg, hb);
            ImU32 hueCol = IM_COL32(static_cast<int>(hr * 255), static_cast<int>(hg * 255), static_cast<int>(hb * 255), 255);
            dl->AddRectFilledMultiColor(sqMin, sqMax,
                                        IM_COL32(255, 255, 255, 255), hueCol,
                                        hueCol, IM_COL32(255, 255, 255, 255));
            dl->AddRectFilledMultiColor(sqMin, sqMax,
                                        IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0),
                                        IM_COL32(0, 0, 0, 255), IM_COL32(0, 0, 0, 255));
            dl->AddRect(sqMin, sqMax, IM_COL32(60, 62, 72, 200));

            // Hue ring & SV square interaction
            ImGui::SetCursorScreenPos(ImVec2(center.x - outerR, center.y - outerR));
            ImGui::InvisibleButton("##CSPColorWheelHit", ImVec2(outerR * 2.0f, outerR * 2.0f));
            static int dragPart = 0; // 1 = hue ring, 2 = SV square
            if (ImGui::IsItemActivated()) {
                float dx = io.MousePos.x - center.x;
                float dy = io.MousePos.y - center.y;
                float dist = std::sqrt(dx * dx + dy * dy);
                if (dist >= innerR - 2.0f && dist <= outerR + 4.0f) dragPart = 1;
                else if (io.MousePos.x >= sqMin.x && io.MousePos.x <= sqMax.x &&
                         io.MousePos.y >= sqMin.y && io.MousePos.y <= sqMax.y) dragPart = 2;
                else dragPart = 0;
            }
            if (!ImGui::IsItemActive()) dragPart = 0;
            if (ImGui::IsItemActive() && dragPart == 1) {
                float ang = std::atan2(io.MousePos.y - center.y, io.MousePos.x - center.x);
                if (ang < 0.0f) ang += 6.2831853f;
                state.colorHue = ang * (360.0f / 6.2831853f);
                ImGui::ColorConvertHSVtoRGB(state.colorHue / 360.0f, state.colorSat, state.colorVal,
                                            state.colorSRGB[0], state.colorSRGB[1], state.colorSRGB[2]);
                state.syncColorFromSRGB();
            } else if (ImGui::IsItemActive() && dragPart == 2) {
                state.colorSat = std::clamp((io.MousePos.x - sqMin.x) / (sqMax.x - sqMin.x), 0.0f, 1.0f);
                state.colorVal = std::clamp(1.0f - (io.MousePos.y - sqMin.y) / (sqMax.y - sqMin.y), 0.0f, 1.0f);
                ImGui::ColorConvertHSVtoRGB(state.colorHue / 360.0f, state.colorSat, state.colorVal,
                                            state.colorSRGB[0], state.colorSRGB[1], state.colorSRGB[2]);
                state.syncColorFromSRGB();
            }

            // Hue marker
            float hAng = state.colorHue * (6.2831853f / 360.0f);
            float midR = (innerR + outerR) * 0.5f;
            ImVec2 hMark(center.x + std::cos(hAng) * midR, center.y + std::sin(hAng) * midR);
            dl->AddCircle(hMark, 4.5f, IM_COL32(255, 255, 255, 245), 16, 1.6f);

            // SV marker
            ImVec2 svMark(sqMin.x + state.colorSat * (sqMax.x - sqMin.x),
                          sqMax.y - state.colorVal * (sqMax.y - sqMin.y));
            dl->AddCircle(svMark, 4.5f, IM_COL32(255, 255, 255, 245), 16, 1.4f);
            dl->AddCircle(svMark, 5.5f, IM_COL32(20, 20, 24, 220), 16, 1.0f);

            // Bigger active color preview swatch + HSV readout
            ImVec2 pvMin = ImGui::GetCursorScreenPos();
            const float pvSz = 24.0f;
            ImU32 curCol = IM_COL32(
                static_cast<int>(std::clamp(state.colorSRGB[0], 0.0f, 1.0f) * 255.0f),
                static_cast<int>(std::clamp(state.colorSRGB[1], 0.0f, 1.0f) * 255.0f),
                static_cast<int>(std::clamp(state.colorSRGB[2], 0.0f, 1.0f) * 255.0f), 255);
            dl->AddRectFilled(pvMin, ImVec2(pvMin.x + pvSz, pvMin.y + pvSz), curCol, 4.0f);
            dl->AddRect(pvMin, ImVec2(pvMin.x + pvSz, pvMin.y + pvSz), IM_COL32(210, 214, 224, 220), 4.0f);
            ImGui::SetCursorScreenPos(ImVec2(pvMin.x + pvSz + 8.0f, pvMin.y + (pvSz - ImGui::GetTextLineHeight()) * 0.5f));
            ImGui::Text("H %.0f  S %.0f  V %.0f",
                        state.colorHue, state.colorSat * 100.0f, state.colorVal * 100.0f);
            ImGui::SetCursorScreenPos(ImVec2(pvMin.x, pvMin.y + pvSz + 6.0f));
            ImGui::Dummy(ImVec2(0.0f, 0.0f));

            // Color history swatches
            if (!state.colorHistory.empty()) {
                ImGui::TextDisabled("History");
                constexpr int kHistCols = 8;
                const float hSz = std::floor((innerW - (kHistCols - 1) * 3.0f) / static_cast<float>(kHistCols));
                const float sw = std::clamp(hSz, 14.0f, 22.0f);
                for (size_t hi = 0; hi < state.colorHistory.size(); ++hi) {
                    if (hi % kHistCols != 0) ImGui::SameLine(0, 3.0f);
                    const auto& hc = state.colorHistory[hi];
                    ImVec2 hMin = ImGui::GetCursorScreenPos();
                    ImU32 hCol = IM_COL32(
                        static_cast<int>(std::clamp(hc[0], 0.0f, 1.0f) * 255.0f),
                        static_cast<int>(std::clamp(hc[1], 0.0f, 1.0f) * 255.0f),
                        static_cast<int>(std::clamp(hc[2], 0.0f, 1.0f) * 255.0f), 255);
                    dl->AddRectFilled(hMin, ImVec2(hMin.x + sw, hMin.y + sw), hCol, 3.0f);
                    dl->AddRect(hMin, ImVec2(hMin.x + sw, hMin.y + sw), IM_COL32(90, 92, 104, 200), 3.0f);
                    std::string hid = std::string("##HistCol_") + std::to_string(hi);
                    if (ImGui::InvisibleButton(hid.c_str(), ImVec2(sw, sw))) {
                        state.colorSRGB[0] = hc[0];
                        state.colorSRGB[1] = hc[1];
                        state.colorSRGB[2] = hc[2];
                        state.syncColorFromSRGB();
                        ImGui::ColorConvertRGBtoHSV(state.colorSRGB[0], state.colorSRGB[1], state.colorSRGB[2],
                                                    state.colorHue, state.colorSat, state.colorVal);
                        state.colorHue *= 360.0f;
                    }
                }
            }
        }
        }
}

} // namespace canvas
