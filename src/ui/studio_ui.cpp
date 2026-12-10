#include "ui/studio_ui.hpp"
#include "features/brush_presets.hpp"
#include "ui/atelier_logo.hpp"
#include "ui/studio_icons.hpp"
#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace canvas {

namespace {

bool minimalFilledSlider(const char* label, float* val, float vMin, float vMax,
                         float width, const char* fmt, bool logScale = false) {
    ImGui::PushID(label);
    const float labelH = ImGui::GetTextLineHeight();
    const float trackH = 6.0f;
    const float totalH = labelH + 4.0f + trackH + 4.0f;
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    char valBuf[32];
    std::snprintf(valBuf, sizeof(valBuf), fmt, *val);
    ImVec2 valSz = ImGui::CalcTextSize(valBuf);

    dl->AddText(p0, IM_COL32(204, 208, 220, 230), label);
    dl->AddText(ImVec2(p0.x + width - valSz.x, p0.y), IM_COL32(238, 242, 252, 245), valBuf);

    ImVec2 tMin(p0.x, p0.y + labelH + 4.0f);
    ImVec2 tMax(p0.x + width, tMin.y + trackH);

    ImGui::SetCursorScreenPos(ImVec2(p0.x, tMin.y - 3.0f));
    ImGui::InvisibleButton("##mslider", ImVec2(width, trackH + 8.0f));

    bool changed = false;
    if (ImGui::IsItemActive()) {
        float mouseX = ImGui::GetIO().MousePos.x;
        float t = std::clamp((mouseX - tMin.x) / std::max(1.0f, width), 0.0f, 1.0f);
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

    dl->AddRectFilled(tMin, tMax, IM_COL32(44, 46, 54, 225), 3.0f);
    float fillW = std::max(trackH, norm * width);
    if (norm > 0.001f) {
        dl->AddRectFilled(tMin, ImVec2(tMin.x + fillW, tMax.y), IM_COL32(148, 152, 166, 240), 3.0f);
    }
    if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
        float thumbX = std::clamp(tMin.x + norm * width, tMin.x + 3.0f, tMax.x - 3.0f);
        dl->AddCircleFilled(ImVec2(thumbX, (tMin.y + tMax.y) * 0.5f), 4.5f, IM_COL32(226, 228, 236, 255));
    }

    ImGui::SetCursorScreenPos(ImVec2(p0.x, p0.y + totalH));
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
    ImGui::PopID();
    return changed;
}

// Render a true BrushEngine-textured tapered S-curve preview (cached by key)
struct StrokePreviewCache {
    int width = 0;
    int height = 0;
    uint64_t key = 0;
    std::vector<uint8_t> alpha; // width * height
};

uint64_t hashBrushPreviewKey(const BrushSettings& b, int w, int h) noexcept {
    auto mix = [](uint64_t h0, uint32_t v) -> uint64_t {
        h0 ^= static_cast<uint64_t>(v) + 0x9e3779b97f4a7c15ULL + (h0 << 6) + (h0 >> 2);
        return h0;
    };
    uint64_t k = 14695981039346656037ULL;
    k = mix(k, static_cast<uint32_t>(b.tip));
    k = mix(k, static_cast<uint32_t>(std::round(b.size * 10.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.hardness * 100.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.opacity * 100.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.flow * 100.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.spacing * 100.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.scatter * 100.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.randomRotation * 1000.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.sizeJitter * 1000.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.pressureSizeMin * 1000.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.pressureSizeMax * 1000.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.pressureOpacityMin * 1000.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.pressureOpacityMax * 1000.0f)));
    k = mix(k, b.blendByDarken ? 1u : 0u);
    k = mix(k, static_cast<uint32_t>(std::round(b.pressureGamma * 1000.0f)));
    k = mix(k, b.pressureCurveActive ? 1u : 0u);
    for (const auto& pt : b.pressureCurve) {
        k = mix(k, static_cast<uint32_t>(std::round(pt[0] * 1000.0f)));
        k = mix(k, static_cast<uint32_t>(std::round(pt[1] * 1000.0f)));
    }
    k = mix(k, static_cast<uint32_t>(std::round(b.textureDepthPct * 10.0f)));
    k = mix(k, static_cast<uint32_t>(reinterpret_cast<uintptr_t>(b.customTip.get()) & 0xFFFFFFFFu));
    k = mix(k, static_cast<uint32_t>(b.customTips.size()));
    for (const auto& t : b.customTips) {
        k = mix(k, static_cast<uint32_t>(reinterpret_cast<uintptr_t>(t.get()) & 0xFFFFFFFFu));
    }
    k = mix(k, static_cast<uint32_t>(w));
    k = mix(k, static_cast<uint32_t>(h));
    return k;
}

void drawTexturedSCurve(ImDrawList* dl, ImVec2 origin, int w, int h,
                        const BrushSettings& srcBrush, ImU32 tintCol,
                        StrokePreviewCache& cache) {
    const uint64_t k = hashBrushPreviewKey(srcBrush, w, h);
    if (cache.key != k || cache.width != w || cache.height != h) {
        cache.width = w;
        cache.height = h;
        cache.key = k;
        cache.alpha.assign(static_cast<size_t>(w) * h, 0);

        SparseTileGrid grid(16);
        BrushEngine engine;
        BrushSettings b = srcBrush;
        b.eraser = false;
        b.stabilizer = 0.0f;
        b.size = std::clamp(srcBrush.size * 0.42f, 2.2f, static_cast<float>(h) * 0.62f);
        b.colorR = 1.0f;
        b.colorG = 1.0f;
        b.colorB = 1.0f;

        const float x0 = 6.0f, y0 = static_cast<float>(h) * 0.78f;
        const float x1 = static_cast<float>(w) * 0.34f, y1 = -static_cast<float>(h) * 0.16f;
        const float x2 = static_cast<float>(w) * 0.66f, y2 = static_cast<float>(h) * 1.16f;
        const float x3 = static_cast<float>(w) - 6.0f, y3 = static_cast<float>(h) * 0.22f;
        const ClipRect clip{true, 0, 0, w, h};
        constexpr int kSteps = 32;
        for (int i = 0; i <= kSteps; ++i) {
            float t = static_cast<float>(i) / static_cast<float>(kSteps);
            float u = 1.0f - t;
            float sx = u*u*u*x0 + 3.0f*u*u*t*x1 + 3.0f*u*t*t*x2 + t*t*t*x3;
            float sy = u*u*u*y0 + 3.0f*u*u*t*y1 + 3.0f*u*t*t*y2 + t*t*t*y3;
            float p = 0.12f + 0.88f * std::sin(t * 3.14159265f);
            StrokeSample s{sx, sy, p, 0.0f, 0.0f};
            if (i == 0) {
                engine.beginStroke(s);
                engine.stampDab(grid, b, s.x, s.y, s.pressure, 0.0f, 0.0f, false, clip);
            } else {
                engine.strokeTo(grid, b, s, false, clip);
            }
        }
        engine.endStroke();

        for (int py = 0; py < h; ++py) {
            for (int px = 0; px < w; ++px) {
                RGBA16F cell = grid.getPixel(px, py);
                if (cell.a == 0) continue;
                float a = std::clamp(halfToFloat(cell.a), 0.0f, 1.0f);
                cache.alpha[static_cast<size_t>(py) * w + px] = static_cast<uint8_t>(std::round(a * 255.0f));
            }
        }
    }

    const uint32_t baseRGB = tintCol & 0x00FFFFFFu;
    const uint32_t baseA = (tintCol >> 24) & 0xFFu;
    for (int py = 0; py < h; ++py) {
        const uint8_t* row = &cache.alpha[static_cast<size_t>(py) * w];
        int px = 0;
        while (px < w) {
            uint8_t a = row[px];
            if (a < 8) { ++px; continue; }
            int runEnd = px + 1;
            while (runEnd < w && std::abs(static_cast<int>(row[runEnd]) - static_cast<int>(a)) <= 12) {
                ++runEnd;
            }
            uint32_t effA = (static_cast<uint32_t>(a) * baseA) / 255u;
            dl->AddRectFilled(ImVec2(origin.x + px, origin.y + py),
                              ImVec2(origin.x + runEnd, origin.y + py + 1),
                              baseRGB | (effA << 24));
            px = runEnd;
        }
    }
}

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

        ImU32 borderCol = isActive
            ? IM_COL32(37, 99, 235, 225)
            : (lightBg ? IM_COL32(71, 85, 105, 110) : IM_COL32(148, 163, 184, 105));
        float thickness = isActive ? 1.5f : 1.0f;

        bg->AddQuad(p0, p1, p2, p3, borderCol, thickness);

