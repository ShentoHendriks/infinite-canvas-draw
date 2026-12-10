#pragma once
#include <algorithm>
#include <cmath>

namespace canvas {

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;
};

struct Camera {
    static constexpr float kBaseScale = 1.0f;  // 100% display zoom = 1 physical px per canvas unit (true 1:1)
    static constexpr float kDefaultZoom = 1.0f; // 100% default reference zoom
    static constexpr float kMinZoom = 0.04f;
    static constexpr float kMaxZoom = 100.0f;

    float x = 0.0f;                 // Canvas center X
    float y = 0.0f;                 // Canvas center Y
    float zoom = kDefaultZoom;      // Display zoom (1.0f = 100% = kBaseScale physical px/unit)
    float rotation = 0.0f;          // Radians
    bool flipX = false;
    bool flipY = false;

    float physicalScale() const noexcept {
        return zoom * kBaseScale;
    }

    void setZoom(float z) noexcept {
        zoom = std::clamp(z, kMinZoom, kMaxZoom);
    }

    void zoomAtScreenPoint(float factor, Vec2 screenPt, Vec2 viewportSize) noexcept {
        Vec2 before = screenToCanvas(screenPt, viewportSize);
        setZoom(zoom * factor);
        Vec2 after = screenToCanvas(screenPt, viewportSize);
        x += (before.x - after.x);
        y += (before.y - after.y);
    }

    // Jump to an absolute zoom level while keeping the canvas point under the viewport center
    // exactly where it is (rotation and flips are preserved).
    void setZoomAtViewportCenter(float targetZoom, Vec2 viewportSize) noexcept {
        const Vec2 center{viewportSize.x * 0.5f, viewportSize.y * 0.5f};
        const Vec2 before = screenToCanvas(center, viewportSize);
        setZoom(targetZoom);
        const Vec2 after = screenToCanvas(center, viewportSize);
        x += (before.x - after.x);
        y += (before.y - after.y);
    }

    void panByScreenDelta(Vec2 screenDelta) noexcept {
        float sc = physicalScale();
        float c = std::cos(-rotation);
        float s = std::sin(-rotation);
        float dx = screenDelta.x / sc;
        float dy = screenDelta.y / sc;
        float rx = dx * c - dy * s;
        float ry = dx * s + dy * c;
        if (flipX) rx = -rx;
        if (flipY) ry = -ry;
        x -= rx;
        y -= ry;
    }

    Vec2 screenToCanvas(Vec2 screenPt, Vec2 viewportSize) const noexcept {
        float sc = physicalScale();
        float dx = (screenPt.x - viewportSize.x * 0.5f) / sc;
        float dy = (screenPt.y - viewportSize.y * 0.5f) / sc;
        float c = std::cos(-rotation);
        float s = std::sin(-rotation);
        float rx = dx * c - dy * s;
        float ry = dx * s + dy * c;
        if (flipX) rx = -rx;
        if (flipY) ry = -ry;
        return {x + rx, y + ry};
    }

    // Linear part of canvasToScreen (flips, then rotation, no translation/scale):
    // maps a canvas-space direction/offset such as a brush dab outline to screen
    // axes so the outline rotates and mirrors with the view like the canvas does.
    Vec2 canvasVectorToScreen(Vec2 v) const noexcept {
        float rx = v.x;
        float ry = v.y;
        if (flipX) rx = -rx;
        if (flipY) ry = -ry;
        float c = std::cos(rotation);
        float s = std::sin(rotation);
        return {rx * c - ry * s, rx * s + ry * c};
    }

    Vec2 canvasToScreen(Vec2 canvasPt, Vec2 viewportSize) const noexcept {
        float sc = physicalScale();
        float rx = canvasPt.x - x;
        float ry = canvasPt.y - y;
        if (flipX) rx = -rx;
        if (flipY) ry = -ry;
        float c = std::cos(rotation);
        float s = std::sin(rotation);
        float dx = rx * c - ry * s;
        float dy = rx * s + ry * c;
        return {dx * sc + viewportSize.x * 0.5f, dy * sc + viewportSize.y * 0.5f};
    }

    void reset() noexcept {
        x = 0.0f;
        y = 0.0f;
        zoom = kDefaultZoom;
        rotation = 0.0f;
        flipX = false;
        flipY = false;
    }
};

} // namespace canvas
