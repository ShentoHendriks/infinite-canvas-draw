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

void drawBrushEditor(StudioState& state) {
// --- BRUSH EDITOR POPUP (right-click a brush row to open) ---
if (state.showBrushEditor) {
    BrushSettings* ebPtr = nullptr;
    std::string editorTitle = "Brush Editor";
    const bool editingImported = state.brushEditorImportedIdx >= 0;
    if (editingImported &&
        state.brushEditorImportedIdx < static_cast<int>(state.importedBrushes.size())) {
        auto& imp = state.importedBrushes[static_cast<size_t>(state.brushEditorImportedIdx)];
        ebPtr = &imp.settings;
        editorTitle += " — " + imp.name;
    } else if (!editingImported && state.brushEditorPresetIdx >= 0 &&
               state.brushEditorPresetIdx < static_cast<int>(features::studioBrushPresets().size())) {
        ebPtr = &state.customPresetBrushes[static_cast<size_t>(state.brushEditorPresetIdx)];
        editorTitle += " — ";
        editorTitle += features::studioBrushPresets()[static_cast<size_t>(state.brushEditorPresetIdx)].name;
    }
    if (!ebPtr) {
        state.showBrushEditor = false;
    } else {
        ImGui::OpenPopup(editorTitle.c_str());
        const ImVec2 disp = ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowSize(ImVec2(440.0f, std::min(720.0f, std::max(320.0f, disp.y - 40.0f))),
                                 ImGuiCond_Appearing);
        ImGui::SetNextWindowPos(ImVec2(disp.x * 0.5f, disp.y * 0.5f), ImGuiCond_Appearing,
                                ImVec2(0.5f, 0.5f));
        if (ImGui::BeginPopupModal(editorTitle.c_str(), &state.showBrushEditor,
                                   ImGuiWindowFlags_NoCollapse)) {
            BrushSettings& eb = *ebPtr;
            const float innerW = ImGui::GetContentRegionAvail().x;
            ImGui::BeginChild("##BrushEditorScroll", ImVec2(0.0f, 0.0f), false);

            // Live preview: test strokes with the real engine into an offscreen grid.
            static SparseTileGrid sPreviewGrid(16);
            static BrushEngine sPreviewEngine;
            static float sPreviewPressure = 0.65f;
            static bool sPreviewDrawing = false;
            static ImVec2 sPreviewLast{-1.0f, -1.0f};
            static int sPreviewKey = -99999;
            {
                const int key = editingImported ? 10000 + state.brushEditorImportedIdx
                                                : state.brushEditorPresetIdx;
                if (sPreviewKey != key) {
                    sPreviewKey = key;
                    sPreviewGrid.clear();
                    sPreviewDrawing = false;
                }
            }
            const float prevH = 86.0f;
            const int prevW = std::max(48, static_cast<int>(innerW));
            ImVec2 pvMin = ImGui::GetCursorScreenPos();
            ImDrawList* pdl = ImGui::GetWindowDrawList();
            pdl->AddRectFilled(pvMin, ImVec2(pvMin.x + innerW, pvMin.y + prevH),
                               IM_COL32(232, 233, 238, 255), 4.0f);
            pdl->AddRect(pvMin, ImVec2(pvMin.x + innerW, pvMin.y + prevH),
                         IM_COL32(90, 94, 110, 255), 4.0f, 0, 1.0f);
            {
                const float paperL[3] = {srgbToLinear(232.0f / 255.0f),
                                         srgbToLinear(233.0f / 255.0f),
                                         srgbToLinear(238.0f / 255.0f)};
                auto toU8 = [](float lin) {
                    float s = lin <= 0.0031308f ? 12.92f * lin
                        : 1.055f * std::pow(std::max(lin, 0.0f), 1.0f / 2.4f) - 0.055f;
                    return static_cast<uint8_t>(std::clamp(s, 0.0f, 1.0f) * 255.0f);
                };
                const int tilesX = (prevW + 255) / 256;
                const int tilesY = (static_cast<int>(prevH) + 255) / 256;
                for (int ty = 0; ty < tilesY; ++ty) {
                    for (int tx = 0; tx < tilesX; ++tx) {
                        const auto* px = sPreviewGrid.getTilePixelsAny({tx, ty});
                        if (!px) continue;
                        for (int ly = 0; ly < 256; ++ly) {
                            const int gy = ty * 256 + ly;
                            if (gy >= static_cast<int>(prevH)) break;
                            int gx = tx * 256;
                            while (gx < std::min(prevW, (tx + 1) * 256)) {
                                const RGBA16F cell = (*px)[static_cast<size_t>(ly * 256 + (gx - tx * 256))];
                                float cr, cg, cb, ca;
                                cell.toLinear(cr, cg, cb, ca);
                                if (ca < 0.004f) { ++gx; continue; }
                                const uint8_t qr = toU8(cr * ca + paperL[0] * (1.0f - ca));
                                const uint8_t qg = toU8(cg * ca + paperL[1] * (1.0f - ca));
                                const uint8_t qb = toU8(cb * ca + paperL[2] * (1.0f - ca));
                                int runEnd = gx + 1;
                                while (runEnd < std::min(prevW, (tx + 1) * 256)) {
                                    const RGBA16F nc = (*px)[static_cast<size_t>(ly * 256 + (runEnd - tx * 256))];
                                    float nr, ng, nb, na;
                                    nc.toLinear(nr, ng, nb, na);
                                    if (na < 0.004f) break;
                                    if (toU8(nr * na + paperL[0] * (1.0f - na)) != qr ||
                                        toU8(ng * na + paperL[1] * (1.0f - na)) != qg ||
                                        toU8(nb * na + paperL[2] * (1.0f - na)) != qb) break;
                                    ++runEnd;
                                }
                                pdl->AddRectFilled(ImVec2(pvMin.x + gx, pvMin.y + gy),
                                                   ImVec2(pvMin.x + runEnd, pvMin.y + gy + 1),
                                                   IM_COL32(qr, qg, qb, 255));
                                gx = runEnd;
                            }
                        }
                    }
                }
            }
            if (sPreviewGrid.tileCount() == 0) {
                const char* hint = "Draw here to test the brush";
                ImVec2 hsz = ImGui::CalcTextSize(hint);
                pdl->AddText(ImVec2(pvMin.x + (innerW - hsz.x) * 0.5f,
                                    pvMin.y + (prevH - hsz.y) * 0.5f),
                             IM_COL32(120, 124, 138, 255), hint);
            }
            ImGui::SetCursorScreenPos(pvMin);
            ImGui::InvisibleButton("##BrushPreviewCanvas", ImVec2(innerW, prevH));
            const bool pvActive = ImGui::IsItemActive();
            if (ImGui::IsItemHovered() || pvActive) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            if (pvActive) {
                const ImVec2 mp = ImGui::GetIO().MousePos;
                const float lx = std::clamp(mp.x - pvMin.x, 0.0f, innerW - 1.0f);
                const float ly = std::clamp(mp.y - pvMin.y, 0.0f, prevH - 1.0f);
                BrushSettings pb = eb;
                pb.eraser = false;
                const ClipRect pclip{true, 0, 0, prevW, static_cast<int>(prevH)};
                if (!sPreviewDrawing) {
                    sPreviewDrawing = true;
                    sPreviewEngine.beginStroke({lx, ly, sPreviewPressure, 0.0f, 0.0f});
                    sPreviewEngine.stampDab(sPreviewGrid, pb, lx, ly, sPreviewPressure,
                                            0.0f, 0.0f, false, pclip);
                } else {
                    const float dx = lx - sPreviewLast.x, dy = ly - sPreviewLast.y;
                    const int steps = std::max(1, static_cast<int>(std::ceil(std::sqrt(dx * dx + dy * dy) / 2.0f)));
                    for (int i = 1; i <= steps; ++i) {
                        const float t = static_cast<float>(i) / static_cast<float>(steps);
                        const StrokeSample smp{sPreviewLast.x + dx * t, sPreviewLast.y + dy * t,
                                               sPreviewPressure, 0.0f, 0.0f};
                        sPreviewEngine.strokeTo(sPreviewGrid, pb, smp, false, pclip);
                    }
                }
                sPreviewLast = ImVec2(lx, ly);
            }
            if (sPreviewDrawing && !pvActive) {
                sPreviewEngine.endStroke();
                sPreviewDrawing = false;
            }
            ImGui::SetCursorScreenPos(ImVec2(pvMin.x, pvMin.y + prevH + 2.0f));
            {
                const float btnW = (innerW - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
                if (ImGui::Button("Pressure samples", ImVec2(btnW, 22.0f))) {
                    BrushSettings pb = eb;
                    pb.eraser = false;
                    pb.size = std::clamp(pb.size, 2.0f, 16.0f);
                    const ClipRect pclip{true, 0, 0, prevW, static_cast<int>(prevH)};
                    const float sampleP[5] = {0.12f, 0.3f, 0.5f, 0.75f, 1.0f};
                    for (int li = 0; li < 5; ++li) {
                        const float yBase = 13.0f + li * 16.0f;
                        sPreviewEngine.beginStroke({8.0f, yBase, sampleP[li], 0.0f, 0.0f});
                        for (float x = 8.0f; x <= static_cast<float>(prevW - 8); x += 2.0f) {
                            const float yy = yBase + 2.5f * std::sin((x - 8.0f) * 0.03f);
                            sPreviewEngine.strokeTo(sPreviewGrid, pb,
                                                    {x, yy, sampleP[li], 0.0f, 0.0f}, false, pclip);
                        }
                        sPreviewEngine.endStroke();
                    }
                }
                ImGui::SameLine();
                if (ImGui::Button("Clear preview", ImVec2(btnW, 22.0f))) {
                    sPreviewGrid.clear();
                    sPreviewDrawing = false;
                }
            }
            {
                float tpPct = sPreviewPressure * 100.0f;
                if (minimalFilledSlider("Test pressure", &tpPct, 5.0f, 100.0f, innerW, "%.0f%%")) {
                    sPreviewPressure = tpPct / 100.0f;
                }
            }

            // Sensitivity curve editor (drag the middle points).
            ImGui::TextDisabled("PRESSURE CURVE");
            {
                const float graphH = 92.0f;
                ImVec2 gMin = ImGui::GetCursorScreenPos();
                ImDrawList* gdl = ImGui::GetWindowDrawList();
                gdl->AddRectFilled(gMin, ImVec2(gMin.x + innerW, gMin.y + graphH),
                                   IM_COL32(34, 36, 44, 255), 4.0f);
                const float gx0 = gMin.x + 7.0f, gy0 = gMin.y + 7.0f;
                const float gw = innerW - 14.0f, gh = graphH - 14.0f;
                auto toGraph = [&](float x, float y) {
                    return ImVec2(gx0 + std::clamp(x, 0.0f, 1.0f) * gw,
                                  gy0 + (1.0f - std::clamp(y, 0.0f, 1.0f)) * gh);
                };
                for (float f = 0.25f; f < 1.0f; f += 0.25f) {
                    gdl->AddLine(toGraph(f, 0.0f), toGraph(f, 1.0f), IM_COL32(70, 74, 88, 160), 1.0f);
                    gdl->AddLine(toGraph(0.0f, f), toGraph(1.0f, f), IM_COL32(70, 74, 88, 160), 1.0f);
                }
                gdl->AddLine(toGraph(0.0f, 0.0f), toGraph(1.0f, 1.0f), IM_COL32(120, 126, 142, 120), 1.0f);
                if (!eb.pressureCurveActive) {
                    ImVec2 prev = toGraph(0.0f, 0.0f);
                    for (int i = 1; i <= 24; ++i) {
                        const float x = i / 24.0f;
                        const float y = std::pow(x, std::clamp(eb.pressureGamma, 0.35f, 3.0f));
                        ImVec2 cur = toGraph(x, y);
                        gdl->AddLine(prev, cur, IM_COL32(96, 165, 250, 220), 1.5f);
                        prev = cur;
                    }
                } else {
                    for (size_t i = 1; i < eb.pressureCurve.size(); ++i) {
                        gdl->AddLine(toGraph(eb.pressureCurve[i - 1][0], eb.pressureCurve[i - 1][1]),
                                     toGraph(eb.pressureCurve[i][0], eb.pressureCurve[i][1]),
                                     IM_COL32(64, 156, 255, 255), 2.0f);
                    }
                }
                for (size_t i = 0; i < eb.pressureCurve.size(); ++i) {
                    const bool endpoint = (i == 0 || i + 1 == eb.pressureCurve.size());
                    const ImVec2 pt = toGraph(eb.pressureCurve[i][0], eb.pressureCurve[i][1]);
                    gdl->AddCircleFilled(pt, endpoint ? 3.5f : 5.0f,
                                         endpoint ? IM_COL32(150, 156, 170, 255)
                                                  : IM_COL32(64, 156, 255, 255));
                }
                ImGui::SetCursorScreenPos(gMin);
                ImGui::InvisibleButton("##PressureCurve", ImVec2(innerW, graphH));
                static int sDragPt = -1;
                if (ImGui::IsItemActive()) {
                    const ImVec2 mp = ImGui::GetIO().MousePos;
                    if (sDragPt < 0) {
                        float bestD2 = 144.0f;
                        for (size_t i = 1; i + 1 < eb.pressureCurve.size(); ++i) {
                            const ImVec2 pt = toGraph(eb.pressureCurve[i][0],
                                                      eb.pressureCurve[i][1]);
                            const float dx = mp.x - pt.x, dy = mp.y - pt.y;
                            const float d2 = dx * dx + dy * dy;
                            if (d2 < bestD2) { bestD2 = d2; sDragPt = static_cast<int>(i); }
                        }
                    }
                    if (sDragPt >= 0) {
                        auto& pts = eb.pressureCurve;
                        const float lo = pts[static_cast<size_t>(sDragPt - 1)][0] + 0.03f;
                        const float hi = pts[static_cast<size_t>(sDragPt + 1)][0] - 0.03f;
                        pts[static_cast<size_t>(sDragPt)][0] =
                            std::clamp((mp.x - gx0) / gw, lo, hi);
                        pts[static_cast<size_t>(sDragPt)][1] =
                            std::clamp(1.0f - (mp.y - gy0) / gh, 0.0f, 1.0f);
                        eb.pressureCurveActive = true;
                    }
                } else {
                    sDragPt = -1;
                }
                if (ImGui::IsItemHovered() || ImGui::IsItemActive())
                    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                ImGui::SetCursorScreenPos(ImVec2(gMin.x, gMin.y + graphH + 2.0f));
                // Reset truly flattens the curve: identity points, curve active,
                // gamma back to 1 — pressure passes through unchanged (flat line).
                if (ImGui::Button("Reset curve to flat line", ImVec2(innerW, 20.0f))) {
                    eb.pressureCurveActive = true;
                    eb.pressureGamma = 1.0f;
                    for (size_t i = 0; i < eb.pressureCurve.size(); ++i) {
                        const float x = static_cast<float>(i) / 4.0f;
                        eb.pressureCurve[i][0] = x;
                        eb.pressureCurve[i][1] = x;
                    }
                }
                if (!eb.pressureCurveActive) {
                    float g = eb.pressureGamma;
                    if (minimalFilledSlider("Pressure Î³", &g, 0.35f, 3.0f, innerW, "%.2f")) {
                        eb.pressureGamma = g;
                    }
                }
            }

            // Advanced brush settings.
            {
                float flowPct = eb.flow * 100.0f;
                if (minimalFilledSlider("Flow", &flowPct, 1.0f, 100.0f, innerW, "%.0f%%"))
                    eb.flow = flowPct / 100.0f;
                float scatPct = eb.scatter * 100.0f;
                if (minimalFilledSlider("Scatter", &scatPct, 0.0f, 200.0f, innerW, "%.0f%%"))
                    eb.scatter = scatPct / 100.0f;
                float ang = eb.angleDeg;
                if (minimalFilledSlider("Angle", &ang, -180.0f, 180.0f, innerW, "%.0fÂ°"))
                    eb.angleDeg = ang;
                float rndPct = eb.roundness * 100.0f;
                if (minimalFilledSlider("Roundness", &rndPct, 10.0f, 100.0f, innerW, "%.0f%%"))
                    eb.roundness = rndPct / 100.0f;
                float jitPct = eb.sizeJitter * 100.0f;
                if (minimalFilledSlider("Size jitter", &jitPct, 0.0f, 50.0f, innerW, "%.0f%%"))
                    eb.sizeJitter = jitPct / 100.0f;
                float rotPct = eb.randomRotation * 100.0f;
                if (minimalFilledSlider("Random rotation", &rotPct, 0.0f, 100.0f, innerW, "%.0f%%"))
                    eb.randomRotation = rotPct / 100.0f;
                float dirPct = eb.directionRotation * 100.0f;
                if (minimalFilledSlider("Follow stroke direction", &dirPct, -100.0f, 100.0f, innerW, "%.0f%%"))
                    eb.directionRotation = dirPct / 100.0f;
                float taperPx = eb.taperInPx;
                if (minimalFilledSlider("Start taper length", &taperPx, 0.0f, 400.0f, innerW, "%.0fpx"))
                    eb.taperInPx = taperPx;
                if (eb.taperInPx > 0.0f) {
                    float taperPct = eb.taperRatio * 100.0f;
                    if (minimalFilledSlider("Start taper size", &taperPct, 5.0f, 100.0f, innerW, "%.0f%%"))
                        eb.taperRatio = taperPct / 100.0f;
                }
                float taperOutPxV = eb.taperOutPx;
                if (minimalFilledSlider("End taper length", &taperOutPxV, 0.0f, 400.0f, innerW, "%.0fpx"))
                    eb.taperOutPx = taperOutPxV;
                if (eb.taperOutPx > 0.0f) {
                    float taperOutPct = eb.taperOutRatio * 100.0f;
                    if (minimalFilledSlider("End taper size", &taperOutPct, 5.0f, 100.0f, innerW, "%.0f%%"))
                        eb.taperOutRatio = taperOutPct / 100.0f;
                }

                auto toggleRow = [&](const char* label, bool& value) {
                    if (value) {
                        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.149f, 0.502f, 0.922f, 1.0f));
                        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.98f, 0.98f, 0.99f, 1.0f));
                    }
                    if (ImGui::Button(label, ImVec2(innerW, 22.0f))) value = !value;
                    if (value) ImGui::PopStyleColor(2);
                };
                toggleRow(eb.pressureSize ? "Pressure for size: ON" : "Pressure for size: OFF",
                          eb.pressureSize);
                toggleRow(eb.pressureOpacity ? "Pressure for opacity: ON" : "Pressure for opacity: OFF",
                          eb.pressureOpacity);
                toggleRow(eb.blendByDarken ? "Cap build-up at opacity: ON" : "Cap build-up at opacity: OFF",
                          eb.blendByDarken);
                toggleRow(eb.tiltAngle ? "Angle follows pen tilt: ON" : "Angle follows pen tilt: OFF",
                          eb.tiltAngle);
                toggleRow(eb.barrelAngle ? "Angle follows barrel roll: ON" : "Angle follows barrel roll: OFF",
                          eb.barrelAngle);
                toggleRow(eb.initialDirection ? "Angle from stroke start: ON" : "Angle from stroke start: OFF",
                          eb.initialDirection);
                toggleRow(eb.tiltSize ? "Size from pen tilt: ON" : "Size from pen tilt: OFF",
                          eb.tiltSize);
                toggleRow(eb.tiltRoundness ? "Roundness from pen tilt: ON" : "Roundness from pen tilt: OFF",
                          eb.tiltRoundness);
                toggleRow(eb.patternSequential ? "Pattern tips in order: ON" : "Pattern tips in order: OFF",
                          eb.patternSequential);
                {
                    const char* sweepLabel = eb.angleSweep == 1 ? "Angle sweep by pressure: ON"
                        : eb.angleSweep == 2 ? "Angle sweep by wheel: ON" : "Angle sweep: OFF";
                    const bool sweepWasOn = eb.angleSweep != 0;
                    if (sweepWasOn) {
                        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.149f, 0.502f, 0.922f, 1.0f));
                        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.98f, 0.98f, 0.99f, 1.0f));
                    }
                    if (ImGui::Button(sweepLabel, ImVec2(innerW, 22.0f))) {
                        // Cycle Off -> Pressure -> Wheel -> Off.
                        eb.angleSweep = (eb.angleSweep + 1) % 3;
                    }
                    if (sweepWasOn) ImGui::PopStyleColor(2);
                    if (eb.angleSweep != 0) {
                        float sweepMinPct = eb.angleSweepMin * 100.0f;
                        if (minimalFilledSlider("Sweep minimum", &sweepMinPct, 0.0f, 100.0f, innerW, "%.0f%%"))
                            eb.angleSweepMin = sweepMinPct / 100.0f;
                    }
                }

                float psMin = eb.pressureSizeMin * 100.0f;
                if (minimalFilledSlider("Size at light press", &psMin, 1.0f, 100.0f, innerW, "%.0f%%"))
                    eb.pressureSizeMin = psMin / 100.0f;
                float psMax = eb.pressureSizeMax * 100.0f;
                if (minimalFilledSlider("Size at full press", &psMax, 10.0f, 100.0f, innerW, "%.0f%%"))
                    eb.pressureSizeMax = psMax / 100.0f;
                float poMin = eb.pressureOpacityMin * 100.0f;
                if (minimalFilledSlider("Opacity at light press", &poMin, 0.0f, 100.0f, innerW, "%.0f%%"))
                    eb.pressureOpacityMin = poMin / 100.0f;
                float poMax = eb.pressureOpacityMax * 100.0f;
                if (minimalFilledSlider("Opacity at full press", &poMax, 10.0f, 100.0f, innerW, "%.0f%%"))
                    eb.pressureOpacityMax = poMax / 100.0f;
                if (eb.texture) {
                    float texPct = eb.textureDepthPct;
                    if (minimalFilledSlider("Texture depth", &texPct, 0.0f, 100.0f, innerW, "%.0f%%"))
                        eb.textureDepthPct = texPct;
                }
            }

            ImGui::EndChild();
            if (ImGui::Button("Done", ImVec2(innerW, 24.0f))) {
                state.showBrushEditor = false;
                ImGui::CloseCurrentPopup();
            }
            // Keep the live brush in sync when editing the active brush.
            const bool isActiveTarget = editingImported
                ? (state.activeImportedBrushIdx == state.brushEditorImportedIdx)
                : (state.activePresetIdx == state.brushEditorPresetIdx);
            if (isActiveTarget) {
                const float cr = state.brush.colorR;
                const float cg = state.brush.colorG;
                const float cb = state.brush.colorB;
                state.brush = eb;
                state.brush.colorR = cr;
                state.brush.colorG = cg;
                state.brush.colorB = cb;
            }
            if (editingImported) state.brushLibraryDirty = true;
            ImGui::EndPopup();
        }
    }
}

}

} // namespace canvas
