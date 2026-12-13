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

bool isLightCanvas(const float bg[3]) noexcept {
    return (bg[0] * 0.299f + bg[1] * 0.587f + bg[2] * 0.114f) > 0.5f;
}

void drawCanvasOverlays(StudioState& state, const Document& doc, ImVec2 vpSize) {
    state.selectionHoverHandle = -1;
    state.transformBoxHoverHandle = -1;
    ImDrawList* bg = ImGui::GetBackgroundDrawList();
    const Camera& cam = state.camera;
    const float fbScale = std::max(1.0f, ImGui::GetIO().DisplayFramebufferScale.x);
    const Vec2 vp{vpSize.x * fbScale, vpSize.y * fbScale};
    auto c2s = [&](Vec2 c) -> ImVec2 {
        Vec2 p = cam.canvasToScreen(c, vp);
        return ImVec2(p.x / fbScale, p.y / fbScale);
    };
    const bool lightBg = !state.showCanvasBg || isLightCanvas(state.canvasBgSRGB);
    // While a frame is selected, canvas chrome (guides, outlines, labels,
    // other frames) is hidden entirely — only the page and the work on it.
    const bool frameActive = (doc.activeArtboardIndex() >= 0 &&
                              doc.activeArtboardIndex() < static_cast<int>(doc.artboards().size()));

    // 1. Infinite Grid / Perspective Guides (adaptive contrast for white vs dark paper)
    if (!frameActive && (state.guideMode == GuideOverlayMode::DotGrid || state.guideMode == GuideOverlayMode::SquareGrid)) {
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
            ImU32 originCol = lightBg ? IM_COL32(55, 142, 240, 140) : IM_COL32(96, 165, 250, 105);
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
    } else if (!frameActive && (state.guideMode == GuideOverlayMode::Perspective1Pt || state.guideMode == GuideOverlayMode::Perspective2Pt)) {
        ImU32 perspCol = lightBg ? IM_COL32(55, 142, 240, 72) : IM_COL32(96, 165, 250, 58);
        ImU32 horizonCol = lightBg ? IM_COL32(55, 142, 240, 130) : IM_COL32(96, 165, 250, 95);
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

    // 1b. Focus backdrop: while a frame is selected/active, everything
    // outside it is fully hidden behind an opaque backdrop so only the page
    // is visible (focus mode). Four overlapping strips (top/bottom
    // full-width, left/right extended into them): adjacent same-color
    // quads sharing an edge still seam — each quad's antialiased fringe
    // blends with the canvas behind it, drawing hairlines along the
    // frame's x/y edges extended across the screen. Overlap puts those
    // interior fringes under opaque fill; the only AA edge left is the
    // frame boundary itself.
    if (frameActive) {
        const auto& ab = doc.artboards()[static_cast<size_t>(doc.activeArtboardIndex())];
        const float fx0 = static_cast<float>(ab.x);
        const float fy0 = static_cast<float>(ab.y);
        const float fx1 = fx0 + static_cast<float>(ab.width);
        const float fy1 = fy0 + static_cast<float>(ab.height);
        const float scale = std::max(cam.physicalScale(), 1e-4f);
        const float m = 4.0f * (std::max(vpSize.x, vpSize.y) * fbScale) / scale + 1000.0f;
        const float ov = 2.0f * fbScale / scale; // ~2 screen px of overlap
        const ImU32 dimCol = IM_COL32(18, 19, 23, 255); // opaque graphite backdrop
        auto quad = [&](Vec2 a, Vec2 b, Vec2 c, Vec2 d) {
            bg->AddQuadFilled(c2s(a), c2s(b), c2s(c), c2s(d), dimCol);
        };
        quad({fx0 - m, fy0 - m}, {fx1 + m, fy0 - m}, {fx1 + m, fy0}, {fx0 - m, fy0}); // top strip
        quad({fx0 - m, fy1}, {fx1 + m, fy1}, {fx1 + m, fy1 + m}, {fx0 - m, fy1 + m}); // bottom strip
        quad({fx0 - m, fy0 - ov}, {fx0, fy0 - ov}, {fx0, fy1 + ov}, {fx0 - m, fy1 + ov}); // left, into strips
        quad({fx1, fy0 - ov}, {fx1 + m, fy0 - ov}, {fx1 + m, fy1 + ov}, {fx1, fy1 + ov}); // right, into strips
    }

    // 2. Named Artboard Frames (outlines + name labels hidden while a frame
    // is entered: the artist is inside the page, not looking at frames)
    if (!frameActive) {
    for (size_t i = 0; i < doc.artboards().size(); ++i) {
        const auto& ab = doc.artboards()[i];
        bool isSelected = (state.selectedFrameId != 0 && ab.id == state.selectedFrameId);

        ImVec2 p0 = c2s({static_cast<float>(ab.x), static_cast<float>(ab.y)});
        ImVec2 p1 = c2s({static_cast<float>(ab.x + ab.width), static_cast<float>(ab.y)});
        ImVec2 p2 = c2s({static_cast<float>(ab.x + ab.width), static_cast<float>(ab.y + ab.height)});
        ImVec2 p3 = c2s({static_cast<float>(ab.x), static_cast<float>(ab.y + ab.height)});

        ImU32 borderCol = isSelected
            ? IM_COL32(55, 142, 240, 235)
            : (lightBg ? IM_COL32(71, 85, 105, 110) : IM_COL32(148, 163, 184, 105));
        float thickness = isSelected ? 1.8f : 1.0f;

        bg->AddQuad(p0, p1, p2, p3, borderCol, thickness);

        // Top-left low-opacity Figma-style frame label
        ImU32 labelCol = isSelected
            ? (lightBg ? IM_COL32(55, 142, 240, 225) : IM_COL32(96, 165, 250, 235))
            : (lightBg ? IM_COL32(30, 41, 59, 130) : IM_COL32(226, 232, 240, 125));
        ImVec2 labelPos(p0.x, p0.y - ImGui::GetFontSize() - 4.0f);
        bg->AddText(labelPos, labelCol, ab.name.c_str());
    }
    }

    // 3. Symmetry Ruler Axes
    if (!frameActive && state.symmetry.mode != SymmetryMode::None) {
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
        const ImU32 selCol = IM_COL32(55, 142, 240, 235);
        const bool isRect = (state.selection.lassoPoints.size() < 3);
        const float selCX = static_cast<float>(state.selection.x) + static_cast<float>(state.selection.w) * 0.5f + state.transformDX;
        const float selCY = static_cast<float>(state.selection.y) + static_cast<float>(state.selection.h) * 0.5f + state.transformDY;
        const float hw = static_cast<float>(state.selection.w) * 0.5f * state.transformScale;
        const float hh = static_cast<float>(state.selection.h) * 0.5f * state.transformScale;
        const float rad = state.transformRotDeg * 3.14159265f / 180.0f;
        const float cs = std::cos(rad), sn = std::sin(rad);
        auto xcorner = [&](float lx, float ly) -> ImVec2 {
            return c2s({selCX + lx * cs - ly * sn, selCY + lx * sn + ly * cs});
        };

        if (!isRect) {
            std::vector<ImVec2> pts;
            pts.reserve(state.selection.lassoPoints.size());
            for (const auto& p : state.selection.lassoPoints) pts.push_back(c2s(p));
            fg->AddPolyline(pts.data(), static_cast<int>(pts.size()), selCol, ImDrawFlags_Closed, 1.8f);
        } else {
            const ImVec2 c0 = xcorner(-hw, -hh);
            const ImVec2 c1 = xcorner(hw, -hh);
            const ImVec2 c2 = xcorner(hw, hh);
            const ImVec2 c3 = xcorner(-hw, hh);

            fg->AddQuad(c0, c1, c2, c3, selCol, 1.8f);

            if (state.activeTool == ToolKind::SelectRect || state.activeTool == ToolKind::Transform) {
                const ImVec2 handles[8] = {
                    c0,
                    ImVec2((c0.x + c1.x) * 0.5f, (c0.y + c1.y) * 0.5f),
                    c1,
                    ImVec2((c1.x + c2.x) * 0.5f, (c1.y + c2.y) * 0.5f),
                    c2,
                    ImVec2((c2.x + c3.x) * 0.5f, (c2.y + c3.y) * 0.5f),
                    c3,
                    ImVec2((c3.x + c0.x) * 0.5f, (c3.y + c0.y) * 0.5f)
                };
                state.selectionHoverHandle = -1;
                const ImVec2 mp = ImGui::GetIO().MousePos;
                const bool canHover = ImGui::IsMousePosValid(&mp) && !ImGui::GetIO().WantCaptureMouse;
                for (int hi = 0; hi < 8; ++hi) {
                    const ImVec2& h = handles[hi];
                    const bool hovered = canHover &&
                        std::abs(mp.x - h.x) <= 9.0f && std::abs(mp.y - h.y) <= 9.0f;
                    if (hovered) state.selectionHoverHandle = hi;
                    const bool pressed = state.selectionDragging && state.selectionActiveHandle == hi;
                    const float half = pressed ? 5.5f : (hovered ? 5.0f : 4.0f);
                    if (hovered || pressed) {
                        fg->AddRectFilled(ImVec2(h.x - half - 3.0f, h.y - half - 3.0f),
                                          ImVec2(h.x + half + 3.0f, h.y + half + 3.0f),
                                          IM_COL32(55, 142, 240, 70), 3.0f);
                    }
                    const ImU32 fill = pressed ? IM_COL32(55, 142, 240, 255) : IM_COL32(255, 255, 255, 255);
                    const ImU32 border = pressed ? IM_COL32(255, 255, 255, 255)
                                                 : (hovered ? IM_COL32(59, 130, 246, 255) : selCol);
                    fg->AddRectFilled(ImVec2(h.x - half, h.y - half), ImVec2(h.x + half, h.y + half),
                                      fill, 1.5f);
                    fg->AddRect(ImVec2(h.x - half, h.y - half), ImVec2(h.x + half, h.y + half),
                                border, 1.5f, 0, pressed ? 2.0f : 1.5f);
                }
            }
        }
    }

    // 5. Interactive Shape / Selection Drag Preview
    if (state.isDraggingPreview) {
        ImU32 prevCol = (state.activeTool == ToolKind::Frame) ? IM_COL32(55, 142, 240, 235) : IM_COL32(55, 142, 240, 220);
        ImVec2 s0 = c2s(state.dragStartCanvas);
        ImVec2 s1 = c2s(state.dragEndCanvas);
        if (state.activeTool == ToolKind::Line) {
            fg->AddLine(s0, s1, prevCol, 2.0f);
        } else if (state.activeTool == ToolKind::Rect || state.activeTool == ToolKind::SelectRect || state.activeTool == ToolKind::Frame) {
            ImVec2 rMin(std::min(s0.x, s1.x), std::min(s0.y, s1.y));
            ImVec2 rMax(std::max(s0.x, s1.x), std::max(s0.y, s1.y));
            if (state.activeTool == ToolKind::Frame) {
                fg->AddRectFilled(rMin, rMax, IM_COL32(55, 142, 240, 22));
            }
            fg->AddRect(rMin, rMax, prevCol, 0.0f, 0, 1.5f);
            if (state.activeTool == ToolKind::Frame) {
                int w = std::max(1, static_cast<int>(std::round(std::abs(state.dragEndCanvas.x - state.dragStartCanvas.x))));
                int h = std::max(1, static_cast<int>(std::round(std::abs(state.dragEndCanvas.y - state.dragStartCanvas.y))));
                char dimBuf[48];
                std::snprintf(dimBuf, sizeof(dimBuf), "%d x %d", w, h);
                fg->AddText(ImVec2(rMin.x, rMax.y + 4.0f), IM_COL32(96, 165, 250, 230), dimBuf);
            }
        } else if (state.activeTool == ToolKind::Ellipse) {
            ImVec2 center((s0.x + s1.x) * 0.5f, (s0.y + s1.y) * 0.5f);
            ImVec2 rad(std::abs(s1.x - s0.x) * 0.5f, std::abs(s1.y - s0.y) * 0.5f);
            fg->AddEllipse(center, rad, prevCol, 0.0f, 48, 1.8f);
        } else if ((state.activeTool == ToolKind::SelectLasso || state.activeTool == ToolKind::MagicFill) &&
                   state.pendingLasso.size() >= 2) {
            std::vector<ImVec2> pts;
            pts.reserve(state.pendingLasso.size());
            for (const auto& p : state.pendingLasso) {
                pts.push_back(c2s(p));
            }
            const bool isEnclose = (state.activeTool == ToolKind::MagicFill &&
                                    state.magicFillMode == MagicFillMode::Enclose);
            const ImU32 strokeCol = (state.activeTool == ToolKind::MagicFill)
                ? IM_COL32(72, 187, 255, 235)
                : prevCol;
            fg->AddPolyline(pts.data(), static_cast<int>(pts.size()), strokeCol, 0, isEnclose ? 1.8f : 2.2f);
            if (isEnclose && pts.size() >= 3) {
                fg->AddLine(pts.back(), pts.front(), IM_COL32(72, 187, 255, 130), 1.3f);
            }
        }
    }

    // 5b. Magic Fill Tap & Tune (ColorDrop) live threshold HUD
    if (state.magicFillTuning) {
        const ImVec2 anchorScr = c2s(state.magicFillAnchorCanvas);
        fg->AddCircle(anchorScr, 7.0f, IM_COL32(255, 255, 255, 220), 20, 2.2f);
        fg->AddCircle(anchorScr, 7.0f, IM_COL32(55, 142, 240, 240), 20, 1.2f);

        if (state.magicFillScrubMoved) {
            const float barW = 240.0f;
            const float barH = 38.0f;
            const float bx = (vpSize.x - barW) * 0.5f;
            const float by = 52.0f;
            const ImVec2 p0(bx, by);
            const ImVec2 p1(bx + barW, by + barH);
            fg->AddRectFilled(p0, p1, IM_COL32(22, 24, 30, 225), 8.0f);
            fg->AddRect(p0, p1, IM_COL32(255, 255, 255, 36), 8.0f, 0, 1.0f);

            const float tolFrac = std::clamp(state.magicFillLiveTolerance, 0.0f, 1.0f);
            char label[64];
            std::snprintf(label, sizeof(label), "Magic Fill Threshold  %.0f%%", tolFrac * 100.0f);
            fg->AddText(ImVec2(bx + 12.0f, by + 6.0f), IM_COL32(236, 240, 246, 245), label);

            if (state.magicFillHitLimit) {
                const char* warn = "Open";
                const ImVec2 ws = ImGui::CalcTextSize(warn);
                fg->AddText(ImVec2(bx + barW - ws.x - 12.0f, by + 6.0f),
                            IM_COL32(251, 191, 36, 240), warn);
            }

            const float trackX0 = bx + 12.0f;
            const float trackX1 = bx + barW - 12.0f;
            const float trackY0 = by + 26.0f;
            const float trackY1 = by + 31.0f;
            fg->AddRectFilled(ImVec2(trackX0, trackY0), ImVec2(trackX1, trackY1),
                              IM_COL32(255, 255, 255, 34), 2.5f);
            const float fillX = trackX0 + (trackX1 - trackX0) * tolFrac;
            if (fillX > trackX0 + 1.0f) {
                fg->AddRectFilled(ImVec2(trackX0, trackY0), ImVec2(fillX, trackY1),
                                  IM_COL32(55, 142, 240, 245), 2.5f);
            }
        }
    }

    // 6. Resize handles: shown under Transform for entered/selected Frame or
    // Image Layer, and also under Select/Frame when a Frame is selected on
    // the root canvas (not yet entered) so selection is clearly indicated.
    const bool showSelectedFrameHandles =
        !frameActive && state.selectedFrameId != 0 &&
        (state.activeTool == ToolKind::Select || state.activeTool == ToolKind::Frame);
    if (state.activeTool == ToolKind::Transform || showSelectedFrameHandles) {
        bool hasSelBox = false;
        bool isFrameBox = false; // frame boxes draw handles only (outline is drawn in section 2)
        float bx = 0.0f, by = 0.0f, bw = 0.0f, bh = 0.0f;
        int abIdx = doc.activeArtboardIndex();
        if (abIdx < 0 && state.selectedFrameId != 0) {
            for (size_t i = 0; i < doc.artboards().size(); ++i) {
                if (doc.artboards()[i].id == state.selectedFrameId) {
                    abIdx = static_cast<int>(i);
                    break;
                }
            }
        }
        const Layer* selImage = nullptr;
        if (state.activeTool == ToolKind::Transform && state.selectedImageLayerId != 0) {
            for (const auto& l : doc.layers()) {
                if (l && l->id == state.selectedImageLayerId && l->imageData.isImageLayer) {
                    selImage = l.get();
                    break;
                }
            }
        }
        if (abIdx >= 0 && abIdx < static_cast<int>(doc.artboards().size())) {
            const auto& ab = doc.artboards()[static_cast<size_t>(abIdx)];
            bx = static_cast<float>(ab.x);
            by = static_cast<float>(ab.y);
            bw = static_cast<float>(ab.width);
            bh = static_cast<float>(ab.height);
            hasSelBox = true;
            isFrameBox = true;
        } else if (selImage) {
            const auto& img = selImage->imageData;
            bx = img.x;
            by = img.y;
            bw = img.width;
            bh = img.height;
            hasSelBox = true;
        }
        if (hasSelBox && bw > 0.0f && bh > 0.0f) {
            ImVec2 tl = c2s({bx, by});
            ImVec2 tr = c2s({bx + bw, by});
            ImVec2 br = c2s({bx + bw, by + bh});
            ImVec2 bl = c2s({bx, by + bh});
            const ImU32 selCol = IM_COL32(55, 142, 240, 240);
            if (!isFrameBox) fg->AddQuad(tl, tr, br, bl, selCol, 1.5f);

            const ImVec2 handles[8] = {
                tl,
                ImVec2((tl.x + tr.x) * 0.5f, (tl.y + tr.y) * 0.5f),
                tr,
                ImVec2((tr.x + br.x) * 0.5f, (tr.y + br.y) * 0.5f),
                br,
                ImVec2((br.x + bl.x) * 0.5f, (br.y + bl.y) * 0.5f),
                bl,
                ImVec2((bl.x + tl.x) * 0.5f, (bl.y + tl.y) * 0.5f)
            };
            state.transformBoxHoverHandle = -1;
            const ImVec2 mpBox = ImGui::GetIO().MousePos;
            const bool canHoverBox = ImGui::IsMousePosValid(&mpBox) && !ImGui::GetIO().WantCaptureMouse;
            for (int hi = 0; hi < 8; ++hi) {
                const ImVec2& h = handles[hi];
                const bool hovered = canHoverBox &&
                    std::abs(mpBox.x - h.x) <= 9.0f && std::abs(mpBox.y - h.y) <= 9.0f;
                if (hovered) state.transformBoxHoverHandle = hi;
                const bool pressed = state.transformBoxDragging && state.transformBoxActiveHandle == hi;
                const float half = pressed ? 5.5f : (hovered ? 5.0f : 4.0f);
                if (hovered || pressed) {
                    fg->AddRectFilled(ImVec2(h.x - half - 3.0f, h.y - half - 3.0f),
                                      ImVec2(h.x + half + 3.0f, h.y + half + 3.0f),
                                      IM_COL32(55, 142, 240, 70), 3.0f);
                }
                const ImU32 fill = pressed ? IM_COL32(55, 142, 240, 255) : IM_COL32(255, 255, 255, 255);
                const ImU32 border = pressed ? IM_COL32(255, 255, 255, 255)
                                             : (hovered ? IM_COL32(59, 130, 246, 255) : selCol);
                fg->AddRectFilled(ImVec2(h.x - half, h.y - half), ImVec2(h.x + half, h.y + half),
                                  fill, 1.5f);
                fg->AddRect(ImVec2(h.x - half, h.y - half), ImVec2(h.x + half, h.y + half),
                            border, 1.5f, 0, pressed ? 2.0f : 1.5f);
            }

            if (!isFrameBox) {
                char dimLbl[48];
                std::snprintf(dimLbl, sizeof(dimLbl), "%d x %d",
                              static_cast<int>(std::round(bw)), static_cast<int>(std::round(bh)));
                fg->AddText(ImVec2((bl.x + br.x) * 0.5f - ImGui::CalcTextSize(dimLbl).x * 0.5f,
                                   std::max(bl.y, br.y) + 6.0f),
                            IM_COL32(59, 130, 246, 240), dimLbl);
            }
        }
    }
}

void drawCanvasCursor(const StudioState& state, ImVec2 mp) {
    ImDrawList* fg = ImGui::GetForegroundDrawList();
    const float dpiScale = std::max(1.0f, ImGui::GetIO().DisplayFramebufferScale.x);
    const float hair = 1.0f / dpiScale; // Exact 1 physical pixel thickness on HiDPI displays
    const float cx = std::floor(mp.x * dpiScale) / dpiScale + 0.5f * hair;
    const float cy = std::floor(mp.y * dpiScale) / dpiScale + 0.5f * hair;

    const bool lightBg = !state.showCanvasBg || isLightCanvas(state.canvasBgSRGB);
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

    // 3. Brush / Eraser Tool: 1px outline of the NEXT dab, from the same engine
    // geometry stampDab stamps with (BrushEngine::dabOutline): pressure-sized
    // diameter, tilt-driven angle/squash/widening, per-tip roundness clamps, the
    // graphite lobe edge, and the traced alpha silhouette of custom tips, then
    // mapped through the camera flip/rotation so it matches the canvas on screen.
    // Razor-thin 1px CSP Precision Crosshair when the dab is under 1.5px on screen.
    if (state.activeTool == ToolKind::Brush || state.activeTool == ToolKind::Eraser) {
        // Pressure at/below the pen's no-contact floor would collapse the outline
        // to the pressure minimum while hovering/aiming; show the nominal dab
        // there (Photoshop/CSP hover convention). In-stroke pressure is live.
        float cursorPressure = std::clamp(state.lastPressure, 0.0f, 1.0f);
        if (cursorPressure <= 0.02f) cursorPressure = 1.0f;

        constexpr int kSegs = 48;
        static thread_local std::vector<std::array<float, 2>> outlinePts;
        BrushEngine::dabOutline(state.brush, cursorPressure, state.lastTiltX, state.lastTiltY,
                                kSegs, outlinePts, 0.0f, 0.0f, state.lastBarrelRad, state.hasBarrel);
        const float scalePx = state.camera.physicalScale() / dpiScale;

        float maxRPx = 0.0f;
        for (const auto& p : outlinePts) {
            const Vec2 so = state.camera.canvasVectorToScreen({p[0], p[1]});
            maxRPx = std::max(maxRPx, std::sqrt(so.x * so.x + so.y * so.y) * scalePx);
        }
        if (maxRPx < 1.5f) {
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
        ImVec2 pts[kSegs];
        const int nPts = std::min<int>(kSegs, static_cast<int>(outlinePts.size()));
        for (int i = 0; i < nPts; ++i) {
            const Vec2 so = state.camera.canvasVectorToScreen(
                {outlinePts[static_cast<size_t>(i)][0], outlinePts[static_cast<size_t>(i)][1]});
            pts[i] = ImVec2(cx + so.x * scalePx, cy + so.y * scalePx);
        }
        if (nPts > 2) fg->AddPolyline(pts, nPts, contourCol, ImDrawFlags_Closed, hair);
        return;
    }

    // 4. Other Canvas Tools (Eyedropper, Fill, Text, Shapes, Selections)
    if (state.activeTool == ToolKind::Eyedropper) {
        drawCrispLine(ImVec2(cx, cy), ImVec2(cx + 8.0f, cy - 8.0f), hair * 1.15f);
        drawCrispLine(ImVec2(cx + 5.0f, cy - 9.0f), ImVec2(cx + 9.0f, cy - 5.0f), hair * 1.25f);
        drawCrispLine(ImVec2(cx + 8.0f, cy - 8.0f), ImVec2(cx + 11.5f, cy - 11.5f), hair * 1.8f);
    } else if (state.activeTool == ToolKind::Fill || state.activeTool == ToolKind::MagicFill) {
        drawCrispLine(ImVec2(cx - 1.0f, cy), ImVec2(cx + 5.5f, cy - 5.5f), hair * 1.15f);
        drawCrispLine(ImVec2(cx + 5.5f, cy - 5.5f), ImVec2(cx + 10.0f, cy - 1.0f), hair * 1.15f);
        drawCrispLine(ImVec2(cx + 10.0f, cy - 1.0f), ImVec2(cx + 3.8f, cy + 4.5f), hair * 1.15f);
        drawCrispLine(ImVec2(cx + 3.8f, cy + 4.5f), ImVec2(cx - 1.0f, cy), hair * 1.15f);
        fg->AddCircleFilled(ImVec2(cx - 2.0f, cy + 3.0f), 1.6f, primaryCol);
        if (state.activeTool == ToolKind::MagicFill) {
            drawCrispLine(ImVec2(cx - 6.0f, cy - 6.0f), ImVec2(cx - 6.0f, cy - 2.0f), hair);
            drawCrispLine(ImVec2(cx - 8.0f, cy - 4.0f), ImVec2(cx - 4.0f, cy - 4.0f), hair);
        }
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

} // namespace canvas
