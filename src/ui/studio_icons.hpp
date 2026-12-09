#pragma once
#include "imgui.h"
#include <cmath>

namespace canvas::ui {

enum class StudioIcon {
    AtelierLogo,
    File,
    Export,
    Guides,
    Symmetry,
    Undo,
    Redo,
    ZoomReset,
    FlipH,
    Zen,
    Minimize,
    Maximize,
    Restore,
    Close,
    Pencil,
    Brush,
    Eraser,
    Eyedropper,
    Bucket,
    Line,
    Rect,
    Ellipse,
    SelectRect,
    Lasso,
    Transform,
    Text,
    Pan,
    Layers,
    Artboards,
    Sliders,
    Palette
};

inline void drawStudioIcon(ImDrawList* dl, ImVec2 c, float s, StudioIcon icon, ImU32 col, float thickness = 1.5f) {
    const float h = s * 0.5f;
    switch (icon) {
        case StudioIcon::AtelierLogo: {
            // Geometric calligraphy nib + drafting diamond
            ImVec2 pts[4] = {{c.x, c.y - h}, {c.x + h * 0.78f, c.y + h * 0.1f},
                             {c.x, c.y + h}, {c.x - h * 0.78f, c.y + h * 0.1f}};
            dl->AddPolyline(pts, 4, col, ImDrawFlags_Closed, thickness + 0.2f);
            dl->AddLine(ImVec2(c.x, c.y - h), ImVec2(c.x, c.y + 1.0f), col, thickness);
            dl->AddCircleFilled(ImVec2(c.x, c.y + 1.5f), 1.8f, col);
            break;
        }
        case StudioIcon::File: {
            dl->AddRect(ImVec2(c.x - h * 0.72f, c.y - h * 0.85f), ImVec2(c.x + h * 0.72f, c.y + h * 0.85f), col, 2.0f, 0, thickness);
            dl->AddLine(ImVec2(c.x - h * 0.35f, c.y - h * 0.25f), ImVec2(c.x + h * 0.35f, c.y - h * 0.25f), col, thickness);
            dl->AddLine(ImVec2(c.x - h * 0.35f, c.y + h * 0.15f), ImVec2(c.x + h * 0.35f, c.y + h * 0.15f), col, thickness);
            break;
        }
        case StudioIcon::Export: {
            const ImVec2 tray[4] = {{c.x - h * 0.75f, c.y + h * 0.2f}, {c.x - h * 0.75f, c.y + h * 0.8f},
                                    {c.x + h * 0.75f, c.y + h * 0.8f}, {c.x + h * 0.75f, c.y + h * 0.2f}};
            dl->AddPolyline(tray, 4, col, 0, thickness);
            dl->AddLine(ImVec2(c.x, c.y + h * 0.35f), ImVec2(c.x, c.y - h * 0.75f), col, thickness);
            dl->AddLine(ImVec2(c.x - h * 0.42f, c.y - h * 0.32f), ImVec2(c.x, c.y - h * 0.78f), col, thickness);
            dl->AddLine(ImVec2(c.x + h * 0.42f, c.y - h * 0.32f), ImVec2(c.x, c.y - h * 0.78f), col, thickness);
            break;
        }
        case StudioIcon::Guides: {
            dl->AddLine(ImVec2(c.x - h * 0.35f, c.y - h * 0.85f), ImVec2(c.x - h * 0.35f, c.y + h * 0.85f), col, thickness);
            dl->AddLine(ImVec2(c.x + h * 0.35f, c.y - h * 0.85f), ImVec2(c.x + h * 0.35f, c.y + h * 0.85f), col, thickness);
            dl->AddLine(ImVec2(c.x - h * 0.85f, c.y - h * 0.35f), ImVec2(c.x + h * 0.85f, c.y - h * 0.35f), col, thickness);
            dl->AddLine(ImVec2(c.x - h * 0.85f, c.y + h * 0.35f), ImVec2(c.x + h * 0.85f, c.y + h * 0.35f), col, thickness);
            break;
        }
        case StudioIcon::Symmetry: {
            dl->AddLine(ImVec2(c.x, c.y - h * 0.9f), ImVec2(c.x, c.y + h * 0.9f), col, thickness);
            dl->AddTriangle(ImVec2(c.x - h * 0.2f, c.y), ImVec2(c.x - h * 0.85f, c.y - h * 0.55f), ImVec2(c.x - h * 0.85f, c.y + h * 0.55f), col, thickness);
            dl->AddTriangle(ImVec2(c.x + h * 0.2f, c.y), ImVec2(c.x + h * 0.85f, c.y - h * 0.55f), ImVec2(c.x + h * 0.85f, c.y + h * 0.55f), col, thickness);
            break;
        }
        case StudioIcon::Undo: {
            dl->PathArcTo(ImVec2(c.x + 1.0f, c.y + 2.0f), h * 0.65f, 3.14159f * 1.1f, 3.14159f * 2.05f, 12);
            dl->PathStroke(col, 0, thickness);
            dl->AddLine(ImVec2(c.x - h * 0.72f, c.y - h * 0.1f), ImVec2(c.x - h * 0.72f, c.y - h * 0.65f), col, thickness);
            dl->AddLine(ImVec2(c.x - h * 0.72f, c.y - h * 0.1f), ImVec2(c.x - h * 0.15f, c.y - h * 0.1f), col, thickness);
            break;
        }
        case StudioIcon::Redo: {
            dl->PathArcTo(ImVec2(c.x - 1.0f, c.y + 2.0f), h * 0.65f, 3.14159f * 0.95f, 3.14159f * 1.9f, 12);
            dl->PathStroke(col, 0, thickness);
            dl->AddLine(ImVec2(c.x + h * 0.72f, c.y - h * 0.1f), ImVec2(c.x + h * 0.72f, c.y - h * 0.65f), col, thickness);
            dl->AddLine(ImVec2(c.x + h * 0.72f, c.y - h * 0.1f), ImVec2(c.x + h * 0.15f, c.y - h * 0.1f), col, thickness);
            break;
        }
        case StudioIcon::ZoomReset: {
            dl->AddCircle(ImVec2(c.x - 1.0f, c.y - 1.0f), h * 0.58f, col, 18, thickness);
            dl->AddLine(ImVec2(c.x + h * 0.35f, c.y + h * 0.35f), ImVec2(c.x + h * 0.85f, c.y + h * 0.85f), col, thickness);
            break;
        }
        case StudioIcon::FlipH: {
            dl->AddLine(ImVec2(c.x - h * 0.85f, c.y), ImVec2(c.x + h * 0.85f, c.y), col, thickness);
            dl->AddLine(ImVec2(c.x - h * 0.45f, c.y - h * 0.4f), ImVec2(c.x - h * 0.85f, c.y), col, thickness);
            dl->AddLine(ImVec2(c.x - h * 0.45f, c.y + h * 0.4f), ImVec2(c.x - h * 0.85f, c.y), col, thickness);
            dl->AddLine(ImVec2(c.x + h * 0.45f, c.y - h * 0.4f), ImVec2(c.x + h * 0.85f, c.y), col, thickness);
            dl->AddLine(ImVec2(c.x + h * 0.45f, c.y + h * 0.4f), ImVec2(c.x + h * 0.85f, c.y), col, thickness);
            break;
        }
        case StudioIcon::Zen: {
            float k = h * 0.75f, d = h * 0.35f;
            const ImVec2 z0[3] = {{c.x - k, c.y - d}, {c.x - k, c.y - k}, {c.x - d, c.y - k}};
            const ImVec2 z1[3] = {{c.x + d, c.y - k}, {c.x + k, c.y - k}, {c.x + k, c.y - d}};
            const ImVec2 z2[3] = {{c.x + k, c.y + d}, {c.x + k, c.y + k}, {c.x + d, c.y + k}};
            const ImVec2 z3[3] = {{c.x - d, c.y + k}, {c.x - k, c.y + k}, {c.x - k, c.y + d}};
            dl->AddPolyline(z0, 3, col, 0, thickness);
            dl->AddPolyline(z1, 3, col, 0, thickness);
            dl->AddPolyline(z2, 3, col, 0, thickness);
            dl->AddPolyline(z3, 3, col, 0, thickness);
            break;
        }
        case StudioIcon::Minimize: {
            dl->AddLine(ImVec2(c.x - 5.5f, c.y + 1.0f), ImVec2(c.x + 5.5f, c.y + 1.0f), col, thickness);
            break;
        }
        case StudioIcon::Maximize: {
            dl->AddRect(ImVec2(c.x - 5.0f, c.y - 5.0f), ImVec2(c.x + 5.0f, c.y + 5.0f), col, 0.0f, 0, thickness);
            break;
        }
        case StudioIcon::Restore: {
            dl->AddRect(ImVec2(c.x - 5.5f, c.y - 3.0f), ImVec2(c.x + 3.0f, c.y + 5.5f), col, 0.0f, 0, thickness);
            const ImVec2 back[5] = {{c.x - 3.0f, c.y - 3.0f}, {c.x - 3.0f, c.y - 5.5f},
                                    {c.x + 5.5f, c.y - 5.5f}, {c.x + 5.5f, c.y + 3.0f},
                                    {c.x + 3.0f, c.y + 3.0f}};
            dl->AddPolyline(back, 5, col, 0, thickness);
            break;
        }
        case StudioIcon::Close: {
            dl->AddLine(ImVec2(c.x - 5.0f, c.y - 5.0f), ImVec2(c.x + 5.0f, c.y + 5.0f), col, thickness);
            dl->AddLine(ImVec2(c.x + 5.0f, c.y - 5.0f), ImVec2(c.x - 5.0f, c.y + 5.0f), col, thickness);
            break;
        }
        case StudioIcon::Pencil:
        case StudioIcon::Brush: {
            // Diagonal angled pencil / brush silhouette
            dl->AddLine(ImVec2(c.x - h * 0.72f, c.y + h * 0.72f), ImVec2(c.x + h * 0.45f, c.y - h * 0.72f), col, thickness);
            dl->AddLine(ImVec2(c.x - h * 0.45f, c.y + h * 0.85f), ImVec2(c.x + h * 0.78f, c.y - h * 0.42f), col, thickness);
            dl->AddLine(ImVec2(c.x + h * 0.45f, c.y - h * 0.72f), ImVec2(c.x + h * 0.78f, c.y - h * 0.42f), col, thickness);
            dl->AddLine(ImVec2(c.x - h * 0.72f, c.y + h * 0.72f), ImVec2(c.x - h * 0.86f, c.y + h * 0.88f), col, thickness);
            dl->AddLine(ImVec2(c.x - h * 0.45f, c.y + h * 0.85f), ImVec2(c.x - h * 0.86f, c.y + h * 0.88f), col, thickness);
            break;
        }
        case StudioIcon::Eraser: {
            ImVec2 pts[4] = {{c.x - h * 0.1f, c.y - h * 0.7f}, {c.x + h * 0.75f, c.y - h * 0.1f},
                             {c.x + h * 0.1f, c.y + h * 0.75f}, {c.x - h * 0.75f, c.y + h * 0.15f}};
            dl->AddPolyline(pts, 4, col, ImDrawFlags_Closed, thickness);
            dl->AddLine(ImVec2(c.x - h * 0.35f, c.y - h * 0.25f), ImVec2(c.x + h * 0.42f, c.y + h * 0.32f), col, thickness);
            break;
        }
        case StudioIcon::Eyedropper: {
            dl->AddLine(ImVec2(c.x - h * 0.75f, c.y + h * 0.75f), ImVec2(c.x + h * 0.25f, c.y - h * 0.25f), col, thickness);
            dl->AddCircle(ImVec2(c.x + h * 0.50f, c.y - h * 0.50f), h * 0.30f, col, 12, thickness);
            dl->AddLine(ImVec2(c.x - h * 0.15f, c.y - h * 0.35f), ImVec2(c.x + h * 0.35f, c.y + h * 0.15f), col, thickness);
            break;
        }
        case StudioIcon::Bucket: {
            ImVec2 pts[4] = {{c.x - h * 0.65f, c.y + h * 0.05f}, {c.x, c.y - h * 0.65f},
                             {c.x + h * 0.65f, c.y}, {c.x, c.y + h * 0.7f}};
            dl->AddPolyline(pts, 4, col, ImDrawFlags_Closed, thickness);
            dl->AddCircleFilled(ImVec2(c.x + h * 0.68f, c.y + h * 0.62f), 2.2f, col);
            break;
        }
        case StudioIcon::Line: {
            dl->AddLine(ImVec2(c.x - h * 0.72f, c.y + h * 0.72f), ImVec2(c.x + h * 0.72f, c.y - h * 0.72f), col, thickness);
            dl->AddCircleFilled(ImVec2(c.x - h * 0.72f, c.y + h * 0.72f), 2.0f, col);
            dl->AddCircleFilled(ImVec2(c.x + h * 0.72f, c.y - h * 0.72f), 2.0f, col);
            break;
        }
        case StudioIcon::Rect: {
            dl->AddRect(ImVec2(c.x - h * 0.75f, c.y - h * 0.58f), ImVec2(c.x + h * 0.75f, c.y + h * 0.58f), col, 1.0f, 0, thickness);
            break;
        }
        case StudioIcon::Ellipse: {
            dl->AddEllipse(c, ImVec2(h * 0.78f, h * 0.58f), col, 0.0f, 24, thickness);
            break;
        }
        case StudioIcon::SelectRect: {
            float k = h * 0.72f;
            dl->AddLine(ImVec2(c.x - k, c.y - k), ImVec2(c.x - k * 0.3f, c.y - k), col, thickness);
            dl->AddLine(ImVec2(c.x + k * 0.3f, c.y - k), ImVec2(c.x + k, c.y - k), col, thickness);
            dl->AddLine(ImVec2(c.x - k, c.y + k), ImVec2(c.x - k * 0.3f, c.y + k), col, thickness);
            dl->AddLine(ImVec2(c.x + k * 0.3f, c.y + k), ImVec2(c.x + k, c.y + k), col, thickness);
            dl->AddLine(ImVec2(c.x - k, c.y - k), ImVec2(c.x - k, c.y - k * 0.3f), col, thickness);
            dl->AddLine(ImVec2(c.x - k, c.y + k * 0.3f), ImVec2(c.x - k, c.y + k), col, thickness);
            dl->AddLine(ImVec2(c.x + k, c.y - k), ImVec2(c.x + k, c.y - k * 0.3f), col, thickness);
            dl->AddLine(ImVec2(c.x + k, c.y + k * 0.3f), ImVec2(c.x + k, c.y + k), col, thickness);
            break;
        }
        case StudioIcon::Lasso: {
            dl->AddEllipse(ImVec2(c.x, c.y - h * 0.12f), ImVec2(h * 0.72f, h * 0.52f), col, 0.0f, 20, thickness);
            dl->AddLine(ImVec2(c.x + h * 0.25f, c.y + h * 0.35f), ImVec2(c.x + h * 0.45f, c.y + h * 0.85f), col, thickness);
            break;
        }
        case StudioIcon::Transform: {
            dl->AddLine(ImVec2(c.x - h * 0.78f, c.y), ImVec2(c.x + h * 0.78f, c.y), col, thickness);
            dl->AddLine(ImVec2(c.x, c.y - h * 0.78f), ImVec2(c.x, c.y + h * 0.78f), col, thickness);
            dl->AddLine(ImVec2(c.x - h * 0.25f, c.y - h * 0.52f), ImVec2(c.x, c.y - h * 0.78f), col, thickness);
            dl->AddLine(ImVec2(c.x + h * 0.25f, c.y - h * 0.52f), ImVec2(c.x, c.y - h * 0.78f), col, thickness);
            dl->AddLine(ImVec2(c.x - h * 0.25f, c.y + h * 0.52f), ImVec2(c.x, c.y + h * 0.78f), col, thickness);
            dl->AddLine(ImVec2(c.x + h * 0.25f, c.y + h * 0.52f), ImVec2(c.x, c.y + h * 0.78f), col, thickness);
            break;
        }
        case StudioIcon::Text: {
            dl->AddLine(ImVec2(c.x - h * 0.65f, c.y - h * 0.72f), ImVec2(c.x + h * 0.65f, c.y - h * 0.72f), col, thickness);
            dl->AddLine(ImVec2(c.x, c.y - h * 0.72f), ImVec2(c.x, c.y + h * 0.78f), col, thickness);
            dl->AddLine(ImVec2(c.x - h * 0.28f, c.y + h * 0.78f), ImVec2(c.x + h * 0.28f, c.y + h * 0.78f), col, thickness);
            break;
        }
        case StudioIcon::Pan: {
            dl->AddRect(ImVec2(c.x - h * 0.55f, c.y - h * 0.2f), ImVec2(c.x + h * 0.55f, c.y + h * 0.75f), col, 3.0f, 0, thickness);
            dl->AddLine(ImVec2(c.x - h * 0.3f, c.y - h * 0.2f), ImVec2(c.x - h * 0.3f, c.y - h * 0.75f), col, thickness);
            dl->AddLine(ImVec2(c.x, c.y - h * 0.2f), ImVec2(c.x, c.y - h * 0.85f), col, thickness);
            dl->AddLine(ImVec2(c.x + h * 0.3f, c.y - h * 0.2f), ImVec2(c.x + h * 0.3f, c.y - h * 0.72f), col, thickness);
            break;
        }
        case StudioIcon::Layers: {
            const ImVec2 top[4] = {{c.x, c.y - h * 0.72f}, {c.x + h * 0.82f, c.y - h * 0.25f},
                                   {c.x, c.y + h * 0.22f}, {c.x - h * 0.82f, c.y - h * 0.25f}};
            dl->AddPolyline(top, 4, col, ImDrawFlags_Closed, thickness);
            const ImVec2 bot[3] = {{c.x - h * 0.82f, c.y + h * 0.22f}, {c.x, c.y + h * 0.68f},
                                   {c.x + h * 0.82f, c.y + h * 0.22f}};
            dl->AddPolyline(bot, 3, col, 0, thickness);
            break;
        }
        case StudioIcon::Artboards: {
            dl->AddRect(ImVec2(c.x - h * 0.65f, c.y - h * 0.65f), ImVec2(c.x + h * 0.65f, c.y + h * 0.65f), col, 0.0f, 0, thickness);
            dl->AddLine(ImVec2(c.x - h * 0.65f, c.y - h * 0.9f), ImVec2(c.x - h * 0.65f, c.y + h * 0.9f), col, 1.0f);
            dl->AddLine(ImVec2(c.x - h * 0.9f, c.y - h * 0.65f), ImVec2(c.x + h * 0.9f, c.y - h * 0.65f), col, 1.0f);
            break;
        }
        case StudioIcon::Sliders: {
            dl->AddLine(ImVec2(c.x - h * 0.78f, c.y - h * 0.42f), ImVec2(c.x + h * 0.78f, c.y - h * 0.42f), col, thickness);
            dl->AddCircleFilled(ImVec2(c.x - h * 0.25f, c.y - h * 0.42f), 2.5f, col);
            dl->AddLine(ImVec2(c.x - h * 0.78f, c.y + h * 0.42f), ImVec2(c.x + h * 0.78f, c.y + h * 0.42f), col, thickness);
            dl->AddCircleFilled(ImVec2(c.x + h * 0.28f, c.y + h * 0.42f), 2.5f, col);
            break;
        }
        case StudioIcon::Palette: {
            dl->AddCircle(c, h * 0.78f, col, 20, thickness);
            dl->AddCircleFilled(ImVec2(c.x - h * 0.25f, c.y - h * 0.22f), 1.8f, col);
            dl->AddCircleFilled(ImVec2(c.x + h * 0.28f, c.y - h * 0.18f), 1.8f, col);
            dl->AddCircleFilled(ImVec2(c.x - h * 0.15f, c.y + h * 0.28f), 1.8f, col);
            break;
        }
    }
}

inline bool studioIconButton(const char* id, StudioIcon icon, ImVec2 btnSize,
                             bool active, const char* tooltip,
                             bool dangerHover = false, float iconSize = 16.0f) {
    ImGui::PushID(id);
    if (active) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.961f, 0.620f, 0.043f, 0.22f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.961f, 0.620f, 0.043f, 0.34f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.961f, 0.620f, 0.043f, 0.85f));
    } else if (dangerHover) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.863f, 0.149f, 0.149f, 0.90f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.725f, 0.110f, 0.110f, 1.00f));
    } else {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.23f, 0.28f, 0.78f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.30f, 0.28f, 0.34f, 0.95f));
    }
    if (!active) ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);

    bool clicked = ImGui::Button("##ib", btnSize);
    ImVec2 rMin = ImGui::GetItemRectMin();
    ImVec2 rMax = ImGui::GetItemRectMax();
    ImVec2 center((rMin.x + rMax.x) * 0.5f, (rMin.y + rMax.y) * 0.5f);
    ImU32 iconCol = active ? IM_COL32(245, 158, 11, 255)
                           : (ImGui::IsItemHovered() ? IM_COL32(250, 250, 252, 255) : IM_COL32(214, 212, 224, 235));
    drawStudioIcon(ImGui::GetWindowDrawList(), center, iconSize, icon, iconCol);

    if (!active) ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);

    if (tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
        ImGui::SetTooltip("%s", tooltip);
    }
    ImGui::PopID();
    return clicked;
}

} // namespace canvas::ui
