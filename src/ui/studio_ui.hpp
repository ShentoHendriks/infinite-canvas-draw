#pragma once
#include "core/brush_engine.hpp"
#include "core/brush_library.hpp"
#include "core/camera.hpp"
#include "core/color_space.hpp"
#include "core/document.hpp"
#include "core/pen_calibration.hpp"
#include "core/tools_engine.hpp"
#include "io/project_io.hpp"
#include "ui/studio_theme.hpp"
#include <array>
#include <cmath>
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
    Pan = 11,
    Frame = 12,
    Select = 13,
    MagicFill = 14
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
    bool wantOpenDialog = false;
    bool wantSaveProject = false;
    bool wantSaveAsDialog = false;
    bool wantLoadProject = false;
    bool wantCloseDoc = false;
    std::string wantOpenRecentPath;
    bool wantExportArtboard = false;
    int exportArtboardIdx = -1;
    bool wantExportAllArtboards = false;
    bool wantExportFullCanvas = false;
    bool wantExportViewport = false;
    int exportQuality = 92;
    int exportScale = 1;
    bool wantCreateFrame = false;
    bool wantEnterFrame = false;
    int enterFrameIdx = -1;
    bool wantExitFrame = false;
    bool wantFitFrame = false;
    int fitFrameIdx = -1;
    int newFrameW = 1440;
    int newFrameH = 1024;
    std::string newFrameName = "Frame";
    bool wantImportImage = false;
    bool wantImportBrushes = false;
    bool wantUndo = false;
    bool wantRedo = false;
    bool wantApplyTransform = false;
    bool wantRasterizeActiveText = false;
    bool wantMinimize = false;
    bool wantToggleMaximize = false;
    bool wantClose = false;
    ExportImageFormat exportFormat = ExportImageFormat::PNG8;
};

struct StudioState {
    Camera camera;
    BrushSettings brush;
    ToolKind activeTool = ToolKind::Brush;
    StudioThemeKind theme = StudioThemeKind::AtelierGraphite;
    ColorWheelMode colorMode = ColorWheelMode::HSV;
    GuideOverlayMode guideMode = GuideOverlayMode::None;
    SymmetryGuide symmetry;
    SelectionMask selection;

    bool zenMode = false;
    bool shapeFilled = false;
    bool showRightDock = true;
    bool showLeftToolBar = true;
    bool showLeftSubSidebar = true;
    float leftSubSidebarWidth = 228.0f;
    int subToolCategory = 0; // 0 = Pencil, 1 = Brush, 2 = Pen
    int lastPencilPresetIdx = 0;
    int lastPenPresetIdx = 3;
    int lastBrushPresetIdx = 4;
    int lastEraserPresetIdx = 7;
    BrushSettings customPresetBrushes[10]{};
    bool customPresetsInitialized = false;
    float layersPanelWidth = 250.0f;
    bool showLayerStyle = false; // Layer Style (fx) modal
    uint64_t layerStyleLayerId = 0;
    int renamingLayerIdx = -1;
    char renameLayerBuf[128] = {};
    bool focusLayerRename = false;
    int customFrameW = 2480;
    int customFrameH = 3508;
    char customFrameName[128] = {};
    // User-saved custom frame sizes shown in the Frame picker, persisted with
    // the session state (see AtelierSessionState); frameSizesDirty tells main
    // to write the session out.
    std::vector<FrameSizePreset> customFrameSizes;
    bool frameSizesDirty = false;
    int framePaperDpi = 300;          // 150 or 300, for Paper/Photo rows
    bool framePaperLandscape = false; // Paper/Photo rows swap w/h when true
    // Frame background color picker session (one undo step per session).
    float frameBgPickerSRGB[3] = {1.0f, 1.0f, 1.0f};
    bool frameBgPickerOpen = false;
    uint64_t frameBgEditLayerId = 0;
    int renamingFrameIdx = -1;
    char renameFrameBuf[128] = {};
    bool focusFrameRename = false;
    bool showExportModal = false;
    int exportSource = 0; // 0 = Full Canvas, 1 = Current Viewport, 2 = Frame
    int exportFrameIdx = -1; // target frame index in doc.artboards() when exportSource == 2
    int exportFormatIdx = 0; // 0 = PNG, 1 = JPG, 2 = PDF
    int exportQuality = 92;
    int exportScale = 1;
    int rightDockTab = 0; // 0=Brush, 1=Color, 2=Layers, 3=Boards

