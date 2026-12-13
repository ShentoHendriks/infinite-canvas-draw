#include "app/canvas_app.hpp"
#include "core/tools_engine.hpp"
#include <algorithm>
#include <cmath>
#include <string>

namespace canvas::app {

namespace {

constexpr uint64_t kMagicFillPreviewLayerId = 0xFFFFFFFDULL;

canvas::MagicFillOptions buildMagicFillOptions(const canvas::StudioState& state,
                                               canvas::MagicFillMode mode,
                                               float tol)
{
    canvas::MagicFillOptions opts;
    opts.mode = mode;
    opts.referMode = state.magicFillReferMode;
    opts.tolerance = std::clamp(tol, 0.0f, 1.0f);
    opts.closeGapPx = state.magicFillCloseGap;
    opts.expandPx = state.magicFillExpand;
    opts.stopAtLineCenter = state.magicFillStopAtLineCenter;
    return opts;
}

} // namespace

void CanvasApp::beginMagicFill(const canvas::Vec2& cp, float sx, float /*sy*/)
{
    syncAllGpuStaleTiles();
    if (!doc.hasActiveLayer()) return;

    const bool shiftHeld = (SDL_GetModState() & SDL_KMOD_SHIFT) != 0;
    magicFillEffectiveMode = (state.magicFillMode == canvas::MagicFillMode::Tap && shiftHeld)
        ? canvas::MagicFillMode::Scribble
        : state.magicFillMode;

    if (magicFillEffectiveMode == canvas::MagicFillMode::Tap) {
        magicFillTuningActive = true;
        magicFillStartScreenX = sx;
        magicFillStartTol = state.magicFillTolerance;
        magicFillLastPreviewTol = -1.0f;
        if (!magicFillCache) {
            magicFillCache = canvas::createMagicFillCache();
        }
        state.magicFillTuning = true;
        state.magicFillScrubMoved = false;
        state.magicFillHitLimit = false;
        state.magicFillLiveTolerance = state.magicFillTolerance;
        state.magicFillAnchorCanvas = cp;
        state.magicFillPreviewPixels = 0;

        rebuildMagicFillPreview(state.magicFillTolerance);
    } else {
        // Scribble or Enclose polyline drag.
        beginShapeDrag(cp);
    }
}

void CanvasApp::rebuildMagicFillPreview(float tol)
{
    if (!magicFillTuningActive || !doc.hasActiveLayer()) return;
    const float clampedTol = std::clamp(tol, 0.0f, 1.0f);
    if (magicFillLastPreviewTol >= 0.0f && std::abs(clampedTol - magicFillLastPreviewTol) < 0.004f) {
        return;
    }
    magicFillLastPreviewTol = clampedTol;
    state.magicFillLiveTolerance = clampedTol;

    const std::vector<canvas::Vec2> pts{state.magicFillAnchorCanvas};
    const canvas::MagicFillOptions opts = buildMagicFillOptions(state, canvas::MagicFillMode::Tap, clampedTol);
    canvas::computeMagicFillMask(doc, pts, opts, magicFillMask, magicFillCache.get());
    state.magicFillHitLimit = magicFillMask.hitSearchLimit;
    state.magicFillPreviewPixels = magicFillMask.pixelCount;

    canvas::writeMagicFillPreview(magicFillMask, doc.activeLayer(),
                                  state.brush.colorR, state.brush.colorG, state.brush.colorB,
                                  state.brush.opacity, magicFillPreviewGrid);
}

void CanvasApp::updateMagicFillDrag(float sx, float /*sy*/)
{
    if (!magicFillTuningActive) return;
    const float dx = sx - magicFillStartScreenX;
    if (!state.magicFillScrubMoved && std::abs(dx) < 6.0f) return;

    state.magicFillScrubMoved = true;
    // Map horizontal drag smoothly: ~350 screen px spans 0..100% tolerance.
    const float signedDx = (dx > 0.0f) ? (dx - 6.0f) : (dx + 6.0f);
    const float newTol = std::clamp(magicFillStartTol + signedDx / 350.0f, 0.0f, 1.0f);
    state.magicFillLiveTolerance = newTol;
    rebuildMagicFillPreview(newTol);
}

void CanvasApp::commitMagicFill()
{
    if (magicFillTuningActive) {
        const size_t n = canvas::commitMagicFillMask(
            doc, magicFillMask,
            state.brush.colorR, state.brush.colorG, state.brush.colorB,
            state.brush.opacity);
        if (state.magicFillScrubMoved) {
            state.magicFillTolerance = state.magicFillLiveTolerance;
        }
        if (n > 0) {
            state.recordColorHistory(state.colorSRGB);
            state.showToast("Magic Filled " + std::to_string(n) + " px");
        } else {
            state.showToast("Magic Fill: no pixels filled");
        }
        cancelMagicFill();
        return;
    }

    // Scribble or Enclose mode commit.
    syncAllGpuStaleTiles();
    const canvas::MagicFillOptions opts =
        buildMagicFillOptions(state, magicFillEffectiveMode, state.magicFillTolerance);
    const size_t n = canvas::magicFill(
        doc, state.pendingLasso,
        state.brush.colorR, state.brush.colorG, state.brush.colorB,
        state.brush.opacity, opts);
    state.pendingLasso.clear();
    if (n > 0) {
        state.recordColorHistory(state.colorSRGB);
        state.showToast("Magic Filled " + std::to_string(n) + " px");
    } else {
        state.showToast("Magic Fill: no enclosed region found");
    }
}

void CanvasApp::cancelMagicFill()
{
    magicFillTuningActive = false;
    magicFillLastPreviewTol = -1.0f;
    magicFillMask = canvas::MagicFillMask{};
    magicFillPreviewGrid.clear();
    magicFillCache.reset();
    state.magicFillTuning = false;
    state.magicFillScrubMoved = false;
    state.magicFillHitLimit = false;
    state.magicFillPreviewPixels = 0;
}

uint64_t CanvasApp::magicFillPreviewLayerId() noexcept
{
    return kMagicFillPreviewLayerId;
}

} // namespace canvas::app
