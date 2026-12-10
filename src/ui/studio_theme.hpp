#pragma once
#include "imgui.h"

namespace canvas {

// Photoshop-style Spectrum dark theme (after PhotoCraft's "Pro" theme):
// flat charcoal panels (#323232), Spectrum blue accent (#378ef0),
// compact 12-13px type, small radii, pill-ish controls, 4px base spacing.
enum class StudioThemeKind : int {
    AtelierGraphite = 0, // Pro: flat charcoal #323232 + Spectrum blue #378EF0
    ObsidianCobalt = 1   // Pro dark variant: deeper charcoal #262626, same accent
};

inline void applyStudioTheme(StudioThemeKind kind) {
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = 4.0f;
    s.ChildRounding = 4.0f;
    s.FrameRounding = 6.0f; // pill-ish buttons/fields (Spectrum)
    s.PopupRounding = 6.0f;
    s.ScrollbarRounding = 6.0f;
    s.GrabRounding = 2.0f;
    s.TabRounding = 4.0f;
    s.WindowBorderSize = 1.0f;
    s.FrameBorderSize = 1.0f;
    s.WindowPadding = ImVec2(12.0f, 10.0f);
    s.FramePadding = ImVec2(8.0f, 4.0f);
    s.ItemSpacing = ImVec2(8.0f, 4.0f);
    s.CellPadding = ImVec2(4.0f, 2.0f);
    s.ScrollbarSize = 8.0f;
    s.GrabMinSize = 20.0f;
    s.TabBarOverlineSize = 2.0f;

    ImVec4* c = s.Colors;
    const bool dark = (kind == StudioThemeKind::ObsidianCobalt);

    // Flat neutral charcoals (no warm/blue tint): panel > frame > hover.
    ImVec4 bgPanel  = dark ? ImVec4(0.149f, 0.149f, 0.149f, 1.00f)  // #262626
                           : ImVec4(0.196f, 0.196f, 0.196f, 1.00f); // #323232
    ImVec4 bgFrame  = dark ? ImVec4(0.184f, 0.184f, 0.184f, 1.00f)  // #2F2F2F
                           : ImVec4(0.227f, 0.227f, 0.227f, 1.00f); // #3A3A3A
    ImVec4 bgHover  = dark ? ImVec4(0.227f, 0.227f, 0.227f, 1.00f)  // #3A3A3A
                           : ImVec4(0.278f, 0.278f, 0.278f, 1.00f); // #474747
    ImVec4 bgTab    = dark ? ImVec4(0.110f, 0.110f, 0.110f, 1.00f)  // #1C1C1C tab strip
                           : ImVec4(0.165f, 0.165f, 0.165f, 1.00f); // #2A2A2A
    ImVec4 border   = dark ? ImVec4(0.271f, 0.271f, 0.271f, 0.90f)  // #454545
                           : ImVec4(0.310f, 0.310f, 0.310f, 0.90f); // #4F4F4F
    ImVec4 ink      = ImVec4(0.925f, 0.925f, 0.925f, 1.00f); // #ECECEC
    ImVec4 inkMuted = ImVec4(0.620f, 0.620f, 0.620f, 1.00f); // #9E9E9E
    ImVec4 accent   = ImVec4(0.216f, 0.557f, 0.941f, 1.00f); // Spectrum blue #378EF0
    ImVec4 accentDim  = ImVec4(0.169f, 0.424f, 0.722f, 1.00f); // pressed #2B6CB8
    ImVec4 accentHi   = ImVec4(0.478f, 0.722f, 1.000f, 1.00f); // #7AB8FF

    c[ImGuiCol_Text]                 = ink;
    c[ImGuiCol_TextDisabled]         = inkMuted;
    c[ImGuiCol_WindowBg]             = bgPanel;
    c[ImGuiCol_ChildBg]              = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_PopupBg]              = ImVec4(bgPanel.x, bgPanel.y, bgPanel.z, 0.98f);
    c[ImGuiCol_Border]               = border;
    c[ImGuiCol_BorderShadow]         = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_FrameBg]              = bgFrame;
    c[ImGuiCol_FrameBgHovered]       = bgHover;
    c[ImGuiCol_FrameBgActive]        = accentDim;
    c[ImGuiCol_TitleBg]              = bgPanel;
    c[ImGuiCol_TitleBgActive]        = bgPanel;
    c[ImGuiCol_TitleBgCollapsed]     = bgPanel;
    c[ImGuiCol_MenuBarBg]            = bgPanel;
    c[ImGuiCol_ScrollbarBg]          = ImVec4(0.08f, 0.08f, 0.08f, 0.35f);
    c[ImGuiCol_ScrollbarGrab]        = ImVec4(0.361f, 0.361f, 0.361f, 1.00f); // #5C5C5C
    c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.471f, 0.471f, 0.471f, 1.00f); // #787878
    c[ImGuiCol_ScrollbarGrabActive]  = accent;
    c[ImGuiCol_CheckMark]            = accentHi;
    c[ImGuiCol_SliderGrab]           = ImVec4(0.850f, 0.850f, 0.850f, 1.00f); // light PS thumb
    c[ImGuiCol_SliderGrabActive]     = accentHi;
    c[ImGuiCol_Button]               = bgFrame;
    c[ImGuiCol_ButtonHovered]        = bgHover;
    c[ImGuiCol_ButtonActive]         = accent;
    c[ImGuiCol_Header]               = bgFrame;
    c[ImGuiCol_HeaderHovered]        = bgHover;
    c[ImGuiCol_HeaderActive]         = accent;
    c[ImGuiCol_Separator]            = border;
    c[ImGuiCol_SeparatorHovered]     = accentDim;
    c[ImGuiCol_SeparatorActive]      = accentHi;
    c[ImGuiCol_ResizeGrip]           = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ResizeGripHovered]    = accentDim;
    c[ImGuiCol_ResizeGripActive]     = accentHi;
    c[ImGuiCol_Tab]                  = bgTab;
    c[ImGuiCol_TabHovered]           = bgHover;
    c[ImGuiCol_TabSelected]          = bgFrame;
    c[ImGuiCol_TabSelectedOverline]  = accentHi;
    c[ImGuiCol_DockingPreview]       = ImVec4(accentHi.x, accentHi.y, accentHi.z, 0.45f);
    c[ImGuiCol_DockingEmptyBg]       = ImVec4(0.118f, 0.118f, 0.118f, 1.00f); // #1E1E1E
    c[ImGuiCol_NavCursor]            = accentHi;
}

} // namespace canvas