        // Top-left low-opacity Figma-style frame label
        ImU32 labelCol = isActive
            ? (lightBg ? IM_COL32(37, 99, 235, 200) : IM_COL32(96, 165, 250, 210))
            : (lightBg ? IM_COL32(30, 41, 59, 130) : IM_COL32(226, 232, 240, 125));
        ImVec2 labelPos(p0.x, p0.y - ImGui::GetFontSize() - 4.0f);
        bg->AddText(labelPos, labelCol, ab.name.c_str());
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
        const ImU32 selCol = IM_COL32(37, 99, 235, 235);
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
                                          IM_COL32(37, 99, 235, 70), 3.0f);
                    }
                    const ImU32 fill = pressed ? IM_COL32(37, 99, 235, 255) : IM_COL32(255, 255, 255, 255);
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
        ImU32 prevCol = (state.activeTool == ToolKind::Frame) ? IM_COL32(37, 99, 235, 235) : IM_COL32(37, 99, 235, 220);
        ImVec2 s0 = c2s(state.dragStartCanvas);
        ImVec2 s1 = c2s(state.dragEndCanvas);
        if (state.activeTool == ToolKind::Line) {
            fg->AddLine(s0, s1, prevCol, 2.0f);
        } else if (state.activeTool == ToolKind::Rect || state.activeTool == ToolKind::SelectRect || state.activeTool == ToolKind::Frame) {
            ImVec2 rMin(std::min(s0.x, s1.x), std::min(s0.y, s1.y));
            ImVec2 rMax(std::max(s0.x, s1.x), std::max(s0.y, s1.y));
            if (state.activeTool == ToolKind::Frame) {
                fg->AddRectFilled(rMin, rMax, IM_COL32(37, 99, 235, 22));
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
        } else if (state.activeTool == ToolKind::SelectLasso && state.pendingLasso.size() >= 2) {
            std::vector<ImVec2> pts;
            for (const auto& p : state.pendingLasso) {
                pts.push_back(c2s(p));
            }
            fg->AddPolyline(pts.data(), static_cast<int>(pts.size()), prevCol, 0, 1.6f);
        }
    }

    // 6. Select Tool: Figma-style bounding box + 8 resize handles for active Frame or Image Layer
    if (state.activeTool == ToolKind::Select) {
        bool hasSelBox = false;
        float bx = 0.0f, by = 0.0f, bw = 0.0f, bh = 0.0f;
        const int abIdx = doc.activeArtboardIndex();
        const Layer* selImage = nullptr;
        if (state.selectedImageLayerId != 0) {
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
            const ImU32 selCol = IM_COL32(37, 99, 235, 240);
            fg->AddQuad(tl, tr, br, bl, selCol, 1.5f);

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
                                      IM_COL32(37, 99, 235, 70), 3.0f);
                }
                const ImU32 fill = pressed ? IM_COL32(37, 99, 235, 255) : IM_COL32(255, 255, 255, 255);
                const ImU32 border = pressed ? IM_COL32(255, 255, 255, 255)
                                             : (hovered ? IM_COL32(59, 130, 246, 255) : selCol);
                fg->AddRectFilled(ImVec2(h.x - half, h.y - half), ImVec2(h.x + half, h.y + half),
                                  fill, 1.5f);
                fg->AddRect(ImVec2(h.x - half, h.y - half), ImVec2(h.x + half, h.y + half),
                            border, 1.5f, 0, pressed ? 2.0f : 1.5f);
            }

            char dimLbl[48];
            std::snprintf(dimLbl, sizeof(dimLbl), "%d x %d",
                          static_cast<int>(std::round(bw)), static_cast<int>(std::round(bh)));
            fg->AddText(ImVec2((bl.x + br.x) * 0.5f - ImGui::CalcTextSize(dimLbl).x * 0.5f,
                               std::max(bl.y, br.y) + 6.0f),
                        IM_COL32(59, 130, 246, 240), dimLbl);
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
        const bool hasCustomTip = (state.brush.customTip && state.brush.customTip->valid()) ||
                                  !state.brush.customTips.empty();
        if (hasCustomTip) {
            // Custom tips stamp their full rectangle: show the rotated stamp outline
            // (size x roundness*size) instead of a circle that would clip it.
            const float angleRad = state.brush.angleDeg * 3.14159265f / 180.0f;
            const float cosA = std::cos(angleRad);
            const float sinA = std::sin(angleRad);
            const float roundness = std::clamp(state.brush.roundness, 0.1f, 1.0f);
            const float hx = rPx;
            const float hy = rPx * roundness;
            const ImVec2 corners[4] = {
                ImVec2(cx - hx, cy - hy), ImVec2(cx + hx, cy - hy),
                ImVec2(cx + hx, cy + hy), ImVec2(cx - hx, cy + hy)};
            ImVec2 pts[4];
            for (int i = 0; i < 4; ++i) {
                const float lx = corners[i].x - cx;
                const float ly = corners[i].y - cy;
                pts[i] = ImVec2(cx + lx * cosA - ly * sinA, cy + lx * sinA + ly * cosA);
            }
            fg->AddPolyline(pts, 4, contourCol, ImDrawFlags_Closed, hair);
        } else if (!isEraser && (state.brush.tip == BrushTipKind::GraphitePencil ||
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

bool isPointOverStudioChrome(float x,
                             float y,
                             const StudioState& state,
                             float displayW,
                             float /*displayH*/) noexcept {
    if (y <= 58.0f || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) return true;
    const float toolRailW = state.showLeftToolBar ? 40.0f : 0.0f;
    if (state.showLeftToolBar && x <= toolRailW) return true;
    if (state.showLeftSubSidebar && x <= (toolRailW + state.leftSubSidebarWidth + 4.0f)) return true;
    if (!state.showLeftSubSidebar && x <= (toolRailW + 26.0f) && y <= 92.0f) return true;
    if (state.showRightDock && x >= (displayW - state.layersPanelWidth - 4.0f)) return true;
    if (!state.showRightDock && x >= (displayW - 44.0f) && y >= 62.0f && y <= 104.0f) return true;
    return false;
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
        const float centerX = std::clamp((io.DisplaySize.x - centerTextW) * 0.5f,
                                         92.0f, std::max(92.0f, rightStartX - centerTextW - 12.0f));

        ImGui::SetCursorPos(ImVec2(centerX, (headerH - textH) * 0.5f));
        ImGui::TextUnformatted(centerBuf);

        state.headerDragMinX = 28.0f;
        state.headerDragMaxX = rightStartX;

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

    // Resizable, collapsible right-side Layers panel
    const float topChromeH = headerH + menuH;

    // =========================================================================
    // CSP LEFT TOOL ICON BAR (38px wide) + COLLAPSIBLE SUB-SIDEBAR
    // =========================================================================
    const float toolRailW = state.showLeftToolBar ? 40.0f : 0.0f;
    const float leftH = std::max(160.0f, io.DisplaySize.y - topChromeH);
    if (state.showLeftToolBar) {
        ImGui::SetNextWindowPos(ImVec2(0.0f, topChromeH), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(toolRailW, leftH), ImGuiCond_Always);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4.0f, 6.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 3.0f));
        ImGuiWindowFlags railFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                     ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                                     ImGuiWindowFlags_NoScrollbar;
        if (ImGui::Begin("##CSPToolRail", nullptr, railFlags)) {
            ImDrawList* rdl = ImGui::GetWindowDrawList();
            rdl->AddLine(ImVec2(toolRailW - 1.0f, topChromeH), ImVec2(toolRailW - 1.0f, topChromeH + leftH),
                         IM_COL32(54, 52, 63, 210), 1.0f);

            const auto& presets = features::studioBrushPresets();
            if (!state.customPresetsInitialized) {
                for (size_t i = 0; i < presets.size(); ++i) {
                    state.customPresetBrushes[i] = state.brush;
                    features::applyPresetToBrush(presets[i], state.customPresetBrushes[i]);
                }
                state.customPresetsInitialized = true;
                if (state.activePresetIdx >= 0 && state.activePresetIdx < static_cast<int>(presets.size())) {
                    // Adopt the preset's tip (e.g. the installed HB Sketch pencil) as the default.
                    state.brush = state.customPresetBrushes[state.activePresetIdx];
                }
            }
            // Keep active preset's customized settings synced (including [ / ] size shortcuts)
            if (state.activePresetIdx >= 0 && state.activePresetIdx < static_cast<int>(presets.size())) {
                state.customPresetBrushes[state.activePresetIdx] = state.brush;
            }
            auto switchToPreset = [&](int targetIdx) {
                if (targetIdx < 0 || targetIdx >= static_cast<int>(presets.size())) return;
                const float cr = state.brush.colorR;
                const float cg = state.brush.colorG;
                const float cb = state.brush.colorB;
                state.brush = state.customPresetBrushes[targetIdx];
                state.brush.colorR = cr;
                state.brush.colorG = cg;
                state.brush.colorB = cb;
                state.activePresetIdx = targetIdx;
                state.activeImportedBrushIdx = -1;
                state.customBrushMode = false;
                state.activeTool = state.brush.eraser ? ToolKind::Eraser : ToolKind::Brush;
            };

            auto toolBtn = [&](const char* id, ui::StudioIcon icon, ToolKind k, const char* tip) {
                bool active = (state.activeTool == k);
                if (ui::studioIconButton(id, icon, ImVec2(30.0f, 30.0f), active, tip)) {
                    state.activeTool = k;
                    state.brush.eraser = (k == ToolKind::Eraser);
                    state.customBrushMode = false;
                }
            };

            toolBtn("T_Select",     ui::StudioIcon::Select,     ToolKind::Select,      "Select (V)");
            toolBtn("T_Pan",        ui::StudioIcon::Pan,        ToolKind::Pan,         "Pan (Space)");
            toolBtn("T_Transform",  ui::StudioIcon::Transform,  ToolKind::Transform,   "Transform (T)");
            toolBtn("T_SelRect",    ui::StudioIcon::SelectRect, ToolKind::SelectRect,  "Rectangle Select (M)");
            toolBtn("T_Lasso",      ui::StudioIcon::Lasso,      ToolKind::SelectLasso, "Lasso Select (W)");
            toolBtn("T_Eyedrop",    ui::StudioIcon::Eyedropper, ToolKind::Eyedropper,  "Eyedropper (I)");
            toolBtn("T_Frame",      ui::StudioIcon::Frame,      ToolKind::Frame,       "Frame (F)");
            ImGui::Separator();

            // Pen, Pencil, and Brush each have their own distinct Lucide icon
            auto drawPresetToolBtn = [&](const char* id, ui::StudioIcon icon, int presetIdx, int cat, bool isActive, const char* tip) {
                if (ui::studioIconButton(id, icon, ImVec2(30.0f, 30.0f), isActive, tip)) {
                    switchToPreset(presetIdx);
                    state.subToolCategory = cat;
                }
            };
            const bool importedActive = (state.activeImportedBrushIdx >= 0);
            const bool brushMode =
                (state.activeTool == ToolKind::Brush && !state.brush.eraser && !importedActive);
            const bool activePresetInk =
                (state.activePresetIdx >= 0 &&
                 state.activePresetIdx < static_cast<int>(presets.size()) &&
                 presets[state.activePresetIdx].ink);
            const bool isPenActive = brushMode &&
                (activePresetInk ||
                 state.brush.tip == BrushTipKind::HardRound ||
                 state.brush.tip == BrushTipKind::FlatCalligraphy);
            const bool activePresetPencil =
                (state.activePresetIdx >= 0 &&
                 state.activePresetIdx < static_cast<int>(presets.size()) &&
                 presets[state.activePresetIdx].pencil);
            const bool isPencilActive =
                brushMode && (isGraphiteTip(state.brush.tip) || activePresetPencil);
            const bool isBrushActive = brushMode && !isPenActive && !isPencilActive;

            drawPresetToolBtn("T_Pen",    ui::StudioIcon::Pen,    state.lastPenPresetIdx,    2, isPenActive,    "Pen / Ink (Inker, Ballpoint Pen)");
            drawPresetToolBtn("T_Pencil", ui::StudioIcon::Pencil, state.lastPencilPresetIdx, 0, isPencilActive, "Pencil (B)");
            drawPresetToolBtn("T_Brush",  ui::StudioIcon::Brush,  state.lastBrushPresetIdx,  1, isBrushActive,  "Brush (Airbrush / Charcoal)");

            // Imported / custom brushes, directly below the standard brush.
            {
                const bool customActive = state.customBrushMode || importedActive;
                if (ui::studioIconButton("T_CustomBrush", ui::StudioIcon::CustomBrush,
                                         ImVec2(30.0f, 30.0f), customActive,
                                         "Custom brushes")) {
                    state.customBrushMode = !state.customBrushMode;
                    state.showLeftSubSidebar = true;
                    if (state.customBrushMode && !state.importedBrushes.empty()) {
                        int target = state.activeImportedBrushIdx;
                        if (target < 0 || target >= static_cast<int>(state.importedBrushes.size())) {
                            target = 0;
                        }
                        auto& imp = state.importedBrushes[static_cast<size_t>(target)];
                        const float cr = state.brush.colorR;
                        const float cg = state.brush.colorG;
                        const float cb = state.brush.colorB;
                        state.brush = imp.settings;
                        state.brush.colorR = cr;
                        state.brush.colorG = cg;
                        state.brush.colorB = cb;
                        state.brush.eraser = false;
                        state.activeTool = ToolKind::Brush;
                        state.activePresetIdx = -1;
                        state.activeImportedBrushIdx = target;
                    }
                }
            }

            if (ui::studioIconButton("T_Eraser", ui::StudioIcon::Eraser, ImVec2(30.0f, 30.0f),
                                     state.activeTool == ToolKind::Eraser, "Eraser (E)")) {
                switchToPreset(state.lastEraserPresetIdx);
            }
            toolBtn("T_Fill",       ui::StudioIcon::Bucket,     ToolKind::Fill,        "Fill (G)");
            toolBtn("T_Line",       ui::StudioIcon::Line,       ToolKind::Line,        "Line (L)");
            toolBtn("T_Rect",       ui::StudioIcon::Rect,       ToolKind::Rect,        "Rectangle (U)");
            toolBtn("T_Ellipse",    ui::StudioIcon::Ellipse,    ToolKind::Ellipse,     "Ellipse (O)");
            toolBtn("T_Text",       ui::StudioIcon::Text,       ToolKind::Text,        "Text (X)");

            // Bottom Primary / Secondary / Transparent swatches (larger for visibility)
            const float swAreaY = topChromeH + leftH - 60.0f;
            if (ImGui::GetCursorScreenPos().y < swAreaY) {
                ImGui::SetCursorScreenPos(ImVec2(4.0f, swAreaY));
                ImVec2 bgPos(15.0f, swAreaY + 11.0f);
                ImVec2 fgPos(4.0f, swAreaY + 1.0f);
                ImU32 secCol = IM_COL32(
                    static_cast<int>(std::clamp(state.secondaryColorSRGB[0], 0.0f, 1.0f) * 255.0f),
                    static_cast<int>(std::clamp(state.secondaryColorSRGB[1], 0.0f, 1.0f) * 255.0f),
                    static_cast<int>(std::clamp(state.secondaryColorSRGB[2], 0.0f, 1.0f) * 255.0f), 255);
                ImU32 priCol = IM_COL32(
                    static_cast<int>(std::clamp(state.colorSRGB[0], 0.0f, 1.0f) * 255.0f),
                    static_cast<int>(std::clamp(state.colorSRGB[1], 0.0f, 1.0f) * 255.0f),
                    static_cast<int>(std::clamp(state.colorSRGB[2], 0.0f, 1.0f) * 255.0f), 255);
                rdl->AddRectFilled(bgPos, ImVec2(bgPos.x + 20.0f, bgPos.y + 20.0f), secCol, 3.0f);
                rdl->AddRect(bgPos, ImVec2(bgPos.x + 20.0f, bgPos.y + 20.0f), IM_COL32(140, 142, 154, 220), 3.0f);
                rdl->AddRectFilled(fgPos, ImVec2(fgPos.x + 20.0f, fgPos.y + 20.0f), priCol, 3.0f);
                rdl->AddRect(fgPos, ImVec2(fgPos.x + 20.0f, fgPos.y + 20.0f), IM_COL32(220, 224, 234, 240), 3.0f);
                if (ImGui::InvisibleButton("##RailColorSwap", ImVec2(32.0f, 32.0f))) {
                    for (int c = 0; c < 3; ++c) std::swap(state.colorSRGB[c], state.secondaryColorSRGB[c]);
                    state.syncColorFromSRGB();
                    ImGui::ColorConvertRGBtoHSV(state.colorSRGB[0], state.colorSRGB[1], state.colorSRGB[2],
                                                state.colorHue, state.colorSat, state.colorVal);
                    state.colorHue *= 360.0f;
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Swap Foreground / Background Color");

                // Transparent / Eraser toggle bar
                ImVec2 trMin(5.0f, swAreaY + 37.0f);
                for (int c = 0; c < 7; ++c) {
                    ImU32 chk = (c & 1) ? IM_COL32(190, 192, 200, 255) : IM_COL32(236, 238, 244, 255);
                    rdl->AddRectFilled(ImVec2(trMin.x + c * 4.2f, trMin.y),
                                       ImVec2(trMin.x + (c + 1) * 4.2f, trMin.y + 10.0f), chk);
                }
                rdl->AddRect(trMin, ImVec2(trMin.x + 30.0f, trMin.y + 10.0f),
                             state.brush.eraser ? IM_COL32(59, 130, 246, 255) : IM_COL32(120, 122, 134, 210), 1.0f);
                ImGui::SetCursorScreenPos(trMin);
                if (ImGui::InvisibleButton("##RailTranspBtn", ImVec2(30.0f, 12.0f))) {
                    state.brush.eraser = !state.brush.eraser;
                    state.activeTool = state.brush.eraser ? ToolKind::Eraser : ToolKind::Brush;
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Toggle Transparent / Eraser (E)");
            }
        }
        ImGui::End();
        ImGui::PopStyleVar(4);
    }

    if (!state.showLeftSubSidebar) {
        ImGui::SetNextWindowPos(ImVec2(toolRailW + 4.0f, topChromeH + 6.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(24.0f, 26.0f), ImGuiCond_Always);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(2.0f, 2.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 4.0f);
        ImGuiWindowFlags expFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                    ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                                    ImGuiWindowFlags_NoScrollbar;
        if (ImGui::Begin("##CSPExpandBtn", nullptr, expFlags)) {
            if (ImGui::Button(">##OpenCSP", ImVec2(20.0f, 22.0f))) {
                state.showLeftSubSidebar = true;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Expand Tool Sidebar");
        }
        ImGui::End();
        ImGui::PopStyleVar(2);
    } else {
        state.leftSubSidebarWidth = std::clamp(state.leftSubSidebarWidth, 196.0f, 340.0f);
        const float sbX = toolRailW;
        const float sbW = state.leftSubSidebarWidth;
        ImGui::SetNextWindowPos(ImVec2(sbX, topChromeH), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(sbW, leftH), ImGuiCond_Always);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 6.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f, 4.0f));
        ImGuiWindowFlags sbFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoScrollbar;
        if (ImGui::Begin("##CSPSubSidebar", nullptr, sbFlags)) {
            ImDrawList* sbdl = ImGui::GetWindowDrawList();

            // Right-edge resize handle
            ImGui::SetCursorScreenPos(ImVec2(sbX + sbW - 5.0f, topChromeH));
            ImGui::InvisibleButton("##CSPResizeEdge", ImVec2(5.0f, leftH));
            const bool sbResHov = ImGui::IsItemHovered();
            const bool sbResAct = ImGui::IsItemActive();
            if (sbResHov || sbResAct) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            if (sbResAct && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
                state.leftSubSidebarWidth = std::clamp(io.MousePos.x - sbX, 196.0f, 340.0f);
            }
            sbdl->AddLine(ImVec2(sbX + sbW - 1.0f, topChromeH), ImVec2(sbX + sbW - 1.0f, topChromeH + leftH),
                          (sbResHov || sbResAct) ? IM_COL32(120, 175, 255, 220) : IM_COL32(54, 52, 63, 210),
                          (sbResHov || sbResAct) ? 2.0f : 1.0f);

            // Top collapse bar
            ImGui::SetCursorPos(ImVec2(8.0f, 4.0f));
            ImGui::TextUnformatted(state.customBrushMode ? "Custom Brushes" : "Sub Tool");
            ImGui::SameLine(sbW - 30.0f);
            if (ImGui::Button("<<##HideCSP", ImVec2(24.0f, 18.0f))) {
                state.showLeftSubSidebar = false;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Collapse Sidebar");

            ImGui::BeginChild("##CSPScrollBody", ImVec2(sbW - 16.0f, leftH - 30.0f), false);
            const float innerW = ImGui::GetContentRegionAvail().x;
            const auto& presets = features::studioBrushPresets();

            // --- 1. SUB TOOL PRESET LIST (filtered to active tool group only) ---
            if (!state.customBrushMode) {
                static StrokePreviewCache sPresetCaches[16];
                const bool activePresetPencil =
                    (state.activePresetIdx >= 0 &&
                     state.activePresetIdx < static_cast<int>(presets.size()) &&
                     presets[state.activePresetIdx].pencil);
                const bool showPencils = (state.activeTool == ToolKind::Brush &&
                                          (isGraphiteTip(state.brush.tip) || activePresetPencil));
                const bool activePresetInk =
                    (state.activePresetIdx >= 0 &&
                     state.activePresetIdx < static_cast<int>(presets.size()) &&
                     presets[state.activePresetIdx].ink);
                const bool showPens    = (state.activeTool == ToolKind::Brush &&
                                          (activePresetInk ||
                                           state.brush.tip == BrushTipKind::HardRound || state.brush.tip == BrushTipKind::FlatCalligraphy));
                const bool showBrushes = (state.activeTool == ToolKind::Brush && !showPencils && !showPens);
                const bool showErasers = (state.activeTool == ToolKind::Eraser);

                int shownCount = 0;
                for (size_t i = 0; i < presets.size(); ++i) {
                    const auto& pr = presets[i];
                    const bool prPencil = !pr.eraser && (pr.pencil || isGraphiteTip(pr.tip));
                    const bool prPen    = !pr.eraser && (pr.ink || pr.tip == BrushTipKind::HardRound || pr.tip == BrushTipKind::FlatCalligraphy);
                    const bool prBrush  = !pr.eraser && !prPencil && !prPen;
                    const bool prEraser = pr.eraser;

                    const bool match = (showPencils && prPencil) ||
                                       (showPens    && prPen)    ||
                                       (showBrushes && prBrush)  ||
                                       (showErasers && prEraser);
                    if (!match) continue;
                    shownCount++;

                    bool selected = (state.activePresetIdx == static_cast<int>(i));
                    ImVec2 rMin = ImGui::GetCursorScreenPos();
                    const float rowH = 30.0f;
                    ImDrawList* dl = ImGui::GetWindowDrawList();
                    ImU32 bg = selected ? IM_COL32(37, 99, 235, 165) : IM_COL32(42, 42, 50, 210);
                    dl->AddRectFilled(rMin, ImVec2(rMin.x + innerW, rMin.y + rowH), bg, 4.0f);

                    BrushSettings pbs;
                    pbs.tip = pr.tip;
                    pbs.customTip = pr.customTip;
                    pbs.size = pr.size;
                    pbs.hardness = pr.hardness;
                    pbs.opacity = pr.opacity;
                    pbs.flow = pr.flow;
                    pbs.spacing = pr.spacing;
                    pbs.scatter = pr.scatter;
                    pbs.angleDeg = pr.angleDeg;
                    pbs.roundness = pr.roundness;
                    pbs.randomRotation = pr.randomRotation;
                    pbs.sizeJitter = pr.sizeJitter;
                    drawTexturedSCurve(dl, ImVec2(rMin.x + 6.0f, rMin.y + 4.0f), 84, 22,
                                       pbs, IM_COL32(236, 240, 248, 240), sPresetCaches[i % 16]);

                    const float ty = rMin.y + (rowH - ImGui::GetTextLineHeight()) * 0.5f;
                    dl->AddText(ImVec2(rMin.x + 96.0f, ty), IM_COL32(238, 240, 246, 250), pr.name);

                    ImGui::SetCursorScreenPos(rMin);
                    std::string btnId = std::string("##PresetRow_") + std::to_string(i);
                    if (ImGui::InvisibleButton(btnId.c_str(), ImVec2(innerW, rowH))) {
                        const float cr = state.brush.colorR;
                        const float cg = state.brush.colorG;
                        const float cb = state.brush.colorB;
                        state.brush = state.customPresetBrushes[i];
                        state.brush.colorR = cr;
                        state.brush.colorG = cg;
                        state.brush.colorB = cb;
                        state.activeTool = state.brush.eraser ? ToolKind::Eraser : ToolKind::Brush;
                        state.activePresetIdx = static_cast<int>(i);
                        state.activeImportedBrushIdx = -1;
                        state.customBrushMode = false;
                        if (prEraser) state.lastEraserPresetIdx = static_cast<int>(i);
                        else if (prPencil) state.lastPencilPresetIdx = static_cast<int>(i);
                        else if (prPen) state.lastPenPresetIdx = static_cast<int>(i);
                        else state.lastBrushPresetIdx = static_cast<int>(i);
                    }
                    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                        state.showBrushEditor = true;
                        state.brushEditorPresetIdx = static_cast<int>(i);
                        state.brushEditorImportedIdx = -1;
                    }
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("Left-click to select · Right-click to edit brush");
                    }
                }
                if (shownCount == 0) {
                    ImGui::TextDisabled("Active tool has no sub-presets");
                }
            }

            ImGui::Spacing();
            ImGui::Separator();
            // Imported Photoshop (.abr) / Clip Studio (.sut) / Procreate (.brush) tips
            {
                if (ImGui::Button("Import ABR / SUT / Procreate Brush...", ImVec2(innerW, 24.0f))) {
                    actions.wantImportBrushes = true;
                }
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("Import Photoshop .abr, Clip Studio .sut, Procreate .brush, or a PNG/JPG brush tip");
                }
                ImGui::Spacing();
                if (state.customBrushMode) {
                    ImGui::TextDisabled("ONLY YOUR CUSTOM BRUSHES");
                } else {
                    ImGui::TextDisabled("IMPORTED BRUSHES");
                }
                if (state.importedBrushes.empty()) {
                    ImGui::TextDisabled(state.customBrushMode
                        ? "No custom brushes yet - import one below."
                        : "No imported brushes yet.");
                } else {
                    static StrokePreviewCache sImportedCaches[32];
                    int moveFrom = -1, moveTo = -1, deleteIdx = -1;
                    for (size_t i = 0; i < state.importedBrushes.size(); ++i) {
                        auto& imp = state.importedBrushes[i];
                        const int idx = static_cast<int>(i);
                        const bool selected = (state.activeImportedBrushIdx == idx);
                        ImVec2 rMin = ImGui::GetCursorScreenPos();
                        const float rowH = 30.0f;
                        ImDrawList* dl = ImGui::GetWindowDrawList();
                        ImU32 rowBg = selected ? IM_COL32(37, 99, 235, 165) : IM_COL32(42, 42, 50, 210);
                        dl->AddRectFilled(rMin, ImVec2(rMin.x + innerW, rMin.y + rowH), rowBg, 4.0f);

                        // Use the same textured S-curve preview as the built-in brushes.
                        drawTexturedSCurve(dl, ImVec2(rMin.x + 6.0f, rMin.y + 4.0f), 84, 22,
                                           imp.settings, IM_COL32(236, 240, 248, 240),
                                           sImportedCaches[i % 32]);

                        if (state.renamingImportedBrushIdx == idx) {
                            ImGui::SetCursorScreenPos(ImVec2(rMin.x + 96.0f,
                                rMin.y + (rowH - ImGui::GetFrameHeight()) * 0.5f));
                            ImGui::SetNextItemWidth(innerW - 100.0f);
                            if (state.focusImportedBrushRename) {
                                ImGui::SetKeyboardFocusHere();
                                state.focusImportedBrushRename = false;
                            }
                            const bool commit = ImGui::InputText("##RenameImportedBrush",
                                state.renameImportedBrushBuf, sizeof(state.renameImportedBrushBuf),
                                ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
                            if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                                state.renamingImportedBrushIdx = -1;
                            } else if (commit || (!ImGui::IsItemActive() && ImGui::IsMouseClicked(ImGuiMouseButton_Left))) {
                                std::string trimmed = state.renameImportedBrushBuf;
                                while (!trimmed.empty() && (trimmed.back() == ' ' || trimmed.back() == '\t')) trimmed.pop_back();
                                const size_t firstNonWs = trimmed.find_first_not_of(" \t");
                                if (firstNonWs == std::string::npos) {
                                    trimmed = "Brush " + std::to_string(idx + 1);
                                } else if (firstNonWs > 0) {
                                    trimmed = trimmed.substr(firstNonWs);
                                }
                                if (imp.name != trimmed) {
                                    imp.name = std::move(trimmed);
                                    state.brushLibraryDirty = true;
                                }
                                state.renamingImportedBrushIdx = -1;
                            }
                        } else {
                            const float ty = rMin.y + (rowH - ImGui::GetTextLineHeight()) * 0.5f;
                            dl->AddText(ImVec2(rMin.x + 96.0f, ty), IM_COL32(238, 240, 246, 250),
                                        imp.name.c_str());

                            ImGui::SetCursorScreenPos(rMin);
                            const std::string rowId = "##ImportedBrushRow" + std::to_string(i);
                            ImGui::PushStyleColor(ImGuiCol_Header, IM_COL32(0, 0, 0, 0));
                            ImGui::PushStyleColor(ImGuiCol_HeaderHovered, IM_COL32(0, 0, 0, 0));
                            ImGui::PushStyleColor(ImGuiCol_HeaderActive, IM_COL32(0, 0, 0, 0));
                            const bool rowClicked = ImGui::Selectable(
                                rowId.c_str(), selected, ImGuiSelectableFlags_AllowOverlap,
                                ImVec2(innerW, rowH));
                            ImGui::PopStyleColor(3);
                            if (rowClicked) {
                                const float cr = state.brush.colorR;
                                const float cg = state.brush.colorG;
                                const float cb = state.brush.colorB;
                                state.brush = imp.settings;
                                state.brush.colorR = cr;
                                state.brush.colorG = cg;
                                state.brush.colorB = cb;
                                state.brush.eraser = false;
                                state.activeTool = ToolKind::Brush;
                                state.activePresetIdx = -1;
                                state.activeImportedBrushIdx = idx;
                                state.showToast("Selected " + imp.name);
                            }
                            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                                state.renamingImportedBrushIdx = idx;
                                std::snprintf(state.renameImportedBrushBuf,
                                              sizeof(state.renameImportedBrushBuf), "%s", imp.name.c_str());
                                state.focusImportedBrushRename = true;
                            }
                            if (ImGui::BeginPopupContextItem(("##ImportedBrushCtx" + std::to_string(i)).c_str())) {
                                if (ImGui::MenuItem("Edit brush…")) {
                                    state.showBrushEditor = true;
                                    state.brushEditorPresetIdx = -1;
                                    state.brushEditorImportedIdx = idx;
                                }
                                if (ImGui::MenuItem("Rename")) {
                                    state.renamingImportedBrushIdx = idx;
                                    std::snprintf(state.renameImportedBrushBuf,
                                                  sizeof(state.renameImportedBrushBuf), "%s", imp.name.c_str());
                                    state.focusImportedBrushRename = true;
                                }
                                ImGui::Separator();
                                if (ImGui::MenuItem("Move Up", nullptr, false, idx > 0)) {
                                    moveFrom = idx;
                                    moveTo = idx - 1;
                                }
                                if (ImGui::MenuItem("Move Down", nullptr, false,
                                        idx + 1 < static_cast<int>(state.importedBrushes.size()))) {
                                    moveFrom = idx;
                                    moveTo = idx + 1;
                                }
                                ImGui::Separator();
                                if (ImGui::MenuItem("Delete")) deleteIdx = idx;
                                ImGui::EndPopup();
                            }
                        }
                    }

                    if (moveFrom >= 0 && moveTo >= 0) {
                        std::swap(state.importedBrushes[static_cast<size_t>(moveFrom)],
                                  state.importedBrushes[static_cast<size_t>(moveTo)]);
                        if (state.activeImportedBrushIdx == moveFrom) {
                            state.activeImportedBrushIdx = moveTo;
                        } else if (state.activeImportedBrushIdx == moveTo) {
                            state.activeImportedBrushIdx = moveFrom;
                        }
                        state.brushLibraryDirty = true;
                    }

                    if (deleteIdx >= 0 && deleteIdx < static_cast<int>(state.importedBrushes.size())) {
                        auto& victim = state.importedBrushes[static_cast<size_t>(deleteIdx)];
                        if (!victim.iconFile.empty()) {
                            state.pendingBrushFileRemove.push_back(victim.iconFile);
                        }
                        for (const auto& tipFile : victim.tipFiles) {
                            if (!tipFile.empty()) state.pendingBrushFileRemove.push_back(tipFile);
                        }
                        if (!victim.textureFile.empty()) {
                            state.pendingBrushFileRemove.push_back(victim.textureFile);
                        }
                        state.importedBrushes.erase(state.importedBrushes.begin() + deleteIdx);
                        if (state.activeImportedBrushIdx == deleteIdx) {
                            state.activeImportedBrushIdx = -1;
                        } else if (state.activeImportedBrushIdx > deleteIdx) {
                            --state.activeImportedBrushIdx;
                        }
                        if (state.renamingImportedBrushIdx == deleteIdx) {
                            state.renamingImportedBrushIdx = -1;
                        }
                        state.brushLibraryDirty = true;
                    }
                }
            }

            if (!state.customBrushMode) {
            ImGui::Spacing();
            ImGui::Separator();

            // --- 2. TOOL PROPERTY ---
            {
                ImVec2 hdrStart = ImGui::GetCursorScreenPos();
                const float hdrH = 22.0f;
                ImGui::SetCursorScreenPos(ImVec2(hdrStart.x, hdrStart.y + (hdrH - ImGui::GetTextLineHeight()) * 0.5f));
                ImGui::TextUnformatted("Tool property");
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

                minimalFilledSlider("Size", &state.brush.size, 0.7f, 300.0f, innerW, "%.1f", true);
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
                }
            }

            ImGui::Spacing();
            ImGui::Separator();

            // --- 3. BRUSH SIZE PRESET GRID ---
            ImGui::TextUnformatted("Brush size");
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
                    ImU32 cellBg = isSel ? IM_COL32(37, 99, 235, 200) : IM_COL32(44, 44, 52, 220);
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
                const ImDrawIdx baseVtx = dl->_VtxCurrentIdx;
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

            ImGui::EndChild();
        }
        ImGui::End();
        ImGui::PopStyleVar(4);
    }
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

            // Panel header: Layers (or Frame name) + Add / Bin / Collapse (Lucide icons)
            if (hasActiveFrame) {
                if (ui::studioIconButton("BackToAllLayers", ui::StudioIcon::ArrowLeft, ImVec2(22.0f, 22.0f),
                                         false, "Show All Canvas Layers", false, 13.0f)) {
                    doc.setActiveArtboardIndex(-1);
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

            // + Add Layer (scoped to active frame if one is selected)
            if (ui::studioIconButton("AddLayer", ui::StudioIcon::Plus, ImVec2(hdrBtnSz, hdrBtnSz), false, "Add Layer", false, 14.0f)) {
                char newName[64];
                std::snprintf(newName, sizeof(newName), "Layer %zu", doc.layers().size() + 1);
                Layer& created = doc.addLayer(newName);
                created.frameId = activeFrameId;
                doc.recordLayerAdded(doc.layers().size() - 1);
                state.selectedImageLayerId = 0;
                state.lastLayerBeforeSelection = 0;
                doc.markModified();
                state.renamingLayerIdx = -1;
            }

            ImGui::SameLine(0, 2);
            const bool canDel = doc.layers().size() > 1;
            if (!canDel) ImGui::BeginDisabled();
            if (ui::studioIconButton("DelLayer", ui::StudioIcon::Trash, ImVec2(hdrBtnSz, hdrBtnSz), false,
                                     canDel ? "Delete Active Layer" : "Cannot delete last layer", true, 14.0f)) {
                if (doc.deleteLayerRecorded(doc.activeLayerIndex())) {
                    doc.markModified();
                    state.selectedImageLayerId = 0;
                    state.lastLayerBeforeSelection = 0;
                    state.renamingLayerIdx = -1;
                }
            }
            if (!canDel) ImGui::EndDisabled();

            ImGui::SameLine(0, 2);
            if (ui::studioIconButton("CollapseLayers", ui::StudioIcon::CollapseRight, ImVec2(hdrBtnSz, hdrBtnSz),
                                     false, "Collapse Layers Panel", false, 14.0f)) {
                state.showRightDock = false;
                state.renamingLayerIdx = -1;
            }

            ImGui::SetCursorPosY(34.0f);
            ImGui::Separator();

            // Figma-style Frame Presets when Frame tool is active
            if (state.activeTool == ToolKind::Frame) {
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, 4.0f));
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 4.0f));
                ImGui::TextDisabled("FRAME PRESETS");

                struct FramePreset { const char* name; int w; int h; };
                static constexpr FramePreset kFramePresets[] = {
                    {"iPhone 16",       393,  852},
                    {"Android",         412,  915},
                    {"iPad Pro",        834, 1194},
                    {"Desktop",        1440, 1024},
                    {"MacBook Pro 14", 1512,  982},
                    {"Instagram",      1080, 1080},
                    {"1080p HD",       1920, 1080},
                    {"A4 Print",       2480, 3508},
                };
                const float btnW = std::max(72.0f, (ImGui::GetContentRegionAvail().x - 6.0f) * 0.5f);
                for (size_t fp = 0; fp < std::size(kFramePresets); ++fp) {
                    const auto& pr = kFramePresets[fp];
                    char lbl[64];
                    std::snprintf(lbl, sizeof(lbl), "%s\n%dx%d", pr.name, pr.w, pr.h);
                    if (ImGui::Button(lbl, ImVec2(btnW, 34.0f))) {
                        actions.wantCreateFrame = true;
                        actions.newFrameW = pr.w;
                        actions.newFrameH = pr.h;
                        actions.newFrameName = pr.name;
                    }
                    if ((fp % 2) == 0 && fp + 1 < std::size(kFramePresets)) {
                        ImGui::SameLine();
                    }
                }

                ImGui::Spacing();
                ImGui::TextDisabled("CUSTOM SIZE");
                const float dimW = std::max(46.0f, (ImGui::GetContentRegionAvail().x - 16.0f) * 0.5f);
                ImGui::SetNextItemWidth(dimW);
                ImGui::InputInt("##CustomFrameW", &state.customFrameW, 0, 0);
                ImGui::SameLine();
                ImGui::TextUnformatted("x");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(dimW);
                ImGui::InputInt("##CustomFrameH", &state.customFrameH, 0, 0);
                state.customFrameW = std::clamp(state.customFrameW, 32, 16384);
                state.customFrameH = std::clamp(state.customFrameH, 32, 16384);
                if (ImGui::Button("Create Frame", ImVec2(-1.0f, 26.0f))) {
                    actions.wantCreateFrame = true;
                    actions.newFrameW = state.customFrameW;
                    actions.newFrameH = state.customFrameH;
                    actions.newFrameName = "Frame";
                }
                ImGui::PopStyleVar(2);
                ImGui::Separator();
            }

            // Transform Inspector when Select tool has a Frame or Image Layer active
            const bool hasSelImage = (!hasActiveFrame && state.selectedImageLayerId != 0 &&
                [&]() {
                    for (const auto& l : doc.layers()) {
                        if (l && l->id == state.selectedImageLayerId && l->imageData.isImageLayer) return true;
                    }
                    return false;
                }());
            if (state.activeTool == ToolKind::Select && (hasActiveFrame || hasSelImage)) {
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, 3.0f));
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 4.0f));
                ImGui::TextDisabled(hasActiveFrame ? "FRAME TRANSFORM" : "IMAGE TRANSFORM");
                const float halfW = std::max(46.0f, (ImGui::GetContentRegionAvail().x - 8.0f) * 0.5f);
                if (hasActiveFrame) {
                    auto& ab = doc.artboards()[static_cast<size_t>(activeAbIdx)];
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
                        doc.markModified();
                    }
                } else {
                    Layer* selLayer = nullptr;
                    for (auto& l : doc.layers()) {
                        if (l && l->id == state.selectedImageLayerId) { selLayer = l.get(); break; }
                    }
                    if (!selLayer) selLayer = &doc.activeLayer();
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
                ImGui::PopStyleVar(2);
                ImGui::Separator();
            }

            // Minimalistic layer list (top-most layer at top)
            const float exportPanelReserve = hasActiveFrame ? 112.0f : 0.0f;
            ImGui::BeginChild("##LayersScroll", ImVec2(0, -exportPanelReserve), false);
            ImGui::Dummy(ImVec2(0.0f, 4.0f));

            // Show Frames in the Layers list (root view)
            if (!hasActiveFrame && !doc.artboards().empty()) {
                for (size_t fi = 0; fi < doc.artboards().size(); ++fi) {
                    const auto& ab = doc.artboards()[fi];
                    ImGui::PushID(static_cast<int>(ab.id) + 100000);
                    const float rowH = 30.0f;
                    const float availW = ImGui::GetContentRegionAvail().x;
                    ImVec2 rowStart = ImGui::GetCursorScreenPos();
                    pdl = ImGui::GetWindowDrawList();

                    ImGui::InvisibleButton("##FrameLayerRow", ImVec2(availW, rowH));
                    const bool hov = ImGui::IsItemHovered();
                    if (hov) {
                        pdl->AddRectFilled(rowStart, ImVec2(rowStart.x + availW, rowStart.y + rowH),
                                           IM_COL32(48, 52, 66, 175), 4.0f);
                    }
                    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
                        const bool hadSelectedImage = (state.selectedImageLayerId != 0);
                        uint64_t restoreLayerId = 0;
                        if (hadSelectedImage) {
                            restoreLayerId = state.lastLayerBeforeSelection;
                            state.lastLayerBeforeSelection = 0;
                        } else if ((state.lastLayerBeforeSelection == 0 || doc.activeArtboardIndex() < 0) &&
                                   !doc.layers().empty() && !doc.activeLayer().imageData.isImageLayer) {
                            state.lastLayerBeforeSelection = doc.activeLayer().id;
                        }
                        doc.setActiveArtboardIndex(static_cast<int>(fi));
                        state.selectedImageLayerId = 0;
                        state.selection.clear();
                        if (hadSelectedImage && restoreLayerId != 0) {
                            for (size_t li = 0; li < doc.layers().size(); ++li) {
                                if (doc.layers()[li] && doc.layers()[li]->id == restoreLayerId) {
                                    doc.setActiveLayerIndex(li);
                                    break;
                                }
                            }
                        }
                        state.renamingLayerIdx = -1;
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
                ImGui::Separator();
            }

            const size_t nLayers = doc.layers().size();
            const float fbScale = std::max(1.0f, io.DisplayFramebufferScale.x);
            const Vec2 vpPhys{io.DisplaySize.x * fbScale, io.DisplaySize.y * fbScale};

            for (size_t rev = 0; rev < nLayers; ++rev) {
                const size_t idx = nLayers - 1 - rev;
                auto& layer = doc.layers()[idx];
                if (hasActiveFrame && layer->frameId != activeFrameId) {
                    continue;
                }
                const bool isActive = (idx == doc.activeLayerIndex());

                ImGui::PushID(static_cast<int>(layer->id));
                const float rowH = 38.0f;
                const float availW = ImGui::GetContentRegionAvail().x;
                ImVec2 rowStart = ImGui::GetCursorScreenPos();

                // Minimalistic flat row highlight
                pdl = ImGui::GetWindowDrawList();
                if (isActive) {
                    pdl->AddRectFilled(rowStart, ImVec2(rowStart.x + availW, rowStart.y + rowH),
                                       IM_COL32(58, 62, 76, 210), 4.0f);
                }

                // Lucide Eye visibility toggle button
                ImGui::SetCursorScreenPos(ImVec2(rowStart.x + 2.0f, rowStart.y + (rowH - 22.0f) * 0.5f));
                if (ImGui::InvisibleButton("##VisBtn", ImVec2(22.0f, 22.0f))) {
                    layer->visible = !layer->visible;
                    doc.markAllCompositeDirty();
                    doc.markModified();
                }
                const bool eyeHov = ImGui::IsItemHovered();
                ImVec2 ec(rowStart.x + 13.0f, rowStart.y + rowH * 0.5f);
                ImU32 eyeCol = layer->visible
                    ? (eyeHov ? IM_COL32(96, 165, 250, 255) : IM_COL32(215, 218, 228, 225))
                    : IM_COL32(105, 108, 120, 145);
                ui::drawStudioIcon(pdl, ec, 14.0f, layer->visible ? ui::StudioIcon::Eye : ui::StudioIcon::EyeOff, eyeCol);
                if (eyeHov) ImGui::SetTooltip(layer->visible ? "Hide Layer" : "Show Layer");

                // Viewport thumbnail preview with checkerboard background
                const float thumbW = 34.0f;
                const float thumbH = 28.0f;
                ImVec2 thMin(rowStart.x + 30.0f, rowStart.y + (rowH - thumbH) * 0.5f);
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

                        for (const auto& [tk, tilePtr] : layer->grid.tiles()) {
                            if (!tilePtr) continue;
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
                                continue;
                            }

                            for (int ly = 0; ly < kTileSize; ly += 4) {
                                const RGBA16F* row = &tilePtr->pixels[static_cast<size_t>(ly) * kTileSize];
                                for (int lx = 0; lx < kTileSize; lx += 4) {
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
                        }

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
                    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
                        if (layer->imageData.isImageLayer) {
                            if (state.selectedImageLayerId == 0 &&
                                (state.lastLayerBeforeSelection == 0 || doc.activeArtboardIndex() < 0)) {
                                const auto& current = doc.activeLayer();
                                if (!current.imageData.isImageLayer) {
                                    state.lastLayerBeforeSelection = current.id;
                                }
                            }
                            doc.setActiveLayerIndex(idx);
                            doc.setActiveArtboardIndex(-1);
                            state.selection.clear();
                            state.selectedImageLayerId = layer->id;
                        } else {
                            doc.setActiveLayerIndex(idx);
                            state.selectedImageLayerId = 0;
                            state.lastLayerBeforeSelection = 0;
                        }
                    }
                    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                        state.renamingLayerIdx = static_cast<int>(idx);
                        std::snprintf(state.renameLayerBuf, sizeof(state.renameLayerBuf), "%s", layer->name.c_str());
                        state.focusLayerRename = true;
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

                    // Render layer name text (dimmed when hidden)
                    const float textY = rowStart.y + (rowH - ImGui::GetTextLineHeight()) * 0.5f;
                    ImU32 nameCol = layer->visible ? IM_COL32(238, 240, 244, 245) : IM_COL32(130, 132, 142, 185);
                    pdl->AddText(ImVec2(nameX, textY), nameCol, layer->name.c_str());
                }

                ImGui::SetCursorScreenPos(ImVec2(rowStart.x, rowStart.y + rowH + 4.0f));
                ImGui::Dummy(ImVec2(0.0f, 0.0f));
                ImGui::PopID();
            }

            // Background row at bottom of layer stack (minimalistic, double-click to open color picker)
            {
                const float rowH = 38.0f;
                const float availW = ImGui::GetContentRegionAvail().x;
                ImVec2 rowStart = ImGui::GetCursorScreenPos();
                pdl = ImGui::GetWindowDrawList();

                // Square color swatch matching layer thumbnail proportions
                const float swW = 34.0f;
                const float swH = 26.0f;
                ImVec2 swMin(rowStart.x + 30.0f, rowStart.y + (rowH - swH) * 0.5f);
                ImVec2 swMax(swMin.x + swW, swMin.y + swH);
                ImU32 bgCol = IM_COL32(
                    static_cast<int>(std::clamp(state.canvasBgSRGB[0], 0.0f, 1.0f) * 255.0f),
                    static_cast<int>(std::clamp(state.canvasBgSRGB[1], 0.0f, 1.0f) * 255.0f),
                    static_cast<int>(std::clamp(state.canvasBgSRGB[2], 0.0f, 1.0f) * 255.0f),
                    255);
                pdl->AddRectFilled(swMin, swMax, bgCol, 2.0f);
                pdl->AddRect(swMin, swMax, IM_COL32(140, 142, 154, 210), 2.0f, 0, 1.0f);

                const float textY = rowStart.y + (rowH - ImGui::GetTextLineHeight()) * 0.5f;
                pdl->AddText(ImVec2(swMax.x + 10.0f, textY), IM_COL32(220, 222, 230, 235), "Background");

                ImGui::SetCursorScreenPos(rowStart);
                ImGui::InvisibleButton("##BackgroundRow", ImVec2(availW, rowH));
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("Double-click to change background color");
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                        ImGui::OpenPopup("BgColorPickerPopup");
                    }
                }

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
            }
            ImGui::EndChild();

            // Figma-style Export Frame section at the bottom when a Frame is selected
            if (hasActiveFrame) {
                const auto& ab = doc.artboards()[static_cast<size_t>(activeAbIdx)];
                const int expScale = std::clamp(state.exportScaleIdx + 1, 1, 4);
                ImGui::Separator();
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, 4.0f));
                ImGui::Text("Export  (%dx%d)", ab.width * expScale, ab.height * expScale);

                const char* fmts[] = {"PNG", "JPG", "PDF"};
                const char* scales[] = {"1x", "2x", "3x", "4x"};
                const float avail = ImGui::GetContentRegionAvail().x;
                ImGui::SetNextItemWidth(avail * 0.48f);
                ImGui::Combo("##FrameExportFmt", &state.exportFormatIdx, fmts, 3);
                ImGui::SameLine();
                ImGui::SetNextItemWidth(avail * 0.48f);
                ImGui::Combo("##FrameExportScale", &state.exportScaleIdx, scales, 4);

                if (state.exportFormatIdx == 1) {
                    ImGui::SetNextItemWidth(-1.0f);
                    ImGui::SliderInt("##FrameExportQ", &state.exportQuality, 10, 100, "Quality %d%%");
                }

                if (ImGui::Button("Export Frame...", ImVec2(-1.0f, 26.0f))) {
                    actions.wantExportArtboard = true;
                    actions.exportFormat = (state.exportFormatIdx == 1)
                        ? ExportImageFormat::JPEG
                        : (state.exportFormatIdx == 2 ? ExportImageFormat::PDF : ExportImageFormat::PNG8);
                    actions.exportQuality = state.exportQuality;
                    actions.exportScale = expScale;
                }
                if (ImGui::Button("Delete Frame", ImVec2(-1.0f, 22.0f))) {
                    doc.deleteFrameRecorded(static_cast<size_t>(activeAbIdx));
                    doc.markModified();
                    state.selectedImageLayerId = 0;
                    state.lastLayerBeforeSelection = 0;
                    state.renamingFrameIdx = -1;
                }
                ImGui::PopStyleVar();
            }
        }
        ImGui::End();
        ImGui::PopStyleVar(3);
    }

    // Export Modal (File -> Export...)
    if (state.showExportModal) {
        ImGui::OpenPopup("Export##Modal");
    }
    ImGui::SetNextWindowSize(ImVec2(340.0f, 0.0f), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 12.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
    if (ImGui::BeginPopupModal("Export##Modal", &state.showExportModal,
                               ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::TextDisabled("SOURCE");
        const bool hasFrame = (doc.activeArtboardIndex() >= 0 &&
                               doc.activeArtboardIndex() < static_cast<int>(doc.artboards().size()));
        if (!hasFrame && state.exportSource == 2) state.exportSource = 0;

        ImGui::RadioButton("Full Canvas", &state.exportSource, 0);
        ImGui::SameLine();
        ImGui::RadioButton("Current Viewport", &state.exportSource, 1);
        if (hasFrame) {
            ImGui::SameLine();
            ImGui::RadioButton("Frame", &state.exportSource, 2);
        }

        ImGui::Spacing();
        ImGui::TextDisabled("FORMAT");
        const char* fmts[] = {"PNG (Lossless)", "JPG (Quality)", "PDF (Document)"};
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::Combo("##ModalExportFmt", &state.exportFormatIdx, fmts, 3);

        ImGui::Spacing();
        ImGui::TextDisabled("UPSCALE");
        const char* scales[] = {"1x (Original)", "2x (200% Bicubic)", "3x (300% Bicubic)", "4x (400% Bicubic)"};
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::Combo("##ModalExportScale", &state.exportScaleIdx, scales, 4);

        if (state.exportFormatIdx == 1) {
            ImGui::Spacing();
            ImGui::TextDisabled("QUALITY");
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::SliderInt("##ModalExportQuality", &state.exportQuality, 10, 100, "%d%%");
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        const float btnW = (ImGui::GetContentRegionAvail().x - 8.0f) * 0.5f;
        if (ImGui::Button("Cancel", ImVec2(btnW, 28.0f))) {
            state.showExportModal = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.145f, 0.388f, 0.922f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.231f, 0.510f, 0.965f, 1.0f));
        if (ImGui::Button("Export...", ImVec2(btnW, 28.0f))) {
            const ExportImageFormat fmtCode = (state.exportFormatIdx == 1)
                ? ExportImageFormat::JPEG
                : (state.exportFormatIdx == 2 ? ExportImageFormat::PDF : ExportImageFormat::PNG8);
            actions.exportFormat = fmtCode;
            actions.exportQuality = state.exportQuality;
            actions.exportScale = std::clamp(state.exportScaleIdx + 1, 1, 4);
            if (state.exportSource == 1) {
                actions.wantExportViewport = true;
            } else if (state.exportSource == 2 && hasFrame) {
                actions.wantExportArtboard = true;
            } else {
                actions.wantExportFullCanvas = true;
            }
            state.showExportModal = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleColor(2);
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(2);

    // Floating selection transform bar (move is also available by dragging inside the selection)
    if (state.selection.active) {
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y - 42.0f),
                                ImGuiCond_Always, ImVec2(0.5f, 1.0f));
        ImGui::SetNextWindowBgAlpha(0.94f);
        const ImGuiWindowFlags selFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                          ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                          ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoScrollbar;
        if (ImGui::Begin("##SelectionTransformBar", nullptr, selFlags)) {
            ImGui::TextDisabled("SELECTION");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(58.0f);
            ImGui::DragFloat("X##SelTX", &state.transformDX, 0.5f, -20000.0f, 20000.0f, "%.0f");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(58.0f);
            ImGui::DragFloat("Y##SelTY", &state.transformDY, 0.5f, -20000.0f, 20000.0f, "%.0f");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(58.0f);
            ImGui::DragFloat("Scale##SelTS", &state.transformScale, 0.005f, 0.05f, 8.0f, "%.2f");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(58.0f);
            ImGui::DragFloat("Rot##SelTR", &state.transformRotDeg, 0.5f, -180.0f, 180.0f, "%.0f");
            ImGui::SameLine();
            if (ImGui::Button("Apply")) {
                actions.wantApplyTransform = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("Deselect")) {
                state.selection.clear();
                state.transformDX = state.transformDY = state.transformRotDeg = 0.0f;
                state.transformScale = 1.0f;
            }
        }
        ImGui::End();
    }

    const bool overUI =
        io.WantCaptureMouse ||
        (state.hasCursorPos && isPointOverStudioChrome(state.cursorScreenPos.x, state.cursorScreenPos.y,
                                                       state, io.DisplaySize.x, io.DisplaySize.y));

    auto cursorForHandle = [](int idx) -> ImGuiMouseCursor {
        switch (idx) {
            case 0: case 4: return ImGuiMouseCursor_ResizeNWSE;
            case 1: case 5: return ImGuiMouseCursor_ResizeNS;
            case 2: case 6: return ImGuiMouseCursor_ResizeNESW;
            case 3: case 7: return ImGuiMouseCursor_ResizeEW;
            default: return ImGuiMouseCursor_ResizeAll;
        }
    };

    const bool selectionTool = (state.activeTool == ToolKind::SelectRect ||
                                state.activeTool == ToolKind::Transform ||
                                state.activeTool == ToolKind::SelectLasso);
    const int activeHandle = (state.selectionActiveHandle >= 0)
        ? state.selectionActiveHandle : state.transformBoxActiveHandle;
    if (state.selectionDragging || state.transformBoxDragging ||
        (state.isDraggingPreview && selectionTool)) {
        ImGui::SetMouseCursor(activeHandle >= 0 ? cursorForHandle(activeHandle)
                                                : ImGuiMouseCursor_ResizeAll);
    }
    bool insideSelection = false;
    bool insideTransformBox = false;
    if (!overUI) {
        const float fbScale = std::max(1.0f, io.DisplayFramebufferScale.x);
        const Vec2 vp{io.DisplaySize.x * fbScale, io.DisplaySize.y * fbScale};
        const Vec2 cp = state.camera.screenToCanvas(
            {io.MousePos.x * fbScale, io.MousePos.y * fbScale}, vp);
        if (state.selection.active && state.selection.w > 0 && state.selection.h > 0) {
            const float cx = static_cast<float>(state.selection.x) +
                             static_cast<float>(state.selection.w) * 0.5f + state.transformDX;
            const float cy = static_cast<float>(state.selection.y) +
                             static_cast<float>(state.selection.h) * 0.5f + state.transformDY;
            float lx = cp.x - cx;
            float ly = cp.y - cy;
            const float rot = -state.transformRotDeg * 3.14159265f / 180.0f;
            const float c = std::cos(rot), s = std::sin(rot);
            const float rx = lx * c - ly * s;
            const float ry = lx * s + ly * c;
            const float scale = std::max(0.05f, state.transformScale);
            insideSelection = std::abs(rx / scale) <= static_cast<float>(state.selection.w) * 0.5f &&
                              std::abs(ry / scale) <= static_cast<float>(state.selection.h) * 0.5f;
        }
        if (state.activeTool == ToolKind::Select) {
            const int abIdx = doc.activeArtboardIndex();
            if (abIdx >= 0 && abIdx < static_cast<int>(doc.artboards().size())) {
                const auto& ab = doc.artboards()[static_cast<size_t>(abIdx)];
                insideTransformBox = cp.x >= ab.x && cp.x <= ab.x + ab.width &&
                                     cp.y >= ab.y && cp.y <= ab.y + ab.height;
            } else if (state.selectedImageLayerId != 0) {
                for (const auto& l : doc.layers()) {
                    if (l && l->id == state.selectedImageLayerId && l->imageData.isImageLayer) {
                        const auto& img = l->imageData;
                        insideTransformBox = cp.x >= img.x && cp.x <= img.x + img.width &&
                                             cp.y >= img.y && cp.y <= img.y + img.height;
                        break;
                    }
                }
            }
        }

        const int hoverHandle = (state.selectionHoverHandle >= 0)
            ? state.selectionHoverHandle : state.transformBoxHoverHandle;
        if (hoverHandle >= 0) {
            ImGui::SetMouseCursor(cursorForHandle(hoverHandle));
        } else if (insideSelection && selectionTool) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        } else if (insideTransformBox && state.activeTool == ToolKind::Select) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        }
    }

    if (!overUI && state.activeTool != ToolKind::Select && !selectionTool) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_None);
        if (state.hasCursorPos) {
            drawCanvasCursor(state, ImVec2(state.cursorScreenPos.x, state.cursorScreenPos.y));
        }
    }

    // Status toast (e.g. "No imported brushes yet").
    if (state.statusToastTimer > 0.0f && !state.statusToast.empty()) {
        const float alpha = std::clamp(state.statusToastTimer, 0.0f, 1.0f);
        ImDrawList* fg = ImGui::GetForegroundDrawList();
        const ImVec2 ts = ImGui::CalcTextSize(state.statusToast.c_str());
        const ImVec2 pos((ImGui::GetIO().DisplaySize.x - ts.x) * 0.5f,
                         ImGui::GetIO().DisplaySize.y - 58.0f);
        fg->AddRectFilled(ImVec2(pos.x - 10.0f, pos.y - 6.0f),
                          ImVec2(pos.x + ts.x + 10.0f, pos.y + ts.y + 6.0f),
                          IM_COL32(20, 20, 25, static_cast<int>(alpha * 225.0f)), 6.0f);
        fg->AddText(pos, IM_COL32(242, 241, 245, static_cast<int>(alpha * 255.0f)),
                    state.statusToast.c_str());
    }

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
            ImGui::OpenPopup("##BrushEditorPopup");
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
                            gdl->AddLine(prev, cur, IM_COL32(220, 160, 80, 200), 1.5f);
                            prev = cur;
                        }
                    } else {
                        for (size_t i = 1; i < eb.pressureCurve.size(); ++i) {
                            gdl->AddLine(toGraph(eb.pressureCurve[i - 1][0], eb.pressureCurve[i - 1][1]),
                                         toGraph(eb.pressureCurve[i][0], eb.pressureCurve[i][1]),
                                         IM_COL32(245, 180, 90, 255), 2.0f);
                        }
                    }
                    for (size_t i = 0; i < eb.pressureCurve.size(); ++i) {
                        const bool endpoint = (i == 0 || i + 1 == eb.pressureCurve.size());
                        const ImVec2 pt = toGraph(eb.pressureCurve[i][0], eb.pressureCurve[i][1]);
                        gdl->AddCircleFilled(pt, endpoint ? 3.5f : 5.0f,
                                             endpoint ? IM_COL32(150, 156, 170, 255)
                                                      : IM_COL32(245, 180, 90, 255));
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
                    auto setCurvePow = [&](float gamma) {
                        eb.pressureCurveActive = true;
                        for (size_t i = 0; i < eb.pressureCurve.size(); ++i) {
                            const float x = static_cast<float>(i) / 4.0f;
                            eb.pressureCurve[i][0] = x;
                            eb.pressureCurve[i][1] = std::pow(x, gamma);
                        }
                    };
                    const float presetW = (innerW - ImGui::GetStyle().ItemSpacing.x * 4.0f) / 5.0f;
                    if (ImGui::Button("Linear", ImVec2(presetW, 20.0f))) setCurvePow(1.0f);
                    ImGui::SameLine();
                    if (ImGui::Button("Gentle", ImVec2(presetW, 20.0f))) setCurvePow(1.5f);
                    ImGui::SameLine();
                    if (ImGui::Button("Sensitive", ImVec2(presetW, 20.0f))) setCurvePow(0.6f);
                    ImGui::SameLine();
                    if (ImGui::Button("Pencil", ImVec2(presetW, 20.0f))) setCurvePow(1.3f);
                    ImGui::SameLine();
                    if (ImGui::Button("Reset γ", ImVec2(presetW, 20.0f))) {
                        eb.pressureCurveActive = false;
                    }
                    if (!eb.pressureCurveActive) {
                        float g = eb.pressureGamma;
                        if (minimalFilledSlider("Pressure γ", &g, 0.35f, 3.0f, innerW, "%.2f")) {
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
                    if (minimalFilledSlider("Angle", &ang, -180.0f, 180.0f, innerW, "%.0f°"))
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

                    auto toggleRow = [&](const char* label, bool& value) {
                        if (value) {
                            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.706f, 0.325f, 0.035f, 1.0f));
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
