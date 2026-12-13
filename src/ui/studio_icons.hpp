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
    Pen,
    Pencil,
    Brush,
    CustomBrush,
    Eraser,
    Eyedropper,
    Bucket,
    MagicFill,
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
    Palette,
    Reset,
    Plus,
    Trash,
    CollapseRight,
    CollapseLeft,
    Eye,
    EyeOff,
    Frame,
    ArrowLeft,
    Select
};

inline const char* lucideGlyphUtf8(StudioIcon icon) noexcept {
    switch (icon) {
        case StudioIcon::AtelierLogo: return "\xEE\x84\xB1"; // U+E131 pen-tool
        case StudioIcon::File:        return "\xEE\x82\x9E"; // U+E09E copy/doc
        case StudioIcon::Export:      return "\xEE\x82\xB2"; // U+E0B2 download
        case StudioIcon::Guides:      return "\xEE\x87\x8B";
        case StudioIcon::Symmetry:    return "\xEE\x87\x8B";
        case StudioIcon::Undo:        return "\xEE\x81\xAE"; // U+E06E chevron-left
        case StudioIcon::ArrowLeft:   return "\xEE\x81\x88"; // U+E048 arrow-left
        case StudioIcon::Redo:        return "\xEE\x81\xAF"; // U+E06F chevron-right
        case StudioIcon::ZoomReset:   return "\xEE\x81\xB6";
        case StudioIcon::FlipH:       return "\xEE\x84\xA1";
        case StudioIcon::Zen:         return "\xEE\x82\xBA";
        case StudioIcon::Minimize:    return "\xEE\x84\x9C"; // U+E11C minus
        case StudioIcon::Maximize:    return "\xEE\x85\xA7"; // U+E167 square
        case StudioIcon::Restore:     return "\xEE\x82\x9E"; // U+E09E copy
        case StudioIcon::Close:       return "\xEE\x86\xB2"; // U+E1B2 x
        case StudioIcon::Pen:         return "\xEE\x84\xB1"; // U+E131 pen-tool
        case StudioIcon::Pencil:      return "\xEE\x87\xB9"; // U+E1F9 pencil
        case StudioIcon::Brush:       return "\xEE\x8B\xA7"; // U+E2E7 paintbrush
        case StudioIcon::CustomBrush: return "\xEE\x90\x92"; // U+E412 sparkles
        case StudioIcon::Eraser:      return "\xEE\x8A\x8F"; // U+E28F eraser
        case StudioIcon::Eyedropper:  return "\xEE\x84\xBB"; // U+E13B pipette
        case StudioIcon::Bucket:      return "\xEE\x8B\xA6"; // U+E2E6 paint-bucket
        case StudioIcon::MagicFill:   return "\xEE\x8D\x9D"; // U+E35D wand-sparkles
        case StudioIcon::Line:        return "\xEE\x94\x9D"; // U+E51D slash
        case StudioIcon::Rect:        return "\xEE\x85\xA7"; // U+E167 square
        case StudioIcon::Ellipse:     return "\xEE\x81\xB6"; // U+E076 circle
        case StudioIcon::SelectRect:  return "\xEE\x87\x8B"; // U+E1CB square-dashed
        case StudioIcon::Lasso:       return "\xEE\x87\x8E"; // U+E1CE lasso
        case StudioIcon::Transform:   return "\xEE\x84\xA1"; // U+E121 move
        case StudioIcon::Text:        return "\xEE\x86\x98"; // U+E198 type
        case StudioIcon::Pan:         return "\xEE\x87\x97"; // U+E1D7 hand
        case StudioIcon::Layers:      return "\xEE\x94\xA9"; // U+E529 layers
        case StudioIcon::Artboards:   return "\xEE\x85\xA7";
        case StudioIcon::Sliders:     return "\xEE\x84\x9C";
        case StudioIcon::Palette:     return "\xEE\x8B\xA7";
        case StudioIcon::Reset:         return "\xEE\x85\x88"; // U+E148 rotate-ccw
        case StudioIcon::Plus:          return "\xEE\x84\xBD"; // U+E13D plus
        case StudioIcon::Trash:         return "\xEE\x86\x8E"; // U+E18E trash-2
        case StudioIcon::CollapseRight: return "\xEE\x81\xB3"; // U+E073 chevrons-right
        case StudioIcon::CollapseLeft:  return "\xEE\x81\xB2"; // U+E072 chevrons-left
        case StudioIcon::Eye:           return "\xEE\x82\xBA"; // U+E0BA eye
        case StudioIcon::EyeOff:        return "\xEE\x82\xBB"; // U+E0BB eye-off
        case StudioIcon::Frame:         return "\xEE\x8A\x91"; // U+E291 frame
        case StudioIcon::Select:        return "\xEE\x84\x9F"; // U+E11F mouse-pointer
    }
    return "\xEE\x84\xB1";
}

inline void drawStudioIcon(ImDrawList* dl, ImVec2 c, float s, StudioIcon icon, ImU32 col, float /*thickness*/ = 1.0f) {
    const char* glyph = lucideGlyphUtf8(icon);
    ImFont* font = ImGui::GetFont();
    const float fontSize = std::max(11.0f, s * 0.80f);
    ImVec2 tsz = font ? font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, glyph) : ImGui::CalcTextSize(glyph);
    ImVec2 pos(std::round(c.x - tsz.x * 0.5f), std::round(c.y - tsz.y * 0.5f));
    dl->AddText(font, fontSize, pos, col, glyph);
}

inline bool studioIconButton(const char* id, StudioIcon icon, ImVec2 btnSize,
                             bool active, const char* tooltip,
                             bool dangerHover = false, float iconSize = 15.0f) {
    ImGui::PushID(id);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
    if (active) {
        // Photoshop selected tool: solid Spectrum-blue square, white glyph.
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.216f, 0.557f, 0.941f, 1.00f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.322f, 0.639f, 0.976f, 1.00f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.478f, 0.722f, 1.000f, 0.60f));
    } else if (dangerHover) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.863f, 0.149f, 0.149f, 0.90f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.725f, 0.110f, 0.110f, 1.00f));
    } else {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.271f, 0.271f, 0.271f, 0.95f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.180f, 0.180f, 0.180f, 1.00f));
    }
    if (!active) ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);

    bool clicked = ImGui::Button("##ib", btnSize);
    ImVec2 rMin = ImGui::GetItemRectMin();
    ImVec2 rMax = ImGui::GetItemRectMax();
    ImVec2 center((rMin.x + rMax.x) * 0.5f, (rMin.y + rMax.y) * 0.5f);
    ImU32 iconCol = active ? IM_COL32(255, 255, 255, 255)
                           : (ImGui::IsItemHovered() ? IM_COL32(242, 242, 242, 255) : IM_COL32(204, 204, 204, 235));
    drawStudioIcon(ImGui::GetWindowDrawList(), center, iconSize, icon, iconCol);

    if (!active) ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar();

    if (tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
        ImGui::SetTooltip("%s", tooltip);
    }
    ImGui::PopID();
    return clicked;
}

} // namespace canvas::ui
