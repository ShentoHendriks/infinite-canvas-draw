#pragma once
#include "core/brush_engine.hpp"
#include "core/camera.hpp"
#include "core/sparse_tile_grid.hpp"
#include "ui/studio_theme.hpp"
#include <string>

namespace canvas {

enum class ToolKind : int {
    Brush = 0,
    Eraser = 1,
    Pan = 2
};

struct StudioState {
    Camera camera;
    BrushSettings brush;
    ToolKind activeTool = ToolKind::Brush;
    StudioThemeKind theme = StudioThemeKind::ObsidianAmber;
    bool zenMode = false;
    bool showGrid = true;
    float colorSRGB[3] = {0.96f, 0.62f, 0.04f};
    float lastPressure = 1.0f;
    float fps = 60.0f;
    Vec2 cursorCanvasPos{0.0f, 0.0f};
    std::string gpuDriver = "SDL_GPU";
};

void renderStudioUI(StudioState& state,
                    const SparseTileGrid& grid,
                    size_t gpuTiles,
                    bool& wantClearCanvas);

} // namespace canvas
