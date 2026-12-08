#pragma once
#include "core/brush_engine.hpp"
#include "core/camera.hpp"
#include "core/color_space.hpp"
#include "core/document.hpp"
#include "core/tools_engine.hpp"
#include "io/project_io.hpp"
#include "ui/studio_theme.hpp"
#include <string>
#include <vector>

namespace canvas {

enum class ToolKind : int {
    Brush = 0,
    Eraser = 1,
    Eyedropper = 2,
    Fill = 3,
    Line = 4,
    Rect = 5,
    Ellipse = 6,
    SelectRect = 7,
    SelectLasso = 8,
    Transform = 9,
    Text = 10,
    Pan = 11
};

enum class ColorWheelMode : int {
    HSV = 0,
    OKLCH = 1
};

enum class GuideOverlayMode : int {
    None = 0,
    DotGrid = 1,
    SquareGrid = 2,
    Perspective1Pt = 3,
    Perspective2Pt = 4
};

struct StudioActions {
    bool wantNewDoc = false;
    bool wantSaveProject = false;
    bool wantLoadProject = false;
    bool wantExportArtboard = false;
    bool wantExportAllArtboards = false;
    bool wantExportFullCanvas = false;
    bool wantImportImage = false;
    bool wantUndo = false;
    bool wantRedo = false;
    bool wantApplyTransform = false;
    bool wantRasterizeActiveText = false;
    ExportImageFormat exportFormat = ExportImageFormat::PNG8;
};

struct StudioState {
    Camera camera;
    BrushSettings brush;
    ToolKind activeTool = ToolKind::Brush;
    StudioThemeKind theme = StudioThemeKind::ObsidianAmber;
    ColorWheelMode colorMode = ColorWheelMode::HSV;
    GuideOverlayMode guideMode = GuideOverlayMode::DotGrid;
    SymmetryGuide symmetry;
    SelectionMask selection;

    bool zenMode = false;
    bool shapeFilled = false;
    bool showQuickBrushHUD = false; // Stretch toggle (cut hint: remove quick HUD block)
    bool showMinimap = true;        // Depth feature (cut hint: delete src/features/minimap.hpp)

    float colorSRGB[3] = {0.96f, 0.62f, 0.04f};
    OKLCH oklch{0.76f, 0.17f, 70.0f};
    float fillTolerance = 0.08f;

    // Transform tool parameters
    float transformDX = 0.0f;
    float transformDY = 0.0f;
    float transformScale = 1.0f;
    float transformRotDeg = 0.0f;

    // Interactive drag preview (for Line / Rect / Ellipse / SelectRect / Lasso)
    bool isDraggingPreview = false;
    Vec2 dragStartCanvas{0.0f, 0.0f};
    Vec2 dragEndCanvas{0.0f, 0.0f};
    std::vector<Vec2> pendingLasso;

    // Project / Export paths
    char projectPath[256] = "project.icdraw";
    char exportPath[256] = "export_artboard.png";
    char importPath[256] = "export_artboard.png";
    std::string statusToast;
    float statusToastTimer = 0.0f;

    // Telemetry
    float lastPressure = 1.0f;
    float lastTiltX = 0.0f;
    float lastTiltY = 0.0f;
    float fps = 60.0f;
    Vec2 cursorCanvasPos{0.0f, 0.0f};
    std::string gpuDriver = "SDL_GPU";

    void syncColorFromSRGB() {
        brush.colorR = srgbToLinear(colorSRGB[0]);
        brush.colorG = srgbToLinear(colorSRGB[1]);
        brush.colorB = srgbToLinear(colorSRGB[2]);
        oklch = linearRgbToOklch({brush.colorR, brush.colorG, brush.colorB});
    }

    void syncColorFromOKLCH() {
        RGB lin = oklchToLinearRgb(oklch);
        brush.colorR = lin.r;
        brush.colorG = lin.g;
        brush.colorB = lin.b;
        colorSRGB[0] = linearToSrgb(lin.r);
        colorSRGB[1] = linearToSrgb(lin.g);
        colorSRGB[2] = linearToSrgb(lin.b);
    }

    void showToast(const std::string& msg) {
        statusToast = msg;
        statusToastTimer = 4.0f;
    }
};

void renderStudioUI(StudioState& state,
                    Document& doc,
                    size_t gpuTiles,
                    StudioActions& actions);

} // namespace canvas
