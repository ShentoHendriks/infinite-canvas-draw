#pragma once
#include "core/camera.hpp"
#include "core/document.hpp"
#include "imgui.h"
#include <algorithm>
#include <cmath>

namespace canvas::features {

// Floating Infinite Canvas Minimap / Navigator (click anywhere to jump camera)
inline void renderCanvasMinimap(Camera& cam, const Document& doc, const float canvasBgSRGB[3],
                                ImVec2 displaySize, bool enabled) {
    if (!enabled) return;

    const float mapW = 166.0f;
    const float mapH = 102.0f;
    ImGui::SetNextWindowPos(ImVec2(12.0f, displaySize.y - mapH - 72.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(mapW + 16.0f, mapH + 34.0f), ImGuiCond_Always);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse;

    if (ImGui::Begin("Navigator", nullptr, flags)) {
        ImVec2 p0 = ImGui::GetCursorScreenPos();
        ImVec2 p1(p0.x + mapW, p0.y + mapH);
        ImDrawList* dl = ImGui::GetWindowDrawList();

        ImU32 bgCol = IM_COL32(
            static_cast<int>(std::clamp(canvasBgSRGB[0], 0.0f, 1.0f) * 255.0f),
            static_cast<int>(std::clamp(canvasBgSRGB[1], 0.0f, 1.0f) * 255.0f),
            static_cast<int>(std::clamp(canvasBgSRGB[2], 0.0f, 1.0f) * 255.0f),
            255);
        bool lightBg = (canvasBgSRGB[0] * 0.299f + canvasBgSRGB[1] * 0.587f + canvasBgSRGB[2] * 0.114f) > 0.5f;

        dl->AddRectFilled(p0, p1, bgCol, 4.0f);
        dl->AddRect(p0, p1, IM_COL32(64, 62, 74, 210), 4.0f);

        // Compute world bounds encompassing camera + tiles + artboards
        float minX = cam.x - 800.0f, maxX = cam.x + 800.0f;
        float minY = cam.y - 520.0f, maxY = cam.y + 520.0f;
        int32_t dx0, dy0, dx1, dy1;
        if (doc.computeDocumentBounds(dx0, dy0, dx1, dy1)) {
            minX = std::min(minX, static_cast<float>(dx0) - 200.0f);
            maxX = std::max(maxX, static_cast<float>(dx1) + 200.0f);
            minY = std::min(minY, static_cast<float>(dy0) - 200.0f);
            maxY = std::max(maxY, static_cast<float>(dy1) + 200.0f);
        }
        for (const auto& ab : doc.artboards()) {
            minX = std::min(minX, static_cast<float>(ab.x) - 120.0f);
            maxX = std::max(maxX, static_cast<float>(ab.x + ab.width) + 120.0f);
            minY = std::min(minY, static_cast<float>(ab.y) - 120.0f);
            maxY = std::max(maxY, static_cast<float>(ab.y + ab.height) + 120.0f);
        }

        float worldW = std::max(1.0f, maxX - minX);
        float worldH = std::max(1.0f, maxY - minY);
        float scale = std::min((mapW - 12.0f) / worldW, (mapH - 12.0f) / worldH);
        float offX = p0.x + (mapW - worldW * scale) * 0.5f;
        float offY = p0.y + (mapH - worldH * scale) * 0.5f;

        auto toMap = [&](float wx, float wy) -> ImVec2 {
            return ImVec2(offX + (wx - minX) * scale, offY + (wy - minY) * scale);
        };

        // Draw live sampled artwork thumbnail from occupied sparse tiles (hot + cold)
        constexpr int kSub = 8;
        constexpr int kStep = kTileSize / kSub;
        for (const auto& l : doc.layers()) {
            if (!l->visible || l->opacity <= 0.01f) continue;
            l->grid.forEachAllTiles([&](const TileKey& tk, const std::vector<RGBA16F>& pixels) {
                float tx0 = static_cast<float>(tk.tx * kTileSize);
                float ty0 = static_cast<float>(tk.ty * kTileSize);
                for (int sy = 0; sy < kSub; ++sy) {
                    for (int sx = 0; sx < kSub; ++sx) {
                        int32_t lx = sx * kStep + kStep / 2;
                        int32_t ly = sy * kStep + kStep / 2;
                        float r, g, b, a;
                        pixels[static_cast<size_t>(ly * kTileSize + lx)].toLinear(r, g, b, a);
                        a *= l->opacity;
                        if (a <= 0.04f) continue;
                        ImVec2 aPt = toMap(tx0 + static_cast<float>(sx * kStep), ty0 + static_cast<float>(sy * kStep));
                        ImVec2 bPt = toMap(tx0 + static_cast<float>((sx + 1) * kStep), ty0 + static_cast<float>((sy + 1) * kStep));
                        ImU32 col = IM_COL32(
                            static_cast<int>(linearToSrgb(r) * 255.0f),
                            static_cast<int>(linearToSrgb(g) * 255.0f),
                            static_cast<int>(linearToSrgb(b) * 255.0f),
                            static_cast<int>(std::clamp(a, 0.0f, 1.0f) * 230.0f));
                        dl->AddRectFilled(aPt, ImVec2(std::max(bPt.x, aPt.x + 1.5f), std::max(bPt.y, aPt.y + 1.5f)), col);
                    }
                }
            });
        }

        // Draw Artboards
        ImU32 abCol = lightBg ? IM_COL32(51, 65, 85, 190) : IM_COL32(226, 232, 240, 175);
        for (const auto& ab : doc.artboards()) {
            ImVec2 a = toMap(static_cast<float>(ab.x), static_cast<float>(ab.y));
            ImVec2 b = toMap(static_cast<float>(ab.x + ab.width), static_cast<float>(ab.y + ab.height));
            dl->AddRect(a, b, abCol, 0.0f, 0, 1.2f);
        }

        // Draw active camera viewport rectangle (in physical pixels, matching GPU & CSP 1:1 pixel zoom)
        float fbScale = std::max(1.0f, ImGui::GetIO().DisplayFramebufferScale.x);
        Vec2 vp{displaySize.x * fbScale, displaySize.y * fbScale};
        Vec2 tl = cam.screenToCanvas({0.0f, 0.0f}, vp);
        Vec2 br = cam.screenToCanvas({vp.x, vp.y}, vp);
        ImVec2 va = toMap(std::min(tl.x, br.x), std::min(tl.y, br.y));
        ImVec2 vb = toMap(std::max(tl.x, br.x), std::max(tl.y, br.y));
        dl->AddRect(va, vb, IM_COL32(245, 158, 11, 235), 0.0f, 0, 1.6f);

        // Click-to-jump interaction
        ImGui::InvisibleButton("##MinimapHit", ImVec2(mapW, mapH));
        if (ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            ImVec2 mp = ImGui::GetMousePos();
            cam.x = minX + (mp.x - offX) / scale;
            cam.y = minY + (mp.y - offY) / scale;
        }
    }
    ImGui::End();
}

} // namespace canvas::features
