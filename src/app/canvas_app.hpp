#pragma once
#include "core/brush_engine.hpp"
#include "core/document.hpp"
#include "core/frame_presets.hpp"
#include "gpu/gpu_renderer.hpp"
#include "io/project_io.hpp"
#include "ui/studio_ui.hpp"
#include "imgui.h"
#include <SDL3/SDL.h>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace canvas::app {

enum class SelectDragMode { None, Move, Handle };

struct SelectionSnapshot {
    bool beforeActive = false;
    int32_t before[4] = {0, 0, 0, 0};
    bool afterActive = false;
    int32_t after[4] = {0, 0, 0, 0};
};

inline bool isSelectionTransformLabel(const std::string& label) {
    return label == "Move Selection" || label == "Transform Selection";
}

int runCanvasApp(int argc, char** argv);

class CanvasApp {
public:
    friend int runCanvasApp(int argc, char** argv);
    CanvasApp(Document& doc, StudioState& state, BrushEngine& brushEngine, GPURenderer& renderer,
            SDL_Window* window, ImGuiIO& io, std::string& captureDir,
            const std::filesystem::path& exeDir, const std::string& brushLibraryDir,
            const std::string& sessionPath, const std::string& autosavePath,
            uint32_t& nextBrushId);

    void persistSession();
    canvas::ProjectToolState exportToolState();
    void importToolState(const canvas::ProjectToolState& ts);
    bool saveDocTo(const std::string& path);
    bool loadDocFrom(const std::string& path);
    // Download GPU-stamped tiles on every layer back to CPU pixels (no-op
    // when nothing is stamp-dirty). Called before CPU reads of tile pixels.
    void syncAllGpuStaleTiles();
    bool isPenRecentlyActive(Uint64 nowNs);
    void stampWithSymmetry(const canvas::StrokeSample& s, bool isFirst);
    canvas::Layer* selectedImageLayer();
    void rememberLayerBeforeSelection();
    void restoreLayerBeforeSelection();
    void deselectImageAndRestoreLayer();
    void beginSelectionPreview();
    void endSelectionPreview();
    void restoreSelectionPreviewTiles();
    void rebuildSelectionPreview(float dx, float dy, float scale);
    bool startSelectionLift();
    void cancelSelectionLift();
    void beginFramePreview(const canvas::Artboard& ab);
    void endFramePreview();
    void cancelFrameMove();
    void cancelImageTransform();
    void markCanvasRectDirty(float x, float y, float w, float h);
    void beginImageGpuPreview(const canvas::ImageLayerData& img);
    void captureSelectionRect(int32_t out[4]);
    void applySelectionSnapshot(const SelectionSnapshot& snap, bool before);
    void recordSelectionSnapshot(bool beforeActive, const int32_t before[4]);
    void cancelActiveSelectionEdit();
    bool performUndo();
    bool performRedo();
    float getFbScale();
    canvas::Vec2 vpPhys();
    void usableViewportInset(float& leftInset, float& rightInset, float& topInset);
    void fitRectToViewport(float cx, float cy, float w, float h);
    void fitFrameToViewport(const canvas::Artboard& ab);
    int selectedFrameIndex() const;
    void selectFrame(int abIdx);
    void enterFrame(int abIdx);
    void exitFrame();
    size_t createFrameWithBackground(const std::string& name, int32_t x, int32_t y,
                                         int32_t w, int32_t h);
    void beginCanvasPointer(float sx, float sy, bool isMiddleButton, bool isLeftOrPen, bool /*fromPen*/,
                            int clickCount = 1);
    void beginBrushStroke(const canvas::Vec2& cp);
    void beginEyedropper(const canvas::Vec2& cp);
    void beginFill(const canvas::Vec2& cp);
    void beginTextLayer(const canvas::Vec2& cp);
    void beginSelectTool(const canvas::Vec2& cp, float sx, float sy, float fb, int clickCount = 1);
    void beginTransformTool(const canvas::Vec2& cp, float sx, float sy, float fb);
    void beginFrameTool(const canvas::Vec2& cp, float fb, int clickCount = 1);
    void beginShapeDrag(const canvas::Vec2& cp);
    void beginMagicFill(const canvas::Vec2& cp, float sx, float sy);
    void rebuildMagicFillPreview(float tol);
    void updateMagicFillDrag(float sx, float sy);
    void commitMagicFill();
    void cancelMagicFill();
    static uint64_t magicFillPreviewLayerId() noexcept;
    bool getSelectedBox(float& bx, float& by, float& bw, float& bh, bool& isFrame);

    void moveCanvasPointer(float sx, float sy, bool /*fromPen*/);
    void endCanvasPointer(bool isLeftOrPen, bool isMiddleButton);