    float secondaryColorSRGB[3] = {1.0f, 1.0f, 1.0f};
    std::vector<std::array<float, 3>> colorHistory;
    float colorHue = 225.0f;
    float colorSat = 0.20f;
    float colorVal = 0.10f;

    void recordColorHistory(const float srgb[3]) {
        auto approxEq = [](const std::array<float, 3>& a, const float b[3]) {
            return std::abs(a[0] - b[0]) < 0.015f &&
                   std::abs(a[1] - b[1]) < 0.015f &&
                   std::abs(a[2] - b[2]) < 0.015f;
        };
        std::erase_if(colorHistory, [&](const std::array<float, 3>& c) { return approxEq(c, srgb); });
        colorHistory.insert(colorHistory.begin(), {srgb[0], srgb[1], srgb[2]});
        if (colorHistory.size() > 16) colorHistory.resize(16);
    }
    int activePresetIdx = 0; // Default: HB Sketch
    // Brush Editor popup (opened by right-clicking a preset/imported brush row).
    bool showBrushEditor = false;
    int brushEditorPresetIdx = -1;
    int brushEditorImportedIdx = -1;
    std::vector<BrushLibraryEntry> importedBrushes;
    int activeImportedBrushIdx = -1;
    // When true the sub-tool sidebar shows only the imported/custom brush list.
    bool customBrushMode = false;
    // Persisted brush-library mutations requested by the UI; main.cpp saves/releases textures.
    bool brushLibraryDirty = false;
    std::vector<std::string> pendingBrushFileRemove;
    int renamingImportedBrushIdx = -1;
    char renameImportedBrushBuf[128] = {};
    bool focusImportedBrushRename = false;
    bool showMinimap = false; // Hidden by default for clean Procreate/CSP canvas space; toggleable

    // Custom frameless window state & drag hit-test bounds
    bool isMaximized = false;
    float headerDragMinX = 280.0f;
    float headerDragMaxX = 960.0f;

    // Default pure white (#FFFFFF) canvas background & darker CSP-matched graphite (#141519) ink
    float canvasBgSRGB[3] = {1.0f, 1.0f, 1.0f};
    bool showCanvasBg = true; // false when the Background row is removed: transparent canvas
    bool canvasBgSelected = false; // Background row clicked once: swatch outlined as selected
    float colorSRGB[3] = {0.08f, 0.085f, 0.10f};
    OKLCH oklch{0.18f, 0.01f, 250.0f};
    float fillTolerance = 0.08f;
    MagicFillMode magicFillMode = MagicFillMode::Tap;
    MagicFillReferMode magicFillReferMode = MagicFillReferMode::OtherLayers;
    float magicFillTolerance = 0.15f;
    int magicFillCloseGap = 4;
    int magicFillExpand = 1;
    bool magicFillStopAtLineCenter = true;

    // Live Magic Fill ColorDrop HUD state
    bool magicFillTuning = false;
    bool magicFillScrubMoved = false;
    bool magicFillHitLimit = false;
    float magicFillLiveTolerance = 0.15f;
    Vec2 magicFillAnchorCanvas{0.0f, 0.0f};
    size_t magicFillPreviewPixels = 0;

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

