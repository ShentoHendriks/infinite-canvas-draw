#pragma once
#include "document.hpp"
#include <string>

namespace canvas {

// Rasterize a TextLayerData into a Layer's SparseTileGrid using FreeType.
// Returns true on success (and populates tiles).
bool rasterizeTextLayer(Layer& layer, const std::string& fallbackFontPath = "");

// Resolve a usable system TrueType font path on Windows / macOS / Linux.
std::string findDefaultSystemFont();

} // namespace canvas
