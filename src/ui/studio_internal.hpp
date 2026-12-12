#pragma once
// Internal shared declarations for the studio_ui panel translation units.
// Not a public header: only src/ui/studio_*.cpp may include this.
#include "ui/studio_ui.hpp"
#include "imgui.h"
#include <algorithm>
#include <cstdint>
#include <vector>

namespace canvas {

// --- Shared studio layout metrics (single source of truth for panel chrome) ---
inline constexpr float kStudioHeaderH = 28.0f;
inline constexpr float kStudioMenuH = 30.0f;
inline constexpr float kStudioTopChromeH = kStudioHeaderH + kStudioMenuH;

inline float studioToolRailW(const StudioState& s) { return s.showLeftToolBar ? 40.0f : 0.0f; }
inline float studioLeftH(const ImGuiIO& io) {
    return std::max(160.0f, io.DisplaySize.y - kStudioTopChromeH);
}

// --- Blend-mode menu tables (layers inspector + layer list combo) ---
struct BlendMenuItem { BlendMode mode; const char* label; };
struct BlendMenuGroup { const char* name; const BlendMenuItem* items; int count; };
inline const BlendMenuGroup* blendMenuGroups(int& groupCount) {
    static constexpr BlendMenuItem gNormal[] = {
        {BlendMode::Normal, "Normal"}, {BlendMode::Dissolve, "Dissolve"}};
    static constexpr BlendMenuItem gDarken[] = {
        {BlendMode::Darken, "Darken"}, {BlendMode::Multiply, "Multiply"},
        {BlendMode::ColorBurn, "Color Burn"}, {BlendMode::LinearBurn, "Linear Burn"},
        {BlendMode::DarkerColor, "Darker Color"}};
    static constexpr BlendMenuItem gLighten[] = {
        {BlendMode::Lighten, "Lighten"}, {BlendMode::Screen, "Screen"},
        {BlendMode::ColorDodge, "Color Dodge"}, {BlendMode::Add, "Linear Dodge (Add)"},
        {BlendMode::LighterColor, "Lighter Color"}};
    static constexpr BlendMenuItem gContrast[] = {
        {BlendMode::Overlay, "Overlay"}, {BlendMode::SoftLight, "Soft Light"},
        {BlendMode::HardLight, "Hard Light"}, {BlendMode::VividLight, "Vivid Light"},
        {BlendMode::LinearLight, "Linear Light"}, {BlendMode::PinLight, "Pin Light"},
        {BlendMode::HardMix, "Hard Mix"}};
    static constexpr BlendMenuItem gInvert[] = {
        {BlendMode::Difference, "Difference"}, {BlendMode::Exclusion, "Exclusion"}};
    static constexpr BlendMenuItem gComponent[] = {
        {BlendMode::Hue, "Hue"}, {BlendMode::Saturation, "Saturation"},
        {BlendMode::Color, "Color"}, {BlendMode::Luminosity, "Luminosity"}};
    static constexpr BlendMenuGroup groups[] = {
        {"", gNormal, 2}, {"Darken", gDarken, 5}, {"Lighten", gLighten, 5},
        {"Contrast", gContrast, 7}, {"Invert", gInvert, 2}, {"Component", gComponent, 4}};
    groupCount = static_cast<int>(std::size(groups));
    return groups;
}
inline const char* blendMenuLabel(BlendMode m) {
    int gc = 0;
    const BlendMenuGroup* groups = blendMenuGroups(gc);
    for (int g = 0; g < gc; ++g)
        for (int i = 0; i < groups[g].count; ++i)
            if (groups[g].items[i].mode == m) return groups[g].items[i].label;
    return blendModeName(m);
}

// --- Shared widgets / preview helpers (studio_widgets.cpp) ---
struct StrokePreviewCache {
    int width = 0;
    int height = 0;
    uint64_t key = 0;
    std::vector<uint8_t> alpha; // width * height
};

bool minimalFilledSlider(const char* label, float* val, float vMin, float vMax,
                         float width, const char* fmt, bool logScale = false);
uint64_t hashBrushPreviewKey(const BrushSettings& b, int w, int h) noexcept;
void drawTexturedSCurve(ImDrawList* dl, ImVec2 origin, int w, int h,
                        const BrushSettings& srcBrush, ImU32 tintCol,
                        StrokePreviewCache& cache);

// --- Canvas presentation (studio_canvas_overlay.cpp) ---
void drawCanvasOverlays(StudioState& state, const Document& doc, ImVec2 vpSize);
void drawCanvasCursor(const StudioState& state, ImVec2 mp);

// --- Panels (one translation unit each, called in order by renderStudioUI) ---
void drawStudioHeader(StudioState& state, Document& doc, StudioActions& actions);
void drawStudioMenuBar(StudioState& state, Document& doc, StudioActions& actions);
void drawStudioToolRail(StudioState& state);
void drawStudioSubSidebar(StudioState& state);
void drawStudioToolProperty(StudioState& state);
void drawStudioLayersPanel(StudioState& state, Document& doc, StudioActions& actions);
void drawFramePicker(StudioState& state, StudioActions& actions, ImDrawList* pdl, bool frameToolActive);
void drawLayerList(StudioState& state, Document& doc, StudioActions& actions, ImDrawList* pdl,
                   bool frameToolActive, bool hasActiveFrame, uint64_t activeFrameId);
void drawLayerStyleModal(StudioState& state, Document& doc);
void drawExportModal(StudioState& state, Document& doc, StudioActions& actions);
void drawSelectionTransformBar(StudioState& state, Document& doc, StudioActions& actions);
void drawBrushEditor(StudioState& state);
void drawPenCalibration(StudioState& state);

} // namespace canvas
