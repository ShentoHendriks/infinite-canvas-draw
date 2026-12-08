#pragma once
#include "imgui.h"

namespace canvas {

enum class StudioThemeKind : int {
    ObsidianAmber = 0,  // Default: Tactile Obsidian Studio (#111317 + #F59E0B)
    WarmGraphiteCobalt = 1 // Taste-fork option: Warm Graphite (#16161A + #3B82F6)
};

inline void applyStudioTheme(StudioThemeKind kind) {
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = 6.0f;
    s.ChildRounding = 5.0f;
    s.FrameRounding = 4.0f;
    s.PopupRounding = 5.0f;
    s.ScrollbarRounding = 6.0f;
    s.GrabRounding = 4.0f;
    s.TabRounding = 5.0f;
    s.WindowBorderSize = 1.0f;
    s.FrameBorderSize = 1.0f;
    s.WindowPadding = ImVec2(10.0f, 10.0f);
    s.FramePadding = ImVec2(8.0f, 4.0f);
    s.ItemSpacing = ImVec2(7.0f, 5.0f);
    s.ScrollbarSize = 10.0f;
    s.GrabMinSize = 10.0f;
    s.TabBarOverlineSize = 2.0f;

    ImVec4* c = s.Colors;
    const bool warm = (kind == StudioThemeKind::WarmGraphiteCobalt);

    ImVec4 bgPanel    = warm ? ImVec4(0.102f, 0.102f, 0.118f, 0.96f) : ImVec4(0.094f, 0.106f, 0.129f, 0.96f);
    ImVec4 bgElev     = warm ? ImVec4(0.149f, 0.149f, 0.173f, 1.00f) : ImVec4(0.133f, 0.149f, 0.188f, 1.00f);
    ImVec4 bgHover    = warm ? ImVec4(0.200f, 0.204f, 0.239f, 1.00f) : ImVec4(0.180f, 0.204f, 0.255f, 1.00f);
    ImVec4 border     = warm ? ImVec4(0.220f, 0.220f, 0.255f, 0.65f) : ImVec4(0.200f, 0.227f, 0.282f, 0.65f);
    ImVec4 ink        = ImVec4(0.925f, 0.937f, 0.957f, 1.00f);
    ImVec4 inkMuted   = ImVec4(0.533f, 0.573f, 0.643f, 1.00f);
    ImVec4 accent     = warm ? ImVec4(0.180f, 0.420f, 0.850f, 1.00f) : ImVec4(0.706f, 0.325f, 0.035f, 1.00f);
    ImVec4 accentDim  = warm ? ImVec4(0.140f, 0.330f, 0.680f, 0.90f) : ImVec4(0.560f, 0.260f, 0.025f, 0.92f);
    ImVec4 accentHi   = warm ? ImVec4(0.280f, 0.540f, 0.960f, 1.00f) : ImVec4(0.851f, 0.467f, 0.024f, 1.00f);

    c[ImGuiCol_Text]                 = ink;
    c[ImGuiCol_TextDisabled]         = inkMuted;
    c[ImGuiCol_WindowBg]             = bgPanel;
    c[ImGuiCol_ChildBg]              = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_PopupBg]              = ImVec4(bgPanel.x, bgPanel.y, bgPanel.z, 0.98f);
    c[ImGuiCol_Border]               = border;
    c[ImGuiCol_BorderShadow]         = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_FrameBg]              = bgElev;
    c[ImGuiCol_FrameBgHovered]       = bgHover;
    c[ImGuiCol_FrameBgActive]        = accentDim;
    c[ImGuiCol_TitleBg]              = bgPanel;
    c[ImGuiCol_TitleBgActive]        = bgElev;
    c[ImGuiCol_TitleBgCollapsed]     = bgPanel;
    c[ImGuiCol_MenuBarBg]            = bgPanel;
    c[ImGuiCol_ScrollbarBg]          = ImVec4(0.06f, 0.07f, 0.08f, 0.4f);
    c[ImGuiCol_ScrollbarGrab]        = bgHover;
    c[ImGuiCol_ScrollbarGrabHovered] = inkMuted;
    c[ImGuiCol_ScrollbarGrabActive]  = accent;
    c[ImGuiCol_CheckMark]            = accent;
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
    c[ImGuiCol_SeparatorActive]      = accent;
    c[ImGuiCol_ResizeGrip]           = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ResizeGripHovered]    = accentDim;
    c[ImGuiCol_ResizeGripActive]     = accent;
    c[ImGuiCol_Tab]                  = ImVec4(bgPanel.x, bgPanel.y, bgPanel.z, 0.90f);
    c[ImGuiCol_TabHovered]           = bgHover;
    c[ImGuiCol_TabSelected]          = ImVec4(bgHover.x, bgHover.y, bgHover.z, 1.00f);
    c[ImGuiCol_TabSelectedOverline]  = accent;
    c[ImGuiCol_DockingPreview]       = ImVec4(accent.x, accent.y, accent.z, 0.45f);
    c[ImGuiCol_DockingEmptyBg]       = ImVec4(0.067f, 0.075f, 0.090f, 1.00f);
    c[ImGuiCol_NavCursor]            = accent;
}

} // namespace canvas
