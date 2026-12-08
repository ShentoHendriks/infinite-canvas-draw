#include "ui/studio_ui.hpp"
#include "core/half_float.hpp"
#include "features/brush_presets.hpp"
#include "features/minimap.hpp"
#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace canvas {

namespace {

void drawCanvasOverlays(const StudioState& state, const Document& doc, ImVec2 vpSize) {
    ImDrawList* bg = ImGui::GetBackgroundDrawList();
    const Camera& cam = state.camera;
    Vec2 vp{vpSize.x, vpSize.y};

    // 1. Infinite Grid / Perspective Guides
    if (state.guideMode == GuideOverlayMode::DotGrid || state.guideMode == GuideOverlayMode::SquareGrid) {
        float spacing = 64.0f;
        while (spacing * cam.zoom < 24.0f) spacing *= 2.0f;
        while (spacing * cam.zoom > 128.0f) spacing *= 0.5f;

        Vec2 tl = cam.screenToCanvas({0.0f, 0.0f}, vp);
        Vec2 tr = cam.screenToCanvas({vpSize.x, 0.0f}, vp);
        Vec2 bl = cam.screenToCanvas({0.0f, vpSize.y}, vp);
        Vec2 br = cam.screenToCanvas({vpSize.x, vpSize.y}, vp);
        float minX = std::min({tl.x, tr.x, bl.x, br.x});
        float maxX = std::max({tl.x, tr.x, bl.x, br.x});
        float minY = std::min({tl.y, tr.y, bl.y, br.y});
        float maxY = std::max({tl.y, tr.y, bl.y, br.y});

        int32_t x0 = static_cast<int32_t>(std::floor(minX / spacing));
        int32_t x1 = static_cast<int32_t>(std::ceil(maxX / spacing));
        int32_t y0 = static_cast<int32_t>(std::floor(minY / spacing));
        int32_t y1 = static_cast<int32_t>(std::ceil(maxY / spacing));

        if (state.guideMode == GuideOverlayMode::DotGrid && (x1 - x0) * (y1 - y0) <= 6000) {
            ImU32 dotCol = IM_COL32(140, 152, 175, 42);
            ImU32 originCol = IM_COL32(245, 158, 11, 95);
            for (int32_t gy = y0; gy <= y1; ++gy) {
                for (int32_t gx = x0; gx <= x1; ++gx) {
                    Vec2 sp = cam.canvasToScreen({gx * spacing, gy * spacing}, vp);
                    bool isOrigin = (gx == 0 && gy == 0);
                    bg->AddCircleFilled(ImVec2(sp.x, sp.y), isOrigin ? 3.5f : 1.3f, isOrigin ? originCol : dotCol);
                }
            }
        } else if (state.guideMode == GuideOverlayMode::SquareGrid && (x1 - x0) <= 120 && (y1 - y0) <= 120) {
            ImU32 lineCol = IM_COL32(140, 152, 175, 26);
            for (int32_t gx = x0; gx <= x1; ++gx) {
                Vec2 a = cam.canvasToScreen({gx * spacing, minY}, vp);
                Vec2 b = cam.canvasToScreen({gx * spacing, maxY}, vp);
                bg->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), lineCol, 1.0f);
            }
            for (int32_t gy = y0; gy <= y1; ++gy) {
                Vec2 a = cam.canvasToScreen({minX, gy * spacing}, vp);
                Vec2 b = cam.canvasToScreen({maxX, gy * spacing}, vp);
                bg->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), lineCol, 1.0f);
            }
        }
    } else if (state.guideMode == GuideOverlayMode::Perspective1Pt || state.guideMode == GuideOverlayMode::Perspective2Pt) {
        ImU32 perspCol = IM_COL32(96, 165, 250, 58);
        ImU32 horizonCol = IM_COL32(245, 158, 11, 90);
        Vec2 hL = cam.canvasToScreen({-4000.0f, 0.0f}, vp);
        Vec2 hR = cam.canvasToScreen({4000.0f, 0.0f}, vp);
        bg->AddLine(ImVec2(hL.x, hL.y), ImVec2(hR.x, hR.y), horizonCol, 1.2f);

        auto drawRays = [&](Vec2 vpCanvas) {
            Vec2 vpScr = cam.canvasToScreen(vpCanvas, vp);
            bg->AddCircleFilled(ImVec2(vpScr.x, vpScr.y), 4.0f, horizonCol);
            for (int i = 0; i < 16; ++i) {
                float a = (2.0f * 3.14159265f * static_cast<float>(i)) / 16.0f;
                Vec2 endScr = cam.canvasToScreen({vpCanvas.x + std::cos(a) * 3500.0f, vpCanvas.y + std::sin(a) * 3500.0f}, vp);
                bg->AddLine(ImVec2(vpScr.x, vpScr.y), ImVec2(endScr.x, endScr.y), perspCol, 1.0f);
            }
        };
        if (state.guideMode == GuideOverlayMode::Perspective1Pt) {
            drawRays({0.0f, 0.0f});
        } else {
            drawRays({-620.0f, 0.0f});
            drawRays({620.0f, 0.0f});
        }
    }

    // 2. Named Artboard Frames
    for (size_t i = 0; i < doc.artboards().size(); ++i) {
        const auto& ab = doc.artboards()[i];
        bool isActive = (static_cast<int>(i) == doc.activeArtboardIndex());

        Vec2 p0 = cam.canvasToScreen({static_cast<float>(ab.x), static_cast<float>(ab.y)}, vp);
        Vec2 p1 = cam.canvasToScreen({static_cast<float>(ab.x + ab.width), static_cast<float>(ab.y)}, vp);
        Vec2 p2 = cam.canvasToScreen({static_cast<float>(ab.x + ab.width), static_cast<float>(ab.y + ab.height)}, vp);
        Vec2 p3 = cam.canvasToScreen({static_cast<float>(ab.x), static_cast<float>(ab.y + ab.height)}, vp);

        ImU32 borderCol = ab.clipToArtboard
            ? IM_COL32(245, 158, 11, 210)
            : (isActive ? IM_COL32(148, 163, 184, 170) : IM_COL32(100, 116, 139, 105));
        float thickness = (isActive || ab.clipToArtboard) ? 1.8f : 1.1f;

        bg->AddQuad(ImVec2(p0.x, p0.y), ImVec2(p1.x, p1.y), ImVec2(p2.x, p2.y), ImVec2(p3.x, p3.y), borderCol, thickness);

        // Architectural corner registration ticks (identical outward 2.5px brackets on all 4 corners)
        const float tick = 10.0f;
        ImU32 tickCol = ab.clipToArtboard ? IM_COL32(245, 158, 11, 255) : IM_COL32(236, 239, 244, 235);
        bg->AddLine(ImVec2(p0.x - 2, p0.y - 2), ImVec2(p0.x + tick, p0.y - 2), tickCol, 2.5f);
        bg->AddLine(ImVec2(p0.x - 2, p0.y - 2), ImVec2(p0.x - 2, p0.y + tick), tickCol, 2.5f);
        bg->AddLine(ImVec2(p1.x + 2, p1.y - 2), ImVec2(p1.x - tick, p1.y - 2), tickCol, 2.5f);
        bg->AddLine(ImVec2(p1.x + 2, p1.y - 2), ImVec2(p1.x + 2, p1.y + tick), tickCol, 2.5f);
        bg->AddLine(ImVec2(p2.x + 2, p2.y + 2), ImVec2(p2.x - tick, p2.y + 2), tickCol, 2.5f);
        bg->AddLine(ImVec2(p2.x + 2, p2.y + 2), ImVec2(p2.x + 2, p2.y - tick), tickCol, 2.5f);
        bg->AddLine(ImVec2(p3.x - 2, p3.y + 2), ImVec2(p3.x + tick, p3.y + 2), tickCol, 2.5f);
        bg->AddLine(ImVec2(p3.x - 2, p3.y + 2), ImVec2(p3.x - 2, p3.y - tick), tickCol, 2.5f);

        // Label badge above top-left corner (clear of registration tick)
        char badge[128];
        std::snprintf(badge, sizeof(badge), "%s  %dx%d%s",
                      ab.name.c_str(), ab.width, ab.height, ab.clipToArtboard ? "  [CLIP]" : "");
        ImVec2 textSz = ImGui::CalcTextSize(badge);
        ImVec2 badgePos(p0.x + 12.0f, p0.y - textSz.y - 10.0f);
        bg->AddRectFilled(ImVec2(badgePos.x - 5.0f, badgePos.y - 2.0f),
                          ImVec2(badgePos.x + textSz.x + 6.0f, badgePos.y + textSz.y + 3.0f),
                          IM_COL32(20, 23, 30, 215), 4.0f);
        bg->AddText(badgePos, borderCol, badge);
    }

    // 3. Symmetry Ruler Axes
    if (state.symmetry.mode != SymmetryMode::None) {
        ImU32 symCol = IM_COL32(52, 211, 153, 150);
        Vec2 pv = cam.canvasToScreen({state.symmetry.pivotX, state.symmetry.pivotY}, vp);
        bg->AddCircle(ImVec2(pv.x, pv.y), 6.0f, symCol, 16, 1.5f);

        auto drawAxis = [&](float angle) {
            Vec2 a = cam.canvasToScreen({state.symmetry.pivotX - std::cos(angle) * 3000.0f,
                                         state.symmetry.pivotY - std::sin(angle) * 3000.0f}, vp);
            Vec2 b = cam.canvasToScreen({state.symmetry.pivotX + std::cos(angle) * 3000.0f,
                                         state.symmetry.pivotY + std::sin(angle) * 3000.0f}, vp);
            bg->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), symCol, 1.2f);
        };

        if (state.symmetry.mode == SymmetryMode::Vertical || state.symmetry.mode == SymmetryMode::Quad) {
            drawAxis(1.5707963f);
        }
        if (state.symmetry.mode == SymmetryMode::Horizontal || state.symmetry.mode == SymmetryMode::Quad) {
            drawAxis(0.0f);
        }
        if (state.symmetry.mode == SymmetryMode::Radial) {
            int n = std::clamp(state.symmetry.radialSlices, 3, 16);
            for (int i = 0; i < n; ++i) {
                drawAxis((3.14159265f * static_cast<float>(i)) / static_cast<float>(n));
            }
        }
    }

    // 4. Active Selection Outline
    ImDrawList* fg = ImGui::GetForegroundDrawList();
    if (state.selection.active) {
        ImU32 selCol = IM_COL32(245, 158, 11, 220);
        if (state.selection.lassoPoints.size() >= 3) {
            std::vector<ImVec2> pts;
            pts.reserve(state.selection.lassoPoints.size());
            for (const auto& p : state.selection.lassoPoints) {
                Vec2 s = cam.canvasToScreen(p, vp);
                pts.push_back(ImVec2(s.x, s.y));
            }
            fg->AddPolyline(pts.data(), static_cast<int>(pts.size()), selCol, ImDrawFlags_Closed, 1.8f);
        } else {
            Vec2 s0 = cam.canvasToScreen({static_cast<float>(state.selection.x), static_cast<float>(state.selection.y)}, vp);
            Vec2 s1 = cam.canvasToScreen({static_cast<float>(state.selection.x + state.selection.w), static_cast<float>(state.selection.y)}, vp);
            Vec2 s2 = cam.canvasToScreen({static_cast<float>(state.selection.x + state.selection.w), static_cast<float>(state.selection.y + state.selection.h)}, vp);
            Vec2 s3 = cam.canvasToScreen({static_cast<float>(state.selection.x), static_cast<float>(state.selection.y + state.selection.h)}, vp);
            fg->AddQuad(ImVec2(s0.x, s0.y), ImVec2(s1.x, s1.y), ImVec2(s2.x, s2.y), ImVec2(s3.x, s3.y), selCol, 1.8f);
        }

        // Live transformed bounding preview when Transform tool is active
        if (state.activeTool == ToolKind::Transform) {
            float cx = static_cast<float>(state.selection.x) + static_cast<float>(state.selection.w) * 0.5f;
            float cy = static_cast<float>(state.selection.y) + static_cast<float>(state.selection.h) * 0.5f;
            float hw = static_cast<float>(state.selection.w) * 0.5f * state.transformScale;
            float hh = static_cast<float>(state.selection.h) * 0.5f * state.transformScale;
            float rad = state.transformRotDeg * 3.14159265f / 180.0f;
            float c = std::cos(rad), s = std::sin(rad);
            auto xformCorner = [&](float lx, float ly) -> ImVec2 {
                Vec2 sc = cam.canvasToScreen({cx + state.transformDX + lx * c - ly * s,
                                              cy + state.transformDY + lx * s + ly * c}, vp);
                return ImVec2(sc.x, sc.y);
            };
            fg->AddQuad(xformCorner(-hw, -hh), xformCorner(hw, -hh), xformCorner(hw, hh), xformCorner(-hw, hh),
                        IM_COL32(56, 189, 248, 235), 2.0f);
        }
    }

    // 5. Interactive Shape / Selection Drag Preview
    if (state.isDraggingPreview) {
        ImU32 prevCol = IM_COL32(245, 158, 11, 200);
        Vec2 s0 = cam.canvasToScreen(state.dragStartCanvas, vp);
        Vec2 s1 = cam.canvasToScreen(state.dragEndCanvas, vp);
        if (state.activeTool == ToolKind::Line) {
            fg->AddLine(ImVec2(s0.x, s0.y), ImVec2(s1.x, s1.y), prevCol, 2.0f);
        } else if (state.activeTool == ToolKind::Rect || state.activeTool == ToolKind::SelectRect) {
            fg->AddRect(ImVec2(std::min(s0.x, s1.x), std::min(s0.y, s1.y)),
                        ImVec2(std::max(s0.x, s1.x), std::max(s0.y, s1.y)), prevCol, 0.0f, 0, 1.8f);
        } else if (state.activeTool == ToolKind::Ellipse) {
            ImVec2 center((s0.x + s1.x) * 0.5f, (s0.y + s1.y) * 0.5f);
            ImVec2 rad(std::abs(s1.x - s0.x) * 0.5f, std::abs(s1.y - s0.y) * 0.5f);
            fg->AddEllipse(center, rad, prevCol, 0.0f, 48, 1.8f);
        } else if (state.activeTool == ToolKind::SelectLasso && state.pendingLasso.size() >= 2) {
            std::vector<ImVec2> pts;
            for (const auto& p : state.pendingLasso) {
                Vec2 sc = cam.canvasToScreen(p, vp);
                pts.push_back(ImVec2(sc.x, sc.y));
            }
            fg->AddPolyline(pts.data(), static_cast<int>(pts.size()), prevCol, 0, 1.6f);
        }
    }
}

} // namespace

