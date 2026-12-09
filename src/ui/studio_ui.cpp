#include "ui/studio_ui.hpp"
#include "core/half_float.hpp"
#include "features/brush_presets.hpp"
#include "features/minimap.hpp"
#include "ui/studio_icons.hpp"
#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace canvas {

namespace {

bool isLightCanvas(const float bg[3]) noexcept {
    return (bg[0] * 0.299f + bg[1] * 0.587f + bg[2] * 0.114f) > 0.5f;
}

void drawCanvasOverlays(const StudioState& state, const Document& doc, ImVec2 vpSize) {
    ImDrawList* bg = ImGui::GetBackgroundDrawList();
    const Camera& cam = state.camera;
    Vec2 vp{vpSize.x, vpSize.y};
    const bool lightBg = isLightCanvas(state.canvasBgSRGB);

    // 1. Infinite Grid / Perspective Guides (adaptive contrast for white vs dark paper)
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
            ImU32 dotCol = lightBg ? IM_COL32(30, 41, 59, 44) : IM_COL32(140, 152, 175, 42);
            ImU32 originCol = lightBg ? IM_COL32(217, 119, 6, 140) : IM_COL32(245, 158, 11, 105);
            for (int32_t gy = y0; gy <= y1; ++gy) {
                for (int32_t gx = x0; gx <= x1; ++gx) {
                    Vec2 sp = cam.canvasToScreen({gx * spacing, gy * spacing}, vp);
                    bool isOrigin = (gx == 0 && gy == 0);
                    bg->AddCircleFilled(ImVec2(sp.x, sp.y), isOrigin ? 3.2f : 1.25f, isOrigin ? originCol : dotCol);
                }
            }
        } else if (state.guideMode == GuideOverlayMode::SquareGrid && (x1 - x0) <= 120 && (y1 - y0) <= 120) {
            ImU32 lineCol = lightBg ? IM_COL32(30, 41, 59, 24) : IM_COL32(140, 152, 175, 26);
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
        ImU32 perspCol = lightBg ? IM_COL32(37, 99, 235, 72) : IM_COL32(96, 165, 250, 58);
        ImU32 horizonCol = lightBg ? IM_COL32(217, 119, 6, 130) : IM_COL32(245, 158, 11, 95);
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
            ? IM_COL32(217, 119, 6, 225)
            : (lightBg ? (isActive ? IM_COL32(30, 41, 59, 175) : IM_COL32(71, 85, 105, 115))
                       : (isActive ? IM_COL32(148, 163, 184, 175) : IM_COL32(100, 116, 139, 110)));
        float thickness = (isActive || ab.clipToArtboard) ? 1.8f : 1.1f;

        bg->AddQuad(ImVec2(p0.x, p0.y), ImVec2(p1.x, p1.y), ImVec2(p2.x, p2.y), ImVec2(p3.x, p3.y), borderCol, thickness);

        const float tick = 10.0f;
        ImU32 tickCol = ab.clipToArtboard ? IM_COL32(217, 119, 6, 255)
                                          : (lightBg ? IM_COL32(15, 23, 42, 220) : IM_COL32(236, 239, 244, 235));
        bg->AddLine(ImVec2(p0.x - 2, p0.y - 2), ImVec2(p0.x + tick, p0.y - 2), tickCol, 2.5f);
        bg->AddLine(ImVec2(p0.x - 2, p0.y - 2), ImVec2(p0.x - 2, p0.y + tick), tickCol, 2.5f);
        bg->AddLine(ImVec2(p1.x + 2, p1.y - 2), ImVec2(p1.x - tick, p1.y - 2), tickCol, 2.5f);
        bg->AddLine(ImVec2(p1.x + 2, p1.y - 2), ImVec2(p1.x + 2, p1.y + tick), tickCol, 2.5f);
        bg->AddLine(ImVec2(p2.x + 2, p2.y + 2), ImVec2(p2.x - tick, p2.y + 2), tickCol, 2.5f);
        bg->AddLine(ImVec2(p2.x + 2, p2.y + 2), ImVec2(p2.x + 2, p2.y - tick), tickCol, 2.5f);
        bg->AddLine(ImVec2(p3.x - 2, p3.y + 2), ImVec2(p3.x + tick, p3.y + 2), tickCol, 2.5f);
        bg->AddLine(ImVec2(p3.x - 2, p3.y + 2), ImVec2(p3.x - 2, p3.y - tick), tickCol, 2.5f);

        char badge[128];
        std::snprintf(badge, sizeof(badge), "%s  %dx%d%s",
                      ab.name.c_str(), ab.width, ab.height, ab.clipToArtboard ? "  [CLIP]" : "");
        ImVec2 textSz = ImGui::CalcTextSize(badge);
        ImVec2 badgePos(p0.x + 12.0f, p0.y - textSz.y - 10.0f);
        ImU32 badgeBg = lightBg ? IM_COL32(29, 28, 32, 230) : IM_COL32(20, 23, 30, 220);
        ImU32 badgeText = ab.clipToArtboard ? IM_COL32(245, 158, 11, 255) : IM_COL32(242, 241, 245, 255);
        bg->AddRectFilled(ImVec2(badgePos.x - 6.0f, badgePos.y - 2.0f),
                          ImVec2(badgePos.x + textSz.x + 7.0f, badgePos.y + textSz.y + 3.0f),
                          badgeBg, 4.0f);
        bg->AddText(badgePos, badgeText, badge);
    }

