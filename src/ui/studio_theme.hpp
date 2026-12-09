#pragma once
#include "imgui.h"

namespace canvas {

enum class StudioThemeKind : int {
    AtelierGraphite = 0, // Default: Warm Graphite (#1D1C20) + Amber (#F59E0B)
    ObsidianCobalt = 1   // Taste-fork: Obsidian (#15171C) + Cobalt (#3B82F6)
};

inline void applyStudioTheme(StudioThemeKind kind) {
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = 7.0f;
    s.ChildRounding = 5.0f;
    s.FrameRounding = 5.0f;
    s.PopupRounding = 6.0f;
    s.ScrollbarRounding = 6.0f;
    s.GrabRounding = 4.0f;
    s.TabRounding = 5.0f;
    s.WindowBorderSize = 1.0f;
    s.FrameBorderSize = 1.0f;
    s.WindowPadding = ImVec2(10.0f, 10.0f);
    s.FramePadding = ImVec2(8.0f, 4.0f);
    s.ItemSpacing = ImVec2(7.0f, 5.0f);
    s.ScrollbarSize = 9.0f;
    s.GrabMinSize = 10.0f;
    s.TabBarOverlineSize = 2.0f;

    ImVec4* c = s.Colors;
    const bool obsidian = (kind == StudioThemeKind::ObsidianCobalt);

    // Warm Graphite (#1D1C20) vs Obsidian (#15171C)
    ImVec4 bgPanel    = obsidian ? ImVec4(0.082f, 0.090f, 0.110f, 0.96f) : ImVec4(0.114f, 0.110f, 0.125f, 0.97f);
    ImVec4 bgElev     = obsidian ? ImVec4(0.125f, 0.137f, 0.173f, 1.00f) : ImVec4(0.149f, 0.145f, 0.169f, 1.00f);
    ImVec4 bgHover    = obsidian ? ImVec4(0.173f, 0.192f, 0.243f, 1.00f) : ImVec4(0.192f, 0.184f, 0.220f, 1.00f);
    ImVec4 border     = obsidian ? ImVec4(0.200f, 0.224f, 0.282f, 0.72f) : ImVec4(0.212f, 0.204f, 0.247f, 0.78f);
    ImVec4 ink        = ImVec4(0.949f, 0.945f, 0.961f, 1.00f); // #F2F1F5
    ImVec4 inkMuted   = ImVec4(0.557f, 0.549f, 0.600f, 1.00f); // #8E8C99
    ImVec4 accent     = obsidian ? ImVec4(0.180f, 0.420f, 0.850f, 1.00f) : ImVec4(0.706f, 0.325f, 0.035f, 1.00f); // WCAG-AA #B45309
    ImVec4 accentDim  = obsidian ? ImVec4(0.140f, 0.330f, 0.680f, 0.90f) : ImVec4(0.560f, 0.260f, 0.025f, 0.92f);
    ImVec4 accentHi   = obsidian ? ImVec4(0.280f, 0.540f, 0.960f, 1.00f) : ImVec4(0.961f, 0.620f, 0.043f, 1.00f); // #F59E0B

    c[ImGuiCol_Text]                 = ink;
    c[ImGuiCol_TextDisabled]         = inkMuted;
    c[ImGuiCol_WindowBg]             = bgPanel;
    c[ImGuiCol_ChildBg]              = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_PopupBg]              = ImVec4(bgPanel.x, bgPanel.y, bgPanel.z, 0.99f);
    c[ImGuiCol_Border]               = border;
    c[ImGuiCol_BorderShadow]         = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_FrameBg]              = bgElev;
    c[ImGuiCol_FrameBgHovered]       = bgHover;
    c[ImGuiCol_FrameBgActive]        = accentDim;
    c[ImGuiCol_TitleBg]              = bgPanel;
    c[ImGuiCol_TitleBgActive]        = bgElev;
    c[ImGuiCol_TitleBgCollapsed]     = bgPanel;
    c[ImGuiCol_MenuBarBg]            = bgPanel;
    c[ImGuiCol_ScrollbarBg]          = ImVec4(0.06f, 0.06f, 0.07f, 0.35f);
    c[ImGuiCol_ScrollbarGrab]        = bgHover;
    c[ImGuiCol_ScrollbarGrabHovered] = inkMuted;
    c[ImGuiCol_ScrollbarGrabActive]  = accent;
    c[ImGuiCol_CheckMark]            = accentHi;
    c[ImGuiCol_SliderGrab]           = accent;
    c[ImGuiCol_SliderGrabActive]     = accentHi;
    c[ImGuiCol_Button]               = bgElev;
    c[ImGuiCol_ButtonHovered]        = bgHover;
    c[ImGuiCol_ButtonActive]         = accentDim;
    c[ImGuiCol_Header]               = bgElev;
    c[ImGuiCol_HeaderHovered]        = bgHover;
    c[ImGuiCol_HeaderActive]         = accentDim;
    c[ImGuiCol_Separator]            = border;
    c[ImGuiCol_SeparatorHovered]     = accentDim;
    c[ImGuiCol_SeparatorActive]      = accentHi;
    c[ImGuiCol_ResizeGrip]           = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ResizeGripHovered]    = accentDim;
    c[ImGuiCol_ResizeGripActive]     = accentHi;
    c[ImGuiCol_Tab]                  = ImVec4(bgPanel.x, bgPanel.y, bgPanel.z, 0.90f);
    c[ImGuiCol_TabHovered]           = bgHover;
    c[ImGuiCol_TabSelected]          = ImVec4(bgHover.x, bgHover.y, bgHover.z, 1.00f);
    c[ImGuiCol_TabSelectedOverline]  = accentHi;
    c[ImGuiCol_DockingPreview]       = ImVec4(accentHi.x, accentHi.y, accentHi.z, 0.45f);
    c[ImGuiCol_DockingEmptyBg]       = ImVec4(0.067f, 0.075f, 0.090f, 1.00f);
    c[ImGuiCol_NavCursor]            = accentHi;
}

} // namespace canvas
