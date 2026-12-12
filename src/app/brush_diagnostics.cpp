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
#include <chrono>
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

int runGpuDabBench(canvas::GPURenderer& renderer) {
    using namespace canvas;
    if (!renderer.computeStampSupported()) {
        std::printf("gpu-dab-bench: compute stamping unsupported on this backend/driver\n");
        return 2;
    }
    constexpr uint64_t kBenchLayerId = 987654ULL;

    auto makeCustomTip = [] {
        auto tip = std::make_shared<BrushTipBitmap>();
        tip->width = 512;
        tip->height = 512;
        tip->alpha.resize(512u * 512u);
        for (int32_t y = 0; y < 512; ++y) {
            for (int32_t x = 0; x < 512; ++x) {
                const float dx = (x - 256.0f) / 256.0f;
                const float dy = (y - 256.0f) / 256.0f;
                const float d = std::sqrt(dx * dx + dy * dy);
                const float fall = std::clamp(1.15f - d, 0.0f, 1.0f);
                const uint32_t grain = (static_cast<uint32_t>(x * 31 + y * 17) % 61u);
                tip->alpha[static_cast<size_t>(y * 512 + x)] =
                    static_cast<uint8_t>(255.0f * fall * (0.75f + grain / 244.0f));
            }
        }
        return tip;
    };

    auto maxPixelDiff = [](const SparseTileGrid& a, const SparseTileGrid& b, const char* label) {
        float worst = 0.0f;
        int32_t wx = 0, wy = 0;
        float w1[4] = {0, 0, 0, 0}, w2[4] = {0, 0, 0, 0};
        for (const auto& [tk, tile] : a.tiles()) {
            const Tile* other = b.getTile(tk);
            if (!other) {
                // Missing tile counts as empty: only a diff if this side painted.
                for (size_t i = 0; i < tile->pixels.size(); ++i) {
                    if (tile->pixels[i].a != 0) {
                        float r1, g1, b1, a1;
                        tile->pixels[i].toLinear(r1, g1, b1, a1);
                        if (a1 > worst) {
                            worst = a1;
                            wx = tk.tx * kTileSize + static_cast<int32_t>(i % kTileSize);
                            wy = tk.ty * kTileSize + static_cast<int32_t>(i / kTileSize);
                            w1[0] = r1; w1[1] = g1; w1[2] = b1; w1[3] = a1;
                            w2[0] = w2[1] = w2[2] = w2[3] = 0.0f;
                        }
                        break;
                    }
                }
                continue;
            }
            for (size_t i = 0; i < tile->pixels.size(); ++i) {
                float r1, g1, b1, a1, r2, g2, b2, a2;
                tile->pixels[i].toLinear(r1, g1, b1, a1);
                other->pixels[i].toLinear(r2, g2, b2, a2);
                const float d = std::max({std::fabs(r1 - r2), std::fabs(g1 - g2),
                                          std::fabs(b1 - b2), std::fabs(a1 - a2)});
                if (d > worst) {
                    worst = d;
                    wx = tk.tx * kTileSize + static_cast<int32_t>(i % kTileSize);
                    wy = tk.ty * kTileSize + static_cast<int32_t>(i / kTileSize);
                    w1[0] = r1; w1[1] = g1; w1[2] = b1; w1[3] = a1;
                    w2[0] = r2; w2[1] = g2; w2[2] = b2; w2[3] = a2;
                }
            }
        }
        std::fprintf(stderr, "[bench] %s worst diff %.4f at (%d,%d) cpu=(%.3f,%.3f,%.3f,%.3f) gpu=(%.3f,%.3f,%.3f,%.3f)\n",
                     label, worst, wx, wy, w1[0], w1[1], w1[2], w1[3], w2[0], w2[1], w2[2], w2[3]);
        std::fflush(stderr);
        return worst;
    };

    int failures = 0;
    auto runOne = [&](const BrushSettings& bs, const char* label) {
        BrushEngine resolver;
        std::vector<BrushEngine::ResolvedDab> dabs;
        Document scratch;
        resolver.setDabSink([&](const BrushEngine::ResolvedDab& rd) { dabs.push_back(rd); });
        resolver.beginStroke({0.0f, 0.0f, 1.0f, 0.0f, 0.0f});
        resolver.stampDab(scratch.activeLayer().grid, bs, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, false, ClipRect{});
        resolver.setDabSink(nullptr);
        resolver.endStroke();
        if (dabs.empty()) {
            std::printf("gpu-dab-bench %-18s FAIL (no dabs resolved)\n", label);
            ++failures;
            return;
        }

        std::fprintf(stderr, "[bench] %s resolved %zu dabs\n", label, dabs.size());
        std::fflush(stderr);
        Document cpuDoc;
        BrushEngine cpuEngine;
        const auto c0 = std::chrono::steady_clock::now();
        for (const auto& rd : dabs) cpuEngine.stampResolvedDab(cpuDoc.activeLayer().grid, rd);
        {
            Document directDoc;
            BrushEngine directEngine;
            directEngine.beginStroke({0.0f, 0.0f, 1.0f, 0.0f, 0.0f});
            directEngine.stampDab(directDoc.activeLayer().grid, bs, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, false, ClipRect{});
            float dr, dg, db, da;
            directDoc.activeLayer().grid.getPixel(-514, -580).toLinear(dr, dg, db, da);
            std::fprintf(stderr, "[bench] %s direct stampDab alpha at (-514,-580) = %.4f\n", label, da);
            std::fflush(stderr);
        }
        const auto c1 = std::chrono::steady_clock::now();
        std::fprintf(stderr, "[bench] %s cpu stamp done\n", label);
        std::fflush(stderr);

        Document gpuDoc;
        const auto g0 = std::chrono::steady_clock::now();
        const bool ok = renderer.stampDabsGPU(kBenchLayerId, gpuDoc.activeLayer().grid, dabs, nullptr);
        const auto g1 = std::chrono::steady_clock::now();
        renderer.syncLayerTiles(kBenchLayerId, gpuDoc.activeLayer().grid);
        const auto g2 = std::chrono::steady_clock::now();
        if (!ok) {
            std::printf("gpu-dab-bench %-18s FAIL (dispatch rejected)\n", label);
            ++failures;
            return;
        }
        std::fprintf(stderr, "[bench] %s dispatched+synced\n", label);
        std::fflush(stderr);
        const double cpuMs = std::chrono::duration<double, std::milli>(c1 - c0).count();
        const double gpuMs = std::chrono::duration<double, std::milli>(g1 - g0).count();
        const double syncMs = std::chrono::duration<double, std::milli>(g2 - g1).count();
        const float diff = maxPixelDiff(cpuDoc.activeLayer().grid, gpuDoc.activeLayer().grid, label);
        {
            float pr, pg, pb, pa, qr, qg, qb, qa;
            cpuDoc.activeLayer().grid.getPixel(0, 0).toLinear(pr, pg, pb, pa);
            gpuDoc.activeLayer().grid.getPixel(0, 0).toLinear(qr, qg, qb, qa);
            std::fprintf(stderr, "[bench] %s center cpu=(%.3f,%.3f,%.3f,%.3f) gpu=(%.3f,%.3f,%.3f,%.3f) cpuTiles=%zu gpuTiles=%zu\n",
                         label, pr, pg, pb, pa, qr, qg, qb, qa,
                         cpuDoc.activeLayer().grid.tileCount(), gpuDoc.activeLayer().grid.tileCount());
            for (int32_t px : {500, 700, 775, 850, 925, 975, 995}) {
                float ca, ga;
                cpuDoc.activeLayer().grid.getPixel(px, 0).toLinear(pr, pg, pb, ca);
                gpuDoc.activeLayer().grid.getPixel(px, 0).toLinear(qr, qg, qb, ga);
                std::fprintf(stderr, "[bench] %s x=%d cpuA=%.4f gpuA=%.4f\n", label, px, ca, ga);
            }
            {
                const BrushEngine::ResolvedDab& rd0 = dabs[0];
                std::fprintf(stderr, "[bench] %s rd effSize=%.1f radius=%.1f hardness=%.3f effAlpha=%.4f min=(%d,%d) max=(%d,%d) tiles=(%d..%d,%d..%d)\n",
                             label, rd0.effSize, rd0.radius, rd0.hardness, rd0.effAlpha,
                             rd0.minX, rd0.minY, rd0.maxX, rd0.maxY, rd0.minTx, rd0.maxTx, rd0.minTy, rd0.maxTy);
                int divergent = 0;
                for (const auto& [tk, tile] : cpuDoc.activeLayer().grid.tiles()) {
                    const Tile* other = gpuDoc.activeLayer().grid.getTile(tk);
                    for (size_t i = 0; i < tile->pixels.size(); ++i) {
                        float ca, ga;
                        tile->pixels[i].toLinear(pr, pg, pb, ca);
                        if (other) {
                            other->pixels[i].toLinear(qr, qg, qb, ga);
                        } else {
                            ga = 0.0f;
                        }
                        if (std::fabs(ca - ga) > 0.01f) {
                            if (divergent < 6) {
                                std::fprintf(stderr, "[bench] %s divergent at (%d,%d) cpuA=%.4f gpuA=%.4f\n",
                                             label, tk.tx * kTileSize + static_cast<int32_t>(i % kTileSize),
                                             tk.ty * kTileSize + static_cast<int32_t>(i / kTileSize), ca, ga);
                            }
                            ++divergent;
                        }
                    }
                }
                std::fprintf(stderr, "[bench] %s divergent pixels (>0.01): %d\n", label, divergent);
                if (std::string(label) == "softround-2000") {
                    for (int32_t ny = -582; ny <= -578; ++ny) {
                        for (int32_t nx = -516; nx <= -512; ++nx) {
                            float ca, ga;
                            cpuDoc.activeLayer().grid.getPixel(nx, ny).toLinear(pr, pg, pb, ca);
                            gpuDoc.activeLayer().grid.getPixel(nx, ny).toLinear(qr, qg, qb, ga);
                            std::fprintf(stderr, "[bench] (%d,%d) cpuA=%.4f gpuA=%.4f\n", nx, ny, ca, ga);
                        }
                    }
                    std::fflush(stderr);
                }
            }
            std::fflush(stderr);
        }
        std::printf("gpu-dab-bench %-18s cpu %.2fms | gpu dispatch %.2fms + sync %.2fms | tiles %zu | maxDiff %.4f\n",
                    label, cpuMs, gpuMs, syncMs, gpuDoc.activeLayer().grid.tileCount(), diff);
        std::fflush(stdout);
        if (diff > 0.05f) ++failures;
    };

    {
        BrushSettings bs;
        bs.tip = BrushTipKind::SoftRound;
        bs.size = 2000.0f;
        bs.spacing = 0.25f;
        bs.opacity = 1.0f;
        bs.flow = 1.0f;
        runOne(bs, "softround-2000");
    }
    {
        BrushSettings bs;
        bs.tip = BrushTipKind::SoftRound;
        bs.customTip = makeCustomTip();
        bs.size = 2000.0f;
        bs.spacing = 0.25f;
        bs.opacity = 1.0f;
        bs.flow = 1.0f;
        runOne(bs, "customtip-2000");
    }
    {
        BrushSettings bs;
        bs.tip = BrushTipKind::GraphitePencil;
        bs.size = 2000.0f;
        bs.spacing = 0.25f;
        bs.opacity = 0.97f;
        bs.flow = 0.9f;
        runOne(bs, "graphite-2000");
    }
    std::printf("gpu-dab-bench: %s\n", failures == 0 ? "ok" : "FAILURES present");
    return failures == 0 ? 0 : 1;
}