    // 3. Symmetry Ruler Axes
    if (state.symmetry.mode != SymmetryMode::None) {
        ImU32 symCol = lightBg ? IM_COL32(5, 150, 105, 170) : IM_COL32(52, 211, 153, 150);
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

    // 4. Active Selection Outline & Transform Preview
    ImDrawList* fg = ImGui::GetForegroundDrawList();
    if (state.selection.active) {
        ImU32 selCol = IM_COL32(217, 119, 6, 235);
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
                        IM_COL32(37, 99, 235, 235), 2.0f);
        }
    }

    // 5. Interactive Shape / Selection Drag Preview
    if (state.isDraggingPreview) {
        ImU32 prevCol = IM_COL32(217, 119, 6, 225);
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

// Procreate-style vertical canvas-edge slider widget
bool verticalProcreateSlider(const char* id, float* val, float vMin, float vMax,
                             ImVec2 size, const char* fmt, bool logScale = false) {
    ImGui::PushID(id);
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImVec2 p1(p0.x + size.x, p0.y + size.y);
    ImGui::InvisibleButton("##vslider", size);

    bool changed = false;
    if (ImGui::IsItemActive()) {
        float mouseY = ImGui::GetMousePos().y;
        float t = std::clamp(1.0f - (mouseY - p0.y) / size.y, 0.0f, 1.0f);
        float nextVal = logScale
            ? vMin * std::pow(vMax / std::max(0.1f, vMin), t)
            : (vMin + (vMax - vMin) * t);
        if (std::abs(nextVal - *val) > 0.0001f) {
            *val = nextVal;
            changed = true;
        }
    }

    float norm = logScale
        ? std::clamp(std::log(std::max(*val, vMin) / std::max(0.1f, vMin)) / std::log(vMax / std::max(0.1f, vMin)), 0.0f, 1.0f)
        : std::clamp((*val - vMin) / (vMax - vMin), 0.0f, 1.0f);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    float trackX = (p0.x + p1.x) * 0.5f;
    dl->AddRectFilled(ImVec2(trackX - 3.5f, p0.y + 4.0f), ImVec2(trackX + 3.5f, p1.y - 4.0f),
                      IM_COL32(48, 46, 56, 220), 3.5f);

    float fillY = p1.y - 4.0f - norm * (size.y - 8.0f);
    dl->AddRectFilled(ImVec2(trackX - 3.5f, fillY), ImVec2(trackX + 3.5f, p1.y - 4.0f),
                      IM_COL32(245, 158, 11, 235), 3.5f);

    // Tactile thumb pill
    dl->AddCircleFilled(ImVec2(trackX, fillY), 7.5f, IM_COL32(242, 241, 245, 255));
    dl->AddCircle(ImVec2(trackX, fillY), 7.5f, IM_COL32(29, 28, 32, 235), 16, 1.8f);

    if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
        char tip[48];
        std::snprintf(tip, sizeof(tip), fmt, *val);
        ImVec2 tsz = ImGui::CalcTextSize(tip);
        ImVec2 b0(p1.x + 8.0f, fillY - tsz.y * 0.5f - 4.0f);
        ImVec2 b1(b0.x + tsz.x + 12.0f, b0.y + tsz.y + 8.0f);
        ImDrawList* fg = ImGui::GetForegroundDrawList();
        fg->AddRectFilled(b0, b1, IM_COL32(29, 28, 32, 240), 5.0f);
        fg->AddRect(b0, b1, IM_COL32(245, 158, 11, 180), 5.0f);
        fg->AddText(ImVec2(b0.x + 6.0f, b0.y + 4.0f), IM_COL32(242, 241, 245, 255), tip);
    }

    ImGui::PopID();
    return changed;
}

