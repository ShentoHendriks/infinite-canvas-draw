#pragma once
#include "core/camera.hpp"
#include "core/document.hpp"
#include "imgui.h"
#include <algorithm>
#include <cmath>

namespace canvas::features {

// Floating Infinite Canvas Minimap / Navigator (click anywhere to jump camera)
inline void renderCanvasMinimap(Camera& cam, const Document& doc, ImVec2 displaySize, bool enabled) {
    if (!enabled) return;

    const float mapW = 190.0f;
    const float mapH = 128.0f;
    ImGui::SetNextWindowPos(ImVec2(14.0f, displaySize.y - mapH - 54.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(mapW + 16.0f, mapH + 34.0f), ImGuiCond_FirstUseEver);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse;

    if (ImGui::Begin("Navigator", nullptr, flags)) {
        ImVec2 p0 = ImGui::GetCursorScreenPos();
        ImVec2 p1(p0.x + mapW, p0.y + mapH);
        ImDrawList* dl = ImGui::GetWindowDrawList();

        dl->AddRectFilled(p0, p1, IM_COL32(14, 16, 21, 240), 4.0f);
        dl->AddRect(p0, p1, IM_COL32(52, 58, 74, 180), 4.0f);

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

        // Draw occupied sparse tiles
        for (const auto& l : doc.layers()) {
            if (!l->visible) continue;
            for (const auto& [tk, t] : l->grid.tiles()) {
                ImVec2 a = toMap(static_cast<float>(tk.tx * kTileSize), static_cast<float>(tk.ty * kTileSize));
                ImVec2 b = toMap(static_cast<float>((tk.tx + 1) * kTileSize), static_cast<float>((tk.ty + 1) * kTileSize));
                dl->AddRectFilled(a, b, IM_COL32(72, 130, 230, 52));
            }
        }

        // Draw Artboards
        for (const auto& ab : doc.artboards()) {
            ImVec2 a = toMap(static_cast<float>(ab.x), static_cast<float>(ab.y));
            ImVec2 b = toMap(static_cast<float>(ab.x + ab.width), static_cast<float>(ab.y + ab.height));
            dl->AddRect(a, b, IM_COL32(226, 232, 240, 175), 0.0f, 0, 1.2f);
        }

        // Draw active camera viewport rectangle
        Vec2 vp{displaySize.x, displaySize.y};
        Vec2 tl = cam.screenToCanvas({0.0f, 0.0f}, vp);
        Vec2 br = cam.screenToCanvas({displaySize.x, displaySize.y}, vp);
        ImVec2 va = toMap(std::min(tl.x, br.x), std::min(tl.y, br.y));
        ImVec2 vb = toMap(std::max(tl.x, br.x), std::max(tl.y, br.y));
        dl->AddRect(va, vb, IM_COL32(245, 158, 11, 230), 0.0f, 0, 1.6f);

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
