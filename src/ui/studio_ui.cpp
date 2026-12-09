#include "ui/studio_ui.hpp"
#include "ui/studio_icons.hpp"
#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>

namespace canvas {

namespace {

bool isLightCanvas(const float bg[3]) noexcept {
    return (bg[0] * 0.299f + bg[1] * 0.587f + bg[2] * 0.114f) > 0.5f;
}

void drawCanvasOverlays(const StudioState& state, const Document& doc, ImVec2 vpSize) {
    ImDrawList* bg = ImGui::GetBackgroundDrawList();
    const Camera& cam = state.camera;
    const float fbScale = std::max(1.0f, ImGui::GetIO().DisplayFramebufferScale.x);
    const Vec2 vp{vpSize.x * fbScale, vpSize.y * fbScale};
    auto c2s = [&](Vec2 c) -> ImVec2 {
        Vec2 p = cam.canvasToScreen(c, vp);
        return ImVec2(p.x / fbScale, p.y / fbScale);
    };
    const bool lightBg = isLightCanvas(state.canvasBgSRGB);

    // 1. Infinite Grid / Perspective Guides (adaptive contrast for white vs dark paper)
    if (state.guideMode == GuideOverlayMode::DotGrid || state.guideMode == GuideOverlayMode::SquareGrid) {
        float spacing = 64.0f;
        const float logicalZoom = cam.physicalScale() / fbScale;
        while (spacing * logicalZoom < 24.0f) spacing *= 2.0f;
        while (spacing * logicalZoom > 128.0f) spacing *= 0.5f;

        Vec2 tl = cam.screenToCanvas({0.0f, 0.0f}, vp);
        Vec2 tr = cam.screenToCanvas({vp.x, 0.0f}, vp);
        Vec2 bl = cam.screenToCanvas({0.0f, vp.y}, vp);
        Vec2 br = cam.screenToCanvas({vp.x, vp.y}, vp);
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
                    ImVec2 sp = c2s({gx * spacing, gy * spacing});
                    bool isOrigin = (gx == 0 && gy == 0);
                    bg->AddCircleFilled(sp, isOrigin ? 3.2f : 1.25f, isOrigin ? originCol : dotCol);
                }
            }
        } else if (state.guideMode == GuideOverlayMode::SquareGrid && (x1 - x0) <= 120 && (y1 - y0) <= 120) {
            ImU32 lineCol = lightBg ? IM_COL32(30, 41, 59, 24) : IM_COL32(140, 152, 175, 26);
            for (int32_t gx = x0; gx <= x1; ++gx) {
                bg->AddLine(c2s({gx * spacing, minY}), c2s({gx * spacing, maxY}), lineCol, 1.0f);
            }
            for (int32_t gy = y0; gy <= y1; ++gy) {
                bg->AddLine(c2s({minX, gy * spacing}), c2s({maxX, gy * spacing}), lineCol, 1.0f);
            }
        }
    } else if (state.guideMode == GuideOverlayMode::Perspective1Pt || state.guideMode == GuideOverlayMode::Perspective2Pt) {
        ImU32 perspCol = lightBg ? IM_COL32(37, 99, 235, 72) : IM_COL32(96, 165, 250, 58);
        ImU32 horizonCol = lightBg ? IM_COL32(217, 119, 6, 130) : IM_COL32(245, 158, 11, 95);
        bg->AddLine(c2s({-4000.0f, 0.0f}), c2s({4000.0f, 0.0f}), horizonCol, 1.2f);

        auto drawRays = [&](Vec2 vpCanvas) {
            ImVec2 vpScr = c2s(vpCanvas);
            bg->AddCircleFilled(vpScr, 4.0f, horizonCol);
            for (int i = 0; i < 16; ++i) {
                float a = (2.0f * 3.14159265f * static_cast<float>(i)) / 16.0f;
                ImVec2 endScr = c2s({vpCanvas.x + std::cos(a) * 3500.0f, vpCanvas.y + std::sin(a) * 3500.0f});
                bg->AddLine(vpScr, endScr, perspCol, 1.0f);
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

        ImVec2 p0 = c2s({static_cast<float>(ab.x), static_cast<float>(ab.y)});
        ImVec2 p1 = c2s({static_cast<float>(ab.x + ab.width), static_cast<float>(ab.y)});
        ImVec2 p2 = c2s({static_cast<float>(ab.x + ab.width), static_cast<float>(ab.y + ab.height)});
        ImVec2 p3 = c2s({static_cast<float>(ab.x), static_cast<float>(ab.y + ab.height)});

        ImU32 borderCol = ab.clipToArtboard
            ? IM_COL32(217, 119, 6, 225)
            : (lightBg ? (isActive ? IM_COL32(30, 41, 59, 175) : IM_COL32(71, 85, 105, 115))
                       : (isActive ? IM_COL32(148, 163, 184, 175) : IM_COL32(100, 116, 139, 110)));
        float thickness = (isActive || ab.clipToArtboard) ? 1.8f : 1.1f;

        bg->AddQuad(p0, p1, p2, p3, borderCol, thickness);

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
        bg->AddCircle(c2s({state.symmetry.pivotX, state.symmetry.pivotY}), 6.0f, symCol, 16, 1.5f);

        auto drawAxis = [&](float angle) {
            ImVec2 a = c2s({state.symmetry.pivotX - std::cos(angle) * 3000.0f,
                            state.symmetry.pivotY - std::sin(angle) * 3000.0f});
            ImVec2 b = c2s({state.symmetry.pivotX + std::cos(angle) * 3000.0f,
                            state.symmetry.pivotY + std::sin(angle) * 3000.0f});
            bg->AddLine(a, b, symCol, 1.2f);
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
                pts.push_back(c2s(p));
            }
            fg->AddPolyline(pts.data(), static_cast<int>(pts.size()), selCol, ImDrawFlags_Closed, 1.8f);
        } else {
            fg->AddQuad(c2s({static_cast<float>(state.selection.x), static_cast<float>(state.selection.y)}),
                        c2s({static_cast<float>(state.selection.x + state.selection.w), static_cast<float>(state.selection.y)}),
                        c2s({static_cast<float>(state.selection.x + state.selection.w), static_cast<float>(state.selection.y + state.selection.h)}),
                        c2s({static_cast<float>(state.selection.x), static_cast<float>(state.selection.y + state.selection.h)}),
                        selCol, 1.8f);
        }

        if (state.activeTool == ToolKind::Transform) {
            float cx = static_cast<float>(state.selection.x) + static_cast<float>(state.selection.w) * 0.5f;
            float cy = static_cast<float>(state.selection.y) + static_cast<float>(state.selection.h) * 0.5f;
            float hw = static_cast<float>(state.selection.w) * 0.5f * state.transformScale;
            float hh = static_cast<float>(state.selection.h) * 0.5f * state.transformScale;
            float rad = state.transformRotDeg * 3.14159265f / 180.0f;
            float c = std::cos(rad), s = std::sin(rad);
            auto xformCorner = [&](float lx, float ly) -> ImVec2 {
                return c2s({cx + state.transformDX + lx * c - ly * s,
                            cy + state.transformDY + lx * s + ly * c});
            };
            fg->AddQuad(xformCorner(-hw, -hh), xformCorner(hw, -hh), xformCorner(hw, hh), xformCorner(-hw, hh),
                        IM_COL32(37, 99, 235, 235), 2.0f);
        }
    }

    // 5. Interactive Shape / Selection Drag Preview
    if (state.isDraggingPreview) {
        ImU32 prevCol = IM_COL32(217, 119, 6, 225);
        ImVec2 s0 = c2s(state.dragStartCanvas);
        ImVec2 s1 = c2s(state.dragEndCanvas);
        if (state.activeTool == ToolKind::Line) {
            fg->AddLine(s0, s1, prevCol, 2.0f);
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
                pts.push_back(c2s(p));
            }
            fg->AddPolyline(pts.data(), static_cast<int>(pts.size()), prevCol, 0, 1.6f);
        }
    }
}

