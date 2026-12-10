#pragma once
#include "core/brush_engine.hpp"
#include "core/document.hpp"

namespace canvas::app {

// Paints the canned pencil sketch used by --capture-demo screenshot runs.
void paintCaptureDemoPencilSketch(Document& doc, BrushEngine& engine);

} // namespace canvas::app
