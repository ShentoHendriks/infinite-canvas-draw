#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace canvas {

struct TextLayerData {
    bool isTextLayer = false;
    std::string text = "Studio Note";
    float x = 0.0f;
    float y = 0.0f;
    float fontSize = 48.0f;
    float colorSRGB[3] = {0.94f, 0.95f, 0.97f};
    std::string fontPath;
};

struct ImageLayerData {
    bool isImageLayer = false;
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    int32_t srcW = 0;
    int32_t srcH = 0;
    std::vector<uint8_t> srcRGBA;
};

// --- Layer Styles (the "fx" stack) ---
// Colors are stored sRGB 0..1 (like TextLayerData::colorSRGB) and converted to
// linear at composite time. Blurs/offsets are canvas pixels. The CPU
// compositor approximates Photoshop's Gaussian blurs with three box-blur
// passes and spread with an alpha remap; see maxReach() for how far a style
// can reach outside the layer's own tiles.

inline int blurSupportPx(float blur) noexcept {
    if (blur < 0.5f) return 0;
    const int rb = std::max(1, static_cast<int>(std::lround(blur * 0.5f)));
    return 3 * rb; // three box passes
}

struct DropShadowSettings {
    bool enabled = false;
    float opacity = 0.5f;
    float offsetX = 6.0f;
    float offsetY = 6.0f;
    float blur = 8.0f;
    float spread = 0.0f; // 0..1, grows the shadow core before the blur falloff
    float colorSRGB[3] = {0.0f, 0.0f, 0.0f};
};

struct InnerShadowSettings {
    bool enabled = false;
    float opacity = 0.5f;
    float offsetX = 0.0f;
    float offsetY = -6.0f;
    float blur = 8.0f;
    float colorSRGB[3] = {0.0f, 0.0f, 0.0f};
};

struct OuterGlowSettings {
    bool enabled = false;
    float opacity = 0.5f;
    float blur = 12.0f;
    float spread = 0.3f;
    float colorSRGB[3] = {1.0f, 1.0f, 1.0f};
};

struct InnerGlowSettings {
    bool enabled = false;
    float opacity = 0.5f;
    float blur = 12.0f;
    float spread = 0.3f;
    float colorSRGB[3] = {1.0f, 1.0f, 1.0f};
};

struct StrokeSettings {
    enum class Position : int { Outside = 0, Center = 1, Inside = 2 };
    bool enabled = false;
    Position position = Position::Outside;
    float width = 4.0f; // px
    float opacity = 1.0f;
    float colorSRGB[3] = {0.0f, 0.0f, 0.0f};
};

struct ColorOverlaySettings {
    bool enabled = false;
    float opacity = 1.0f;
    float colorSRGB[3] = {1.0f, 1.0f, 1.0f};
};

struct GradientOverlaySettings {
    bool enabled = false;
    float opacity = 1.0f;
    float angleDeg = 90.0f; // canvas angle: 0 = left-to-right, 90 = top-to-bottom
    float color1SRGB[3] = {0.0f, 0.0f, 0.0f};
    float color2SRGB[3] = {1.0f, 1.0f, 1.0f};
};

struct BevelEmbossSettings {
    bool enabled = false;
    float opacity = 1.0f;
    float size = 6.0f;     // blur radius over the alpha silhouette
    float strength = 1.0f; // 0..2
    float angleDeg = 135.0f; // light direction, canvas degrees (y down)
    float highlightSRGB[3] = {1.0f, 1.0f, 1.0f};
    float shadowSRGB[3] = {0.0f, 0.0f, 0.0f};
};

struct LayerEffects {
    DropShadowSettings dropShadow;
    InnerShadowSettings innerShadow;
    OuterGlowSettings outerGlow;
    InnerGlowSettings innerGlow;
    StrokeSettings stroke;
    ColorOverlaySettings colorOverlay;
    GradientOverlaySettings gradientOverlay;
    BevelEmbossSettings bevel;

    bool anyEnabled() const noexcept {
        return dropShadow.enabled || innerShadow.enabled || outerGlow.enabled ||
               innerGlow.enabled || stroke.enabled || colorOverlay.enabled ||
               gradientOverlay.enabled || bevel.enabled;
    }
    // How far (px) this style can affect pixels outside the layer content.
    // Also the source-neighbourhood radius the compositor must gather.
    int maxReach() const noexcept {
        int reach = 0;
        if (dropShadow.enabled) {
            const int off = static_cast<int>(std::max(std::abs(dropShadow.offsetX),
                                                      std::abs(dropShadow.offsetY)));
            reach = std::max(reach, off + blurSupportPx(dropShadow.blur));
        }
        if (innerShadow.enabled) reach = std::max(reach, blurSupportPx(innerShadow.blur));
        if (outerGlow.enabled) reach = std::max(reach, blurSupportPx(outerGlow.blur));
        if (innerGlow.enabled) reach = std::max(reach, blurSupportPx(innerGlow.blur));
        if (stroke.enabled) {
            const int w = static_cast<int>(std::ceil(stroke.width));
            reach = std::max(reach, stroke.position == StrokeSettings::Position::Center ? (w + 1) / 2 : w);
            if (stroke.position == StrokeSettings::Position::Inside) reach = std::max(reach, w);
        }
        if (bevel.enabled) {
            reach = std::max(reach, blurSupportPx(bevel.size) + static_cast<int>(std::ceil(bevel.size)) + 2);
        }
        return reach;
    }
};

} // namespace canvas