void drawCanvasCursor(const StudioState& state, ImVec2 mp) {
    ImDrawList* fg = ImGui::GetForegroundDrawList();
    const float dpiScale = std::max(1.0f, ImGui::GetIO().DisplayFramebufferScale.x);
    const float hair = 1.0f / dpiScale; // Exact 1 physical pixel thickness on HiDPI displays
    const float cx = std::floor(mp.x * dpiScale) / dpiScale + 0.5f * hair;
    const float cy = std::floor(mp.y * dpiScale) / dpiScale + 0.5f * hair;

    const bool lightBg = isLightCanvas(state.canvasBgSRGB);
    const ImU32 primaryCol = lightBg ? IM_COL32(28, 29, 34, 225) : IM_COL32(238, 240, 244, 225);
    const ImU32 darkCol = IM_COL32(24, 25, 30, 240);
    const ImU32 fillCol = IM_COL32(252, 252, 254, 245);

    auto drawCrispLine = [&](ImVec2 a, ImVec2 b, float thick = -1.0f) {
        fg->AddLine(a, b, primaryCol, (thick > 0.0f) ? thick : hair);
    };

    // 1. Ctrl + Space: Crisp 1px Magnifying Glass Zoom Cursor
    if (state.isZoomShortcutHeld || state.isScrubZooming) {
        const float r = 6.0f;
        fg->AddCircleFilled(ImVec2(cx, cy), r, IM_COL32(255, 255, 255, 175), 24);
        fg->AddCircle(ImVec2(cx, cy), r, darkCol, 24, hair * 1.25f);
        fg->AddLine(ImVec2(cx + 4.3f, cy + 4.3f), ImVec2(cx + 9.8f, cy + 9.8f), darkCol, hair * 1.6f);
        fg->AddLine(ImVec2(cx - 2.5f, cy), ImVec2(cx + 2.5f, cy), darkCol, hair);
        fg->AddLine(ImVec2(cx, cy - 2.5f), ImVec2(cx, cy + 2.5f), darkCol, hair);
        return;
    }

    // 2. Space / Pan Tool: Crisp Open Hand (hover) or Grabbing Hand (actively panning)
    if (state.isPanningActive || state.isPanShortcutHeld || state.activeTool == ToolKind::Pan) {
        if (state.isPanningActive) {
            const ImVec2 palm[] = {
                {cx - 5.5f, cy - 1.5f},
                {cx - 3.5f, cy - 4.5f},
                {cx + 4.5f, cy - 4.5f},
                {cx + 6.0f, cy - 1.5f},
                {cx + 5.0f, cy + 5.0f},
                {cx + 3.0f, cy + 6.8f},
                {cx - 3.0f, cy + 6.8f},
                {cx - 5.0f, cy + 3.5f},
                {cx - 7.2f, cy + 1.2f},
                {cx - 6.8f, cy - 0.5f},
            };
            fg->AddConvexPolyFilled(palm, 10, fillCol);
            fg->AddPolyline(palm, 10, darkCol, ImDrawFlags_Closed, hair * 1.15f);
            fg->AddLine(ImVec2(cx - 1.6f, cy - 4.3f), ImVec2(cx - 1.6f, cy - 1.0f), darkCol, hair);
            fg->AddLine(ImVec2(cx + 0.8f, cy - 4.3f), ImVec2(cx + 0.8f, cy - 1.0f), darkCol, hair);
            fg->AddLine(ImVec2(cx + 3.0f, cy - 4.3f), ImVec2(cx + 3.0f, cy - 1.2f), darkCol, hair);
        } else {
            const ImVec2 palm[] = {
                {cx - 5.0f, cy + 1.0f},
                {cx - 7.8f, cy - 1.8f},
                {cx - 6.4f, cy - 3.2f},
                {cx - 4.0f, cy - 1.0f},
                {cx - 4.0f, cy - 6.8f},
                {cx - 2.2f, cy - 7.8f},
                {cx - 1.3f, cy - 2.2f},
                {cx - 1.0f, cy - 8.6f},
                {cx + 0.8f, cy - 8.6f},
                {cx + 1.0f, cy - 2.2f},
                {cx + 1.8f, cy - 7.8f},
                {cx + 3.6f, cy - 7.2f},
                {cx + 3.4f, cy - 1.8f},
                {cx + 4.5f, cy - 5.4f},
                {cx + 5.8f, cy - 4.5f},
                {cx + 5.0f, cy + 3.2f},
                {cx + 3.2f, cy + 6.8f},
                {cx - 3.2f, cy + 6.8f},
            };
            fg->AddConvexPolyFilled(palm, 18, fillCol);
            fg->AddPolyline(palm, 18, darkCol, ImDrawFlags_Closed, hair * 1.15f);
        }
        return;
    }

    // 3. Brush / Eraser Tool: Razor-thin 1px CSP Precision Crosshair (< 1.5px radius) or 1px Nib Outline
    if (state.activeTool == ToolKind::Brush || state.activeTool == ToolKind::Eraser) {
        const float rPx = (state.brush.size * 0.5f * state.camera.physicalScale()) / dpiScale;
        if (rPx < 1.5f) {
            // Exact 1-physical-pixel axis-aligned 4-tick CSP crosshair + 1px center dot
            const float halfH = 0.5f * hair;
            fg->AddRectFilled(ImVec2(cx - halfH, cy - 9.0f), ImVec2(cx + halfH, cy - 4.0f), primaryCol);
            fg->AddRectFilled(ImVec2(cx - halfH, cy + 4.0f), ImVec2(cx + halfH, cy + 9.0f), primaryCol);
            fg->AddRectFilled(ImVec2(cx - 9.0f, cy - halfH), ImVec2(cx - 4.0f, cy + halfH), primaryCol);
            fg->AddRectFilled(ImVec2(cx + 4.0f, cy - halfH), ImVec2(cx + 9.0f, cy + halfH), primaryCol);
            fg->AddRectFilled(ImVec2(cx - hair, cy - hair), ImVec2(cx + hair, cy + hair), primaryCol);
            return;
        }

        const bool isEraser = (state.activeTool == ToolKind::Eraser || state.brush.eraser);
        const ImU32 contourCol = isEraser ? IM_COL32(200, 38, 38, 225) : primaryCol;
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
            fg->AddPolyline(pts, kSegs, contourCol, ImDrawFlags_Closed, hair);
        } else {
            fg->AddCircle(ImVec2(cx, cy), rPx, contourCol, 36, hair);
        }
        return;
    }

    // 4. Other Canvas Tools (Eyedropper, Fill, Text, Shapes, Selections)
    if (state.activeTool == ToolKind::Eyedropper) {
        drawCrispLine(ImVec2(cx, cy), ImVec2(cx + 8.0f, cy - 8.0f), hair * 1.15f);
        drawCrispLine(ImVec2(cx + 5.0f, cy - 9.0f), ImVec2(cx + 9.0f, cy - 5.0f), hair * 1.25f);
        drawCrispLine(ImVec2(cx + 8.0f, cy - 8.0f), ImVec2(cx + 11.5f, cy - 11.5f), hair * 1.8f);
    } else if (state.activeTool == ToolKind::Fill) {
        drawCrispLine(ImVec2(cx - 1.0f, cy), ImVec2(cx + 5.5f, cy - 5.5f), hair * 1.15f);
        drawCrispLine(ImVec2(cx + 5.5f, cy - 5.5f), ImVec2(cx + 10.0f, cy - 1.0f), hair * 1.15f);
        drawCrispLine(ImVec2(cx + 10.0f, cy - 1.0f), ImVec2(cx + 3.8f, cy + 4.5f), hair * 1.15f);
        drawCrispLine(ImVec2(cx + 3.8f, cy + 4.5f), ImVec2(cx - 1.0f, cy), hair * 1.15f);
        fg->AddCircleFilled(ImVec2(cx - 2.0f, cy + 3.0f), 1.6f, primaryCol);
    } else if (state.activeTool == ToolKind::Text) {
        drawCrispLine(ImVec2(cx, cy - 7.5f), ImVec2(cx, cy + 7.5f), hair);
        drawCrispLine(ImVec2(cx - 3.0f, cy - 7.5f), ImVec2(cx + 3.0f, cy - 7.5f), hair);
        drawCrispLine(ImVec2(cx - 3.0f, cy + 7.5f), ImVec2(cx + 3.0f, cy + 7.5f), hair);
    } else {
        const float halfH = 0.5f * hair;
        fg->AddRectFilled(ImVec2(cx - 7.0f, cy - halfH), ImVec2(cx + 7.0f, cy + halfH), primaryCol);
        fg->AddRectFilled(ImVec2(cx - halfH, cy - 7.0f), ImVec2(cx + halfH, cy + 7.0f), primaryCol);
    }
}

} // namespace

