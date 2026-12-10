#include "ui/studio_internal.hpp"
#include "imgui.h"
#include "ui/studio_icons.hpp"
#include "ui/studio_theme.hpp"
#include "features/brush_presets.hpp"
#include "ui/atelier_logo.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace canvas {

bool minimalFilledSlider(const char* label, float* val, float vMin, float vMax,
                         float width, const char* fmt, bool logScale) {
    ImGui::PushID(label);
    const float labelH = ImGui::GetTextLineHeight();
    const float trackH = 4.0f;
    const float totalH = labelH + 4.0f + trackH + 4.0f;
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    char valBuf[32];
    std::snprintf(valBuf, sizeof(valBuf), fmt, *val);
    ImVec2 valSz = ImGui::CalcTextSize(valBuf);

    dl->AddText(p0, IM_COL32(200, 200, 200, 255), label);
    dl->AddText(ImVec2(p0.x + width - valSz.x, p0.y), IM_COL32(236, 236, 236, 255), valBuf);

    ImVec2 tMin(p0.x, p0.y + labelH + 4.0f);
    ImVec2 tMax(p0.x + width, tMin.y + trackH);

    ImGui::SetCursorScreenPos(ImVec2(p0.x, tMin.y - 3.0f));
    ImGui::InvisibleButton("##mslider", ImVec2(width, trackH + 8.0f));

    bool changed = false;
    if (ImGui::IsItemActive()) {
        float mouseX = ImGui::GetIO().MousePos.x;
        float t = std::clamp((mouseX - tMin.x) / std::max(1.0f, width), 0.0f, 1.0f);
        float nextVal = logScale
            ? vMin * std::pow(vMax / std::max(0.1f, vMin), t)
            : (vMin + (vMax - vMin) * t);
        if (std::abs(nextVal - *val) > 0.0001f) {
            *val = nextVal;
            changed = true;
        }
    }

    float norm = logScale
        ? std::clamp(std::log(std::max(*val, vMin) / std::max(0.1f, vMin)) / std::log(vMax / std::max(0.1f, vMin)), 0.0f, 1.0f)
        : std::clamp((*val - vMin) / (vMax - vMin), 0.0f, 1.0f);

    // Photoshop inspector slider: thin dark track, Spectrum-blue fill,
    // always-visible light rectangular thumb with a dark outline.
    dl->AddRectFilled(tMin, tMax, IM_COL32(20, 20, 20, 255), 2.0f);
    float fillW = std::max(trackH, norm * width);
    if (norm > 0.001f) {
        dl->AddRectFilled(tMin, ImVec2(tMin.x + fillW, tMax.y), IM_COL32(55, 142, 240, 255), 2.0f);
    }
    {
        float thumbX = std::clamp(tMin.x + norm * width, tMin.x + 5.0f, tMax.x - 5.0f);
        const float thumbY0 = tMin.y - 4.0f, thumbY1 = tMax.y + 4.0f;
        dl->AddRectFilled(ImVec2(thumbX - 5.0f, thumbY0), ImVec2(thumbX + 5.0f, thumbY1),
                          IM_COL32(232, 232, 232, 255), 3.0f);
        dl->AddRect(ImVec2(thumbX - 5.0f, thumbY0), ImVec2(thumbX + 5.0f, thumbY1),
                    IM_COL32(12, 12, 12, 255), 3.0f, 0, 1.0f);
    }

    ImGui::SetCursorScreenPos(ImVec2(p0.x, p0.y + totalH));
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
    ImGui::PopID();
    return changed;
}

uint64_t hashBrushPreviewKey(const BrushSettings& b, int w, int h) noexcept {
    auto mix = [](uint64_t h0, uint32_t v) -> uint64_t {
        h0 ^= static_cast<uint64_t>(v) + 0x9e3779b97f4a7c15ULL + (h0 << 6) + (h0 >> 2);
        return h0;
    };
    uint64_t k = 14695981039346656037ULL;
    k = mix(k, static_cast<uint32_t>(b.tip));
    k = mix(k, static_cast<uint32_t>(std::round(b.size * 10.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.hardness * 100.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.opacity * 100.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.flow * 100.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.spacing * 100.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.scatter * 100.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.randomRotation * 1000.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.sizeJitter * 1000.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.pressureSizeMin * 1000.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.pressureSizeMax * 1000.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.pressureOpacityMin * 1000.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.pressureOpacityMax * 1000.0f)));
    k = mix(k, b.blendByDarken ? 1u : 0u);
    k = mix(k, static_cast<uint32_t>(std::round(b.pressureGamma * 1000.0f)));
    k = mix(k, b.pressureCurveActive ? 1u : 0u);
    for (const auto& pt : b.pressureCurve) {
        k = mix(k, static_cast<uint32_t>(std::round(pt[0] * 1000.0f)));
        k = mix(k, static_cast<uint32_t>(std::round(pt[1] * 1000.0f)));
    }
    k = mix(k, static_cast<uint32_t>(std::round(b.textureDepthPct * 10.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.angleDeg * 10.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.roundness * 1000.0f)));
    k = mix(k, b.tiltAngle ? 1u : 0u);
    k = mix(k, b.barrelAngle ? 1u : 0u);
    k = mix(k, b.initialDirection ? 1u : 0u);
    k = mix(k, static_cast<uint32_t>(std::round(b.directionRotation * 1000.0f)));
    k = mix(k, static_cast<uint32_t>(b.angleFadeSteps));
    k = mix(k, static_cast<uint32_t>(b.angleSweep));
    k = mix(k, static_cast<uint32_t>(std::round(b.angleSweepMin * 1000.0f)));
    k = mix(k, b.tiltSize ? 1u : 0u);
    k = mix(k, b.tiltRoundness ? 1u : 0u);
    k = mix(k, static_cast<uint32_t>(std::round(b.roundnessMin * 1000.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.taperInPx * 10.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.taperRatio * 1000.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.taperOutPx * 10.0f)));
    k = mix(k, static_cast<uint32_t>(std::round(b.taperOutRatio * 1000.0f)));
    k = mix(k, b.patternSequential ? 1u : 0u);
    k = mix(k, static_cast<uint32_t>(b.textureBlendMode));
    k = mix(k, b.textureEachTip ? 1u : 0u);
    k = mix(k, static_cast<uint32_t>(std::round(b.textureBrightness)));
    k = mix(k, static_cast<uint32_t>(std::round(b.textureContrast)));
    k = mix(k, static_cast<uint32_t>(reinterpret_cast<uintptr_t>(b.texture.get()) & 0xFFFFFFFFu));
    k = mix(k, static_cast<uint32_t>(reinterpret_cast<uintptr_t>(b.customTip.get()) & 0xFFFFFFFFu));
    k = mix(k, static_cast<uint32_t>(b.customTips.size()));
    for (const auto& t : b.customTips) {
        k = mix(k, static_cast<uint32_t>(reinterpret_cast<uintptr_t>(t.get()) & 0xFFFFFFFFu));
    }
    k = mix(k, static_cast<uint32_t>(w));
    k = mix(k, static_cast<uint32_t>(h));
    return k;
}