    // Zero-lag GPU texture preview while moving/resizing an Image Layer
    bool isLiveImagePreview = false;
    void* liveImagePreviewTex = nullptr;
    float liveImgX = 0.0f;
    float liveImgY = 0.0f;
    float liveImgW = 0.0f;
    float liveImgH = 0.0f;
    // Image layer explicitly picked with the Select tool (0 = nothing selected)
    uint64_t selectedImageLayerId = 0;
    // Frame selected on canvas/Layers without being entered (0 = none).
    // Double-clicking a frame enters it (doc.activeArtboardIndex() >= 0).
    uint64_t selectedFrameId = 0;
    // Transform handle hover/press feedback (pixel selection and Select-tool boxes)
    int selectionHoverHandle = -1;
    int selectionActiveHandle = -1;
    bool selectionDragging = false;
    int transformBoxHoverHandle = -1;
    int transformBoxActiveHandle = -1;
    bool transformBoxDragging = false;
    // Live GPU preview while moving/scaling a pixel selection
    bool isLiveSelectionPreview = false;
    void* liveSelectionTex = nullptr;
    // Live GPU preview while moving a frame's contents
    bool isLiveFramePreview = false;
    void* liveFramePreviewTex = nullptr;
    float liveFrameX = 0.0f;
    float liveFrameY = 0.0f;
    float liveFrameW = 0.0f;
    float liveFrameH = 0.0f;
    // Layer that was active before selecting an image/frame; restored when the selection clears
    uint64_t lastLayerBeforeSelection = 0;

    // Project / Export paths
    char projectPath[256] = "Untitled.icdraw";
    bool hasNamedProject = false;
    std::vector<std::string> recentFiles;
    char exportPath[256] = "artwork.png";
    int exportScaleIdx = 0; // 0=1x, 1=2x, 2=3x, 3=4x

    void addRecentFile(const std::string& path) {
        if (path.empty()) return;
        std::erase(recentFiles, path);
        recentFiles.insert(recentFiles.begin(), path);
        if (recentFiles.size() > 10) recentFiles.resize(10);
    }
    char importPath[256] = "artwork.png";
    std::string statusToast;
    float statusToastTimer = 0.0f;

    // Telemetry
    float lastPressure = 1.0f;    // calibrated pressure fed to strokes
    float penRawPressure = 1.0f;  // raw tablet pressure before calibration mapping
    bool hasPenPressure = false;  // true once any real PEN_AXIS pressure arrived
    float lastTiltX = 0.0f;
    float lastTiltY = 0.0f;
    float lastBarrelRad = 0.0f; // pen barrel rotation (radians), valid when hasBarrel
    bool hasBarrel = false;
    float lastWheel = 0.0f; // stylus finger wheel, 0..1, valid when hasWheel
    bool hasWheel = false;
    // Global pen calibration (File > Calibrate Sensitivity), applied to raw
    // pressure before per-brush curves so it works for every brush.
    PenCalibration penCalibration;
    // Latched by "Reset to default" in the calibration dialog: live learning must
    // not silently recreate a calibration the user explicitly flattened. Cleared
    // only by running the calibration wizard again.
    bool penCalibrationOptOut = false;
    // Live-learning reservoir: raw pressures from real strokes (rolling window,
    // oldest half dropped when full) + lifetime count for confidence/persistence.
    std::vector<float> penUsageSamples;
    uint32_t penUsageCount = 0;
    bool showPenCalibration = false;
    bool penCalibrationDirty = false; // main persists the session when set
    float fps = 60.0f;
    Vec2 cursorCanvasPos{0.0f, 0.0f};
    Vec2 cursorScreenPos{0.0f, 0.0f};
    bool hasCursorPos = false;
    bool isZoomShortcutHeld = false;
    bool isScrubZooming = false;
    bool isPanShortcutHeld = false;
    bool isPanningActive = false;
    Vec2 zoomAnchorScreen{0.0f, 0.0f};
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

bool isPointOverStudioChrome(float x,
                             float y,
                             const StudioState& state,
                             float displayW,
                             float displayH) noexcept;

// Activates a built-in preset exactly like the rail preset buttons do (keeps the
// foreground color, leaves Custom Brushes, opens the sub-sidebar). Shared with the
// keyboard shortcuts in main.cpp (B = Pencil, A = Brush, P = Pen, E = Eraser) so
// keys and buttons can never drift apart.
void activateStudioPreset(StudioState& state, int presetIdx);

void renderStudioUI(StudioState& state,
                    Document& doc,
                    size_t gpuTiles,
                    StudioActions& actions);

} // namespace canvas