int runGpuStrokeSmoke(canvas::GPURenderer& renderer, SDL_Window* window, const std::string& outBmp) {
    using namespace canvas;
    Document doc;
    BrushEngine engine;
    BrushSettings bs;
    bs.tip = BrushTipKind::SoftRound;
    bs.size = 400.0f;
    bs.spacing = 0.15f;
    bs.opacity = 0.85f;
    bs.flow = 0.9f;
    Camera cam;
    cam.x = 0.0f;
    cam.y = 0.0f;
    cam.zoom = 0.5f;
    const float bg[4] = {0.95f, 0.95f, 0.95f, 1.0f};
    Layer& layer = doc.activeLayer();

    for (int f = 0; f < 8; ++f) {
        std::vector<BrushEngine::ResolvedDab> dabs;
        engine.setDabSink([&](const BrushEngine::ResolvedDab& rd) { dabs.push_back(rd); });
        const float x = -400.0f + static_cast<float>(f) * 110.0f;
        const float y = std::sin(static_cast<float>(f) * 0.6f) * 120.0f;
        StrokeSample s{x, y, 0.8f, 0.0f, 0.0f};
        if (f == 0) {
            engine.beginStroke(s);
            engine.stampDab(layer.grid, bs, x, y, 0.8f, 0.0f, 0.0f, false, ClipRect{});
        } else {
            engine.strokeTo(layer.grid, bs, s, false, ClipRect{});
        }
        engine.setDabSink(nullptr);
        if (!dabs.empty()) renderer.stampDabsGPU(layer.id, layer.grid, dabs, nullptr);
        std::vector<GPULayerView> views = {{layer.id, &layer.grid, 1.0f, true}};
        renderer.renderFrame(window, cam, views, bg, (f == 7) ? outBmp : "");
    }
    return 0;
}