void drawTexturedSCurve(ImDrawList* dl, ImVec2 origin, int w, int h,
                        const BrushSettings& srcBrush, ImU32 tintCol,
                        StrokePreviewCache& cache) {
    const uint64_t k = hashBrushPreviewKey(srcBrush, w, h);
    if (cache.key != k || cache.width != w || cache.height != h) {
        cache.width = w;
        cache.height = h;
        cache.key = k;
        cache.alpha.assign(static_cast<size_t>(w) * h, 0);

        SparseTileGrid grid(16);
        BrushEngine engine;
        BrushSettings b = srcBrush;
        b.eraser = false;
        b.stabilizer = 0.0f;
        b.size = std::clamp(srcBrush.size * 0.42f, 2.2f, static_cast<float>(h) * 0.62f);
        b.colorR = 1.0f;
        b.colorG = 1.0f;
        b.colorB = 1.0f;

        const float x0 = 6.0f, y0 = static_cast<float>(h) * 0.78f;
        const float x1 = static_cast<float>(w) * 0.34f, y1 = -static_cast<float>(h) * 0.16f;
        const float x2 = static_cast<float>(w) * 0.66f, y2 = static_cast<float>(h) * 1.16f;
        const float x3 = static_cast<float>(w) - 6.0f, y3 = static_cast<float>(h) * 0.22f;
        const ClipRect clip{true, 0, 0, w, h};
        constexpr int kSteps = 32;
        for (int i = 0; i <= kSteps; ++i) {
            float t = static_cast<float>(i) / static_cast<float>(kSteps);
            float u = 1.0f - t;
            float sx = u*u*u*x0 + 3.0f*u*u*t*x1 + 3.0f*u*t*t*x2 + t*t*t*x3;
            float sy = u*u*u*y0 + 3.0f*u*u*t*y1 + 3.0f*u*t*t*y2 + t*t*t*y3;
            float p = 0.12f + 0.88f * std::sin(t * 3.14159265f);
            StrokeSample s{sx, sy, p, 0.0f, 0.0f};
            if (i == 0) {
                engine.beginStroke(s);
                engine.stampDab(grid, b, s.x, s.y, s.pressure, 0.0f, 0.0f, false, clip);
            } else {
                engine.strokeTo(grid, b, s, false, clip);
            }
        }
        engine.endStroke();

        for (int py = 0; py < h; ++py) {
            for (int px = 0; px < w; ++px) {
                RGBA16F cell = grid.getPixel(px, py);
                if (cell.a == 0) continue;
                float a = std::clamp(halfToFloat(cell.a), 0.0f, 1.0f);
                cache.alpha[static_cast<size_t>(py) * w + px] = static_cast<uint8_t>(std::round(a * 255.0f));
            }
        }
    }

    const uint32_t baseRGB = tintCol & 0x00FFFFFFu;
    const uint32_t baseA = (tintCol >> 24) & 0xFFu;
    for (int py = 0; py < h; ++py) {
        const uint8_t* row = &cache.alpha[static_cast<size_t>(py) * w];
        int px = 0;
        while (px < w) {
            uint8_t a = row[px];
            if (a < 8) { ++px; continue; }
            int runEnd = px + 1;
            while (runEnd < w && std::abs(static_cast<int>(row[runEnd]) - static_cast<int>(a)) <= 12) {
                ++runEnd;
            }
            uint32_t effA = (static_cast<uint32_t>(a) * baseA) / 255u;
            dl->AddRectFilled(ImVec2(origin.x + px, origin.y + py),
                              ImVec2(origin.x + runEnd, origin.y + py + 1),
                              baseRGB | (effA << 24));
            px = runEnd;
        }
    }
}

} // namespace canvas
