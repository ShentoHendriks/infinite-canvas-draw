#pragma once
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace canvas {

// Drawing-focused frame sizes for the Frame tool picker: paper and photo
// print sizes (shown at a chosen DPI), common drawing canvas ratios, and
// the user's own saved custom sizes. No device/screen presets: frames in
// this app are pages and canvases to draw on, not app windows.

inline constexpr int kMinFrameSize = 32;
inline constexpr int kMaxFrameSize = 16384;

struct FrameSizePreset {
    std::string name;
    int width = 0;
    int height = 0;
};

inline FrameSizePreset sanitizeFrameSizePreset(FrameSizePreset p) {
    p.width = std::clamp(p.width, kMinFrameSize, kMaxFrameSize);
    p.height = std::clamp(p.height, kMinFrameSize, kMaxFrameSize);
    const size_t first = p.name.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        p.name = "Custom";
    } else {
        const size_t last = p.name.find_last_not_of(" \t\r\n");
        p.name = p.name.substr(first, last - first + 1);
    }
    return p;
}

inline FrameSizePreset makeCustomFrameSizePreset(std::string name, int width, int height) {
    FrameSizePreset p;
    p.name = std::move(name);
    p.width = width;
    p.height = height;
    p = sanitizeFrameSizePreset(std::move(p));
    if (p.name == "Custom") {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "Custom %d \xC3\x97 %d", p.width, p.height);
        p.name = buf;
    }
    return p;
}

// Save a custom size. Sizes are deduplicated by width x height (a saved
// size is a size, whatever it was called); returns false when the size is
// already saved.
inline bool addCustomFrameSize(std::vector<FrameSizePreset>& list, FrameSizePreset p) {
    p = sanitizeFrameSizePreset(std::move(p));
    for (const auto& e : list) {
        if (e.width == p.width && e.height == p.height) return false;
    }
    list.push_back(std::move(p));
    return true;
}

inline bool removeCustomFrameSize(std::vector<FrameSizePreset>& list, size_t idx) {
    if (idx >= list.size()) return false;
    list.erase(list.begin() + static_cast<std::ptrdiff_t>(idx));
    return true;
}

// Paper sizes in millimetres, portrait orientation (width < height).
struct PaperSpec {
    const char* name;
    float widthMM;
    float heightMM;
};

inline const PaperSpec* paperSpecs(int& count) noexcept {
    static constexpr PaperSpec kSpecs[] = {
        {"A4", 210.0f, 297.0f},     {"A5", 148.0f, 210.0f},     {"A6", 105.0f, 148.0f},
        {"A3", 297.0f, 420.0f},     {"A2", 420.0f, 594.0f},     {"Letter", 215.9f, 279.4f},
        {"Legal", 215.9f, 355.6f},  {"Tabloid", 279.4f, 431.8f},
    };
    count = static_cast<int>(sizeof(kSpecs) / sizeof(kSpecs[0]));
    return kSpecs;
}

// Photo print sizes in inches, portrait orientation (width < height).
struct PhotoSpec {
    const char* name;
    float widthIn;
    float heightIn;
};

inline const PhotoSpec* photoSpecs(int& count) noexcept {
    static constexpr PhotoSpec kSpecs[] = {
        {"Photo 4\xC3\x97" "6", 4.0f, 6.0f},
        {"Photo 5\xC3\x97" "7", 5.0f, 7.0f},
        {"Photo 8\xC3\x97" "10", 8.0f, 10.0f},
        {"Photo 8\xC3\x97" "12", 8.0f, 12.0f},
    };
    count = static_cast<int>(sizeof(kSpecs) / sizeof(kSpecs[0]));
    return kSpecs;
}

// Common drawing-canvas ratios. The longer side is 3000px; specs with
// ratioW > ratioH are landscape-native, the rest portrait-native.
struct CanvasRatioSpec {
    const char* name;
    int ratioW;
    int ratioH;
};

inline const CanvasRatioSpec* canvasRatioSpecs(int& count) noexcept {
    static constexpr CanvasRatioSpec kSpecs[] = {
        {"Square 1:1", 1, 1},
        {"Portrait 4:5", 4, 5},
        {"Portrait 3:4", 3, 4},
        {"Portrait 2:3", 2, 3},
        {"Landscape 3:2", 3, 2},
        {"Landscape 16:9", 16, 9},
    };
    count = static_cast<int>(sizeof(kSpecs) / sizeof(kSpecs[0]));
    return kSpecs;
}

inline constexpr int kCanvasLongEdge = 3000;

// The picker offers print sizes at 150 DPI (lighter canvases) or 300 DPI
// (full print resolution); anything else from an older file falls back to 300.
inline int sanitizeFramePaperDpi(int dpi) noexcept {
    return dpi == 150 ? 150 : 300;
}

// Pixel size of a paper spec at a DPI; landscape swaps width and height.
inline FrameSizePreset paperFramePreset(const PaperSpec& spec, int dpi, bool landscape) {
    const float scale = static_cast<float>(sanitizeFramePaperDpi(dpi)) / 25.4f;
    FrameSizePreset p;
    p.name = spec.name;
    p.width = static_cast<int>(std::lround(spec.widthMM * scale));
    p.height = static_cast<int>(std::lround(spec.heightMM * scale));
    if (landscape) std::swap(p.width, p.height);
    return sanitizeFrameSizePreset(std::move(p));
}

inline FrameSizePreset photoFramePreset(const PhotoSpec& spec, int dpi, bool landscape) {
    const float scale = static_cast<float>(sanitizeFramePaperDpi(dpi));
    FrameSizePreset p;
    p.name = spec.name;
    p.width = static_cast<int>(std::lround(spec.widthIn * scale));
    p.height = static_cast<int>(std::lround(spec.heightIn * scale));
    if (landscape) std::swap(p.width, p.height);
    return sanitizeFrameSizePreset(std::move(p));
}

inline FrameSizePreset canvasFramePreset(const CanvasRatioSpec& spec) {
    FrameSizePreset p;
    p.name = spec.name;
    if (spec.ratioW >= spec.ratioH) {
        p.width = kCanvasLongEdge;
        p.height = static_cast<int>(
            std::lround(static_cast<float>(kCanvasLongEdge) * spec.ratioH / spec.ratioW));
    } else {
        p.height = kCanvasLongEdge;
        p.width = static_cast<int>(
            std::lround(static_cast<float>(kCanvasLongEdge) * spec.ratioW / spec.ratioH));
    }
    return sanitizeFrameSizePreset(std::move(p));
}

} // namespace canvas
