#pragma once
#include <algorithm>
#include <cmath>

namespace canvas {

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;
};

struct Camera {
    static constexpr float kDefaultZoom = 0.35f; // CSP 300-DPI Fit-to-Screen supersampled default (1.0f = 1:1 physical pixels)
    static constexpr float kMinZoom = 0.02f;
    static constexpr float kMaxZoom = 64.0f;

    float x = 0.0f;                 // Canvas center X
    float y = 0.0f;                 // Canvas center Y
    float zoom = kDefaultZoom;      // Pixels per canvas unit
    float rotation = 0.0f;          // Radians
    bool flipX = false;
    bool flipY = false;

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

    void panByScreenDelta(Vec2 screenDelta) noexcept {
        float c = std::cos(-rotation);
        float s = std::sin(-rotation);
        float dx = screenDelta.x / zoom;
        float dy = screenDelta.y / zoom;
        float rx = dx * c - dy * s;
        float ry = dx * s + dy * c;
        if (flipX) rx = -rx;
        if (flipY) ry = -ry;
        x -= rx;
        y -= ry;
    }

    Vec2 screenToCanvas(Vec2 screenPt, Vec2 viewportSize) const noexcept {
        float dx = (screenPt.x - viewportSize.x * 0.5f) / zoom;
        float dy = (screenPt.y - viewportSize.y * 0.5f) / zoom;
        float c = std::cos(-rotation);
        float s = std::sin(-rotation);
        float rx = dx * c - dy * s;
        float ry = dx * s + dy * c;
        if (flipX) rx = -rx;
        if (flipY) ry = -ry;
        return {x + rx, y + ry};
    }

    Vec2 canvasToScreen(Vec2 canvasPt, Vec2 viewportSize) const noexcept {
        float rx = canvasPt.x - x;
        float ry = canvasPt.y - y;
        if (flipX) rx = -rx;
        if (flipY) ry = -ry;
        float c = std::cos(rotation);
        float s = std::sin(rotation);
        float dx = rx * c - ry * s;
        float dy = rx * s + ry * c;
        return {dx * zoom + viewportSize.x * 0.5f, dy * zoom + viewportSize.y * 0.5f};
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