bool isPointOverStudioChrome(float /*x*/,
                             float y,
                             const StudioState& /*state*/,
                             float /*displayW*/,
                             float /*displayH*/) noexcept {
    return y <= 58.0f || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
}

void renderStudioUI(StudioState& state,
                    Document& doc,
                    size_t gpuTiles,
                    StudioActions& actions) {
    (void)gpuTiles;
    ImGuiIO& io = ImGui::GetIO();
    drawCanvasOverlays(state, doc, io.DisplaySize);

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

        ImVec2 logoPos(14.0f, headerH * 0.5f);
        ui::drawStudioIcon(hdl, logoPos, 14.0f, ui::StudioIcon::AtelierLogo, IM_COL32(245, 158, 11, 255), 1.4f);

        const float textH = ImGui::GetTextLineHeight();
        ImGui::SetCursorPos(ImVec2(28.0f, (headerH - textH) * 0.5f));
        ImGui::TextUnformatted("Atelier");

        std::string docName = (state.projectPath[0] != '\0')
            ? std::filesystem::path(state.projectPath).stem().string()
            : "Untitled";
        if (docName.empty()) docName = "Untitled";

        char centerBuf[320];
        std::snprintf(centerBuf, sizeof(centerBuf), "%s%s (%.0f%%)",
                      docName.c_str(), doc.isUnsaved() ? "*" : "", state.camera.zoom * 100.0f);

        const float centerTextW = ImGui::CalcTextSize(centerBuf).x;
        const float btnW = 28.0f;
        const float btnH = 22.0f;
        const float controlsW = btnW * 3.0f + 6.0f;
        const float rightStartX = std::max(120.0f, io.DisplaySize.x - controlsW);
        const float centerX = std::clamp((io.DisplaySize.x - centerTextW) * 0.5f,
                                         92.0f, std::max(92.0f, rightStartX - centerTextW - 12.0f));

        ImGui::SetCursorPos(ImVec2(centerX, (headerH - textH) * 0.5f));
        ImGui::TextUnformatted(centerBuf);

        state.headerDragMinX = 28.0f;
        state.headerDragMaxX = rightStartX;

        ImGui::SetCursorPos(ImVec2(rightStartX, (headerH - btnH) * 0.5f));
        if (ui::studioIconButton("WinMin", ui::StudioIcon::Minimize, ImVec2(btnW, btnH), false, "Minimize")) {
            actions.wantMinimize = true;
        }
        ImGui::SameLine(0, 0);
        if (ui::studioIconButton("WinMax", state.isMaximized ? ui::StudioIcon::Restore : ui::StudioIcon::Maximize,
                                 ImVec2(btnW, btnH), false, state.isMaximized ? "Restore" : "Maximize")) {
            actions.wantToggleMaximize = true;
        }
        ImGui::SameLine(0, 0);
        if (ui::studioIconButton("WinClose", ui::StudioIcon::Close, ImVec2(btnW, btnH), false, "Close", true)) {
            actions.wantClose = true;
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(4);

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
                ImGui::EndMenu();
            }
            ImGui::PopStyleVar(2);
            ImGui::EndMenuBar();
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(5);

    const bool overUI =
        io.WantCaptureMouse ||
        (state.hasCursorPos && isPointOverStudioChrome(state.cursorScreenPos.x, state.cursorScreenPos.y,
                                                       state, io.DisplaySize.x, io.DisplaySize.y));
    if (!overUI) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_None);
        if (state.hasCursorPos) {
            drawCanvasCursor(state, ImVec2(state.cursorScreenPos.x, state.cursorScreenPos.y));
        }
    }
}

} // namespace canvas