void drawCanvasCursor(const StudioState& state, ImVec2 mp) {
    ImDrawList* fg = ImGui::GetForegroundDrawList();
    const float cx = std::floor(mp.x) + 0.5f;
    const float cy = std::floor(mp.y) + 0.5f;
    const ImU32 darkCol = IM_COL32(28, 29, 34, 240);
    const ImU32 haloCol = IM_COL32(255, 255, 255, 215);
    const ImU32 fillCol = IM_COL32(250, 250, 252, 245);

    auto drawDualLine = [&](ImVec2 a, ImVec2 b, float thick = 1.25f) {
        fg->AddLine(a, b, haloCol, thick + 1.4f);
        fg->AddLine(a, b, darkCol, thick);
    };

    // 1. Ctrl + Space: Crisp Magnifying Glass Zoom Cursor
    if (state.isZoomShortcutHeld || state.isScrubZooming) {
        const float r = 6.5f;
        fg->AddCircleFilled(ImVec2(cx, cy), r, IM_COL32(255, 255, 255, 165), 24);
        fg->AddCircle(ImVec2(cx, cy), r + 0.9f, haloCol, 24, 1.1f);
        fg->AddCircle(ImVec2(cx, cy), r, darkCol, 24, 1.5f);
        drawDualLine(ImVec2(cx + 4.7f, cy + 4.7f), ImVec2(cx + 10.8f, cy + 10.8f), 2.1f);
        fg->AddLine(ImVec2(cx - 2.8f, cy), ImVec2(cx + 2.8f, cy), darkCol, 1.25f);
        fg->AddLine(ImVec2(cx, cy - 2.8f), ImVec2(cx, cy + 2.8f), darkCol, 1.25f);
        return;
    }

    // 2. Space / Pan Tool: Open Hand (hover) or Grabbing Hand (actively panning)
    if (state.isPanningActive || state.isPanShortcutHeld || state.activeTool == ToolKind::Pan) {
        if (state.isPanningActive) {
            // Grabbing (closed/clenched) hand
            const ImVec2 palm[] = {
                {cx - 6.0f, cy - 1.5f},
                {cx - 4.0f, cy - 5.0f},
                {cx + 5.0f, cy - 5.0f},
                {cx + 6.5f, cy - 1.5f},
                {cx + 5.5f, cy + 5.5f},
                {cx + 3.5f, cy + 7.5f},
                {cx - 3.5f, cy + 7.5f},
                {cx - 5.5f, cy + 4.0f},
                {cx - 8.0f, cy + 1.5f},
                {cx - 7.5f, cy - 0.5f},
            };
            fg->AddConvexPolyFilled(palm, 10, fillCol);
            fg->AddPolyline(palm, 10, haloCol, ImDrawFlags_Closed, 2.4f);
            fg->AddPolyline(palm, 10, darkCol, ImDrawFlags_Closed, 1.35f);
            // Curled finger ridges
            fg->AddLine(ImVec2(cx - 1.8f, cy - 4.8f), ImVec2(cx - 1.8f, cy - 1.0f), darkCol, 1.15f);
            fg->AddLine(ImVec2(cx + 0.8f, cy - 4.8f), ImVec2(cx + 0.8f, cy - 1.0f), darkCol, 1.15f);
            fg->AddLine(ImVec2(cx + 3.2f, cy - 4.8f), ImVec2(cx + 3.2f, cy - 1.2f), darkCol, 1.15f);
        } else {
            // Open palm hand
            const ImVec2 palm[] = {
                {cx - 5.5f, cy + 1.0f},
                {cx - 8.5f, cy - 2.0f},
                {cx - 7.0f, cy - 3.5f},
                {cx - 4.5f, cy - 1.0f},
                {cx - 4.5f, cy - 7.5f},
                {cx - 2.5f, cy - 8.5f},
                {cx - 1.5f, cy - 2.5f},
                {cx - 1.2f, cy - 9.5f},
                {cx + 0.8f, cy - 9.5f},
                {cx + 1.2f, cy - 2.5f},
                {cx + 2.0f, cy - 8.5f},
                {cx + 4.0f, cy - 8.0f},
                {cx + 3.8f, cy - 2.0f},
                {cx + 5.0f, cy - 6.0f},
                {cx + 6.5f, cy - 5.0f},
                {cx + 5.5f, cy + 3.5f},
                {cx + 3.5f, cy + 7.5f},
                {cx - 3.5f, cy + 7.5f},
            };
            fg->AddConvexPolyFilled(palm, 18, fillCol);
            fg->AddPolyline(palm, 18, haloCol, ImDrawFlags_Closed, 2.2f);
            fg->AddPolyline(palm, 18, darkCol, ImDrawFlags_Closed, 1.3f);
        }
        return;
    }

    // 3. Brush / Eraser Tool: CSP Precision Crosshair (< 4.5px radius) or True Nib Outline
    if (state.activeTool == ToolKind::Brush || state.activeTool == ToolKind::Eraser) {
        const float rPx = state.brush.size * 0.5f * state.camera.zoom;
        if (rPx < 4.5f) {
            // Clip Studio Paint precision 4-tick crosshair + center mark
            drawDualLine(ImVec2(cx, cy - 10.5f), ImVec2(cx, cy - 4.5f), 1.2f);
            drawDualLine(ImVec2(cx, cy + 4.5f),  ImVec2(cx, cy + 10.5f), 1.2f);
            drawDualLine(ImVec2(cx - 10.5f, cy), ImVec2(cx - 4.5f, cy), 1.2f);
            drawDualLine(ImVec2(cx + 4.5f, cy),  ImVec2(cx + 10.5f, cy), 1.2f);
            if (rPx >= 1.6f) {
                fg->AddCircle(ImVec2(cx, cy), rPx + 0.6f, haloCol, 20, 1.0f);
                fg->AddCircle(ImVec2(cx, cy), rPx, darkCol, 20, 1.15f);
            } else {
                fg->AddRectFilled(ImVec2(cx - 1.5f, cy - 1.5f), ImVec2(cx + 1.5f, cy + 1.5f), haloCol);
                fg->AddRectFilled(ImVec2(cx - 1.0f, cy - 1.0f), ImVec2(cx + 1.0f, cy + 1.0f), darkCol);
            }
            return;
        }

        const bool isEraser = (state.activeTool == ToolKind::Eraser || state.brush.eraser);
        const ImU32 contourCol = isEraser ? IM_COL32(185, 28, 28, 230) : darkCol;
        if (!isEraser && (state.brush.tip == BrushTipKind::GraphitePencil ||
                          state.brush.tip == BrushTipKind::Graphite6B ||
                          state.brush.tip == BrushTipKind::FlatCalligraphy)) {
            constexpr int kSegs = 40;
            ImVec2 pts[kSegs];
            const float angleRad = state.brush.angleDeg * 3.14159265f / 180.0f;
            const float cosA = std::cos(angleRad);
            const float sinA = std::sin(angleRad);
            float roundness = std::clamp(state.brush.roundness, 0.1f, 1.0f);
            if (state.brush.tip == BrushTipKind::FlatCalligraphy) {
                roundness = std::min(roundness, 0.35f);
            } else if (state.brush.tip == BrushTipKind::Graphite6B) {
                roundness = std::min(roundness, 0.68f);
            } else {
                roundness = std::min(roundness, 0.78f);
            }
            for (int i = 0; i < kSegs; ++i) {
                const float theta = (6.2831853f * static_cast<float>(i)) / static_cast<float>(kSegs);
                float lobe = 1.0f;
                if (state.brush.tip == BrushTipKind::GraphitePencil) {
                    lobe = 1.0f + 0.16f * std::sin(theta * 3.0f + 0.7f)
                                + 0.11f * std::cos(theta * 5.0f - 1.3f)
                                + 0.08f * std::sin(theta * 7.0f + 2.1f);
                } else if (state.brush.tip == BrushTipKind::Graphite6B) {
                    lobe = 1.0f + 0.18f * std::cos(theta * 2.0f + 0.4f)
                                + 0.12f * std::sin(theta * 4.0f - 0.9f)
                                + 0.09f * std::cos(theta * 6.0f + 1.5f);
                }
                const float lx = std::cos(theta) * lobe * rPx;
                const float ly = std::sin(theta) * lobe * roundness * rPx;
                pts[i] = ImVec2(cx + lx * cosA - ly * sinA, cy + lx * sinA + ly * cosA);
            }
            fg->AddPolyline(pts, kSegs, haloCol, ImDrawFlags_Closed, 2.0f);
            fg->AddPolyline(pts, kSegs, contourCol, ImDrawFlags_Closed, 1.15f);
        } else {
            fg->AddCircle(ImVec2(cx, cy), rPx + 0.7f, haloCol, 36, 1.1f);
            fg->AddCircle(ImVec2(cx, cy), rPx, contourCol, 36, 1.15f);
        }
        return;
    }

    // 4. Other Canvas Tools (Eyedropper, Fill, Text, Shapes, Selections)
    if (state.activeTool == ToolKind::Eyedropper) {
        drawDualLine(ImVec2(cx, cy), ImVec2(cx + 8.5f, cy - 8.5f), 1.4f);
        drawDualLine(ImVec2(cx + 5.5f, cy - 9.5f), ImVec2(cx + 9.5f, cy - 5.5f), 1.6f);
        drawDualLine(ImVec2(cx + 8.5f, cy - 8.5f), ImVec2(cx + 12.0f, cy - 12.0f), 2.4f);
    } else if (state.activeTool == ToolKind::Fill) {
        drawDualLine(ImVec2(cx - 1.0f, cy), ImVec2(cx + 6.0f, cy - 6.0f), 1.4f);
        drawDualLine(ImVec2(cx + 6.0f, cy - 6.0f), ImVec2(cx + 11.0f, cy - 1.0f), 1.4f);
        drawDualLine(ImVec2(cx + 11.0f, cy - 1.0f), ImVec2(cx + 4.0f, cy + 5.0f), 1.4f);
        drawDualLine(ImVec2(cx + 4.0f, cy + 5.0f), ImVec2(cx - 1.0f, cy), 1.4f);
        fg->AddCircleFilled(ImVec2(cx - 2.0f, cy + 3.5f), 2.0f, darkCol);
    } else if (state.activeTool == ToolKind::Text) {
        drawDualLine(ImVec2(cx, cy - 8.0f), ImVec2(cx, cy + 8.0f), 1.25f);
        drawDualLine(ImVec2(cx - 3.5f, cy - 8.0f), ImVec2(cx + 3.5f, cy - 8.0f), 1.25f);
        drawDualLine(ImVec2(cx - 3.5f, cy + 8.0f), ImVec2(cx + 3.5f, cy + 8.0f), 1.25f);
    } else {
        drawDualLine(ImVec2(cx - 7.5f, cy), ImVec2(cx + 7.5f, cy), 1.2f);
        drawDualLine(ImVec2(cx, cy - 7.5f), ImVec2(cx, cy + 7.5f), 1.2f);
    }
}

} // namespace

