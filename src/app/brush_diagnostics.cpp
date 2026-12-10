#include "app/brush_diagnostics.hpp"
#include "core/brush_engine.hpp"
#include "core/brush_library.hpp"
#include "features/brush_import.hpp"
#include "features/brush_presets.hpp"
#include "core/camera.hpp"
#include "core/color_space.hpp"
#include "core/document.hpp"
#include "core/half_float.hpp"
#include "core/text_renderer.hpp"
#include "core/tools_engine.hpp"
#include "gpu/gpu_renderer.hpp"
#include "io/project_io.hpp"
#include "ui/atelier_logo.hpp"
#include "ui/studio_theme.hpp"
#include "ui/studio_ui.hpp"
#include <SDL3/SDL.h>
#include "imgui.h"
#include "imgui_freetype.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlgpu3.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#endif
namespace fs = std::filesystem;

namespace canvas::app {

int runBrushDiagnostics(int argc, char** argv) {
    auto dumpOne = [](const canvas::BrushSettings& s, const std::string& name) {
        std::printf("[%s]\n", name.c_str());
        std::printf(" size=%.2f hardness=%.2f opacity=%.3f flow=%.3f spacing=%.3f scatter=%.3f angleDeg=%.1f roundness=%.3f stabilizer=%.2f\n",
                    s.size, s.hardness, s.opacity, s.flow, s.spacing, s.scatter, s.angleDeg, s.roundness, s.stabilizer);
        std::printf(" gamma=%.3f curveActive=%d sizeOn=%d opOn=%d tiltAngle=%d barrel=%d initDir=%d dirFollow=%.2f fadeSteps=%d\n",
                    s.pressureGamma, (int)s.pressureCurveActive, (int)s.pressureSize, (int)s.pressureOpacity,
                    (int)s.tiltAngle, (int)s.barrelAngle, (int)s.initialDirection, s.directionRotation, s.angleFadeSteps);
        if (s.pressureCurveActive) {
            std::printf(" curve:");
            for (const auto& pt : s.pressureCurve) std::printf(" (%.2f,%.2f)", pt[0], pt[1]);
            std::printf("\n");
        }
        std::printf(" sizeRange=[%.3f..%.3f] opacityRange=[%.3f..%.3f] tiltSize=%d tiltRound=%d roundMin=%.2f\n",
                    s.pressureSizeMin, s.pressureSizeMax, s.pressureOpacityMin, s.pressureOpacityMax,
                    (int)s.tiltSize, (int)s.tiltRoundness, s.roundnessMin);
        std::printf(" randomRot=%.3f sizeJitter=%.3f taperIn=%.1fpx ratio=%.2f taperOut=%.1fpx ratio=%.2f sequential=%d blendDarken=%d tipKind=%d\n",
                    s.randomRotation, s.sizeJitter, s.taperInPx, s.taperRatio, s.taperOutPx, s.taperOutRatio,
                    (int)s.patternSequential, (int)s.blendByDarken, (int)s.tip);
        std::printf(" angleSweep=%d min=%.2f\n", s.angleSweep, s.angleSweepMin);
        if (s.dualTip && s.dualTip->valid())
            std::printf(" dualTip=%dx%d dualSize=%.1f dualAngle=%.1f dualRound=%.2f dualBlend=%d\n",
                        s.dualTip->width, s.dualTip->height, s.dualSize, s.dualAngleDeg, s.dualRoundness, s.dualBlendMode);
        const float ps[5] = {0.0f, 0.15f, 0.3f, 0.55f, 1.0f};
        std::printf(" effSize:");
        for (float p : ps) std::printf(" p=%.2f->%.1f", p, canvas::BrushEngine::effectiveBrushSize(s, p));
        std::printf("\n");
        if (s.customTip && s.customTip->valid())
            std::printf(" tip=%dx%d\n", s.customTip->width, s.customTip->height);
        if (!s.customTips.empty()) {
            std::printf(" tips[%zu]:", s.customTips.size());
            for (const auto& t : s.customTips) if (t && t->valid()) std::printf(" %dx%d", t->width, t->height);
            std::printf("\n");
        }
        if (s.texture && s.texture->valid())
            std::printf(" texture=%dx%d tile=%.0fx%.0f depth=%.0f minDepth=%.0f blend=%d eachTip=%d invert=%d bright=%.0f contrast=%.0f\n",
                        s.texture->width, s.texture->height, s.texture->tileW, s.texture->tileH,
                        s.textureDepthPct, s.textureMinDepthPct, s.textureBlendMode, (int)s.textureEachTip,
                        (int)s.textureInvert, s.textureBrightness, s.textureContrast);
    };
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--brush-dump" && i + 1 < argc) {
            const std::string path = argv[++i];
            auto brushes = canvas::features::importBrushFile(path);
            std::printf("%s: %zu brush(es)\n", path.c_str(), brushes.size());
            for (const auto& b : brushes) dumpOne(b.settings, b.name);
            return brushes.empty() ? 2 : 0;
        }
        if (std::string(argv[i]) == "--brush-sheet" && i + 2 < argc) {
            const std::string path = argv[++i];
            const std::string outPng = argv[++i];
            int brushIdx = 0;
            if (i + 1 < argc && argv[i + 1][0] >= '0' && argv[i + 1][0] <= '9') brushIdx = std::atoi(argv[++i]);
            auto brushes = canvas::features::importBrushFile(path);
            if (brushes.empty() || brushIdx < 0 || brushIdx >= static_cast<int>(brushes.size())) {
                std::fprintf(stderr, "brush-sheet: no brush %d in %s\n", brushIdx, path.c_str());
                return 2;
            }
            canvas::BrushSettings bs = brushes[static_cast<size_t>(brushIdx)].settings;
            bs.stabilizer = 0.0f; // geometry sheet: no lazy-mouse lag
            canvas::Document doc;
            canvas::BrushEngine engine;
            canvas::ClipRect noClip{};
            auto& grid = doc.activeLayer().grid;
            auto stroke = [&](float x0, float y0, float x1, float y1, float p, float tx, float ty) {
                const float len = std::hypot(x1 - x0, y1 - y0);
                const int n = std::max(2, static_cast<int>(len / 8.0f));
                for (int k = 0; k <= n; ++k) {
                    const float t = static_cast<float>(k) / static_cast<float>(n);
                    canvas::StrokeSample s{x0 + (x1 - x0) * t, y0 + (y1 - y0) * t, p, tx, ty};
                    if (k == 0) engine.beginStroke(s);
                    engine.strokeTo(grid, bs, s, false, noClip);
                }
                engine.endStroke();
            };
            const float ramp[5] = {0.1f, 0.3f, 0.55f, 0.8f, 1.0f};
            for (int r = 0; r < 5; ++r) stroke(40.0f + r * 320.0f, 120.0f, 300.0f + r * 320.0f, 120.0f, ramp[r], 0.0f, 0.0f);
            stroke(60, 300, 340, 300, 0.9f, 0.0f, 0.0f);    // right
            stroke(500, 300, 500, 580, 0.9f, 0.0f, 0.0f);   // down
            stroke(940, 300, 660, 300, 0.9f, 0.0f, 0.0f);   // left
            stroke(1180, 580, 1180, 300, 0.9f, 0.0f, 0.0f); // up
            stroke(60, 700, 340, 980, 0.9f, 0.0f, 0.0f);    // diagonal
            stroke(500, 700, 500, 980, 0.9f, 0.7f, 0.0f);   // tilt +x
            stroke(700, 700, 980, 700, 0.9f, 0.0f, 0.7f);   // tilt +y
            stroke(1180, 700, 1180, 980, 0.9f, -0.7f, 0.0f); // tilt -x
            for (int gy = 0; gy < 2; ++gy) {
                for (int gx = 0; gx < 4; ++gx) {
                    engine.beginStroke({1400.0f + gx * 200.0f, 300.0f + gy * 300.0f, 1.0f, 0.0f, 0.0f});
                    engine.stampDab(grid, bs, 1400.0f + gx * 200.0f, 300.0f + gy * 300.0f, 1.0f, 0.0f, 0.0f, false, noClip);
                    engine.endStroke();
                }
            }
            doc.markAllCompositeDirty();
            const float white[3] = {1.0f, 1.0f, 1.0f};
            const bool ok = canvas::exportFullCanvasImage(doc, outPng, canvas::ExportImageFormat::PNG8, 92, white);
            std::printf("brush-sheet %s -> %s (%s)\n", path.c_str(), outPng.c_str(), ok ? "ok" : "FAIL");
            return ok ? 0 : 1;
        }
    }
    return -1;
}

} // namespace canvas::app