int runProjectBench(canvas::GPURenderer& renderer, SDL_Window* window,
                    const std::string& projectPath, const std::string& outDir) {
    using namespace canvas;
    fs::create_directories(outDir);
    const std::string logPath = (fs::path(outDir) / "bench.txt").string();
    FILE* log = std::fopen(logPath.c_str(), "w");
    auto logf = [&](const char* msg) {
        if (log) { std::fputs(msg, log); std::fflush(log); }
        std::fputs(msg, stderr);
    };
    char buf[512];

    Document doc;
    Camera cam;
    ProjectToolState ts;
    const auto t0 = std::chrono::steady_clock::now();
    const bool loadOk = loadProjectICDraw(doc, cam, projectPath, &ts);
    const auto t1 = std::chrono::steady_clock::now();
    const double loadMs = std::chrono::duration<double, std::milli>(t1 - t0).count();

    size_t residentTiles = 0, coldTiles = 0;
    for (const auto& l : doc.layers()) {
        if (!l) continue;
        residentTiles += l->grid.residentCount();
        coldTiles += l->grid.coldCount();
    }
    std::snprintf(buf, sizeof(buf), "loadOk=%d loadMs=%.1f layers=%zu residentTiles=%zu coldTiles=%zu\n",
                  loadOk ? 1 : 0, loadMs, doc.layers().size(), residentTiles, coldTiles);
    logf(buf);
    if (!loadOk) {
        if (log) std::fclose(log);
        return 1;
    }

    const float bg[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    std::vector<GPULayerView> views;
    for (const auto& l : doc.layers()) {
        if (l && l->visible && l->grid.tileCount() > 0) {
            views.push_back({l->id, &l->grid, l->opacity, true, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                             static_cast<int>(l->blendMode)});
        }
    }

    const std::string shot1 = (fs::path(outDir) / "render_open.bmp").string();
    const auto r0 = std::chrono::steady_clock::now();
    renderer.renderFrame(window, cam, views, bg, shot1);
    const auto r1 = std::chrono::steady_clock::now();
    const double firstRenderMs = std::chrono::duration<double, std::milli>(r1 - r0).count();
    std::snprintf(buf, sizeof(buf), "firstRenderMs=%.1f uploadedTiles=%zu\n",
                  firstRenderMs, renderer.uploadedTileCount());
    logf(buf);

    const std::string shot1b = (fs::path(outDir) / "render_open2.bmp").string();
    const auto r2 = std::chrono::steady_clock::now();
    renderer.renderFrame(window, cam, views, bg, shot1b);
    const auto r3 = std::chrono::steady_clock::now();
    std::snprintf(buf, sizeof(buf), "secondRenderMs=%.1f\n",
                  std::chrono::duration<double, std::milli>(r3 - r2).count());
    logf(buf);

    // Paint a big stroke across the top-left to test GPU stamping on a >2048-tile layer.
    if (!doc.layers().empty()) {
        Layer& layer = *doc.layers()[0];
        BrushEngine eng;
        BrushSettings bs;
        bs.tip = BrushTipKind::SoftRound;
        bs.size = 400.0f;
        bs.spacing = 0.2f;
        bs.opacity = 0.9f;
        bs.flow = 1.0f;
        bs.colorR = 0.05f; bs.colorG = 0.05f; bs.colorB = 0.05f;
        std::vector<BrushEngine::ResolvedDab> dabs;
        eng.setDabSink([&](const BrushEngine::ResolvedDab& rd) { dabs.push_back(rd); });
        eng.beginStroke({-4500.0f, -6500.0f, 1.0f, 0.0f, 0.0f});
        for (int s = 0; s <= 25; ++s) {
            const float x = -4500.0f + static_cast<float>(s) * 200.0f;
            const float y = -6500.0f + static_cast<float>(s % 2) * 300.0f;
            StrokeSample smp{x, y, 1.0f, 0.0f, 0.0f};
            if (s == 0) eng.stampDab(layer.grid, bs, x, y, 1.0f, 0.0f, 0.0f, false, ClipRect{});
            else eng.strokeTo(layer.grid, bs, smp, false, ClipRect{});
        }
        eng.endStroke();
        eng.setDabSink(nullptr);
        const auto d0 = std::chrono::steady_clock::now();
        renderer.stampDabsGPU(layer.id, layer.grid, dabs, nullptr);
        renderer.syncLayerTiles(layer.id, layer.grid);
        const auto d1 = std::chrono::steady_clock::now();
        const std::string shot2 = (fs::path(outDir) / "render_after_stroke.bmp").string();
        renderer.renderFrame(window, cam, views, bg, shot2);
        std::snprintf(buf, sizeof(buf), "strokeDabs=%zu strokeMs=%.1f residentAfter=%zu coldAfter=%zu\n",
                      dabs.size(), std::chrono::duration<double, std::milli>(d1 - d0).count(),
                      layer.grid.residentCount(), layer.grid.coldCount());
        logf(buf);
    }

    const std::string savePath = (fs::path(outDir) / "resaved.icdraw").string();
    const auto s0 = std::chrono::steady_clock::now();
    const bool saveOk = saveProjectICDraw(doc, cam, savePath, &ts);
    const auto s1 = std::chrono::steady_clock::now();
    const double saveMs = std::chrono::duration<double, std::milli>(s1 - s0).count();
    const uintmax_t savedBytes = saveOk && fs::exists(savePath) ? fs::file_size(savePath) : 0;
    std::snprintf(buf, sizeof(buf), "saveOk=%d saveMs=%.1f savedBytes=%llu\n",
                  saveOk ? 1 : 0, saveMs, static_cast<unsigned long long>(savedBytes));
    logf(buf);

    // Reload the newly saved file to measure round-trip open speed
    Document doc2;
    Camera cam2;
    ProjectToolState ts2;
    const auto l0 = std::chrono::steady_clock::now();
    const bool reloadOk = saveOk && loadProjectICDraw(doc2, cam2, savePath, &ts2);
    const auto l1 = std::chrono::steady_clock::now();
    std::snprintf(buf, sizeof(buf), "reloadOk=%d reloadMs=%.1f\n",
                  reloadOk ? 1 : 0, std::chrono::duration<double, std::milli>(l1 - l0).count());
    logf(buf);

    if (log) std::fclose(log);
    return (loadOk && saveOk && reloadOk) ? 0 : 1;
}

} // namespace canvas::app