    void dispatchEvent(const SDL_Event& ev);
    void onKeyDown(const SDL_Event& ev);
    void onKeyUp(const SDL_Event& ev);
    void onMouseWheel(const SDL_Event& ev);
    void onPenMotion(const SDL_Event& ev);
    void onPenAxis(const SDL_Event& ev);
    void onPenDown(const SDL_Event& ev);
    void onPenUp(const SDL_Event& ev);
    void onPenProximityOut(const SDL_Event& ev);
    void onMouseButtonDown(const SDL_Event& ev);
    void onMouseButtonUp(const SDL_Event& ev);
    void onMouseMotion(const SDL_Event& ev);
    Uint64 updateBeforeFrame();
    void handleStudioActions(StudioActions& actions);
    void presentFrame();
    void flushPendingGpuDabs();

private:
    // Shared objects owned by runCanvasApp (references: bodies keep the
    // original local names doc/state/brushEngine/... unchanged).
    Document& doc;
    StudioState& state;
    BrushEngine& brushEngine;
    GPURenderer& renderer;
    SDL_Window* window;
    ImGuiIO& io;
    std::string& captureDir;
    const std::filesystem::path& exeDir;
    std::vector<canvas::BrushEngine::ResolvedDab> pendingGpuDabs_;
    uint64_t pendingGpuLayerId_ = 0;
    const std::string& brushLibraryDir;
    const std::string& sessionPath;
    const std::string& autosavePath;
    uint32_t& nextBrushId;

    // Interaction state (formerly locals in runCanvasApp).
    bool running = true;
    bool isPainting = false;
    bool isMovingSelection = false;
    bool isScalingSelection = false;
    int selectionScaleHandle = -1;
    float selScaleAnchorX = 0.0f, selScaleAnchorY = 0.0f;
    float selScaleOrigCenterX = 0.0f, selScaleOrigCenterY = 0.0f;
    float selScaleOrigW = 1.0f, selScaleOrigH = 1.0f;
    float selScaleStartScale = 1.0f;
    std::vector<canvas::RGBA16F> liftedSelectionPixels;
    uint64_t liftedSelectionLayerId = 0;
    bool hasLiftedSelection = false;
    canvas::SparseTileGrid selectionGpuGrid{4096};
    uint64_t selectionGpuLayerId = 0;
    bool selectionGpuPreview = false;
    std::vector<canvas::TileKey> selectionPreviewTiles;
    std::unordered_map<canvas::TileKey, std::unique_ptr<canvas::Tile>, canvas::TileKeyHash>
        selectionPreviewBaseTiles;
    bool selectionPreviewDirty = false;
    bool imagePreviewDirty = false;
    int32_t imagePendingShiftX = 0;
    int32_t imagePendingShiftY = 0;
    bool imageGpuPreview = false;
    float imageGpuBaseX = 0.0f, imageGpuBaseY = 0.0f;
    float imageGpuBaseW = 1.0f, imageGpuBaseH = 1.0f;
    std::vector<uint64_t> hiddenFramePreviewLayers;
    bool selectionBeforeActive = false;
    int32_t selectionBeforeRect[4] = {0, 0, 0, 0};
    canvas::Vec2 selectionMoveStart{0.0f, 0.0f};
    float selectionMoveStartDX = 0.0f;
    float selectionMoveStartDY = 0.0f;
    bool isPanning = false;
    bool isZooming = false;
    bool spaceHeld = false;
    bool ctrlHeld = false;
    bool penInContact = false;
    Uint64 lastPenEventNs = 0;
    Uint64 lastPenDownNs = 0;
    canvas::Vec2 lastPenDownScreen{0.0f, 0.0f};
    canvas::Vec2 lastPointerScreen{0.0f, 0.0f};
    bool pointerBusy = false;
    int captureFrame = 0;
    double autosaveAccum = 0.0;
    Uint64 lastTick = SDL_GetTicksNS();

    bool penEraserTipActive = false;
    canvas::Vec2 lastSymSample{0.0f, 0.0f};
    SelectDragMode selectDragMode = SelectDragMode::None;
    bool selectTargetIsFrame = false;
    int selectHandleIdx = -1;
    canvas::Vec2 selectDragOriginCanvas{0.0f, 0.0f};
    float selectOrigX = 0.0f, selectOrigY = 0.0f, selectOrigW = 0.0f, selectOrigH = 0.0f;
    bool savedImgVisBeforePreview = true;
    uint64_t pendingFrameTranslateId = 0;
    int32_t pendingFrameDx = 0;
    int32_t pendingFrameDy = 0;
    uint64_t xformImageLayerId = 0;
    float xformImgBeforeX = 0.0f, xformImgBeforeY = 0.0f;
    float xformImgBeforeW = 0.0f, xformImgBeforeH = 0.0f;
    uint64_t xformFrameId = 0;
    canvas::Artboard xformFrameBefore{};
    int32_t xformFrameDx = 0;
    int32_t xformFrameDy = 0;
    uint64_t lastAutosaveRevision = ~0ull;
    std::vector<SelectionSnapshot> selectionUndoSnapshots;
    std::vector<SelectionSnapshot> selectionRedoSnapshots;

    // Interactive Magic Fill (ColorDrop Tap & Tune + live preview)
    bool magicFillTuningActive = false;
    canvas::MagicFillMode magicFillEffectiveMode = canvas::MagicFillMode::Tap;
    float magicFillStartScreenX = 0.0f;
    float magicFillStartTol = 0.15f;
    float magicFillLastPreviewTol = -1.0f;
    canvas::SparseTileGrid magicFillPreviewGrid{4096};
    canvas::MagicFillCachePtr magicFillCache;
    canvas::MagicFillMask magicFillMask;
};

} // namespace canvas::app