void renderStudioUI(StudioState& state,
                    Document& doc,
                    size_t gpuTiles,
                    StudioActions& actions) {
    ImGuiIO& io = ImGui::GetIO();
    drawCanvasOverlays(state, doc, io.DisplaySize);

    if (state.zenMode) {
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 168.0f, io.DisplaySize.y - 42.0f), ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(0.70f);
        ImGuiWindowFlags zenFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                    ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                    ImGuiWindowFlags_NoNav;
        if (ImGui::Begin("##ZenPill", nullptr, zenFlags)) {
            ImGui::TextDisabled("ZEN MODE  [Tab]");
        }
        ImGui::End();
        return;
    }

    // Transparent full-viewport dockspace
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::SetNextWindowViewport(vp->ID);
    ImGuiWindowFlags hostFlags = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar |
                                 ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
                                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus |
                                 ImGuiWindowFlags_NoNavFocus | ImGuiWindowFlags_NoBackground;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##StudioDockHost", nullptr, hostFlags);
    ImGui::PopStyleVar();
    ImGui::DockSpace(ImGui::GetID("StudioDockSpace"), ImVec2(0, 0), ImGuiDockNodeFlags_PassthruCentralNode);
    ImGui::End();

    // --- 1. Top Command Bar ---
    ImGui::SetNextWindowPos(ImVec2(14.0f, 12.0f), ImGuiCond_FirstUseEver);
    ImGuiWindowFlags barFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoResize;
    if (ImGui::Begin("Command Bar", nullptr, barFlags)) {
        ImGui::TextUnformatted("INFINITE CANVAS");
        ImGui::SameLine(0, 10);
        ImGui::TextDisabled("RGBA16F | %s", state.gpuDriver.c_str());
        ImGui::SameLine(0, 14);
        bool openNewConfirm = false;
        if (ImGui::Button("File")) ImGui::OpenPopup("FilePopup");
        if (ImGui::BeginPopup("FilePopup")) {
            ImGui::InputText("Project (.icdraw)", state.projectPath, sizeof(state.projectPath));
            if (ImGui::Button("Save Project (Ctrl+S)")) { actions.wantSaveProject = true; ImGui::CloseCurrentPopup(); }
            ImGui::SameLine();
            if (ImGui::Button("Load Project")) { actions.wantLoadProject = true; ImGui::CloseCurrentPopup(); }
            ImGui::Separator();
            if (ImGui::Button("New Canvas...")) { openNewConfirm = true; ImGui::CloseCurrentPopup(); }
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Export")) ImGui::OpenPopup("ExportPopup");
        if (ImGui::BeginPopup("ExportPopup")) {
            ImGui::InputText("Export File", state.exportPath, sizeof(state.exportPath));
            int fmtIdx = static_cast<int>(actions.exportFormat);
            if (ImGui::Combo("Format", &fmtIdx, "PNG 8-bit\0PNG 16-bit\0JPEG\0WebP\0")) {
                actions.exportFormat = static_cast<ExportImageFormat>(fmtIdx);
            }
            if (ImGui::Button("Export Active Artboard")) { actions.wantExportArtboard = true; ImGui::CloseCurrentPopup(); }
            if (ImGui::Button("Export All Artboards")) { actions.wantExportAllArtboards = true; ImGui::CloseCurrentPopup(); }
            if (ImGui::Button("Export Full Canvas")) { actions.wantExportFullCanvas = true; ImGui::CloseCurrentPopup(); }
            ImGui::Separator();
            ImGui::InputText("Import", state.importPath, sizeof(state.importPath));
            if (ImGui::Button("Import Image as Layer")) { actions.wantImportImage = true; ImGui::CloseCurrentPopup(); }
            ImGui::EndPopup();
        }
        ImGui::SameLine(0, 12);
        ImGui::BeginDisabled(!doc.canUndo());
        if (ImGui::Button("Undo")) actions.wantUndo = true;
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!doc.canRedo());
        if (ImGui::Button("Redo")) actions.wantRedo = true;
        ImGui::EndDisabled();

        ImGui::SameLine(0, 12);
        if (ImGui::Button("Reset (0)")) state.camera.reset();
        ImGui::SameLine();
        if (ImGui::Button("Flip H")) state.camera.flipX = !state.camera.flipX;
        ImGui::SameLine();
        ImGui::SetNextItemWidth(108.0f);
        static const char* kGuideItems[] = {"No Guide", "Dot Grid", "Square Grid", "1-Pt Persp", "2-Pt Persp"};
        int gIdx = static_cast<int>(state.guideMode);
        if (ImGui::Combo("##Guides", &gIdx, kGuideItems, IM_ARRAYSIZE(kGuideItems))) {
            state.guideMode = static_cast<GuideOverlayMode>(gIdx);
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(98.0f);
        int symIdx = static_cast<int>(state.symmetry.mode);
        if (ImGui::Combo("##Symmetry", &symIdx, "No Sym\0Mirror V\0Mirror H\0Quad Sym\0Radial\0")) {
            state.symmetry.mode = static_cast<SymmetryMode>(symIdx);
        }
        ImGui::SameLine();
        if (ImGui::Button("Zen (Tab)")) state.zenMode = true;
        ImGui::SameLine();
        if (ImGui::Button("New...")) openNewConfirm = true;
        if (openNewConfirm) ImGui::OpenPopup("ConfirmNewPopup");
        if (ImGui::BeginPopupModal("ConfirmNewPopup", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted("Clear all layers and start a fresh infinite canvas?");
            ImGui::Separator();
            if (ImGui::Button("Create New", ImVec2(110, 0))) {
                actions.wantNewDoc = true;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(90, 0))) {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }
    ImGui::End();

    // Responsive dock layout that reflows cleanly on any window resize (1280x720, 1366x768, 1440x900+)
    static ImVec2 lastDispSize(0.0f, 0.0f);
    const bool dispChanged = (std::abs(lastDispSize.x - io.DisplaySize.x) > 1.0f ||
                              std::abs(lastDispSize.y - io.DisplaySize.y) > 1.0f);
    lastDispSize = io.DisplaySize;
    const ImGuiCond dockCond = dispChanged ? ImGuiCond_Always : ImGuiCond_FirstUseEver;

    const float topY = 62.0f;
    const float bottomMargin = 54.0f;
    const float usableH = std::max(360.0f, io.DisplaySize.y - topY - bottomMargin);
    const float navReservedH = state.showMinimap ? 168.0f : 0.0f;
    const float toolsH = std::min(504.0f, std::max(240.0f, usableH - navReservedH - 12.0f));
    const float rightTopH = std::min(516.0f, usableH * 0.65f);
    const float rightBotY = topY + rightTopH + 12.0f;
    const float rightBotH = std::max(180.0f, usableH - rightTopH - 12.0f);

    // --- 2. Left Tool Strip ---
    ImGui::SetNextWindowPos(ImVec2(14.0f, topY), dockCond);
    ImGui::SetNextWindowSize(ImVec2(158.0f, toolsH), dockCond);
    if (ImGui::Begin("Tools")) {
        auto toolBtn = [&](const char* name, const char* key, ToolKind k) {
            bool active = (state.activeTool == k);
            if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_SliderGrab));
            std::string id = std::string("##tool_") + name;
            bool clicked = ImGui::Button(id.c_str(), ImVec2(-1.0f, 24.0f));
            ImVec2 rMin = ImGui::GetItemRectMin();
            ImVec2 rMax = ImGui::GetItemRectMax();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            ImU32 labelCol = active ? IM_COL32(15, 18, 24, 255) : IM_COL32(236, 239, 244, 245);
            ImU32 keyCol   = active ? IM_COL32(30, 34, 42, 220) : IM_COL32(136, 146, 164, 220);
            float textY = rMin.y + (rMax.y - rMin.y - ImGui::GetFontSize()) * 0.5f;
            dl->AddText(ImVec2(rMin.x + 10.0f, textY), labelCol, name);
            ImVec2 keySz = ImGui::CalcTextSize(key);
            dl->AddText(ImVec2(rMax.x - keySz.x - 9.0f, textY), keyCol, key);
            if (clicked) {
                state.activeTool = k;
                state.brush.eraser = (k == ToolKind::Eraser);
            }
            if (active) ImGui::PopStyleColor();
        };
        toolBtn("Brush",       "B",   ToolKind::Brush);
        toolBtn("Eraser",      "E",   ToolKind::Eraser);
        toolBtn("Eyedropper",  "I",   ToolKind::Eyedropper);
        toolBtn("Flood Fill",  "G",   ToolKind::Fill);
        ImGui::Separator();
        toolBtn("Line",        "L",   ToolKind::Line);
        toolBtn("Rectangle",   "U",   ToolKind::Rect);
        toolBtn("Ellipse",     "O",   ToolKind::Ellipse);
        if (state.activeTool == ToolKind::Rect || state.activeTool == ToolKind::Ellipse) {
            ImGui::Checkbox("Filled Shape", &state.shapeFilled);
        }
        ImGui::Separator();
        toolBtn("Select Rect", "M",   ToolKind::SelectRect);
        toolBtn("Lasso",       "W",   ToolKind::SelectLasso);
        toolBtn("Transform",   "T",   ToolKind::Transform);
        toolBtn("Text Layer",  "X",   ToolKind::Text);
        toolBtn("Pan",         "Spc", ToolKind::Pan);

        if (state.activeTool == ToolKind::Transform && state.selection.active) {
            ImGui::Separator();
            ImGui::TextDisabled("Transform");
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::DragFloat("##tdx", &state.transformDX, 1.0f, -2000.0f, 2000.0f, "dX: %.0f");
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::DragFloat("##tdy", &state.transformDY, 1.0f, -2000.0f, 2000.0f, "dY: %.0f");
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::SliderFloat("##tsc", &state.transformScale, 0.2f, 3.0f, "Scale %.2f");
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::SliderFloat("##trot", &state.transformRotDeg, -180.0f, 180.0f, "Rot %.0f");
            if (ImGui::Button("Apply", ImVec2(-1.0f, 0))) actions.wantApplyTransform = true;
            if (ImGui::Button("Clear Sel", ImVec2(-1.0f, 0))) state.selection.clear();
        }

        ImGui::Separator();
        ImGui::TextDisabled("Studio Theme");
        ImGui::SetNextItemWidth(-1.0f);
        int tIdx = static_cast<int>(state.theme);
        if (ImGui::Combo("##StudioTheme", &tIdx, "Obsidian Amber\0Graphite Cobalt\0")) {
            state.theme = static_cast<StudioThemeKind>(tIdx);
            applyStudioTheme(state.theme);
        }
        ImGui::Checkbox("Quick HUD", &state.showQuickBrushHUD);
        ImGui::Checkbox("Navigator", &state.showMinimap);
    }
    ImGui::End();

    // --- 3. Right Top: Brush & Color Panel ---
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 294.0f, topY), dockCond);
    ImGui::SetNextWindowSize(ImVec2(280.0f, rightTopH), dockCond);
    if (ImGui::Begin("Color & Brush")) {
        int cm = static_cast<int>(state.colorMode);
        if (ImGui::RadioButton("HSV Wheel", &cm, 0)) state.colorMode = ColorWheelMode::HSV;
        ImGui::SameLine();
        if (ImGui::RadioButton("OKLCH", &cm, 1)) state.colorMode = ColorWheelMode::OKLCH;

        if (state.colorMode == ColorWheelMode::HSV) {
            ImGui::SetCursorPosX((ImGui::GetContentRegionAvail().x - 140.0f) * 0.5f + 10.0f);
            ImGui::SetNextItemWidth(140.0f);
            if (ImGui::ColorPicker3("##ColorWheel", state.colorSRGB,
                                    ImGuiColorEditFlags_PickerHueWheel | ImGuiColorEditFlags_NoSidePreview |
                                    ImGuiColorEditFlags_NoSmallPreview | ImGuiColorEditFlags_NoInputs)) {
                state.syncColorFromSRGB();
            }
        } else {
            ImVec4 swatchCol(state.colorSRGB[0], state.colorSRGB[1], state.colorSRGB[2], 1.0f);
            ImGui::ColorButton("##OklchPreview", swatchCol, ImGuiColorEditFlags_NoTooltip,
                               ImVec2(ImGui::GetContentRegionAvail().x, 24.0f));
            bool ch = false;
            ch |= ImGui::SliderFloat("Lightness (L)", &state.oklch.L, 0.0f, 1.0f, "%.3f");
            ch |= ImGui::SliderFloat("Chroma (C)", &state.oklch.C, 0.0f, 0.34f, "%.3f");
            ch |= ImGui::SliderFloat("Hue (h)", &state.oklch.h, 0.0f, 360.0f, "%.0f deg");
            if (ch) state.syncColorFromOKLCH();
        }

        // Studio Palette Swatches
        const auto& swatches = defaultStudioSwatches();
        for (size_t i = 0; i < swatches.size(); ++i) {
            if (i % 6 != 0) ImGui::SameLine();
            ImGui::PushID(static_cast<int>(i));
            ImVec4 sc(swatches[i].r, swatches[i].g, swatches[i].b, 1.0f);
            if (ImGui::ColorButton("##sw", sc, 0, ImVec2(34.0f, 18.0f))) {
                state.colorSRGB[0] = swatches[i].r;
                state.colorSRGB[1] = swatches[i].g;
                state.colorSRGB[2] = swatches[i].b;
                state.syncColorFromSRGB();
            }
            ImGui::PopID();
        }

        ImGui::Separator();
        bool presetEraser = (state.activeTool == ToolKind::Eraser);
        features::renderBrushPresetsShelf(state.brush, presetEraser);
        if (presetEraser != (state.activeTool == ToolKind::Eraser)) {
            state.activeTool = presetEraser ? ToolKind::Eraser : ToolKind::Brush;
        }
        ImGui::Separator();
        int tipIdx = static_cast<int>(state.brush.tip);
        if (ImGui::Combo("Tip", &tipIdx, "Soft Round\0Hard Round\0Charcoal\0Calligraphy\0Speckle\0")) {
            state.brush.tip = static_cast<BrushTipKind>(tipIdx);
        }
        ImGui::SliderFloat("Size", &state.brush.size, 1.0f, 180.0f, "%.0f px");
        ImGui::SliderFloat("Hardness", &state.brush.hardness, 0.0f, 1.0f, "%.2f");
        ImGui::SliderFloat("Opacity", &state.brush.opacity, 0.05f, 1.0f, "%.2f");
        ImGui::SliderFloat("Flow", &state.brush.flow, 0.05f, 1.0f, "%.2f");
        ImGui::SliderFloat("Spacing", &state.brush.spacing, 0.05f, 0.8f, "%.2f");
        if (ImGui::TreeNode("Dynamics")) {
            ImGui::SliderFloat("Scatter", &state.brush.scatter, 0.0f, 1.5f, "%.2f");
            ImGui::SliderFloat("Stabilizer", &state.brush.stabilizer, 0.0f, 0.9f, "%.2f");
            ImGui::SliderFloat("Angle", &state.brush.angleDeg, -180.0f, 180.0f, "%.0f deg");
            ImGui::SliderFloat("Roundness", &state.brush.roundness, 0.1f, 1.0f, "%.2f");
            ImGui::Checkbox("Pressure -> Size", &state.brush.pressureSize);
            ImGui::Checkbox("Pressure -> Opacity", &state.brush.pressureOpacity);
            ImGui::Checkbox("Tilt -> Angle", &state.brush.tiltAngle);
            if (state.symmetry.mode != SymmetryMode::None) {
                ImGui::DragFloat2("Sym Pivot", &state.symmetry.pivotX, 1.0f, -4000.0f, 4000.0f, "%.0f");
                if (state.symmetry.mode == SymmetryMode::Radial) {
                    ImGui::SliderInt("Radial", &state.symmetry.radialSlices, 3, 16);
                }
            }
            ImGui::TreePop();
        }
    }
    ImGui::End();

    // --- 4. Right Bottom: Layers & Artboards Panel ---
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 294.0f, rightBotY), dockCond);
    ImGui::SetNextWindowSize(ImVec2(280.0f, rightBotH), dockCond);
    if (ImGui::Begin("Layers & Artboards")) {
        if (ImGui::BeginTabBar("StudioRightTabs")) {
            if (ImGui::BeginTabItem("Layers")) {
                if (ImGui::Button("+ Layer")) {
                    char buf[64];
                    std::snprintf(buf, sizeof(buf), "Layer %zu", doc.layers().size() + 1);
                    doc.addLayer(buf);
                }
                ImGui::SameLine();
                if (ImGui::Button("+ Text")) {
                    Layer& tl = doc.addLayer("Text Layer");
                    tl.textData.isTextLayer = true;
                    tl.textData.text = "INFINITE 16-BIT";
                    tl.textData.x = state.camera.x - 160.0f;
                    tl.textData.y = state.camera.y - 30.0f;
                    tl.textData.fontSize = 44.0f;
                    tl.textData.colorSRGB[0] = state.colorSRGB[0];
                    tl.textData.colorSRGB[1] = state.colorSRGB[1];
                    tl.textData.colorSRGB[2] = state.colorSRGB[2];
                    actions.wantRasterizeActiveText = true;
                }
                ImGui::SameLine();
                ImGui::BeginDisabled(doc.layers().size() <= 1);
                if (ImGui::Button("Del")) doc.deleteLayer(doc.activeLayerIndex());
                ImGui::EndDisabled();

                // Active layer properties
                Layer& cur = doc.activeLayer();
                int bm = static_cast<int>(cur.blendMode);
                if (ImGui::Combo("Blend", &bm, "Normal\0Multiply\0Screen\0Overlay\0Add\0")) {
                    cur.blendMode = static_cast<BlendMode>(bm);
                    doc.markAllCompositeDirty();
                }
                if (ImGui::SliderFloat("Layer Opacity", &cur.opacity, 0.0f, 1.0f, "%.2f")) {
                    doc.markAllCompositeDirty();
                }
                ImGui::Checkbox("Alpha Lock", &cur.alphaLock);
                ImGui::SameLine();
                if (ImGui::SmallButton("Up") && doc.activeLayerIndex() + 1 < doc.layers().size()) {
                    doc.moveLayer(doc.activeLayerIndex(), doc.activeLayerIndex() + 1);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("Dn") && doc.activeLayerIndex() > 0) {
                    doc.moveLayer(doc.activeLayerIndex(), doc.activeLayerIndex() - 1);
                }

                if (cur.textData.isTextLayer) {
                    ImGui::Separator();
                    char tbuf[256]{};
                    std::strncpy(tbuf, cur.textData.text.c_str(), sizeof(tbuf) - 1);
                    if (ImGui::InputText("Text", tbuf, sizeof(tbuf))) {
                        cur.textData.text = tbuf;
                        actions.wantRasterizeActiveText = true;
                    }
                    if (ImGui::SliderFloat("Font Px", &cur.textData.fontSize, 12.0f, 140.0f, "%.0f")) {
                        actions.wantRasterizeActiveText = true;
                    }
                    if (ImGui::DragFloat2("Text Pos", &cur.textData.x, 1.0f, -4000.0f, 4000.0f, "%.0f")) {
                        actions.wantRasterizeActiveText = true;
                    }
                    if (ImGui::ColorEdit3("Text Color", cur.textData.colorSRGB)) {
                        actions.wantRasterizeActiveText = true;
                    }
                }

                ImGui::Separator();
                // Layer list (top-to-bottom)
                for (int i = static_cast<int>(doc.layers().size()) - 1; i >= 0; --i) {
                    auto& l = doc.layers()[static_cast<size_t>(i)];
                    ImGui::PushID(static_cast<int>(l->id));
                    bool vis = l->visible;
                    if (ImGui::Checkbox("##v", &vis)) {
                        l->visible = vis;
                        doc.markAllCompositeDirty();
                    }
                    ImGui::SameLine();
                    bool selected = (static_cast<size_t>(i) == doc.activeLayerIndex());
                    char rowLabel[128];
                    std::snprintf(rowLabel, sizeof(rowLabel), "%s  [%s]%s",
                                  l->name.c_str(), blendModeName(l->blendMode), l->alphaLock ? " L" : "");
                    if (ImGui::Selectable(rowLabel, selected)) {
                        doc.setActiveLayerIndex(static_cast<size_t>(i));
                    }
                    ImGui::PopID();
                }
                ImGui::EndTabItem();
            }

            if (ImGui::BeginTabItem("Artboards")) {
                if (ImGui::Button("+ 1024x640")) {
                    char buf[64];
                    std::snprintf(buf, sizeof(buf), "Artboard %zu", doc.artboards().size() + 1);
                    int32_t ox = static_cast<int32_t>(state.camera.x) - 512;
                    int32_t oy = static_cast<int32_t>(state.camera.y) - 320;
                    doc.addArtboard(buf, ox, oy, 1024, 640);
                }
                ImGui::SameLine();
                if (ImGui::Button("+ 1080x1080")) {
                    char buf[64];
                    std::snprintf(buf, sizeof(buf), "Square %zu", doc.artboards().size() + 1);
                    doc.addArtboard(buf, static_cast<int32_t>(state.camera.x) - 540,
                                    static_cast<int32_t>(state.camera.y) - 540, 1080, 1080);
                }
                ImGui::Separator();
                for (size_t i = 0; i < doc.artboards().size(); ++i) {
                    auto& ab = doc.artboards()[i];
                    ImGui::PushID(static_cast<int>(ab.id));
                    bool sel = (static_cast<int>(i) == doc.activeArtboardIndex());
                    if (ImGui::Selectable(ab.name.c_str(), sel)) {
                        doc.setActiveArtboardIndex(static_cast<int>(i));
                    }
                    if (sel) {
                        char nbuf[64]{};
                        std::strncpy(nbuf, ab.name.c_str(), sizeof(nbuf) - 1);
                        if (ImGui::InputText("Name", nbuf, sizeof(nbuf))) ab.name = nbuf;
                        ImGui::DragInt2("XY", &ab.x, 2.0f, -10000, 10000);
                        int wh[2] = {ab.width, ab.height};
                        if (ImGui::DragInt2("WH", wh, 2.0f, 16, 8192)) {
                            ab.width = std::max(16, wh[0]);
                            ab.height = std::max(16, wh[1]);
                        }
                        ImGui::Checkbox("Clip to Artboard", &ab.clipToArtboard);
                        ImGui::SameLine();
                        if (ImGui::SmallButton("Focus")) {
                            state.camera.x = static_cast<float>(ab.x) + static_cast<float>(ab.width) * 0.5f;
                            state.camera.y = static_cast<float>(ab.y) + static_cast<float>(ab.height) * 0.5f;
                        }
                        ImGui::SameLine();
                        if (ImGui::SmallButton("Del")) {
                            doc.removeArtboard(i);
                            ImGui::PopID();
                            break;
                        }
                    }
                    ImGui::PopID();
                }
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
    }
    ImGui::End();

    // --- 5. Optional Quick Brush HUD (Stretch feature behind clean toggle) ---
    if (state.showQuickBrushHUD) {
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f - 135.0f, io.DisplaySize.y - 96.0f), ImGuiCond_FirstUseEver);
        ImGuiWindowFlags qFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize;
        if (ImGui::Begin("##QuickHUD", nullptr, qFlags)) {
            ImGui::SetNextItemWidth(100.0f);
            ImGui::SliderFloat("Sz", &state.brush.size, 1.0f, 180.0f, "%.0f");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(100.0f);
            ImGui::SliderFloat("Op", &state.brush.opacity, 0.05f, 1.0f, "%.2f");
        }
        ImGui::End();
    }

    // --- 5b. Depth Feature: Infinite Canvas Navigator Minimap ---
    features::renderCanvasMinimap(state.camera, doc, io.DisplaySize, state.showMinimap);

    // --- 5c. Live Zoom-Accurate Brush Cursor Ring ---
    if (!io.WantCaptureMouse && (state.activeTool == ToolKind::Brush || state.activeTool == ToolKind::Eraser)) {
        ImVec2 mp = ImGui::GetMousePos();
        float rPx = std::max(2.0f, state.brush.size * 0.5f * state.camera.zoom);
        ImU32 ringCol = (state.activeTool == ToolKind::Eraser)
            ? IM_COL32(248, 113, 113, 200)
            : IM_COL32(245, 158, 11, 200);
        ImGui::GetForegroundDrawList()->AddCircle(mp, rPx, ringCol, 32, 1.3f);
    }

    // --- 6. Bottom Telemetry HUD ---
    ImGui::SetNextWindowPos(ImVec2(14.0f, io.DisplaySize.y - 40.0f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.86f);
    ImGuiWindowFlags hudFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                ImGuiWindowFlags_NoNav;
    if (ImGui::Begin("##StatusHUD", nullptr, hudFlags)) {
        ImGui::Text("Pos (%.0f, %.0f) | Zoom %.0f%% | Rot %.0f | Layers %zu | Undo %zu | Tiles %zu RAM / %zu GPU | %.0f FPS",
                    state.cursorCanvasPos.x, state.cursorCanvasPos.y,
                    state.camera.zoom * 100.0f,
                    state.camera.rotation * 57.29578f,
                    doc.layers().size(),
                    doc.undoDepth(),
                    doc.totalRAMTiles(), gpuTiles, state.fps);
        if (state.statusToastTimer > 0.0f && !state.statusToast.empty()) {
            ImGui::SameLine(0, 14);
            ImGui::TextColored(ImVec4(0.96f, 0.62f, 0.04f, 1.0f), "[%s]", state.statusToast.c_str());
        }
    }
    ImGui::End();
}

} // namespace canvas
