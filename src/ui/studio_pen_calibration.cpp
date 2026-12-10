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

void drawPenCalibration(StudioState& state) {
// --- PEN CALIBRATION POPUP (File > Calibrate Sensitivity...) ---
// Captures raw tablet pressure at the softest / usual / hardest comfortable
// touch, derives one global mapping (canvas::calibratePenFromSamples), and
// applies it before every brush's own pressure curve, so the result works
// for all brushes. Sliders allow manual fine-tuning of the same anchors.
if (state.showPenCalibration) {
    static std::vector<float> sSoftSamples, sUsualSamples, sHardSamples;
    static float sLastSampledRaw = -1.0f;
    static int sCalStage = 0; // 0 softest, 1 usual, 2 hardest
    static float sCalSoftPct = 5.0f, sCalUsualPct = 30.0f, sCalHardPct = 70.0f;
    static SparseTileGrid sCalGrid(16);
    static BrushEngine sCalEngine;
    static PenCalibration sCalBefore; // snapshot at dialog open ("old" calibration)
    static bool sCalShowOld = false;  // pad draws through old vs new mapping
    static bool sCalDrawing = false;
    static ImVec2 sCalLast{-1.0f, -1.0f};
    static bool sCalWasOpen = false;
    if (!sCalWasOpen) {
        sCalWasOpen = true;
        sSoftSamples.clear();
        sUsualSamples.clear();
        sHardSamples.clear();
        sLastSampledRaw = -1.0f;
        sCalStage = 0;
        sCalGrid.clear();
        sCalShowOld = false;
        sCalBefore = state.penCalibration;
        sCalDrawing = false;
        const PenCalibration init = sanitizePenCalibration(state.penCalibration);
        sCalSoftPct = init.soft * 100.0f;
        sCalUsualPct = init.usual * 100.0f;
        sCalHardPct = init.hard * 100.0f;
    }

    ImGui::OpenPopup("Calibrate Sensitivity##PenCal");
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowSize(ImVec2(460.0f, std::min(660.0f, std::max(380.0f, disp.y - 40.0f))),
                             ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(ImVec2(disp.x * 0.5f, disp.y * 0.5f), ImGuiCond_Appearing,
                            ImVec2(0.5f, 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    if (ImGui::BeginPopupModal("Calibrate Sensitivity##PenCal", &state.showPenCalibration,
                               ImGuiWindowFlags_NoCollapse)) {
        const float innerW = ImGui::GetContentRegionAvail().x;
        const PenCalibration cur = sanitizePenCalibration(state.penCalibration);
        if (cur.calibrated) {
            ImGui::Text("Current sensitivity: calibrated");
            ImGui::TextDisabled("Soft %.0f%% -> 6%% - Usual %.0f%% -> 38%% - Hardest %.0f%% -> 90%%",
                                cur.soft * 100.0f, cur.usual * 100.0f, cur.hard * 100.0f);
            ImGui::TextDisabled("Gain at usual touch: x%.2f (before per-brush curves)",
                                penCalibrationGainAtUsual(state.penCalibration));
        } else {
            ImGui::Text("Current sensitivity: default (uncalibrated)");
            ImGui::TextDisabled("Raw tablet pressure is used as-is; each brush's own curve still applies.");
        }
        {
            char liveBuf[176];
            std::snprintf(liveBuf, sizeof(liveBuf),
                          "Live learning: %u real-stroke samples Â· strength %.0f%%%s",
                          state.penUsageCount,
                          cur.calibrated ? cur.strength * 100.0f : 0.0f,
                          cur.calibrated ? "" : " (auto-calibrates as you draw)");
            ImGui::TextDisabled("%s", liveBuf);
        }
        if (state.hasPenPressure) {
            ImGui::TextDisabled("Pen now: raw %.0f%% -> mapped %.0f%%",
                                state.penRawPressure * 100.0f,
                                mapCalibratedPressure(state.penCalibration, state.penRawPressure) * 100.0f);
        } else {
            ImGui::TextDisabled("No pen pressure seen yet - draw with your stylus below (mouse = full pressure).");
        }

        ImGui::Separator();
        ImGui::TextDisabled("Draw each stage below, then apply.");

        // Stage selector showing each stage's average drawn pressure.
        const char* stageNames[3] = {"Softest", "Usual", "Hardest"};
        auto stageSamples = [&](int s) -> const std::vector<float>& {
            return s == 0 ? sSoftSamples : (s == 1 ? sUsualSamples : sHardSamples);
        };
        const float stageBtnW = (innerW - ImGui::GetStyle().ItemSpacing.x * 2.0f) / 3.0f;
        for (int s = 0; s < 3; ++s) {
            if (s > 0) ImGui::SameLine();
            if (sCalStage == s) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.149f, 0.502f, 0.922f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.98f, 0.98f, 0.99f, 1.0f));
            }
            char stageLabel[64];
            const auto& vec = stageSamples(s);
            if (vec.empty()) {
                std::snprintf(stageLabel, sizeof(stageLabel), "%s", stageNames[s]);
            } else {
                std::snprintf(stageLabel, sizeof(stageLabel), "%s %.0f%%", stageNames[s],
                              pen_calibration_detail::averageOf(vec, 0.0f) * 100.0f);
            }
            if (ImGui::Button(stageLabel, ImVec2(stageBtnW, 24.0f))) {
                // Fresh start: clicking a stage clears the pad and that
                // stage's samples so it can be drawn again from scratch.
                sCalStage = s;
                if (sCalDrawing) { sCalEngine.endStroke(); sCalDrawing = false; }
                sCalGrid.clear();
                if (s == 0) sSoftSamples.clear();
                else if (s == 1) sUsualSamples.clear();
                else sHardSamples.clear();
                sLastSampledRaw = -1.0f;
            }
            if (sCalStage == s) ImGui::PopStyleColor(2);
        }
        const char* stageHints[3] = {
            "Draw a line with your lightest comfortable touch - the faintest line you'd still use.",
            "Draw a line with your normal, relaxed writing pressure.",
            "Draw a line pressing as hard as you comfortably would for a full dark stroke."};
        ImGui::TextWrapped("%s", stageHints[sCalStage]);
        {
            const auto& sel = stageSamples(sCalStage);
            if (!sel.empty()) {
                ImGui::TextDisabled("Selected stage average: %.0f%% pressure (%zu samples, updates as you draw)",
                                    pen_calibration_detail::averageOf(sel, 0.0f) * 100.0f, sel.size());
            } else {
                ImGui::TextDisabled("Selected stage: no samples yet - draw in the pad below.");
            }
        }

        // Candidate anchors (driven live by stage averages + graph drags).
        PenCalibration candidate;
        candidate.calibrated = true;
        candidate.soft = sCalSoftPct / 100.0f;
        candidate.usual = sCalUsualPct / 100.0f;
        candidate.hard = sCalHardPct / 100.0f;
        candidate = sanitizePenCalibration(candidate);

        // --- Sensitivity graph (CSP-style): x = raw pressure, y = mapped output.
        // Blue = candidate curve (live from stage samples), grey = old
        // calibration, faint diagonal = identity. Colored dots are the drawn
        // samples (blue soft / orange usual / red hardest); the white dot is
        // the pen right now. Anchor points drag horizontally to retune.
        {
            const float graphH = 148.0f;
            ImVec2 gMin = ImGui::GetCursorScreenPos();
            ImDrawList* gdl = ImGui::GetWindowDrawList();
            const float gx0 = gMin.x + 30.0f, gy0 = gMin.y + 10.0f;
            const float gw = innerW - 42.0f, gh = graphH - 32.0f;
            auto toGraph = [&](float x, float y) {
                return ImVec2(gx0 + std::clamp(x, 0.0f, 1.0f) * gw,
                              gy0 + (1.0f - std::clamp(y, 0.0f, 1.0f)) * gh);
            };
            gdl->AddRectFilled(gMin, ImVec2(gMin.x + innerW, gMin.y + graphH),
                               IM_COL32(27, 29, 35, 255), 6.0f);
            gdl->AddRect(gMin, ImVec2(gMin.x + innerW, gMin.y + graphH),
                         IM_COL32(58, 62, 72, 255), 6.0f, 0, 1.0f);
            for (float f = 0.25f; f < 1.0f; f += 0.25f) {
                const ImVec2 vx = toGraph(f, 0.0f), hy = toGraph(0.0f, f);
                gdl->AddLine(ImVec2(vx.x, gy0), ImVec2(vx.x, gy0 + gh), IM_COL32(255, 255, 255, 16), 1.0f);
                gdl->AddLine(ImVec2(gx0, hy.y), ImVec2(gx0 + gw, hy.y), IM_COL32(255, 255, 255, 16), 1.0f);
            }
            gdl->AddLine(toGraph(0.0f, 0.0f), toGraph(1.0f, 1.0f), IM_COL32(255, 255, 255, 60), 1.0f);
            gdl->AddText(ImVec2(gx0, gy0 + gh + 3.0f), IM_COL32(150, 156, 170, 220), "Raw 0%");
            gdl->AddText(ImVec2(gx0 + gw - 52.0f, gy0 + gh + 3.0f), IM_COL32(150, 156, 170, 220), "Raw 100%");
            gdl->AddText(ImVec2(gMin.x + 6.0f, gy0), IM_COL32(150, 156, 170, 220), "Out");
            auto drawCurve = [&](const PenCalibration& c, ImU32 col, float thick) {
                const PenCalibration s = sanitizePenCalibration(c);
                const float xs[5] = {0.0f, s.soft, s.usual, s.hard, 1.0f};
                const float ys[5] = {0.0f, 0.10f, 0.50f, 0.98f, 1.0f};
                ImVec2 pts[5];
                for (int i = 0; i < 5; ++i) pts[i] = toGraph(xs[i], ys[i]);
                gdl->AddPolyline(pts, 5, col, 0, thick);
            };
            if (sCalBefore.calibrated) {
                drawCurve(sCalBefore, IM_COL32(148, 155, 168, 220), 1.5f);
            }
            // Sample dots (through the candidate curve), live as you draw.
            const ImU32 stageCols[3] = {IM_COL32(133, 182, 255, 190), IM_COL32(64, 156, 255, 220),
                                        IM_COL32(176, 216, 255, 210)};
            for (int s = 0; s < 3; ++s) {
                const auto& vec = stageSamples(s);
                const size_t step = std::max<size_t>(1, vec.size() / 250);
                const float rDot = (s == sCalStage) ? 2.3f : 1.4f;
                for (size_t i = 0; i < vec.size(); i += step) {
                    const float raw = vec[i];
                    gdl->AddCircleFilled(toGraph(raw, mapCalibratedPressure(candidate, raw)),
                                         rDot, stageCols[s]);
                }
            }
            drawCurve(candidate, IM_COL32(64, 156, 255, 255), 2.5f);
            // Anchor points (draggable along x) + live pen dot.
            const float anchorX[3] = {candidate.soft, candidate.usual, candidate.hard};
            const float anchorY[3] = {0.10f, 0.50f, 0.98f};
            const char* anchorNames[3] = {"Soft", "Usual", "Hard"};
            for (int a = 0; a < 3; ++a) {
                const ImVec2 pt = toGraph(anchorX[a], anchorY[a]);
                gdl->AddCircleFilled(pt, 5.0f, IM_COL32(64, 156, 255, 255));
                gdl->AddCircle(pt, 5.0f, IM_COL32(20, 20, 24, 255), 16, 1.2f);
                char aBuf[40];
                std::snprintf(aBuf, sizeof(aBuf), "%s %.0f%%", anchorNames[a], anchorX[a] * 100.0f);
                const float labelY = anchorY[a] > 0.9f ? pt.y + 8.0f : pt.y - 16.0f;
                gdl->AddText(ImVec2(std::clamp(pt.x - 22.0f, gx0, gx0 + gw - 60.0f), labelY),
                             IM_COL32(232, 236, 245, 235), aBuf);
            }
            if (state.hasPenPressure) {
                const ImVec2 pt = toGraph(state.penRawPressure,
                                          mapCalibratedPressure(candidate, state.penRawPressure));
                gdl->AddCircleFilled(pt, 3.5f, IM_COL32(255, 255, 255, 255));
                gdl->AddCircle(pt, 3.5f, IM_COL32(20, 20, 24, 255), 16, 1.2f);
            }
            ImGui::SetCursorScreenPos(gMin);
            ImGui::InvisibleButton("##PenCalGraph", ImVec2(innerW, graphH));
            static int sDragAnchor = -1;
            if (ImGui::IsItemActive()) {
                const ImVec2 mp = ImGui::GetIO().MousePos;
                if (sDragAnchor < 0) {
                    float bestD2 = 196.0f;
                    for (int a = 0; a < 3; ++a) {
                        const ImVec2 pt = toGraph(anchorX[a], anchorY[a]);
                        const float dx = mp.x - pt.x, dy = mp.y - pt.y;
                        const float d2 = dx * dx + dy * dy;
                        if (d2 < bestD2) { bestD2 = d2; sDragAnchor = a; }
                    }
                }
                if (sDragAnchor >= 0) {
                    const float pct = std::clamp((mp.x - gx0) / gw * 100.0f, 0.0f, 100.0f);
                    if (sDragAnchor == 0) sCalSoftPct = std::clamp(pct, 2.0f, sCalUsualPct - 3.0f);
                    else if (sDragAnchor == 1) sCalUsualPct = std::clamp(pct, sCalSoftPct + 3.0f, sCalHardPct - 3.0f);
                    else sCalHardPct = std::clamp(pct, sCalUsualPct + 3.0f, 100.0f);
                }
            } else {
                sDragAnchor = -1;
            }
            if (ImGui::IsItemHovered() || ImGui::IsItemActive())
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            ImGui::SetCursorScreenPos(ImVec2(gMin.x, gMin.y + graphH + 2.0f));
            ImGui::TextDisabled("Soft %.0f%% -> 6%% - Usual %.0f%% -> 38%% - Hardest %.0f%% -> 90%% (drag the blue points)",
                                candidate.soft * 100.0f, candidate.usual * 100.0f, candidate.hard * 100.0f);
        }

        // Single test canvas with an Old/New toggle: strokes draw through
        // the old (snapshot at dialog open) or new (candidate) calibration;
        // switching clears the pad so the same stroke can be redrawn and
        // compared under the other mapping.
        const float padH = 104.0f;
        const int padW = std::max(48, static_cast<int>(innerW));
        const int padHi = static_cast<int>(padH);
        {
            const float togW = (innerW - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
            auto clearPad = [&]() {
                if (sCalDrawing) { sCalEngine.endStroke(); sCalDrawing = false; }
                sCalGrid.clear();
            };
            auto toggleBtn = [&](const char* label, bool active) -> bool {
                if (active) {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.149f, 0.502f, 0.922f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.98f, 0.98f, 0.99f, 1.0f));
                }
                const bool clicked = ImGui::Button(label, ImVec2(togW, 24.0f));
                if (active) ImGui::PopStyleColor(2);
                return clicked;
            };
            const PenCalibration beforeCal = sanitizePenCalibration(sCalBefore);
            char oldLabel[72];
            if (beforeCal.calibrated) {
                std::snprintf(oldLabel, sizeof(oldLabel), "Old calibration (usual %.0f%%)", beforeCal.usual * 100.0f);
            } else {
                std::snprintf(oldLabel, sizeof(oldLabel), "Old calibration (raw)");
            }
            if (toggleBtn(oldLabel, sCalShowOld)) { sCalShowOld = true; clearPad(); }
            ImGui::SameLine();
            char newLabel[72];
            std::snprintf(newLabel, sizeof(newLabel), "New calibration (usual %.0f%%)", candidate.usual * 100.0f);
            if (toggleBtn(newLabel, !sCalShowOld)) { sCalShowOld = false; clearPad(); }
            ImGui::TextDisabled("Drawing with: %s - draw the same stroke in both modes to compare",
                                sCalShowOld ? "Old calibration" : "New calibration");
        }
        ImVec2 pvMin = ImGui::GetCursorScreenPos();
        ImDrawList* pdl = ImGui::GetWindowDrawList();
        pdl->AddRectFilled(pvMin, ImVec2(pvMin.x + innerW, pvMin.y + padH),
                           IM_COL32(232, 233, 238, 255), 4.0f);
        pdl->AddRect(pvMin, ImVec2(pvMin.x + innerW, pvMin.y + padH),
                     IM_COL32(72, 76, 88, 255), 6.0f, 0, 1.0f);
        {
            const float paperL[3] = {srgbToLinear(232.0f / 255.0f), srgbToLinear(233.0f / 255.0f),
                                     srgbToLinear(238.0f / 255.0f)};
            auto toU8 = [](float lin) {
                float s = lin <= 0.0031308f ? 12.92f * lin
                                              : 1.055f * std::pow(std::max(lin, 0.0f), 1.0f / 2.4f) - 0.055f;
                return static_cast<uint8_t>(std::clamp(s, 0.0f, 1.0f) * 255.0f);
            };
            auto renderGrid = [&](const SparseTileGrid& grid, ImVec2 mn) {
                const int tilesX = (padW + 255) / 256;
                const int tilesY = (padHi + 255) / 256;
                for (int ty = 0; ty < tilesY; ++ty) {
                    for (int tx = 0; tx < tilesX; ++tx) {
                        const auto* px = grid.getTilePixelsAny({tx, ty});
                        if (!px) continue;
                        for (int ly = 0; ly < 256; ++ly) {
                            const int gy = ty * 256 + ly;
                            if (gy >= padHi) break;
                            for (int gx = tx * 256; gx < std::min(padW, (tx + 1) * 256); ++gx) {
                                const RGBA16F cell = (*px)[static_cast<size_t>(ly * 256 + (gx - tx * 256))];
                                float cr, cg, cb, ca;
                                cell.toLinear(cr, cg, cb, ca);
                                if (ca < 0.004f) continue;
                                pdl->AddRectFilled(
                                    ImVec2(mn.x + gx, mn.y + gy),
                                    ImVec2(mn.x + gx + 1.0f, mn.y + gy + 1.0f),
                                    IM_COL32(toU8(cr * ca + paperL[0] * (1.0f - ca)),
                                             toU8(cg * ca + paperL[1] * (1.0f - ca)),
                                             toU8(cb * ca + paperL[2] * (1.0f - ca)), 255));
                            }
                        }
                    }
                }
            };
            renderGrid(sCalGrid, pvMin);
        }
        if (sCalGrid.tileCount() == 0) {
            const char* hint = "Draw here with your pen";
            ImVec2 hsz = ImGui::CalcTextSize(hint);
            pdl->AddText(ImVec2(pvMin.x + (innerW - hsz.x) * 0.5f,
                                pvMin.y + (padH - hsz.y) * 0.5f),
                         IM_COL32(120, 124, 138, 255), hint);
        }
        ImGui::SetCursorScreenPos(pvMin);
        ImGui::InvisibleButton("##PenCalibrationPad", ImVec2(innerW, padH));
        const bool pvActive = ImGui::IsItemActive();
        if (ImGui::IsItemHovered() || pvActive) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (pvActive) {
            const ImVec2 mp = ImGui::GetIO().MousePos;
            const float lx = std::clamp(mp.x - pvMin.x, 0.0f, innerW - 1.0f);
            const float ly = std::clamp(mp.y - pvMin.y, 0.0f, padH - 1.0f);
            const float rawP = state.hasPenPressure ? state.penRawPressure : 1.0f;
            const float mappedP = mapCalibratedPressure(sCalShowOld ? sCalBefore : candidate, rawP);
            if (state.hasPenPressure && std::abs(rawP - sLastSampledRaw) > 0.002f) {
                sLastSampledRaw = rawP;
                std::vector<float>& stageVec = sCalStage == 0   ? sSoftSamples
                                               : sCalStage == 1 ? sUsualSamples
                                                                : sHardSamples;
                stageVec.push_back(rawP);
                // Live: the selected stage's anchor (graph point) follows
                // the robust average of what has been drawn in that stage.
                float& sliderPct =
                    sCalStage == 0 ? sCalSoftPct : (sCalStage == 1 ? sCalUsualPct : sCalHardPct);
                if (stageVec.size() >= 3) {
                    sliderPct = pen_calibration_detail::robustStageAverage(stageVec, sliderPct / 100.0f) * 100.0f;
                }
            }
            BrushSettings pb = state.brush;
            pb.eraser = false;
            pb.size = std::clamp(pb.size, 3.0f, 18.0f);
            const ClipRect pclip{true, 0, 0, padW, padHi};
            if (!sCalDrawing) {
                sCalDrawing = true;
                sCalEngine.beginStroke({lx, ly, mappedP, state.lastTiltX, state.lastTiltY});
                sCalEngine.stampDab(sCalGrid, pb, lx, ly, mappedP, state.lastTiltX,
                                    state.lastTiltY, false, pclip);
            } else {
                const float dx = lx - sCalLast.x, dy = ly - sCalLast.y;
                const int steps = std::max(1, static_cast<int>(std::ceil(std::sqrt(dx * dx + dy * dy) / 2.0f)));
                for (int i = 1; i <= steps; ++i) {
                    const float t = static_cast<float>(i) / static_cast<float>(steps);
                    sCalEngine.strokeTo(sCalGrid, pb,
                                        {sCalLast.x + dx * t, sCalLast.y + dy * t, mappedP,
                                         state.lastTiltX, state.lastTiltY},
                                        false, pclip);
                }
            }
            sCalLast = ImVec2(lx, ly);
        }
        if (sCalDrawing && !pvActive) {
            sCalEngine.endStroke();
            sCalDrawing = false;
        }
        ImGui::SetCursorScreenPos(ImVec2(pvMin.x, pvMin.y + padH + 2.0f));

        const float btnHalf = (innerW - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
        if (ImGui::Button("Calibrate automatically", ImVec2(btnHalf, 26.0f))) {
            auto stageVec = [](const std::vector<float>& samples, float sliderVal) {
                if (samples.size() >= 3) return samples;
                return std::vector<float>{sliderVal, sliderVal, sliderVal};
            };
            const PenCalibration result = calibratePenFromSamples(
                stageVec(sSoftSamples, candidate.soft), stageVec(sUsualSamples, candidate.usual),
                stageVec(sHardSamples, candidate.hard));
            state.penCalibration = result;
            state.penCalibrationOptOut = false;
            state.penCalibrationDirty = true;
            state.lastPressure = mapCalibratedPressure(result, state.penRawPressure);
            sCalSoftPct = result.soft * 100.0f;
            sCalUsualPct = result.usual * 100.0f;
            sCalHardPct = result.hard * 100.0f;
            char toastBuf[128];
            std::snprintf(toastBuf, sizeof(toastBuf),
                          "Pen calibrated: usual %.0f%% -> 38%% (gain x%.2f) - applies to all brushes",
                          result.usual * 100.0f, penCalibrationGainAtUsual(result));
            state.showToast(toastBuf);
        }
        ImGui::SameLine();
        if (ImGui::Button("Reset to default", ImVec2(btnHalf, 26.0f))) {
            // True flat reset: uncalibrated (identity mapping), usage evidence
            // cleared, and live learning latched off until recalibrated — so
            // the curve stays flat instead of creeping back within a few strokes.
            state.penCalibration = PenCalibration{};
            state.penCalibrationOptOut = true;
            state.penUsageSamples.clear();
            state.penUsageCount = 0;
            state.penCalibrationDirty = true;
            state.lastPressure = mapCalibratedPressure(state.penCalibration, state.penRawPressure);
            sCalSoftPct = 5.0f;
            sCalUsualPct = 30.0f;
            sCalHardPct = 70.0f;
            state.showToast("Pen calibration reset to flat (stays off until recalibrated)");
        }
        if (ImGui::Button("Clear pad & samples", ImVec2(btnHalf, 22.0f))) {
            sCalGrid.clear();
            sSoftSamples.clear();
            sUsualSamples.clear();
            sHardSamples.clear();
            sLastSampledRaw = -1.0f;
            sCalDrawing = false;
        }
        ImGui::SameLine();
        if (ImGui::Button("Done", ImVec2(btnHalf, 22.0f))) {
            state.showPenCalibration = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::TextDisabled("Calibration maps your tablet before each brush's own curve, so it fits every brush.");
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(2);
    if (!state.showPenCalibration) sCalWasOpen = false;
}
}

} // namespace canvas
