#pragma once
#include "imgui.h"
#include <cstdint>
#include <vector>

namespace canvas::ui {

// Draws the Atelier mark (tapered "A" with an amber crossbar) centered at `center`.
// `size` is the full bounding-box size in pixels.
void drawAtelierLogo(ImDrawList* dl, ImVec2 center, float size, float alpha = 1.0f);

// Rasterizes the same mark to an RGBA8 buffer. When `withTile` is true it is rendered as a
// rounded graphite app-icon tile; otherwise the background is transparent.
std::vector<uint8_t> rasterizeAtelierLogo(int size, bool withTile);

} // namespace canvas::ui