bool isPointOverStudioChrome(float x,
                             float y,
                             const StudioState& state,
                             float displayW,
                             float displayH) noexcept {
    if (state.zenMode) return false;
    if (y <= 42.0f || y >= (displayH - 30.0f)) return true;
    // Left CSP icon rail (x ~12..56, y ~52..500)
    if (x >= 10.0f && x <= 58.0f && y >= 48.0f && y <= 510.0f) return true;
    // Procreate vertical size/opacity/undo rail (x ~66..106, centered vertically)
    const float proY = std::max(54.0f, (displayH - 310.0f) * 0.5f);
    if (x >= 62.0f && x <= 112.0f && y >= (proY - 6.0f) && y <= (proY + 374.0f)) return true;
    // Right collapsible CSP dock (286px wide; also guard floating expand tab)
    if (state.showRightDock && x >= (displayW - 304.0f)) return true;
    if (!state.showRightDock && x >= (displayW - 44.0f) && y <= 84.0f) return true;
    return false;
}

void renderStudioUI(StudioState& state,
                    Document& doc,
                    size_t gpuTiles,
                    StudioActions& actions) {
    ImGuiIO& io = ImGui::GetIO();
    drawCanvasOverlays(state, doc, io.DisplaySize);

    if (state.zenMode) {
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 156.0f, io.DisplaySize.y - 40.0f), ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(0.72f);
        ImGuiWindowFlags zenFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                    ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                    ImGuiWindowFlags_NoNav;
        bool overZenUI = io.WantCaptureMouse;
        if (ImGui::Begin("##ZenPill", nullptr, zenFlags)) {
            ImGui::TextDisabled("ZEN MODE  [Tab]");
            if (ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) overZenUI = true;
        }
        ImGui::End();
        if (!overZenUI) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_None);
            if (state.hasCursorPos) {
                drawCanvasCursor(state, ImVec2(state.cursorScreenPos.x, state.cursorScreenPos.y));
            }
        }
        return;
    }

    // =========================================================================
    // 1. CUSTOM PROCREATE-STYLE UNIFIED TOP HEADER (40px, frameless Windows bar)
    // =========================================================================
    const float headerH = 40.0f;
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(io.DisplaySize.x, headerH), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 4.0f));
    ImGuiWindowFlags hdrFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                                ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    bool openNewConfirm = false;
    if (ImGui::Begin("##AtelierHeader", nullptr, hdrFlags)) {
        ImDrawList* hdl = ImGui::GetWindowDrawList();
        hdl->AddLine(ImVec2(0.0f, headerH - 1.0f), ImVec2(io.DisplaySize.x, headerH - 1.0f),
                     IM_COL32(54, 52, 63, 210), 1.0f);

        // Left Brand Mark + Icon Quick Actions
        ImVec2 logoPos(18.0f, headerH * 0.5f);
        ui::drawStudioIcon(hdl, logoPos, 18.0f, ui::StudioIcon::AtelierLogo, IM_COL32(245, 158, 11, 255), 1.6f);
        ImGui::SetCursorPos(ImVec2(34.0f, 11.0f));
        ImGui::TextUnformatted("Atelier");
        ImGui::SameLine(0, 14);
        ImGui::SetCursorPosY(5.0f);

        if (ui::studioIconButton("HdrFile", ui::StudioIcon::File, ImVec2(30, 30), false, "File & Project (Ctrl+S)")) {
            ImGui::OpenPopup("FilePopup");
        }
        if (ImGui::BeginPopup("FilePopup")) {
            ImGui::InputText("Project (.icdraw)", state.projectPath, sizeof(state.projectPath));
            if (ImGui::Button("Save Project (Ctrl+S)")) { actions.wantSaveProject = true; ImGui::CloseCurrentPopup(); }
            ImGui::SameLine();
            if (ImGui::Button("Load Project")) { actions.wantLoadProject = true; ImGui::CloseCurrentPopup(); }
            ImGui::Separator();
            if (ImGui::Button("New Canvas...")) { openNewConfirm = true; ImGui::CloseCurrentPopup(); }
            ImGui::EndPopup();
        }

        ImGui::SameLine(0, 2);
        if (ui::studioIconButton("HdrExport", ui::StudioIcon::Export, ImVec2(30, 30), false, "Export / Import Image")) {
            ImGui::OpenPopup("ExportPopup");
        }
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

        ImGui::SameLine(0, 2);
        if (ui::studioIconButton("HdrGuides", ui::StudioIcon::Guides, ImVec2(30, 30),
                                 state.guideMode != GuideOverlayMode::None, "Canvas Guides & Grids")) {
            ImGui::OpenPopup("GuidesPopup");
        }
        if (ImGui::BeginPopup("GuidesPopup")) {
            static const char* kGuideNames[] = {"None", "Dot Grid", "Square Grid", "1-Pt Perspective", "2-Pt Perspective"};
            for (int i = 0; i < 5; ++i) {
                if (ImGui::Selectable(kGuideNames[i], static_cast<int>(state.guideMode) == i)) {
                    state.guideMode = static_cast<GuideOverlayMode>(i);
                }
            }
            ImGui::Separator();
            ImGui::Checkbox("Show Navigator", &state.showMinimap);
            ImGui::EndPopup();
        }

        ImGui::SameLine(0, 2);
        if (ui::studioIconButton("HdrSym", ui::StudioIcon::Symmetry, ImVec2(30, 30),
                                 state.symmetry.mode != SymmetryMode::None, "Symmetry Ruler")) {
            ImGui::OpenPopup("SymmetryPopup");
        }
        if (ImGui::BeginPopup("SymmetryPopup")) {
            static const char* kSymNames[] = {"Off", "Vertical Mirror", "Horizontal Mirror", "Quad Mirror", "Radial Kaleidoscope"};
            for (int i = 0; i < 5; ++i) {
                if (ImGui::Selectable(kSymNames[i], static_cast<int>(state.symmetry.mode) == i)) {
                    state.symmetry.mode = static_cast<SymmetryMode>(i);
                }
            }
            if (state.symmetry.mode != SymmetryMode::None) {
                ImGui::Separator();
                ImGui::DragFloat2("Pivot", &state.symmetry.pivotX, 1.0f, -4000.0f, 4000.0f, "%.0f");
                if (state.symmetry.mode == SymmetryMode::Radial) {
                    ImGui::SliderInt("Slices", &state.symmetry.radialSlices, 3, 16);
                }
            }
            ImGui::EndPopup();
        }

        ImGui::SameLine(0, 2);
        if (ui::studioIconButton("HdrFlip", ui::StudioIcon::FlipH, ImVec2(30, 30), state.camera.flipX, "Flip View Horizontally [H]")) {
            state.camera.flipX = !state.camera.flipX;
        }
        ImGui::SameLine(0, 2);
        if (ui::studioIconButton("HdrReset", ui::StudioIcon::ZoomReset, ImVec2(30, 30), false, "Reset Camera View [0]")) {
            state.camera.reset();
        }

        state.headerDragMinX = ImGui::GetItemRectMax().x + 10.0f;

        // Centered Document Title + Zoom Pill (inside native drag strip)
        std::string docLabel = std::filesystem::path(state.projectPath).filename().string();
        char centerTitle[160];
        std::snprintf(centerTitle, sizeof(centerTitle), "%s  •  %.0f%%", docLabel.c_str(), state.camera.zoom * 100.0f);
        ImVec2 cSz = ImGui::CalcTextSize(centerTitle);
        float centerX = std::max(state.headerDragMinX + 16.0f, (io.DisplaySize.x - cSz.x) * 0.5f);
        ImGui::SetCursorPos(ImVec2(centerX, 11.0f));
        ImGui::TextDisabled("%s", centerTitle);

        // Right Studio Quick Cluster (Procreate style) + Native Windows Min/Max/Close
        const float rightClusterW = 290.0f;
        float rightStartX = std::max(centerX + cSz.x + 16.0f, io.DisplaySize.x - rightClusterW);
        state.headerDragMaxX = rightStartX - 8.0f;

        ImGui::SetCursorPos(ImVec2(rightStartX, 5.0f));
        if (ui::studioIconButton("HdrBrush", ui::StudioIcon::Pencil, ImVec2(30, 30),
                                 state.activeTool == ToolKind::Brush && state.showRightDock && state.rightDockTab == 0,
                                 "Brush Studio [B]")) {
            state.activeTool = ToolKind::Brush;
            state.brush.eraser = false;
            state.showRightDock = true;
            state.rightDockTab = 0;
        }
        ImGui::SameLine(0, 3);
        if (ui::studioIconButton("HdrEraser", ui::StudioIcon::Eraser, ImVec2(30, 30),
                                 state.activeTool == ToolKind::Eraser, "Eraser [E]")) {
            state.activeTool = ToolKind::Eraser;
            state.brush.eraser = true;
        }
        ImGui::SameLine(0, 3);
        if (ui::studioIconButton("HdrLayers", ui::StudioIcon::Layers, ImVec2(30, 30),
                                 state.showRightDock && state.rightDockTab == 2, "Layers Panel")) {
            if (state.showRightDock && state.rightDockTab == 2) state.showRightDock = false;
            else { state.showRightDock = true; state.rightDockTab = 2; }
        }
        ImGui::SameLine(0, 6);

        // Procreate-style live circular Color Dot button
        ImGui::PushID("HdrColorDot");
        ImVec2 dotStart = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##colordot", ImVec2(28, 30))) {
            if (state.showRightDock && state.rightDockTab == 1) state.showRightDock = false;
            else { state.showRightDock = true; state.rightDockTab = 1; }
        }
        ImVec2 dotCenter(dotStart.x + 14.0f, dotStart.y + 15.0f);
        ImU32 curColU32 = IM_COL32(
            static_cast<int>(std::clamp(state.colorSRGB[0], 0.0f, 1.0f) * 255.0f),
            static_cast<int>(std::clamp(state.colorSRGB[1], 0.0f, 1.0f) * 255.0f),
            static_cast<int>(std::clamp(state.colorSRGB[2], 0.0f, 1.0f) * 255.0f), 255);
        hdl->AddCircleFilled(dotCenter, 10.5f, curColU32, 24);
        hdl->AddCircle(dotCenter, 10.5f, IM_COL32(242, 241, 245, 220), 24, 1.5f);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("Color Palette");
        ImGui::PopID();

        ImGui::SameLine(0, 4);
        if (ui::studioIconButton("HdrZen", ui::StudioIcon::Zen, ImVec2(30, 30), false, "Zen Mode [Tab]")) {
            state.zenMode = true;
        }

        // Divider before Windows controls
        ImGui::SameLine(0, 8);
        ImVec2 divPos = ImGui::GetCursorScreenPos();
        hdl->AddLine(ImVec2(divPos.x, 10.0f), ImVec2(divPos.x, 30.0f), IM_COL32(72, 70, 82, 200), 1.0f);
        ImGui::Dummy(ImVec2(6.0f, 30.0f));
        ImGui::SameLine(0, 2);

        if (ui::studioIconButton("WinMin", ui::StudioIcon::Minimize, ImVec2(32, 30), false, "Minimize")) {
            actions.wantMinimize = true;
        }
        ImGui::SameLine(0, 0);
        if (ui::studioIconButton("WinMax", state.isMaximized ? ui::StudioIcon::Restore : ui::StudioIcon::Maximize,
                                 ImVec2(32, 30), false, state.isMaximized ? "Restore" : "Maximize")) {
            actions.wantToggleMaximize = true;
        }
        ImGui::SameLine(0, 0);
        if (ui::studioIconButton("WinClose", ui::StudioIcon::Close, ImVec2(34, 30), false, "Close", true)) {
            actions.wantClose = true;
        }

        if (openNewConfirm) ImGui::OpenPopup("ConfirmNewPopup");
        if (ImGui::BeginPopupModal("ConfirmNewPopup", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted("Clear all layers and start a fresh blank canvas?");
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
    ImGui::PopStyleVar(3);

    // =========================================================================
    // 2. CLIP STUDIO PAINT-INSPIRED SLIM LEFT ICON TOOL RAIL (46px wide)
    // =========================================================================
    const float railX = 12.0f;
    const float railY = 52.0f;
    ImGui::SetNextWindowPos(ImVec2(railX, railY), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.95f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 8.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 4.0f));
    ImGuiWindowFlags railFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize |
                                 ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin("##ToolRail", nullptr, railFlags)) {
        auto railBtn = [&](const char* id, ui::StudioIcon icon, ToolKind k, const char* tip) {
            bool active = (state.activeTool == k);
            if (ui::studioIconButton(id, icon, ImVec2(32, 32), active, tip)) {
                state.activeTool = k;
                state.brush.eraser = (k == ToolKind::Eraser);
            }
        };
        railBtn("TBrush", ui::StudioIcon::Pencil,     ToolKind::Brush,       "Pencil / Brush  [B]");
        railBtn("TErase", ui::StudioIcon::Eraser,     ToolKind::Eraser,      "Eraser  [E]");
        railBtn("TEye",   ui::StudioIcon::Eyedropper, ToolKind::Eyedropper,  "Eyedropper  [I]");
        railBtn("TFill",  ui::StudioIcon::Bucket,     ToolKind::Fill,        "Flood Fill  [G]");
        ImGui::Separator();
        railBtn("TLine",  ui::StudioIcon::Line,       ToolKind::Line,        "Line  [L]");
        railBtn("TRect",  ui::StudioIcon::Rect,       ToolKind::Rect,        "Rectangle  [U]");
        railBtn("TEll",   ui::StudioIcon::Ellipse,    ToolKind::Ellipse,     "Ellipse  [O]");
        ImGui::Separator();
        railBtn("TSelR",  ui::StudioIcon::SelectRect, ToolKind::SelectRect,  "Rect Select  [M]");
        railBtn("TLasso", ui::StudioIcon::Lasso,      ToolKind::SelectLasso, "Lasso  [W]");
        railBtn("TXform", ui::StudioIcon::Transform,  ToolKind::Transform,   "Transform  [T]");
        railBtn("TText",  ui::StudioIcon::Text,       ToolKind::Text,        "Text Layer  [X]");
        railBtn("TPan",   ui::StudioIcon::Pan,        ToolKind::Pan,         "Pan Canvas  [Space]");
    }
    ImGui::End();
    ImGui::PopStyleVar(2);

    // =========================================================================
    // 3. PROCREATE-STYLE FLOATING VERTICAL SIZE / OPACITY / UNDO RAIL
    // =========================================================================
    const float proY = std::max(54.0f, (io.DisplaySize.y - 310.0f) * 0.5f);
    ImGui::SetNextWindowPos(ImVec2(66.0f, proY), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.92f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 8.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 5.0f));
    if (ImGui::Begin("##ProcreateSliders", nullptr, railFlags)) {
        verticalProcreateSlider("ProSize", &state.brush.size, 1.0f, 240.0f, ImVec2(26, 108), "Size: %.1f px", true);
        if (ui::studioIconButton("ProPick", ui::StudioIcon::Eyedropper, ImVec2(26, 24),
                                 state.activeTool == ToolKind::Eyedropper, "Eyedropper [I]", false, 14.0f)) {
            state.activeTool = ToolKind::Eyedropper;
        }
        verticalProcreateSlider("ProOpacity", &state.brush.opacity, 0.05f, 1.0f, ImVec2(26, 108), "Opacity: %.0f%%", false);
        ImGui::Separator();
        ImGui::BeginDisabled(!doc.canUndo());
        if (ui::studioIconButton("ProUndo", ui::StudioIcon::Undo, ImVec2(26, 24), false, "Undo [Ctrl+Z]", false, 14.0f)) {
            actions.wantUndo = true;
        }
        ImGui::EndDisabled();
        ImGui::BeginDisabled(!doc.canRedo());
        if (ui::studioIconButton("ProRedo", ui::StudioIcon::Redo, ImVec2(26, 24), false, "Redo [Ctrl+Y]", false, 14.0f)) {
            actions.wantRedo = true;
        }
        ImGui::EndDisabled();
    }
    ImGui::End();
    ImGui::PopStyleVar(2);

    // Contextual sub-tool pill for Rect/Ellipse Filled or Transform parameters
    if (state.activeTool == ToolKind::Rect || state.activeTool == ToolKind::Ellipse ||
        (state.activeTool == ToolKind::Transform && state.selection.active)) {
        ImGui::SetNextWindowPos(ImVec2(114.0f, 52.0f), ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(0.95f);
        if (ImGui::Begin("##SubToolPill", nullptr, railFlags)) {
            if (state.activeTool == ToolKind::Rect || state.activeTool == ToolKind::Ellipse) {
                ImGui::Checkbox("Filled Shape", &state.shapeFilled);
            } else {
                ImGui::SetNextItemWidth(90); ImGui::DragFloat("##tdx", &state.transformDX, 1.0f, -2000.0f, 2000.0f, "dX %.0f");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(90); ImGui::DragFloat("##tdy", &state.transformDY, 1.0f, -2000.0f, 2000.0f, "dY %.0f");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(90); ImGui::SliderFloat("##tsc", &state.transformScale, 0.2f, 3.0f, "x%.2f");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(90); ImGui::SliderFloat("##trot", &state.transformRotDeg, -180.0f, 180.0f, "%.0f deg");
                ImGui::SameLine();
                if (ImGui::Button("Apply")) actions.wantApplyTransform = true;
                ImGui::SameLine();
                if (ImGui::Button("Clear")) state.selection.clear();
            }
        }
        ImGui::End();
    }

    // =========================================================================
    // 4. COLLAPSIBLE CLIP STUDIO PAINT RIGHT STUDIO DOCK
    // =========================================================================
    if (state.showRightDock) {
        const float dockW = 286.0f;
        const float dockH = std::max(320.0f, io.DisplaySize.y - headerH - 28.0f);
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - dockW, headerH), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(dockW, dockH), ImGuiCond_Always);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGuiWindowFlags dockFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings;
        if (ImGui::Begin("##RightStudioDock", nullptr, dockFlags)) {
            // Top Icon+Text Tab Strip
            auto dockTab = [&](const char* label, int tabIdx, float w) {
                bool sel = (state.rightDockTab == tabIdx);
                if (sel) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.706f, 0.325f, 0.035f, 1.0f));
                if (ImGui::Button(label, ImVec2(w, 26.0f))) state.rightDockTab = tabIdx;
                if (sel) ImGui::PopStyleColor();
            };
            dockTab("Brush",  0, 58.0f); ImGui::SameLine(0, 4);
            dockTab("Color",  1, 56.0f); ImGui::SameLine(0, 4);
            dockTab("Layers", 2, 60.0f); ImGui::SameLine(0, 4);
            dockTab("Boards", 3, 60.0f); ImGui::SameLine(0, 4);
            if (ImGui::Button(">", ImVec2(22.0f, 26.0f))) state.showRightDock = false;
            ImGui::Separator();

            if (state.rightDockTab == 0) {
                // --- BRUSH STUDIO TAB ---
                bool presetEraser = (state.activeTool == ToolKind::Eraser);
                features::renderBrushPresetsShelf(state.brush, presetEraser, state.activePresetIdx);
                if (presetEraser != (state.activeTool == ToolKind::Eraser)) {
                    state.activeTool = presetEraser ? ToolKind::Eraser : ToolKind::Brush;
                }
                ImGui::Separator();
                static const char* kTipNames[] = {
                    "Soft Round", "Hard Round", "Charcoal", "Calligraphy", "Speckle",
                    "HB Pencil (CSP)", "6B Soft Pencil", "0.5 Mech Pencil"
                };
                int tipIdx = static_cast<int>(state.brush.tip);
                if (ImGui::Combo("Tip", &tipIdx, kTipNames, IM_ARRAYSIZE(kTipNames))) {
                    state.brush.tip = static_cast<BrushTipKind>(tipIdx);
                }
                ImGui::SliderFloat("Size", &state.brush.size, 1.0f, 240.0f, "%.1f px");
                ImGui::SliderFloat("Hardness", &state.brush.hardness, 0.0f, 1.0f, "%.2f");
                ImGui::SliderFloat("Opacity", &state.brush.opacity, 0.05f, 1.0f, "%.2f");
                ImGui::SliderFloat("Flow", &state.brush.flow, 0.05f, 1.0f, "%.2f");
                ImGui::SliderFloat("Spacing", &state.brush.spacing, 0.04f, 0.8f, "%.2f");
                if (ImGui::TreeNodeEx("Dynamics", ImGuiTreeNodeFlags_DefaultOpen)) {
                    ImGui::SliderFloat("Scatter", &state.brush.scatter, 0.0f, 1.5f, "%.2f");
                    ImGui::SliderFloat("Stabilizer", &state.brush.stabilizer, 0.0f, 0.9f, "%.2f");
                    ImGui::SliderFloat("Sensitivity", &state.brush.pressureGamma, 0.40f, 2.40f, "%.2f");
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
                        ImGui::SetTooltip("<1.0 softer touch, >1.0 firmer control");
                    }
                    ImGui::SliderFloat("Angle", &state.brush.angleDeg, -180.0f, 180.0f, "%.0f deg");
                    ImGui::SliderFloat("Roundness", &state.brush.roundness, 0.1f, 1.0f, "%.2f");
                    ImGui::Checkbox("Pressure -> Size", &state.brush.pressureSize);
                    ImGui::Checkbox("Pressure -> Opacity", &state.brush.pressureOpacity);
                    ImGui::Checkbox("Tilt -> Angle", &state.brush.tiltAngle);
                    ImGui::TreePop();
                }
            } else if (state.rightDockTab == 1) {
                // --- COLOR STUDIO TAB ---
                int cm = static_cast<int>(state.colorMode);
                if (ImGui::RadioButton("HSV Wheel", &cm, 0)) state.colorMode = ColorWheelMode::HSV;
                ImGui::SameLine();
                if (ImGui::RadioButton("OKLCH", &cm, 1)) state.colorMode = ColorWheelMode::OKLCH;

                if (state.colorMode == ColorWheelMode::HSV) {
                    ImGui::SetCursorPosX((ImGui::GetContentRegionAvail().x - 180.0f) * 0.5f + 10.0f);
                    ImGui::SetNextItemWidth(180.0f);
                    if (ImGui::ColorPicker3("##ColorWheel", state.colorSRGB,
                                            ImGuiColorEditFlags_PickerHueWheel | ImGuiColorEditFlags_NoSidePreview |
                                            ImGuiColorEditFlags_NoSmallPreview | ImGuiColorEditFlags_NoInputs)) {
                        state.syncColorFromSRGB();
                    }
                } else {
                    ImVec4 swatchCol(state.colorSRGB[0], state.colorSRGB[1], state.colorSRGB[2], 1.0f);
                    ImGui::ColorButton("##OklchPreview", swatchCol, ImGuiColorEditFlags_NoTooltip,
                                       ImVec2(ImGui::GetContentRegionAvail().x, 26.0f));
                    bool ch = false;
                    ch |= ImGui::SliderFloat("Lightness (L)", &state.oklch.L, 0.0f, 1.0f, "%.3f");
                    ch |= ImGui::SliderFloat("Chroma (C)", &state.oklch.C, 0.0f, 0.34f, "%.3f");
                    ch |= ImGui::SliderFloat("Hue (h)", &state.oklch.h, 0.0f, 360.0f, "%.0f deg");
                    if (ch) state.syncColorFromOKLCH();
                }

                ImGui::Separator();
                ImGui::TextDisabled("STUDIO PALETTE");
                const auto& swatches = defaultStudioSwatches();
                for (size_t i = 0; i < swatches.size(); ++i) {
                    if (i % 6 != 0) ImGui::SameLine();
                    ImGui::PushID(static_cast<int>(i));
                    ImVec4 sc(swatches[i].r, swatches[i].g, swatches[i].b, 1.0f);
                    if (ImGui::ColorButton("##sw", sc, 0, ImVec2(36.0f, 22.0f))) {
                        state.colorSRGB[0] = swatches[i].r;
                        state.colorSRGB[1] = swatches[i].g;
                        state.colorSRGB[2] = swatches[i].b;
                        state.syncColorFromSRGB();
                    }
                    ImGui::PopID();
                }
                ImGui::Separator();
                ImGui::TextDisabled("STUDIO APPEARANCE");
                int tIdx = static_cast<int>(state.theme);
                static const char* kThemeNames[] = {"Atelier Warm Graphite", "Obsidian Cobalt"};
                if (ImGui::Combo("Theme", &tIdx, kThemeNames, IM_ARRAYSIZE(kThemeNames))) {
                    state.theme = static_cast<StudioThemeKind>(tIdx);
                    applyStudioTheme(state.theme);
                }
                ImGui::Checkbox("Show Canvas Navigator", &state.showMinimap);
            } else if (state.rightDockTab == 2) {
                // --- LAYERS & PINNED PAPER BACKGROUND TAB ---
                if (ImGui::Button("+ Layer")) {
                    char buf[64];
                    std::snprintf(buf, sizeof(buf), "Layer %zu", doc.layers().size() + 1);
                    doc.addLayer(buf);
                }
                ImGui::SameLine();
                if (ImGui::Button("+ Text")) {
                    Layer& tl = doc.addLayer("Text Layer");
                    tl.textData.isTextLayer = true;
                    tl.textData.text = "Atelier Note";
                    tl.textData.x = state.camera.x - 100.0f;
                    tl.textData.y = state.camera.y - 24.0f;
                    tl.textData.fontSize = 42.0f;
                    tl.textData.colorSRGB[0] = state.colorSRGB[0];
                    tl.textData.colorSRGB[1] = state.colorSRGB[1];
                    tl.textData.colorSRGB[2] = state.colorSRGB[2];
                    actions.wantRasterizeActiveText = true;
                }
                ImGui::SameLine();
                ImGui::BeginDisabled(doc.layers().size() <= 1);
                if (ImGui::Button("Del")) doc.deleteLayer(doc.activeLayerIndex());
                ImGui::EndDisabled();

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
                // Scrollable layer list leaving room for pinned Background Color row at bottom
                float listH = std::max(100.0f, ImGui::GetContentRegionAvail().y - 108.0f);
                if (ImGui::BeginChild("##LayerStack", ImVec2(0, listH), false)) {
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
                }
                ImGui::EndChild();

                // Pinned Procreate/CSP "Background Color" (Paper) layer row
                ImGui::Separator();
                ImGui::TextDisabled("PAPER / BACKGROUND COLOR");
                ImGui::ColorEdit3("##CanvasPaperBg", state.canvasBgSRGB, ImGuiColorEditFlags_NoInputs);
                ImGui::SameLine();
                if (ImGui::SmallButton("White")) { state.canvasBgSRGB[0] = state.canvasBgSRGB[1] = state.canvasBgSRGB[2] = 1.0f; }
                ImGui::SameLine();
                if (ImGui::SmallButton("Warm")) { state.canvasBgSRGB[0] = 0.969f; state.canvasBgSRGB[1] = 0.953f; state.canvasBgSRGB[2] = 0.918f; }
                ImGui::SameLine();
                if (ImGui::SmallButton("Gray")) { state.canvasBgSRGB[0] = 0.898f; state.canvasBgSRGB[1] = 0.906f; state.canvasBgSRGB[2] = 0.922f; }
                ImGui::SameLine();
                if (ImGui::SmallButton("Dark")) { state.canvasBgSRGB[0] = 0.078f; state.canvasBgSRGB[1] = 0.086f; state.canvasBgSRGB[2] = 0.106f; }
            } else {
                // --- ARTBOARDS TAB ---
                if (ImGui::Button("+ 1024x640")) {
                    char buf[64];
                    std::snprintf(buf, sizeof(buf), "Artboard %zu", doc.artboards().size() + 1);
                    doc.addArtboard(buf, static_cast<int32_t>(state.camera.x) - 512,
                                    static_cast<int32_t>(state.camera.y) - 320, 1024, 640);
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
            }
        }
        ImGui::End();
        ImGui::PopStyleVar();
    }

    // =========================================================================
    // 5. OPTIONAL NAVIGATOR & CANVAS CURSOR VISIBILITY
    // =========================================================================
    features::renderCanvasMinimap(state.camera, doc, state.canvasBgSRGB, io.DisplaySize, state.showMinimap);

    const bool overUI =
        io.WantCaptureMouse ||
        ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow |
                               ImGuiHoveredFlags_AllowWhenBlockedByPopup |
                               ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) ||
        ImGui::IsAnyItemHovered() ||
        (state.hasCursorPos && isPointOverStudioChrome(state.cursorScreenPos.x, state.cursorScreenPos.y,
                                                       state, io.DisplaySize.x, io.DisplaySize.y));
    if (!overUI) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_None);
        if (state.hasCursorPos) {
            drawCanvasCursor(state, ImVec2(state.cursorScreenPos.x, state.cursorScreenPos.y));
        }
    }

    // =========================================================================
    // 6. SLIM BOTTOM STUDIO FOOTER STRIP (28px tall)
    // =========================================================================
    const float footerH = 28.0f;
    ImGui::SetNextWindowPos(ImVec2(0.0f, io.DisplaySize.y - footerH), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(io.DisplaySize.x, footerH), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 5.0f));
    if (ImGui::Begin("##AtelierFooter", nullptr, hdrFlags)) {
        ImGui::GetWindowDrawList()->AddLine(
            ImVec2(0.0f, io.DisplaySize.y - footerH),
            ImVec2(io.DisplaySize.x, io.DisplaySize.y - footerH),
            IM_COL32(54, 52, 63, 210), 1.0f);

        const auto& presets = features::studioBrushPresets();
        const char* activeBrushName = (state.activePresetIdx >= 0 && state.activePresetIdx < static_cast<int>(presets.size()))
            ? presets[static_cast<size_t>(state.activePresetIdx)].name
            : "Custom";

        ImGui::TextDisabled("Pos (%.0f, %.0f)  |  Zoom %.0f%%  |  Rot %.0f deg  |  %s (%.0f px)  |  Layers %zu  |  Tiles %zu RAM / %zu GPU  |  %.0f FPS",
                            state.cursorCanvasPos.x, state.cursorCanvasPos.y,
                            state.camera.zoom * 100.0f,
                            state.camera.rotation * 57.29578f,
                            activeBrushName, state.brush.size,
                            doc.layers().size(),
                            doc.totalRAMTiles(), gpuTiles, state.fps);
        if (state.statusToastTimer > 0.0f && !state.statusToast.empty()) {
            ImGui::SameLine(0, 16);
            ImGui::TextColored(ImVec4(0.961f, 0.620f, 0.043f, 1.0f), "[%s]", state.statusToast.c_str());
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
}

} // namespace canvas
