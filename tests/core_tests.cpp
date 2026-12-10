#include "core/brush_engine.hpp"
#include "core/brush_library.hpp"
#include "core/camera.hpp"
#include "core/color_space.hpp"
#include "core/document.hpp"
#include "core/frame_presets.hpp"
#include "core/half_float.hpp"
#include "core/pen_calibration.hpp"
#include "core/sparse_tile_grid.hpp"
#include "core/text_renderer.hpp"
#include "core/tools_engine.hpp"
#include "features/brush_import.hpp"
#include "io/project_io.hpp"
#include <zstd.h>
#include <zlib.h>
#include <stb_image_write.h>
#include <stb_image.h>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static int gFailures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::fprintf(stderr, "FAIL: %s\n", msg); gFailures++; } } while (0)

static void be16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v >> 8));
    out.push_back(static_cast<uint8_t>(v));
}
static void be32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v >> 24));
    out.push_back(static_cast<uint8_t>(v >> 16));
    out.push_back(static_cast<uint8_t>(v >> 8));
    out.push_back(static_cast<uint8_t>(v));
}
static std::vector<uint8_t> readAllBytes(const std::string& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return {};
    const auto n = f.tellg();
    std::vector<uint8_t> data(static_cast<size_t>(n));
    f.seekg(0);
    f.read(reinterpret_cast<char*>(data.data()), n);
    return data;
}

int main() {
    using namespace canvas;

    // 1. Half-float round-trip precision
    float testVals[] = {0.0f, 0.25f, 0.5f, 1.0f, 2.5f, -0.75f};
    for (float v : testVals) {
        float rt = halfToFloat(floatToHalf(v));
        CHECK(std::abs(rt - v) < 0.002f, "half-float round-trip accuracy");
    }

    // 2. Negative & positive infinite tile coordinate bijection
    int32_t coords[] = {-1025, -257, -256, -255, -1, 0, 1, 255, 256, 257, 1024};
    for (int32_t x : coords) {
        for (int32_t y : coords) {
            TileKey k;
            int32_t lx, ly, rx, ry;
            worldToTileLocal(x, y, k, lx, ly);
            CHECK(lx >= 0 && lx < kTileSize && ly >= 0 && ly < kTileSize, "local coords in [0, 256)");
            tileLocalToWorld(k, lx, ly, rx, ry);
            CHECK(rx == x && ry == y, "world <-> tile bijection");
        }
    }

    // 3. SparseTileGrid LRU eviction cap + lossless cold backing store rehydration (F2)
    SparseTileGrid grid(4);
    for (int i = 0; i < 10; ++i) {
        grid.setPixel(i * kTileSize + 5, -i * kTileSize - 5, RGBA16F::fromLinear(1.0f, 0.5f, 0.0f, 1.0f));
    }
    CHECK(grid.residentCount() <= 4, "LRU residentCount respects cap");
    CHECK(grid.evictedCount() == 6, "LRU evictedCount matches overflow");
    CHECK(grid.coldCount() == 6, "Evicted non-empty tiles preserved in cold backing store");
    float er, eg, eb, ea;
    grid.getPixel(5, -5).toLinear(er, eg, eb, ea);
    CHECK(ea > 0.99f && er > 0.99f, "Evicted tile pixel reads back losslessly");

    // 4. Camera screen <-> canvas round-trip with rotation + flip + zoom
    Camera cam;
    CHECK(std::abs(cam.zoom - Camera::kDefaultZoom) < 0.001f &&
          std::abs(cam.zoom - 1.0f) < 0.001f &&
          std::abs(cam.physicalScale() - 1.0f) < 0.001f,
          "Camera initializes at 100% display zoom (1:1 physical scale)");
    cam.x = -120.5f; cam.y = 340.25f; cam.zoom = 2.35f; cam.rotation = 0.72f; cam.flipX = true;
    Vec2 vp{1440.0f, 900.0f};
    Vec2 sp{512.0f, 333.0f};
    Vec2 sp2 = cam.canvasToScreen(cam.screenToCanvas(sp, vp), vp);
    CHECK(std::abs(sp2.x - sp.x) < 0.01f && std::abs(sp2.y - sp.y) < 0.01f, "Camera round-trip");

    // 100% zoom command keeps the canvas point under the viewport center and all view settings
    {
        const Vec2 center{vp.x * 0.5f, vp.y * 0.5f};
        cam.zoom = 2.35f;
        cam.rotation = 0.72f;
        cam.flipX = true;
        cam.flipY = false;
        Vec2 centerCanvasBefore = cam.screenToCanvas(center, vp);
        cam.setZoomAtViewportCenter(1.0f, vp);
        Vec2 centerCanvasAfter = cam.screenToCanvas(center, vp);
        CHECK(std::abs(cam.zoom - 1.0f) < 0.001f, "100% zoom sets zoom to 1.0");
        CHECK(std::abs(centerCanvasBefore.x - centerCanvasAfter.x) < 0.01f &&
              std::abs(centerCanvasBefore.y - centerCanvasAfter.y) < 0.01f,
              "100% zoom keeps the viewport-center canvas location");
        CHECK(std::abs(cam.rotation - 0.72f) < 0.001f && cam.flipX && !cam.flipY,
              "100% zoom preserves rotation and flips");

        cam.zoom = 0.25f;
        centerCanvasBefore = cam.screenToCanvas(center, vp);
        cam.setZoomAtViewportCenter(1.0f, vp);
        centerCanvasAfter = cam.screenToCanvas(center, vp);
        CHECK(std::abs(centerCanvasBefore.x - centerCanvasAfter.x) < 0.01f &&
              std::abs(centerCanvasBefore.y - centerCanvasAfter.y) < 0.01f,
              "100% zoom in from below also keeps the center location");
    }

    cam.reset();
    CHECK(std::abs(cam.zoom - 1.0f) < 0.001f && std::abs(cam.physicalScale() - 1.0f) < 0.001f,
          "Camera::reset restores 100% default zoom (1:1 physical scale)");

    // 5. HSV & OKLCH color space conversions
    HSV hsv{210.0f, 0.75f, 0.85f};
    HSV hsvRT = srgbToHsv(hsvToSrgb(hsv));
    CHECK(std::abs(hsvRT.h - hsv.h) < 0.5f && std::abs(hsvRT.s - hsv.s) < 0.01f, "HSV round-trip");
    RGB linIn{0.4f, 0.6f, 0.2f};
    RGB linOut = oklchToLinearRgb(linearRgbToOklch(linIn));
    CHECK(std::abs(linOut.r - linIn.r) < 0.01f && std::abs(linOut.g - linIn.g) < 0.01f, "OKLCH round-trip");

    // 6. Multi-layer Blend Modes & Alpha-Lock
    {
        Document doc;
        doc.activeLayer().grid.setPixel(10, 10, RGBA16F::fromLinear(0.8f, 0.4f, 0.2f, 1.0f));
        auto& l2 = doc.addLayer("MultiplyLayer");
        l2.blendMode = BlendMode::Multiply;
        l2.grid.setPixel(10, 10, RGBA16F::fromLinear(0.5f, 0.5f, 0.5f, 1.0f));
        float r, g, b, a;
        doc.sampleCompositedLinear(10, 10, r, g, b, a);
        CHECK(std::abs(r - 0.4f) < 0.02f && std::abs(g - 0.2f) < 0.02f, "Multiply blend exact linear math");

        l2.blendMode = BlendMode::Screen;
        doc.sampleCompositedLinear(10, 10, r, g, b, a);
        CHECK(std::abs(r - 0.9f) < 0.02f, "Screen blend exact linear math");

        l2.blendMode = BlendMode::Add;
        doc.sampleCompositedLinear(10, 10, r, g, b, a);
        CHECK(r > 1.2f, "Add blend preserves HDR > 1.0 in RGBA16F");

        // Alpha-lock test: painting on empty pixel must leave alpha 0
        l2.alphaLock = true;
        BrushEngine be;
        BrushSettings bs;
        bs.size = 10.0f; bs.opacity = 1.0f; bs.flow = 1.0f; bs.colorR = 1.0f;
        be.stampDab(l2.grid, bs, 50.0f, 50.0f, 1.0f, 0.0f, 0.0f, true, ClipRect{});
        float ar, ag, ab, aa;
        l2.grid.getPixel(50, 50).toLinear(ar, ag, ab, aa);
        CHECK(aa == 0.0f, "Alpha-lock prevents painting transparent pixels");
    }

    // 6b. Full Photoshop blend-mode set, clipping masks, fill opacity, layer styles
    {
        auto fillBlock = [](Layer& l, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                            float r, float g, float b, float a) {
            for (int32_t y = y0; y <= y1; ++y)
                for (int32_t x = x0; x <= x1; ++x)
                    l.grid.setPixel(x, y, RGBA16F::fromLinear(r, g, b, a));
        };
        auto lumOf = [](float r, float g, float b) { return 0.3f * r + 0.59f * g + 0.11f * b; };

        // Separable modes against base (0.8, 0.4, 0.2) with src (0.5, 0.5, 0.5)
        {
            Document doc;
            fillBlock(doc.activeLayer(), 10, 10, 10, 10, 0.8f, 0.4f, 0.2f, 1.0f);
            auto& l2 = doc.addLayer("Top");
            fillBlock(l2, 10, 10, 10, 10, 0.5f, 0.5f, 0.5f, 1.0f);
            float r, g, b, a;
            auto sampleWith = [&](BlendMode m) {
                l2.blendMode = m;
                doc.sampleCompositedLinear(10, 10, r, g, b, a);
            };
            sampleWith(BlendMode::Darken);
            CHECK(std::abs(r - 0.5f) < 0.02f && std::abs(g - 0.4f) < 0.02f && std::abs(b - 0.2f) < 0.02f, "Darken = per-channel min");
            sampleWith(BlendMode::Lighten);
            CHECK(std::abs(r - 0.8f) < 0.02f && std::abs(g - 0.5f) < 0.02f && std::abs(b - 0.5f) < 0.02f, "Lighten = per-channel max");
            sampleWith(BlendMode::ColorBurn);
            CHECK(std::abs(r - 0.6f) < 0.02f, "Color Burn = 1-(1-b)/s");
            sampleWith(BlendMode::LinearBurn);
            CHECK(std::abs(r - 0.3f) < 0.02f && std::abs(g) < 0.02f, "Linear Burn clamps at 0");
            sampleWith(BlendMode::ColorDodge);
            CHECK(std::abs(r - 1.0f) < 0.02f, "Color Dodge saturates at 1");
            sampleWith(BlendMode::Difference);
            CHECK(std::abs(r - 0.3f) < 0.02f && std::abs(g - 0.1f) < 0.02f, "Difference = |b-s|");
            sampleWith(BlendMode::Exclusion);
            CHECK(std::abs(r - 0.5f) < 0.02f, "Exclusion = b+s-2bs");
            sampleWith(BlendMode::SoftLight);
            // b=0.8,s=0.5 -> b + (2s-1)*(D(b)-b) = 0.8 (boundary); use s=0.25 layer below for a stronger check
            CHECK(std::abs(r - 0.8f) < 0.02f, "Soft Light at s=0.5 is identity");
            sampleWith(BlendMode::HardLight);
            CHECK(std::abs(r - 0.8f) < 0.02f && std::abs(g - 0.4f) < 0.02f, "Hard Light at s=0.5 is identity");

            fillBlock(l2, 10, 10, 10, 10, 0.25f, 0.25f, 0.25f, 1.0f);
            sampleWith(BlendMode::SoftLight); // 0.8 - (1-0.5)*0.8*0.2 = 0.72
            CHECK(std::abs(r - 0.72f) < 0.02f, "Soft Light dark branch");
            sampleWith(BlendMode::HardLight); // 2*0.8*0.25 = 0.4
            CHECK(std::abs(r - 0.4f) < 0.02f, "Hard Light dark branch");
            sampleWith(BlendMode::VividLight); // burn(0.8, 0.5) = 0.6
            CHECK(std::abs(r - 0.6f) < 0.02f, "Vivid Light dark branch = Color Burn");
            sampleWith(BlendMode::LinearLight); // 0.8 + 0.5 - 1 = 0.3
            CHECK(std::abs(r - 0.3f) < 0.02f, "Linear Light dark branch = Linear Burn");
            sampleWith(BlendMode::PinLight); // darken(0.8, 0.5) = 0.5
            CHECK(std::abs(r - 0.5f) < 0.02f, "Pin Light dark branch = Darken");
            sampleWith(BlendMode::HardMix); // vivid=0.6 >= 0.5 -> 1
            CHECK(std::abs(r - 1.0f) < 0.02f, "Hard Mix posterizes Vivid Light");

            // Non-separable modes: base (0.8,0.4,0.2) lum~=0.498 sat=0.6; src red (1,0,0) lum=0.3 sat=1
            fillBlock(l2, 10, 10, 10, 10, 1.0f, 0.0f, 0.0f, 1.0f);
            sampleWith(BlendMode::Hue);
            CHECK(std::abs(lumOf(r, g, b) - lumOf(0.8f, 0.4f, 0.2f)) < 0.02f &&
                  std::abs((std::max({r, g, b}) - std::min({r, g, b})) - 0.6f) < 0.03f &&
                  r > g && r > b, "Hue takes base lum+sat, src hue");
            sampleWith(BlendMode::Color);
            CHECK(std::abs(lumOf(r, g, b) - lumOf(0.8f, 0.4f, 0.2f)) < 0.02f && r > g && g >= b - 0.01f,
                  "Color takes base lum, src hue+sat");
            sampleWith(BlendMode::Luminosity);
            CHECK(std::abs(lumOf(r, g, b) - 0.3f) < 0.02f, "Luminosity takes src lum");
            sampleWith(BlendMode::Saturation);
            CHECK(std::abs((std::max({r, g, b}) - std::min({r, g, b})) - 1.0f) < 0.03f &&
                  std::abs(lumOf(r, g, b) - lumOf(0.8f, 0.4f, 0.2f)) < 0.02f,
                  "Saturation takes src sat, base lum");

            // Darker/Lighter Color pick a whole pixel by luminance
            fillBlock(l2, 10, 10, 10, 10, 0.2f, 0.1f, 0.1f, 1.0f);
            fillBlock(*doc.layers()[0], 10, 10, 10, 10, 0.9f, 0.9f, 0.9f, 1.0f);
            sampleWith(BlendMode::DarkerColor);
            CHECK(std::abs(r - 0.2f) < 0.02f && std::abs(g - 0.1f) < 0.02f, "Darker Color picks darker pixel");
            sampleWith(BlendMode::LighterColor);
            CHECK(std::abs(r - 0.9f) < 0.02f, "Lighter Color picks lighter pixel");

            // Dissolve: deterministic hash keeps roughly the source-alpha fraction of pixels
            fillBlock(*doc.layers()[0], 0, 10, 199, 10, 0.0f, 0.0f, 1.0f, 1.0f);
            fillBlock(l2, 0, 10, 199, 10, 1.0f, 0.0f, 0.0f, 0.5f);
            sampleWith(BlendMode::Dissolve);
            int redCount = 0;
            for (int x = 0; x < 200; ++x) {
                float rr, gg, bb, aa;
                doc.sampleCompositedLinear(x, 10, rr, gg, bb, aa);
                if (rr >= 0.49f) ++redCount;
            }
            CHECK(redCount > 30 && redCount < 170, "Dissolve dithers source over backdrop");
            CHECK(doc.needsCpuComposite(), "Dissolve document requires CPU composite");
        }

        // Clipping mask: clipped layer only shows inside the base silhouette
        {
            Document doc;
            fillBlock(doc.activeLayer(), 0, 0, 19, 19, 1.0f, 1.0f, 1.0f, 1.0f);
            auto& clip = doc.addLayer("ClipRed");
            clip.clipped = true;
            fillBlock(clip, 10, 10, 29, 29, 1.0f, 0.0f, 0.0f, 1.0f);
            float r, g, b, a;
            doc.sampleCompositedLinear(15, 15, r, g, b, a);
            CHECK(r > 0.9f && a > 0.9f, "Clipped layer paints inside base");
            doc.sampleCompositedLinear(25, 15, r, g, b, a);
            CHECK(a < 0.01f, "Clipped layer hidden outside base silhouette");

            auto& clip2 = doc.addLayer("ClipGreen");
            clip2.clipped = true;
            fillBlock(clip2, 20, 10, 39, 29, 0.0f, 1.0f, 0.0f, 1.0f);
            doc.sampleCompositedLinear(35, 15, r, g, b, a);
            CHECK(a < 0.01f, "Second clipped layer shares the same base");
            doc.sampleCompositedLinear(15, 15, r, g, b, a);
            CHECK(r > 0.9f, "First clipped layer still visible after chain");

            // Hiding a clipped layer must not break the group for layers above it
            fillBlock(clip2, 15, 15, 15, 15, 0.0f, 1.0f, 0.0f, 1.0f);
            doc.layers()[1]->visible = false;
            doc.sampleCompositedLinear(15, 15, r, g, b, a);
            CHECK(g > 0.9f, "Hidden clipped layer does not break the clipping group");
            doc.layers()[1]->visible = true;

            // Clipped bottom layer has no base: renders unclipped (documented fallback)
            Document soloDoc;
            soloDoc.activeLayer().clipped = true;
            fillBlock(soloDoc.activeLayer(), 5, 5, 5, 5, 1.0f, 0.0f, 0.0f, 1.0f);
            soloDoc.sampleCompositedLinear(5, 5, r, g, b, a);
            CHECK(r > 0.9f && a > 0.9f, "Clipped bottom layer renders unclipped");
        }

        // Fill opacity vs opacity with a drop shadow
        {
            Document doc;
            auto& l = doc.activeLayer();
            fillBlock(l, 10, 10, 19, 19, 1.0f, 1.0f, 1.0f, 1.0f);
            l.effects.dropShadow.enabled = true;
            l.effects.dropShadow.opacity = 0.8f;
            l.effects.dropShadow.offsetX = 8.0f;
            l.effects.dropShadow.offsetY = 0.0f;
            l.effects.dropShadow.blur = 0.0f;
            float r, g, b, a;
            doc.sampleCompositedLinear(24, 15, r, g, b, a);
            CHECK(a > 0.7f && r < 0.1f, "Drop shadow lands at +offset with its own opacity");
            doc.sampleCompositedLinear(2, 15, r, g, b, a);
            CHECK(a < 0.01f, "No shadow on the opposite side");

            l.fillOpacity = 0.5f;
            doc.sampleCompositedLinear(12, 15, r, g, b, a);
            CHECK(std::abs(a - 0.5f) < 0.03f, "Fill opacity halves content alpha");
            doc.sampleCompositedLinear(24, 15, r, g, b, a);
            CHECK(std::abs(a - 0.8f) < 0.03f, "Fill opacity does not affect the shadow");

            l.fillOpacity = 1.0f;
            l.opacity = 0.5f;
            doc.sampleCompositedLinear(24, 15, r, g, b, a);
            CHECK(std::abs(a - 0.4f) < 0.03f, "Layer opacity halves the shadow too");
            CHECK(doc.needsCpuComposite(), "Layer styles require CPU composite");
        }

        // Outer glow, inner shadow, strokes, overlays, bevel
        {
            Document doc;
            auto& l = doc.activeLayer();
            fillBlock(l, 10, 10, 29, 29, 1.0f, 1.0f, 1.0f, 1.0f);
            float r, g, b, a;

            l.effects.outerGlow.enabled = true;
            l.effects.outerGlow.opacity = 1.0f;
            l.effects.outerGlow.blur = 10.0f;
            l.effects.outerGlow.spread = 0.7f;
            l.effects.outerGlow.colorSRGB[0] = 1.0f;
            l.effects.outerGlow.colorSRGB[1] = 0.0f;
            l.effects.outerGlow.colorSRGB[2] = 0.0f;
            doc.sampleCompositedLinear(31, 20, r, g, b, a);
            CHECK(a > 0.08f && r > g, "Outer glow spills outside the silhouette");
            l.effects.outerGlow.enabled = false;

            l.effects.innerShadow.enabled = true;
            l.effects.innerShadow.opacity = 1.0f;
            l.effects.innerShadow.offsetX = 0.0f;
            l.effects.innerShadow.offsetY = -6.0f;
            l.effects.innerShadow.blur = 2.0f;
            doc.sampleCompositedLinear(20, 28, r, g, b, a);
            CHECK(r < 0.4f, "Inner shadow darkens the inside edge");
            doc.sampleCompositedLinear(20, 20, r, g, b, a);
            CHECK(r > 0.8f, "Inner shadow leaves the centre alone");
            l.effects.innerShadow.enabled = false;

            l.effects.stroke.enabled = true;
            l.effects.stroke.position = StrokeSettings::Position::Outside;
            l.effects.stroke.width = 3.0f;
            l.effects.stroke.opacity = 1.0f;
            doc.sampleCompositedLinear(31, 20, r, g, b, a);
            CHECK(a > 0.8f && r < 0.1f, "Outside stroke paints just outside the edge");
            doc.sampleCompositedLinear(40, 20, r, g, b, a);
            CHECK(a < 0.01f, "Outside stroke ends at its width");
            l.effects.stroke.position = StrokeSettings::Position::Inside;
            doc.sampleCompositedLinear(10, 20, r, g, b, a);
            CHECK(r < 0.1f && a > 0.8f, "Inside stroke paints the inside edge");
            doc.sampleCompositedLinear(20, 20, r, g, b, a);
            CHECK(r > 0.8f, "Inside stroke leaves the centre alone");
            l.effects.stroke.enabled = false;

            l.effects.colorOverlay.enabled = true;
            l.effects.colorOverlay.opacity = 1.0f;
            l.effects.colorOverlay.colorSRGB[0] = 1.0f;
            l.effects.colorOverlay.colorSRGB[1] = 0.0f;
            l.effects.colorOverlay.colorSRGB[2] = 0.0f;
            doc.sampleCompositedLinear(20, 20, r, g, b, a);
            CHECK(r > 0.9f && g < 0.1f, "Color Overlay replaces content color");
            l.effects.colorOverlay.enabled = false;

            fillBlock(l, 0, 10, 255, 19, 1.0f, 1.0f, 1.0f, 1.0f);
            l.effects.gradientOverlay.enabled = true;
            l.effects.gradientOverlay.opacity = 1.0f;
            l.effects.gradientOverlay.angleDeg = 0.0f;
            l.effects.gradientOverlay.color1SRGB[0] = l.effects.gradientOverlay.color1SRGB[1] =
                l.effects.gradientOverlay.color1SRGB[2] = 0.0f;
            l.effects.gradientOverlay.color2SRGB[0] = l.effects.gradientOverlay.color2SRGB[1] =
                l.effects.gradientOverlay.color2SRGB[2] = 1.0f;
            doc.sampleCompositedLinear(5, 15, r, g, b, a);
            CHECK(r < 0.35f, "Gradient Overlay starts at color 1");
            doc.sampleCompositedLinear(250, 15, r, g, b, a);
            CHECK(r > 0.65f, "Gradient Overlay ends at color 2");
            l.effects.gradientOverlay.enabled = false;
            fillBlock(l, 0, 10, 255, 19, 0.5f, 0.5f, 0.5f, 1.0f);

            l.effects.bevel.enabled = true;
            l.effects.bevel.size = 4.0f;
            l.effects.bevel.opacity = 1.0f;
            float maxEdge = 0.0f;
            for (int x = 10; x <= 29; ++x) {
                float rr, gg, bb, aa;
                doc.sampleCompositedLinear(x, 10, rr, gg, bb, aa);
                maxEdge = std::max(maxEdge, rr);
            }
            CHECK(maxEdge > 0.62f, "Bevel highlights the lit edge");
        }

        // Effect reach across a tile boundary + solo
        {
            Document doc;
            auto& l = doc.activeLayer();
            fillBlock(l, 248, 10, 262, 19, 1.0f, 1.0f, 1.0f, 1.0f);
            l.effects.dropShadow.enabled = true;
            l.effects.dropShadow.opacity = 1.0f;
            l.effects.dropShadow.offsetX = 6.0f;
            l.effects.dropShadow.offsetY = 0.0f;
            l.effects.dropShadow.blur = 2.0f;
            const auto& comp = doc.compositeGrid();
            const float shadowA = halfToFloat(comp.getPixel(266, 15).a);
            CHECK(shadowA > 0.2f, "Drop shadow crosses into the neighbouring tile");

            Document soloDoc;
            fillBlock(soloDoc.activeLayer(), 10, 10, 10, 10, 1.0f, 0.0f, 0.0f, 1.0f);
            auto& top = soloDoc.addLayer("Top");
            fillBlock(top, 10, 10, 10, 10, 0.0f, 1.0f, 0.0f, 1.0f);
            float r, g, b, a;
            soloDoc.soloLayerId = soloDoc.layers()[0]->id;
            soloDoc.sampleCompositedLinear(10, 10, r, g, b, a);
            CHECK(r > 0.9f && g < 0.1f, "Solo shows only the soloed layer");
            soloDoc.soloLayerId = 0;
            soloDoc.sampleCompositedLinear(10, 10, r, g, b, a);
            CHECK(g > 0.9f, "Clearing solo restores the stack");

            // Soloing a clipped layer keeps its base as the clip source
            top.clipped = true;
            soloDoc.soloLayerId = top.id;
            soloDoc.sampleCompositedLinear(10, 10, r, g, b, a);
            CHECK(g > 0.9f && a > 0.9f, "Solo of a clipped layer includes its base");
            soloDoc.soloLayerId = 0;
            top.clipped = false;
            CHECK(!soloDoc.needsCpuComposite(), "Plain Normal stack stays on the GPU path");
            top.blendMode = BlendMode::Overlay;
            CHECK(soloDoc.needsCpuComposite(), "Overlay stack needs CPU composite");
        }

        // Persistence round-trip for fill/clip/blend/styles
        {
            Document doc;
            fillBlock(doc.activeLayer(), 0, 0, 40, 40, 0.8f, 0.8f, 0.8f, 1.0f);
            auto& styled = doc.addLayer("Styled");
            styled.blendMode = BlendMode::SoftLight;
            styled.fillOpacity = 0.7f;
            styled.clipped = true;
            styled.alphaLock = true;
            styled.effects.dropShadow.enabled = true;
            styled.effects.dropShadow.opacity = 0.33f;
            styled.effects.dropShadow.offsetX = 7.0f;
            styled.effects.dropShadow.offsetY = -3.0f;
            styled.effects.dropShadow.blur = 5.0f;
            styled.effects.dropShadow.spread = 0.25f;
            styled.effects.dropShadow.colorSRGB[0] = 0.2f;
            styled.effects.dropShadow.colorSRGB[1] = 0.4f;
            styled.effects.dropShadow.colorSRGB[2] = 0.6f;
            styled.effects.stroke.enabled = true;
            styled.effects.stroke.position = StrokeSettings::Position::Center;
            styled.effects.stroke.width = 3.0f;
            styled.effects.stroke.opacity = 0.9f;
            styled.effects.stroke.colorSRGB[0] = 1.0f;
            styled.effects.stroke.colorSRGB[1] = 0.5f;
            styled.effects.gradientOverlay.enabled = true;
            styled.effects.gradientOverlay.angleDeg = 45.0f;
            fillBlock(styled, 10, 10, 30, 30, 0.5f, 0.5f, 0.5f, 1.0f);

            float r0, g0, b0, a0;
            doc.sampleCompositedLinear(20, 20, r0, g0, b0, a0);

            fs::path fxDir = fs::temp_directory_path() / "infinite_canvas_tests";
            fs::create_directories(fxDir);
            const std::string fxPath = (fxDir / "fx_roundtrip.icdraw").string();
            Camera fxCam;
            CHECK(saveProjectICDraw(doc, fxCam, fxPath, nullptr), "Styled project saves");
            Document reloaded;
            Camera reloadedCam;
            CHECK(loadProjectICDraw(reloaded, reloadedCam, fxPath, nullptr), "Styled project reloads");
            CHECK(reloaded.layers().size() == 2, "Styled reload keeps layer count");
            if (reloaded.layers().size() == 2) {
                const Layer& rl = *reloaded.layers()[1];
                CHECK(rl.blendMode == BlendMode::SoftLight, "Blend mode survives reload");
                CHECK(std::abs(rl.fillOpacity - 0.7f) < 0.01f, "Fill opacity survives reload");
                CHECK(rl.clipped && rl.alphaLock, "Clip + alpha lock survive reload");
                CHECK(rl.effects.dropShadow.enabled && std::abs(rl.effects.dropShadow.opacity - 0.33f) < 0.01f &&
                      std::abs(rl.effects.dropShadow.offsetX - 7.0f) < 0.01f &&
                      std::abs(rl.effects.dropShadow.blur - 5.0f) < 0.01f &&
                      std::abs(rl.effects.dropShadow.colorSRGB[2] - 0.6f) < 0.01f,
                      "Drop shadow survives reload");
                CHECK(rl.effects.stroke.enabled &&
                      rl.effects.stroke.position == StrokeSettings::Position::Center &&
                      std::abs(rl.effects.stroke.width - 3.0f) < 0.01f, "Stroke survives reload");
                CHECK(rl.effects.gradientOverlay.enabled &&
                      std::abs(rl.effects.gradientOverlay.angleDeg - 45.0f) < 0.01f, "Gradient overlay survives reload");
            }
            float r1, g1, b1, a1;
            reloaded.sampleCompositedLinear(20, 20, r1, g1, b1, a1);
            CHECK(std::abs(r1 - r0) < 0.06f && std::abs(a1 - a0) < 0.06f,
                  "Composited pixel matches after reload");
        }
    }

    // 7. Copy-on-Write Tile-Delta Undo/Redo exact identity
    {
        Document doc;
        BrushEngine be;
        BrushSettings bs;
        bs.size = 24.0f; bs.opacity = 1.0f; bs.flow = 1.0f; bs.colorR = 0.9f; bs.colorG = 0.5f; bs.colorB = 0.1f;

        doc.beginTransaction("Stroke 1");
        be.stampDab(doc.activeLayer().grid, bs, -5.0f, -5.0f, 1.0f, 0.0f, 0.0f, false, ClipRect{},
                    [&](const TileKey& tk) { doc.snapshotTileBeforeEdit(tk); });
        doc.commitTransaction();
        RGBA16F paintedPx = doc.activeLayer().grid.getPixel(-5, -5);
        CHECK(paintedPx.a != 0, "Painted pixel non-empty before undo");

        CHECK(doc.undo(), "Undo succeeds");
        CHECK(doc.activeLayer().grid.getPixel(-5, -5).a == 0, "Undo restores exact empty pixel");
        CHECK(doc.redo(), "Redo succeeds");
        CHECK(doc.activeLayer().grid.getPixel(-5, -5) == paintedPx, "Redo restores exact RGBA16F pixel");
    }

    // 8. Artboard Clip-to-Artboard + Flood Fill + Selection/Transform + Shapes + Symmetry
    {
        Document doc;
        auto& ab = doc.addArtboard("TestBoard", 0, 0, 128, 128);
        ab.clipToArtboard = true;
        BrushEngine be;
        BrushSettings bs;
        bs.size = 16.0f; bs.opacity = 1.0f; bs.flow = 1.0f; bs.colorR = 0.2f; bs.colorG = 0.8f; bs.colorB = 0.4f;
        rasterizeRect(doc, be, bs, -20.0f, -20.0f, 40.0f, 40.0f, true);
        CHECK(doc.activeLayer().grid.getPixel(-5, -5).a == 0, "Clip to Artboard blocks outside pixels");
        CHECK(doc.activeLayer().grid.getPixel(10, 10).a != 0, "Clip to Artboard allows inside pixels");

        size_t filled = floodFill(doc, 80, 80, 0.9f, 0.1f, 0.1f, 1.0f, 0.05f, 64);
        CHECK(filled > 1000 && filled <= 128 * 128, "Flood fill bounded cleanly to artboard");

        SelectionMask sel;
        sel.setRect(0, 0, 32, 32);
        transformSelection(doc, sel, 40.0f, 40.0f, 1.0f, 0.0f);
        CHECK(doc.activeLayer().grid.getPixel(50, 50).a != 0, "Transform selection moves pixels");

        // Rectangle selection transforms only the active layer
        {
            Document single;
            Layer& base = *single.layers()[0];
            base.grid.setPixel(2, 2, RGBA16F::fromLinear(1.0f, 0.0f, 0.0f, 1.0f));
            Layer& active = single.addLayer("Active");
            active.grid.setPixel(4, 4, RGBA16F::fromLinear(0.0f, 1.0f, 0.0f, 1.0f));
            Layer& hidden = single.addLayer("Hidden");
            hidden.visible = false;
            hidden.grid.setPixel(6, 6, RGBA16F::fromLinear(0.0f, 0.0f, 1.0f, 1.0f));
            single.setActiveLayerIndex(1);

            SelectionMask singleSel;
            singleSel.setRect(0, 0, 16, 16);
            std::vector<RGBA16F> lifted;
            CHECK(liftSelectionFromLayer(single, single.activeLayer(), singleSel, lifted),
                  "Lift extracts the active layer's selected pixels");
            CHECK(single.activeLayer().grid.getPixel(4, 4).a == 0,
                  "Lift clears the active layer's selected pixels");
            CHECK(base.grid.getPixel(2, 2).a != 0,
                  "Lift leaves other layers untouched");

            dropTransformedSelection(single, single.activeLayer(), singleSel, lifted, 100.0f, 0.0f, 1.0f, 0.0f);
            single.commitTransaction();
            CHECK(single.activeLayer().grid.getPixel(104, 4).a != 0,
                  "Drop moves the active layer's pixels");
            CHECK(base.grid.getPixel(2, 2).a != 0,
                  "Transform leaves other layers untouched");
            CHECK(hidden.grid.getPixel(6, 6).a != 0,
                  "Transform leaves hidden layers untouched");

            CHECK(single.undo(), "Active-layer selection transform undo succeeds");
            CHECK(single.activeLayer().grid.getPixel(4, 4).a != 0 &&
                  single.activeLayer().grid.getPixel(104, 4).a == 0,
                  "Undo restores the active layer's original pixels");

            // Cancelling a lift restores the pixels without leaving an undo step
            std::vector<RGBA16F> cancelLift;
            CHECK(liftSelectionFromLayer(single, single.activeLayer(), singleSel, cancelLift),
                  "Lift for cancellation succeeds");
            restoreLiftedSelection(single, single.activeLayer(), singleSel, cancelLift);
            CHECK(single.activeLayer().grid.getPixel(4, 4).a != 0,
                  "Cancelling a lift restores the active layer pixels");
        }

        SymmetryGuide sym;
        sym.mode = SymmetryMode::Radial;
        sym.radialSlices = 6;
        CHECK(sym.mirrorPoints(100.0f, 0.0f).size() == 6, "Radial 6-fold symmetry produces 6 points");
    }

    // 8b. Photoshop ABR / Clip Studio SUT / image brush tip import
    {
        fs::path tmpDir = fs::temp_directory_path() / "infinite_canvas_brush_tests";
        fs::create_directories(tmpDir);

        // Minimal Photoshop ABR v6 (subversion 1) with one 2x2 sampled tip.
        std::vector<uint8_t> record;
        record.insert(record.end(), 37, 0u); // key
        record.insert(record.end(), 10, 0u); // v6 subversion-1 padding
        be32(record, 0); be32(record, 0); be32(record, 2); be32(record, 2); // top,left,bottom,right
        be16(record, 8);                     // depth
        record.push_back(0);                 // compression
        record.push_back(0); record.push_back(64); record.push_back(128); record.push_back(255);

        std::vector<uint8_t> samplePayload;
        be32(samplePayload, static_cast<uint32_t>(record.size()));
        samplePayload.insert(samplePayload.end(), record.begin(), record.end());
        while (samplePayload.size() % 4 != 0) samplePayload.push_back(0);

        std::vector<uint8_t> abr;
        abr.insert(abr.end(), {'8', 'B', 'I', 'M'});
        be16(abr, 6); be16(abr, 1);
        abr.insert(abr.end(), {'8', 'B', 'I', 'M', 's', 'a', 'm', 'p'});
        be32(abr, static_cast<uint32_t>(samplePayload.size()));
        abr.insert(abr.end(), samplePayload.begin(), samplePayload.end());
        std::string abrPath = (tmpDir / "tip.abr").string();
        { std::ofstream f(abrPath, std::ios::binary); f.write(reinterpret_cast<const char*>(abr.data()), abr.size()); }

        auto abrBrushes = canvas::features::importBrushFile(abrPath);
        CHECK(abrBrushes.size() == 1, "ABR v6 sampled brush imports");
        CHECK(abrBrushes.size() == 1 && abrBrushes[0].settings.customTip &&
              abrBrushes[0].settings.customTip->width == 2 &&
              abrBrushes[0].settings.customTip->height == 2,
              "ABR tip dimensions are correct");
        CHECK(abrBrushes.size() == 1 && abrBrushes[0].settings.customTip->alpha[0] == 0 &&
              abrBrushes[0].settings.customTip->alpha[1] == 64 &&
              abrBrushes[0].settings.customTip->alpha[2] == 128 &&
              abrBrushes[0].settings.customTip->alpha[3] == 255,
              "ABR grayscale tip is converted to alpha");

        // ABR descriptor dynamics: Pen Pressure size/paint dynamics, minimum diameter and
        // authored smoothing (the configuration a real Photoshop ink brush ships with).
        {
            auto putStr = [](std::vector<uint8_t>& b, const char* s) {
                while (*s) b.push_back(static_cast<uint8_t>(*s++));
            };
            auto putDouble = [&](std::vector<uint8_t>& b, double v) {
                uint64_t bits = 0;
                std::memcpy(&bits, &v, sizeof(bits));
                for (int i = 7; i >= 0; --i) b.push_back(static_cast<uint8_t>(bits >> (i * 8)));
            };
            auto putLong = [](std::vector<uint8_t>& b, int32_t v) { be32(b, static_cast<uint32_t>(v)); };
            std::vector<uint8_t> dynDesc;
            auto putDyn = [&](const char* obj, int32_t control, double minPct) {
                putStr(dynDesc, obj); putStr(dynDesc, "Objc");
                putStr(dynDesc, "bVTylong"); putLong(dynDesc, control);
                putStr(dynDesc, "jitterUntF#Prc"); putDouble(dynDesc, 0.0);
                putStr(dynDesc, "Mnm UntF#Prc"); putDouble(dynDesc, minPct);
            };
            putStr(dynDesc, "DmtrUntF#Pxl"); putDouble(dynDesc, 10.0);
            putStr(dynDesc, "SpcnUntF#Prc"); putDouble(dynDesc, 5.0);
            putStr(dynDesc, "minimumDiameterUntF#Prc"); putDouble(dynDesc, 66.0);
            putDyn("szVr", 2, 0.0);
            putDyn("angleDynamics", 7, 0.0); // Direction: follow stroke direction
            putDyn("prVr", 2, 60.0);
            putDyn("opVr", 2, 0.0);
            putStr(dynDesc, "useScatterbool"); dynDesc.push_back(0);
            putStr(dynDesc, "usePressureOverridesSizebool"); dynDesc.push_back(0);
            putStr(dynDesc, "usePressureOverridesOpacitybool"); dynDesc.push_back(0);
            putStr(dynDesc, "flowlong"); putLong(dynDesc, 100);
            putStr(dynDesc, "Opctlong"); putLong(dynDesc, 100);
            putStr(dynDesc, "toolOptionsObjc");
            putStr(dynDesc, "smoothingbool"); dynDesc.push_back(1);
            putStr(dynDesc, "smoothingValuedoub"); putDouble(dynDesc, 0.0);

            std::vector<uint8_t> abrDyn = abr;
            abrDyn.insert(abrDyn.end(), {'8', 'B', 'I', 'M', 'd', 'e', 's', 'c'});
            be32(abrDyn, static_cast<uint32_t>(dynDesc.size()));
            abrDyn.insert(abrDyn.end(), dynDesc.begin(), dynDesc.end());
            std::string abrDynPath = (tmpDir / "dyn.abr").string();
            { std::ofstream f(abrDynPath, std::ios::binary); f.write(reinterpret_cast<const char*>(abrDyn.data()), abrDyn.size()); }
            auto dynBrushes = canvas::features::importBrushFile(abrDynPath);
            CHECK(dynBrushes.size() == 1, "ABR with descriptor dynamics imports");
            if (!dynBrushes.empty()) {
                const BrushSettings& ds = dynBrushes[0].settings;
                CHECK(ds.pressureSize && std::abs(ds.pressureSizeMin - 0.66f) < 0.01f,
                      "Size dynamics (Pen Pressure) + minimum diameter map to pressureSizeMin");
                CHECK(ds.pressureOpacity && std::abs(ds.pressureOpacityMin - 0.05f) < 0.01f,
                      "Paint dynamics (Pen Pressure) map to pressureOpacityMin");
                CHECK(std::abs(ds.stabilizer - 0.5f) < 0.001f,
                      "Imported ABR brushes default to 50% stabilization");
                CHECK(std::abs(ds.size - 10.0f) < 0.01f && std::abs(ds.spacing - 0.05f) < 0.001f,
                      "Descriptor diameter/spacing still applied with dynamics present");
                CHECK(std::abs(ds.directionRotation - 1.0f) < 0.001f && !ds.initialDirection,
                      "Angle dynamics control 7 (Direction) maps to stroke-direction following");
                CHECK(std::abs(ds.pressureGamma - 1.0f) < 0.001f,
                      "ABR imported brushes use authored linear pressure response (gamma 1)");

                // Angle control 2 (Pen Pressure sweep) with a 20% minimum.
                dynDesc.clear();
                putStr(dynDesc, "DmtrUntF#Pxl"); putDouble(dynDesc, 10.0);
                putDyn("angleDynamics", 2, 20.0);
                std::vector<uint8_t> abrDyn2 = abr;
                abrDyn2.insert(abrDyn2.end(), {'8', 'B', 'I', 'M', 'd', 'e', 's', 'c'});
                be32(abrDyn2, static_cast<uint32_t>(dynDesc.size()));
                abrDyn2.insert(abrDyn2.end(), dynDesc.begin(), dynDesc.end());
                std::string abrDyn2Path = (tmpDir / "dyn2.abr").string();
                { std::ofstream f(abrDyn2Path, std::ios::binary); f.write(reinterpret_cast<const char*>(abrDyn2.data()), abrDyn2.size()); }
                auto dyn2Brushes = canvas::features::importBrushFile(abrDyn2Path);
                CHECK(dyn2Brushes.size() == 1, "ABR with angle sweep dynamics imports");
                if (!dyn2Brushes.empty()) {
                    const BrushSettings& ds2 = dyn2Brushes[0].settings;
                    CHECK(ds2.angleSweep == 1 && std::abs(ds2.angleSweepMin - 0.2f) < 0.001f,
                          "Angle control 2 maps to pressure sweep with authored minimum");
                }

                // Dual brush: two sampled tips; descriptor enables dual with the
                // second tip (resolved by sampledData UUID), size/angle/roundness.
                {
                    auto makeRecord = [&](const std::string& uuid, const uint8_t px[4]) {
                        std::vector<uint8_t> rec;
                        for (char c : uuid) rec.push_back(static_cast<uint8_t>(c));
                        rec.push_back(0);                        // 37th key byte
                        rec.insert(rec.end(), 10, 0u);           // v6 subversion-1 padding
                        be32(rec, 0); be32(rec, 0); be32(rec, 2); be32(rec, 2);
                        be16(rec, 8);
                        rec.push_back(0);
                        rec.insert(rec.end(), px, px + 4);
                        return rec;
                    };
                    const uint8_t px1[4] = {255, 255, 255, 255};
                    const uint8_t px2[4] = {10, 20, 30, 40};
                    const std::string uuid1 = "11111111-2222-3333-4444-555555555555";
                    const std::string uuid2 = "aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee";
                    const auto rec1 = makeRecord(uuid1, px1);
                    const auto rec2 = makeRecord(uuid2, px2);
                    std::vector<uint8_t> dualPayload;
                    be32(dualPayload, static_cast<uint32_t>(rec1.size()));
                    dualPayload.insert(dualPayload.end(), rec1.begin(), rec1.end());
                    while (dualPayload.size() % 4 != 0) dualPayload.push_back(0);
                    be32(dualPayload, static_cast<uint32_t>(rec2.size()));
                    dualPayload.insert(dualPayload.end(), rec2.begin(), rec2.end());
                    while (dualPayload.size() % 4 != 0) dualPayload.push_back(0);

                    std::vector<uint8_t> abrDual;
                    abrDual.insert(abrDual.end(), {'8', 'B', 'I', 'M'});
                    be16(abrDual, 6); be16(abrDual, 1);
                    abrDual.insert(abrDual.end(), {'8', 'B', 'I', 'M', 's', 'a', 'm', 'p'});
                    be32(abrDual, static_cast<uint32_t>(dualPayload.size()));
                    abrDual.insert(abrDual.end(), dualPayload.begin(), dualPayload.end());

                    std::vector<uint8_t> dualDesc;
                    putStr(dualDesc, "DmtrUntF#Pxl"); putDouble(dualDesc, 10.0);
                    putStr(dualDesc, "useDualBrushbool"); dualDesc.push_back(1);
                    putStr(dualDesc, "dualBrushObjc");
                    putStr(dualDesc, "DmtrUntF#Pxl"); putDouble(dualDesc, 20.0);
                    putStr(dualDesc, "AnglUntF#Ang"); putDouble(dualDesc, 30.0);
                    putStr(dualDesc, "RndnUntF#Prc"); putDouble(dualDesc, 50.0);
                    putStr(dualDesc, "flipXbool"); dualDesc.push_back(0);
                    putStr(dualDesc, "flipYbool"); dualDesc.push_back(0);
                    putStr(dualDesc, "BlnMenum");
                    be32(dualDesc, 0); putStr(dualDesc, "BlnM"); be32(dualDesc, 0); putStr(dualDesc, "Nrml");
                    putStr(dualDesc, "sampledDataTEXT");
                    be32(dualDesc, 36);
                    for (char c : uuid2) { dualDesc.push_back(0); dualDesc.push_back(static_cast<uint8_t>(c)); }
                    abrDual.insert(abrDual.end(), {'8', 'B', 'I', 'M', 'd', 'e', 's', 'c'});
                    be32(abrDual, static_cast<uint32_t>(dualDesc.size()));
                    abrDual.insert(abrDual.end(), dualDesc.begin(), dualDesc.end());
                    std::string abrDualPath = (tmpDir / "dual.abr").string();
                    { std::ofstream f(abrDualPath, std::ios::binary); f.write(reinterpret_cast<const char*>(abrDual.data()), abrDual.size()); }
                    auto dualBrushes = canvas::features::importBrushFile(abrDualPath);
                    CHECK(dualBrushes.size() == 2, "ABR with dual brush imports both sampled tips");
                    if (!dualBrushes.empty()) {
                        const BrushSettings& dbs = dualBrushes[0].settings;
                        CHECK(dbs.dualTip && dbs.dualTip->valid() && dbs.dualTip->alpha[0] == 10 && dbs.dualTip->alpha[3] == 40,
                              "Dual tip resolved by sampledData UUID to the second sampled tip");
                        CHECK(std::abs(dbs.dualSize - 20.0f) < 0.01f && std::abs(dbs.dualAngleDeg - 30.0f) < 0.01f &&
                              std::abs(dbs.dualRoundness - 0.5f) < 0.001f,
                              "Dual size/angle/roundness mapped from dualBrush descriptor");
                    }
                }
            }
        }

        // Clip Studio .sut brushes are SQLite containers; the brush tip PNG is embedded.
        const int tw = 8, th = 8;
        std::vector<uint8_t> tipPixels(static_cast<size_t>(tw) * th * 4, 255);
        for (int y = 0; y < th; ++y) {
            for (int x = 0; x < tw; ++x) {
                tipPixels[(static_cast<size_t>(y) * tw + x) * 4 + 3] =
                    static_cast<uint8_t>(x * 255 / (tw - 1));
            }
        }
        std::string pngPath = (tmpDir / "tip.png").string();
        CHECK(stbi_write_png(pngPath.c_str(), tw, th, 4, tipPixels.data(), tw * 4) != 0,
              "Synthetic brush-tip PNG written");
        std::vector<uint8_t> pngBytes = readAllBytes(pngPath);
        std::string sutPath = (tmpDir / "brush.sut").string();
        {
            std::ofstream f(sutPath, std::ios::binary);
            const char sqliteHeader[16] = {'S','Q','L','i','t','e',' ','f','o','r','m','a','t',' ','3',0};
            f.write(sqliteHeader, sizeof(sqliteHeader));
            f.write(reinterpret_cast<const char*>(pngBytes.data()),
                    static_cast<std::streamsize>(pngBytes.size()));
        }
        auto sutBrushes = canvas::features::importBrushFile(sutPath);
        CHECK(sutBrushes.size() == 1 && sutBrushes[0].settings.customTip &&
              sutBrushes[0].settings.customTip->width == tw &&
              sutBrushes[0].settings.customTip->height == th,
              "CSP SUT embedded brush tip imports with correct size");

        // Real .sut files store the tip inside a TAR blob; verify the TAR PNG extractor.
        {
            std::vector<uint8_t> tar(512, 0);
            const char* memberName = "thumbnail/thumbnail.png";
            std::memcpy(tar.data(), memberName, std::strlen(memberName));
            const char* sizeOctal = "00000000000";
            std::memcpy(tar.data() + 124, sizeOctal, 11);
            const int sz = static_cast<int>(pngBytes.size());
            char octal[12];
            std::snprintf(octal, sizeof(octal), "%011o", sz);
            std::memcpy(tar.data() + 124, octal, 11);
            tar[156] = '0';
            tar.insert(tar.end(), pngBytes.begin(), pngBytes.end());
            while (tar.size() % 512 != 0) tar.push_back(0);
            tar.insert(tar.end(), 1024, 0);
            std::vector<uint8_t> extracted;
            CHECK(canvas::features::brush_import_detail::tarLargestPng(tar, extracted) &&
                  extracted == pngBytes,
                  "SUT TAR thumbnail extraction returns the embedded PNG");
        }

#ifdef _WIN32
        // Full-resolution CSP tile extraction: synthesize a real .sut (SQLite + TAR +
        // C2F layer with counter-grid + zlib tiles) and verify the importer rebuilds the
        // 512x512 tip from tiles instead of falling back to the 64px thumbnail.
        {
            auto patternAt = [](int x, int y) -> uint8_t {
                const double dx = x - 256.0, dy = y - 256.0;
                const double d = std::sqrt(dx * dx + dy * dy);
                double v = (255.0 - d * 1.5) / 16.0;
                v = std::clamp(std::floor(v) * 16.0, 0.0, 255.0);
                return static_cast<uint8_t>(v);
            };
            std::vector<std::vector<uint8_t>> tileStreams;
            for (int ty = 0; ty < 2; ++ty) {
                for (int tx = 0; tx < 2; ++tx) {
                    std::vector<uint8_t> raw(131072);
                    for (int y = 0; y < 256; ++y) {
                        for (int x = 0; x < 256; ++x) {
                            const uint8_t a = patternAt(tx * 256 + x, ty * 256 + y);
                            raw[static_cast<size_t>(y) * 256 + x] = a;
                            raw[65536 + static_cast<size_t>(y) * 256 + x] = static_cast<uint8_t>(255 - a);
                        }
                    }
                    uLongf bound = compressBound(static_cast<uLong>(raw.size()));
                    std::vector<uint8_t> comp(bound);
                    if (compress2(comp.data(), &bound, raw.data(),
                                  static_cast<uLong>(raw.size()), 9) == Z_OK) {
                        comp.resize(bound);
                        tileStreams.push_back(std::move(comp));
                    }
                }
            }
            bool tilesFit = tileStreams.size() == 4;
            for (const auto& ts : tileStreams) tilesFit = tilesFit && ts.size() < 3900;
            CHECK(tilesFit, "Synthetic CSP tiles compress into single grid cells");

            auto buildSut = [&](bool withGrid, const std::string& outPath) -> bool {
                const size_t S = 4096, RES = 100;
                std::vector<uint8_t> d2(140000, 0xAB);
                // Minimal preview PNG header (signature + IHDR 512x512) at the payload
                // start, mirroring real .layer files; the importer reads canvas size here.
                {
                    const uint8_t pngSig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
                    std::memcpy(d2.data(), pngSig, 8);
                    d2[11] = 13;
                    std::memcpy(d2.data() + 12, "IHDR", 4);
                    d2[16] = 0; d2[17] = 0; d2[18] = 2; d2[19] = 0; // width 512 BE
                    d2[20] = 0; d2[21] = 0; d2[22] = 2; d2[23] = 0; // height 512 BE
                    d2[24] = 8;
                    d2[25] = 6;
                }
                if (withGrid) {
                    for (size_t p = RES, v = 20; p + 4 <= d2.size(); p += S, ++v) {
                        d2[p] = 0; d2[p + 1] = 0;
                        d2[p + 2] = static_cast<uint8_t>(v >> 8);
                        d2[p + 3] = static_cast<uint8_t>(v);
                    }
                    size_t at = RES + 100;
                    for (const auto& ts : tileStreams) {
                        if (at + ts.size() >= d2.size()) return false;
                        std::memcpy(d2.data() + at, ts.data(), ts.size());
                        at += 12288;
                    }
                }
                // C2F envelope: sig + HEAD + dATA(dummy) + dATA(d2) + TAIL.
                std::vector<uint8_t> layer = {0x89, 'C', '2', 'F', 0x0D, 0x0A, 0x1A, 0x0A};
                auto chunk = [&](const char* type, const std::vector<uint8_t>& payload) {
                    const uint32_t len = static_cast<uint32_t>(payload.size());
                    for (int i = 0; i < 4; ++i) layer.push_back(static_cast<uint8_t>(len >> (8 * i)));
                    for (int i = 0; i < 4; ++i) layer.push_back(static_cast<uint8_t>(type[i]));
                    layer.insert(layer.end(), payload.begin(), payload.end());
                    layer.insert(layer.end(), 4, 0); // CRC (parser ignores it)
                };
                chunk("HEAD", {});
                chunk("dATA", std::vector<uint8_t>(16, 1));
                chunk("dATA", d2);
                chunk("TAIL", {});
                // Thumbnail PNG (64x64 sampling of the same pattern).
                std::vector<uint8_t> thumbPx(64u * 64u * 4u, 255);
                for (int y = 0; y < 64; ++y) {
                    for (int x = 0; x < 64; ++x) {
                        thumbPx[(static_cast<size_t>(y) * 64 + x) * 4 + 3] = patternAt(x * 8 + 4, y * 8 + 4);
                    }
                }
                const std::string thumbPath = (tmpDir / "csp_thumb.png").string();
                if (stbi_write_png(thumbPath.c_str(), 64, 64, 4, thumbPx.data(), 64 * 4) == 0) return false;
                const std::vector<uint8_t> thumbBytes = readAllBytes(thumbPath);
                // TAR with thumbnail + layer entries.
                std::vector<uint8_t> tar;
                auto addEntry = [&](const char* name, const std::vector<uint8_t>& data) {
                    std::vector<uint8_t> hdr(512, 0);
                    std::memcpy(hdr.data(), name, std::strlen(name));
                    char octal[12];
                    std::snprintf(octal, sizeof(octal), "%011o", static_cast<unsigned>(data.size()));
                    std::memcpy(hdr.data() + 124, octal, 11);
                    hdr[156] = '0';
                    tar.insert(tar.end(), hdr.begin(), hdr.end());
                    tar.insert(tar.end(), data.begin(), data.end());
                    while (tar.size() % 512 != 0) tar.push_back(0);
                };
                addEntry("thumbnail/thumbnail.png", thumbBytes);
                addEntry("data/material_0.layer", layer);
                tar.insert(tar.end(), 1024, 0);
                // SQLite container via the system winsqlite3 (same DLL the importer uses).
                HMODULE lib = LoadLibraryA("winsqlite3.dll");
                if (!lib) lib = LoadLibraryA("sqlite3.dll");
                if (!lib) return false;
                using OpenFn = int(*)(const char*, void**, int, const char*);
                using ExecFn = int(*)(void*, const char*, void*, void*, char**);
                using PrepareFn = int(*)(void*, const char*, int, void**, const char**);
                using BindBlobFn = int(*)(void*, int, const void*, int, void*);
                using BindDoubleFn = int(*)(void*, int, double);
                using StepFn = int(*)(void*);
                using FinalizeFn = int(*)(void*);
                using CloseFn = int(*)(void*);
                auto openFn = reinterpret_cast<OpenFn>(reinterpret_cast<void*>(GetProcAddress(lib, "sqlite3_open_v2")));
                auto execFn = reinterpret_cast<ExecFn>(reinterpret_cast<void*>(GetProcAddress(lib, "sqlite3_exec")));
                auto prepareFn = reinterpret_cast<PrepareFn>(reinterpret_cast<void*>(GetProcAddress(lib, "sqlite3_prepare_v2")));
                auto bindBlobFn = reinterpret_cast<BindBlobFn>(reinterpret_cast<void*>(GetProcAddress(lib, "sqlite3_bind_blob")));
                auto bindDoubleFn = reinterpret_cast<BindDoubleFn>(reinterpret_cast<void*>(GetProcAddress(lib, "sqlite3_bind_double")));
                auto stepFn = reinterpret_cast<StepFn>(reinterpret_cast<void*>(GetProcAddress(lib, "sqlite3_step")));
                auto finalizeFn = reinterpret_cast<FinalizeFn>(reinterpret_cast<void*>(GetProcAddress(lib, "sqlite3_finalize")));
                auto closeFn = reinterpret_cast<CloseFn>(reinterpret_cast<void*>(GetProcAddress(lib, "sqlite3_close")));
                if (!openFn || !execFn || !prepareFn || !bindBlobFn || !bindDoubleFn || !stepFn || !finalizeFn || !closeFn) {
                    FreeLibrary(lib);
                    return false;
                }
                void* db = nullptr;
                if (openFn(outPath.c_str(), &db, 0x00000006, nullptr) != 0 || !db) { FreeLibrary(lib); return false; }
                auto execSql = [&](const char* sql) {
                    return execFn(db, sql, nullptr, nullptr, nullptr) == 0;
                };
                bool ok = execSql("CREATE TABLE Node(_PW_ID INTEGER PRIMARY KEY, NodeName TEXT, NodeVariantID INTEGER);") &&
                          execSql("CREATE TABLE Variant(_PW_ID INTEGER PRIMARY KEY, VariantID INTEGER, BrushSize REAL, BrushInterval REAL, "
                                  "Opacity REAL, BrushFlow REAL, BrushHardness REAL, BrushRotation REAL, "
                                  "BrushRotationRandomScale REAL, BrushBlur REAL, BrushThickness REAL, "
                                  "BrushUsePatternImage REAL, BrushPatternImageArray BLOB, "
                                  "BrushBlendPatternByDarken REAL, BrushSizeEffector BLOB, BrushOpacityEffector BLOB, "
                                  "BrushFlowEffector BLOB, BrushRotationEffector REAL, BrushPatternOrderType REAL, "
                                  "BrushPatternReverseHorizontal REAL, BrushPatternReverseVertical REAL, "
                                  "BrushUseIn REAL, BrushInLength REAL, BrushInLengthUnit REAL, BrushInRatio REAL, BrushSizeUnit REAL, "
                                  "BrushUseOut REAL, BrushOutLength REAL, BrushOutLengthUnit REAL, BrushOutRatio REAL);") &&
                          execSql("CREATE TABLE MaterialFile(_PW_ID INTEGER PRIMARY KEY, FileData BLOB, CatalogPath TEXT);") &&
                          execSql("INSERT INTO Node VALUES(1,'SyntheticCSP',1);");
                if (ok) {
                    void* stmt = nullptr;
                    ok = prepareFn(db, "INSERT INTO Variant VALUES(1,1,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?);;", -1, &stmt, nullptr) == 0 && stmt;
                    if (ok) {
                        const double vals[] = {100.0, 10.0, 100.0, 100.0, 100.0, 0.0, 0.0, 0.0, 100.0, 0.0};
                        for (int i = 0; i < 10; ++i) bindDoubleFn(stmt, i + 1, vals[i]);
                        bindBlobFn(stmt, 11, nullptr, 0, reinterpret_cast<void*>(static_cast<intptr_t>(-1)));
                        bindDoubleFn(stmt, 12, 0.0);
                        bindBlobFn(stmt, 13, nullptr, 0, reinterpret_cast<void*>(static_cast<intptr_t>(-1)));
                        bindBlobFn(stmt, 14, nullptr, 0, reinterpret_cast<void*>(static_cast<intptr_t>(-1)));
                        bindBlobFn(stmt, 15, nullptr, 0, reinterpret_cast<void*>(static_cast<intptr_t>(-1)));
                        // RotationEffector 64 = stroke-direction controller; OrderType 3 random;
                        // In taper on, 20px at 30%.
                        const double extra[] = {64.0, 3.0, 0.0, 0.0, 1.0, 20.0, 0.0, 30.0, 0.0, 1.0, 25.0, 0.0, 40.0};
                        for (int i = 0; i < 13; ++i) bindDoubleFn(stmt, 16 + i, extra[i]);
                        ok = stepFn(stmt) == 101;
                        finalizeFn(stmt);
                    }
                }
                if (ok) {
                    void* stmt = nullptr;
                    ok = prepareFn(db, "INSERT INTO MaterialFile VALUES(1,?,'0123456789abcdef0123456789abcdefABCD');",
                                   -1, &stmt, nullptr) == 0 && stmt;
                    if (ok) {
                        bindBlobFn(stmt, 1, tar.data(), static_cast<int>(tar.size()),
                                   reinterpret_cast<void*>(static_cast<intptr_t>(-1)));
                        ok = stepFn(stmt) == 101;
                        finalizeFn(stmt);
                    }
                }
                closeFn(db);
                FreeLibrary(lib);
                return ok;
            };

            if (tilesFit) {
                const std::string fullPath = (tmpDir / "fullres.sut").string();
                CHECK(buildSut(true, fullPath), "Synthetic full-res SUT built");
                auto fullBrushes = canvas::features::importBrushFile(fullPath);
                CHECK(fullBrushes.size() == 1 && fullBrushes[0].settings.customTip &&
                      fullBrushes[0].settings.customTip->width == 512 &&
                      fullBrushes[0].settings.customTip->height == 512,
                      "CSP full-res tile tip reconstructs at 512x512");
                if (!fullBrushes.empty() && fullBrushes[0].settings.customTip &&
                    fullBrushes[0].settings.customTip->width == 512) {
                    const auto& tip = fullBrushes[0].settings.customTip;
                    CHECK(tip->alpha[static_cast<size_t>(256) * 512 + 256] > 200,
                          "Full-res tip center is opaque");
                    CHECK(tip->alpha[0] == 0, "Full-res tip corner is transparent");
                }
                if (!fullBrushes.empty()) {
                    const BrushSettings& fs2 = fullBrushes[0].settings;
                    CHECK(std::abs(fs2.directionRotation - 1.0f) < 0.001f,
                          "CSP rotation effector 0x40 maps to stroke-direction following");
                    CHECK(std::abs(fs2.taperInPx - 20.0f) < 0.01f && std::abs(fs2.taperRatio - 0.3f) < 0.001f,
                          "CSP In taper maps to start taper length/ratio");
                    CHECK(std::abs(fs2.taperOutPx - 25.0f) < 0.01f && std::abs(fs2.taperOutRatio - 0.4f) < 0.001f,
                          "CSP Out taper maps to end taper length/ratio");
                    CHECK(std::abs(fs2.pressureGamma - 1.0f) < 0.001f,
                          "CSP imported brushes use authored linear pressure response (gamma 1)");
                }
                const std::string thumbPath2 = (tmpDir / "thumbonly.sut").string();
                CHECK(buildSut(false, thumbPath2), "Synthetic thumbnail-only SUT built");
                auto thumbBrushes = canvas::features::importBrushFile(thumbPath2);
                CHECK(thumbBrushes.size() == 1 && thumbBrushes[0].settings.customTip &&
                      thumbBrushes[0].settings.customTip->width == 64,
                      "CSP import falls back to thumbnail without tile grid");
            }
        }
#endif

        // Procreate .brush import (real-file test, skipped when the sample is absent).
        {
            const std::string proPath = R"(C:\Users\Shento\Downloads\Ballpoint_Pen.brush)";
            if (fs::exists(proPath)) {
                auto pro = canvas::features::importBrushFile(proPath);
                CHECK(pro.size() == 1, "Procreate .brush imports one brush");
                if (!pro.empty()) {
                    CHECK(pro[0].name == "Ballpoint Pen", "Procreate brush name from archive");
                    CHECK(pro[0].settings.texture && pro[0].settings.texture->valid(),
                          "Procreate grain becomes brush texture");
                    CHECK(pro[0].settings.pressureOpacity && !pro[0].settings.pressureSize,
                          "Procreate pressure opacity/size strengths mapped");
                    CHECK(pro[0].settings.size > 2.0f && pro[0].settings.size < 100.0f,
                          "Procreate paintSize maps to a pen-like size");
                    CHECK(pro[0].settings.blendByDarken,
                          "Procreate grain accumulation uses darken compensation");
                    CHECK(pro[0].settings.texture->tileH > 4000.0f &&
                          pro[0].settings.texture->tileH < 5000.0f,
                          "Texturized grain period is imageWidth*scale/sqrt(2) (4467px)");
                    CHECK(pro[0].settings.texture->width == 2048 && pro[0].settings.texture->height == 2048,
                          "Procreate grain kept at full authored resolution (2048x2048)");
                    CHECK(std::abs(pro[0].settings.directionRotation - 1.0f) < 0.001f,
                          "Procreate shapeRotation=1 maps to follow stroke direction");
                    CHECK(pro[0].settings.taperInPx > 10.0f && pro[0].settings.taperInPx < 30.0f &&
                          std::abs(pro[0].settings.taperRatio - 0.5539f) < 0.02f,
                          "Procreate start taper maps to length/ratio");
                    CHECK(pro[0].settings.taperOutPx > 10.0f && pro[0].settings.taperOutPx < 30.0f &&
                          std::abs(pro[0].settings.taperOutRatio - 0.5539f) < 0.02f,
                          "Procreate end taper maps to length/ratio");
                }
            }
        }

        // Real CSP .sut samples (skipped when absent): full-resolution tips win over
        // the ~300px thumbnails, and rotation/taper controllers map as authored.
        {
            struct SutExpect { const char* file; float dirFollow; float randRot; float sizeLo; float sizeHi; };
            const SutExpect expects[] = {
                {R"(C:\Users\Shento\Downloads\test\Random cloud.sut)", 0.0f, 0.21f, 450.0f, 550.0f},
                {R"(C:\Users\Shento\Downloads\test\Soft cloud.sut)", 1.0f, 1.0f, 400.0f, 500.0f},
                {R"(C:\Users\Shento\Downloads\test\Spash cloud.sut)", 1.0f, 1.0f, 140.0f, 200.0f},
                {R"(C:\Users\Shento\Downloads\test\Tail cloud.sut)", 1.0f, 1.0f, 240.0f, 320.0f},
            };
            for (const auto& e : expects) {
                if (!fs::exists(e.file)) continue;
                auto sut = canvas::features::importBrushFile(e.file);
                CHECK(sut.size() == 1, "Real CSP .sut imports one brush");
                if (sut.empty()) continue;
                const BrushSettings& ss = sut[0].settings;
                const BrushTipBitmap* tip = ss.customTip ? ss.customTip.get()
                    : (!ss.customTips.empty() ? ss.customTips.front().get() : nullptr);
                CHECK(tip && tip->valid() && tip->width >= 1900,
                      "Real CSP tip reconstructed at full resolution (not the 300px thumbnail)");
                CHECK(std::abs(ss.directionRotation - e.dirFollow) < 0.001f,
                      "CSP BrushRotationEffector stroke-direction bit maps to direction following");
                CHECK(std::abs(ss.randomRotation - e.randRot) < 0.01f,
                      "CSP BrushRotationRandomScale maps to random rotation");
                CHECK(std::abs(ss.taperInPx - 20.0f) < 0.01f,
                      "CSP In taper length (20px) is imported");
                CHECK(std::abs(ss.taperOutPx - 20.0f) < 0.01f && std::abs(ss.taperOutRatio - 0.3f) < 0.001f,
                      "CSP Out taper length/ratio (20px, 30%) is imported");
                CHECK(ss.size >= e.sizeLo && ss.size <= e.sizeHi,
                      "CSP BrushSizeUnit 2 size is stored in 10px units (CSP-verified)");
            }
            // CSP 1.5-exported Ground.sut (when present): stored 30.0 unit-2 must map
            // to the 300.0px CSP itself displays for this brush.
            {
                const std::string groundPath = std::string(std::getenv("USERPROFILE")) + R"(\Documents\Ground.sut)";
                if (fs::exists(groundPath)) {
                    auto ground = canvas::features::importBrushFile(groundPath);
                    CHECK(!ground.empty() && std::abs(ground[0].settings.size - 300.0f) < 1.0f,
                          "CSP-exported Ground (stored 30 unit-2) imports at CSP-displayed 300px");
                }
            }
            // Bundled Photoshop ABR: texture + pen-pressure dynamics as authored.
            const std::string bpPath = fs::exists("assets/brushes/ballpoint_pen.abr")
                ? "assets/brushes/ballpoint_pen.abr" : "../assets/brushes/ballpoint_pen.abr";
            if (fs::exists(bpPath)) {
                auto bp = canvas::features::importBrushFile(bpPath);
                CHECK(!bp.empty(), "Bundled ballpoint ABR imports");
                if (!bp.empty()) {
                    CHECK(bp[0].settings.texture && bp[0].settings.texture->valid(),
                          "Ballpoint ABR paper texture imported");
                    CHECK(bp[0].settings.pressureSize && std::abs(bp[0].settings.pressureSizeMin - 0.66f) < 0.01f,
                          "Ballpoint ABR minimum diameter 66% maps to pressure size range");
                }
            }
        }

        // Pattern tips + per-dab random rotation (CSP brush-pattern behavior).
        {
            auto hardTip = std::make_shared<canvas::BrushTipBitmap>();
            hardTip->width = 32;
            hardTip->height = 32;
            hardTip->alpha.assign(32u * 32u, 0);
            for (int y = 8; y < 24; ++y) {
                for (int x = 8; x < 24; ++x) hardTip->alpha[static_cast<size_t>(y) * 32 + x] = 255;
            }
            auto softTip = canvas::features::brush_import_detail::blurTipAlpha(hardTip, 6);
            CHECK(softTip && softTip->width == 32 && softTip->height == 32,
                  "blurTipAlpha preserves tip dimensions");
            CHECK(softTip->alpha[static_cast<size_t>(8) * 32 + 16] < 255,
                  "blurTipAlpha softens a hard tip edge");
            CHECK(softTip->alpha[static_cast<size_t>(16) * 32 + 16] == 255,
                  "blurTipAlpha keeps the solid tip core");

            Document patternDoc;
            BrushEngine patternEngine;
            BrushSettings pbs;
            pbs.tip = BrushTipKind::SoftRound;
            pbs.customTips = {hardTip, softTip};
            pbs.randomRotation = 1.0f;
            pbs.size = 24.0f;
            pbs.opacity = 1.0f;
            pbs.flow = 1.0f;
            patternEngine.beginStroke({16.0f, 16.0f, 1.0f, 0.0f, 0.0f});
            patternEngine.stampDab(patternDoc.activeLayer().grid, pbs, 16.0f, 16.0f, 1.0f,
                                   0.0f, 0.0f, false, ClipRect{});
            CHECK(patternDoc.activeLayer().grid.getPixel(16, 16).a != 0,
                  "Pattern-tip brush with random rotation stamps pixels");
        }

        // Rotation controllers: stroke-direction following, barrel rotation, tilt
        // azimuth, start taper, and sequential pattern order. Asymmetric tip: only
        // the right half paints, so rotation moves the painted half predictably.
        {
            auto rightTip = std::make_shared<canvas::BrushTipBitmap>();
            rightTip->width = 32; rightTip->height = 32;
            rightTip->alpha.assign(32u * 32u, 0);
            for (int y = 0; y < 32; ++y)
                for (int x = 16; x < 32; ++x) rightTip->alpha[static_cast<size_t>(y) * 32 + x] = 255;
            auto alphaAt = [](Document& d, int x, int y) {
                float r, g, b, a;
                d.activeLayer().grid.getPixel(x, y).toLinear(r, g, b, a);
                return a;
            };
            auto baseSettings = [&]() {
                BrushSettings bs;
                bs.tip = BrushTipKind::SoftRound;
                bs.customTip = rightTip;
                bs.size = 32.0f; bs.spacing = 1.0f;
                bs.opacity = 1.0f; bs.flow = 1.0f;
                bs.pressureSize = false; bs.pressureOpacity = false;
                bs.stabilizer = 0.0f;
                return bs;
            };

            // Angle resolution precedence (unit level).
            {
                BrushSettings bs = baseSettings();
                bs.directionRotation = 1.0f;
                const float down = BrushEngine::effectiveAngleRad(bs, 0.0f, 0.0f, 1.5707963f);
                CHECK(std::abs(down - 1.5707963f) < 0.001f,
                      "Direction following rotates by the stroke direction");
                bs.barrelAngle = true;
                const float barrel = BrushEngine::effectiveAngleRad(bs, 0.0f, 0.0f, 1.5707963f, 0.0f, 0.5f, true);
                CHECK(std::abs(barrel - 0.5f) < 0.001f,
                      "Barrel rotation wins over direction following");
                bs.tiltAngle = true;
                const float tilt = BrushEngine::effectiveAngleRad(bs, 0.0f, 1.0f, 0.0f, 0.0f, 0.5f, true);
                CHECK(std::abs(tilt - 1.5707963f) < 0.001f,
                      "Tilt azimuth wins over barrel and direction");
            }

            // Stamp level: moving down with direction following turns the right-half
            // tip into the bottom half.
            {
                Document doc;
                BrushEngine eng;
                BrushSettings bs = baseSettings();
                bs.directionRotation = 1.0f;
                eng.beginStroke({100.0f, 100.0f, 1.0f, 0.0f, 0.0f});
                eng.strokeTo(doc.activeLayer().grid, bs, {100.0f, 170.0f, 1.0f, 0.0f, 0.0f}, false, ClipRect{});
                eng.endStroke();
                CHECK(alphaAt(doc, 92, 140) > 0.1f,
                      "Direction-followed stamp paints below-left of travel axis");
                CHECK(alphaAt(doc, 108, 124) < 0.01f,
                      "Direction-followed stamp does not paint the unrotated right half");

                Document ctrl;
                BrushEngine eng2;
                BrushSettings cs = baseSettings();
                eng2.beginStroke({100.0f, 100.0f, 1.0f, 0.0f, 0.0f});
                eng2.strokeTo(ctrl.activeLayer().grid, cs, {100.0f, 170.0f, 1.0f, 0.0f, 0.0f}, false, ClipRect{});
                eng2.endStroke();
                CHECK(alphaAt(ctrl, 92, 140) < 0.01f && alphaAt(ctrl, 108, 124) > 0.1f,
                      "Static brush keeps the right-half tip unrotated (control)");
            }

            // Barrel rotation and tilt azimuth rotate a single stamp identically.
            {
                Document doc;
                BrushEngine eng;
                BrushSettings bs = baseSettings();
                bs.barrelAngle = true;
                eng.beginStroke({100.0f, 100.0f, 1.0f, 0.0f, 0.0f});
                eng.stampDab(doc.activeLayer().grid, bs, 100.0f, 100.0f, 1.0f, 0.0f, 0.0f,
                             false, ClipRect{}, nullptr, 1.5707963f, true);
                CHECK(alphaAt(doc, 92, 110) > 0.1f && alphaAt(doc, 110, 90) < 0.01f,
                      "Barrel-rotated stamp turns the right half to the bottom");

                Document doc2;
                BrushSettings ts = baseSettings();
                ts.tiltAngle = true;
                eng.beginStroke({100.0f, 100.0f, 1.0f, 0.0f, 1.0f});
                eng.stampDab(doc2.activeLayer().grid, ts, 100.0f, 100.0f, 1.0f, 0.0f, 1.0f, false, ClipRect{});
                CHECK(alphaAt(doc2, 92, 110) > 0.1f && alphaAt(doc2, 110, 90) < 0.01f,
                      "Tilt-azimuth stamp turns the right half to the bottom");
            }

            // Angle sweep by pressure: at p=0.5 (gamma 1) the tip turns a half turn,
            // so the right-half tip paints on the left.
            {
                Document doc;
                BrushEngine eng;
                BrushSettings bs = baseSettings();
                bs.angleSweep = 1;
                bs.pressureGamma = 1.0f;
                eng.beginStroke({100.0f, 100.0f, 0.5f, 0.0f, 0.0f});
                eng.stampDab(doc.activeLayer().grid, bs, 100.0f, 100.0f, 0.5f, 0.0f, 0.0f, false, ClipRect{});
                CHECK(alphaAt(doc, 92, 100) > 0.1f && alphaAt(doc, 108, 100) < 0.01f,
                      "Pressure-swept angle turns the right-half tip to the left at p=0.5");

                Document doc2;
                BrushSettings ws = baseSettings();
                ws.angleSweep = 2;
                eng.beginStroke({100.0f, 100.0f, 1.0f, 0.0f, 0.0f});
                eng.stampDab(doc2.activeLayer().grid, ws, 100.0f, 100.0f, 1.0f, 0.0f, 0.0f,
                             false, ClipRect{}, nullptr, 0.0f, false, 0.25f, true);
                CHECK(alphaAt(doc2, 92, 110) > 0.1f && alphaAt(doc2, 110, 90) < 0.01f,
                      "Wheel-swept angle turns the right-half tip down at wheel=0.25");
            }

            // Start taper: the first dabs of the stroke are much smaller.
            {
                Document doc;
                BrushEngine eng;
                BrushSettings bs;
                bs.tip = BrushTipKind::HardRound;
                bs.size = 40.0f; bs.spacing = 0.1f;
                bs.opacity = 1.0f; bs.flow = 1.0f;
                bs.pressureSize = false; bs.pressureOpacity = false;
                bs.stabilizer = 0.0f;
                bs.taperInPx = 200.0f; bs.taperRatio = 0.1f;
                eng.beginStroke({0.0f, 100.0f, 1.0f, 0.0f, 0.0f});
                for (int x = 20; x <= 300; x += 20)
                    eng.strokeTo(doc.activeLayer().grid, bs, {static_cast<float>(x), 100.0f, 1.0f, 0.0f, 0.0f}, false, ClipRect{});
                eng.endStroke();
                auto columnHeight = [&](int x) {
                    int count = 0;
                    for (int y = 60; y < 140; ++y) if (alphaAt(doc, x, y) > 0.1f) ++count;
                    return count;
                };
                CHECK(columnHeight(10) < columnHeight(250) * 0.5f,
                      "Start taper keeps early-stroke dabs small, full size later");
            }

            // End taper: the last dabs of the stroke shrink back down.
            {
                Document doc;
                BrushEngine eng;
                BrushSettings bs;
                bs.tip = BrushTipKind::HardRound;
                bs.size = 40.0f; bs.spacing = 0.1f;
                bs.opacity = 1.0f; bs.flow = 1.0f;
                bs.pressureSize = false; bs.pressureOpacity = false;
                bs.stabilizer = 0.0f;
                bs.taperOutPx = 200.0f; bs.taperOutRatio = 0.1f;
                eng.beginStroke({0.0f, 100.0f, 1.0f, 0.0f, 0.0f});
                for (int x = 20; x <= 300; x += 20)
                    eng.strokeTo(doc.activeLayer().grid, bs, {static_cast<float>(x), 100.0f, 1.0f, 0.0f, 0.0f}, false, ClipRect{});
                eng.endStroke();
                auto columnHeight = [&](int x) {
                    int count = 0;
                    for (int y = 60; y < 140; ++y) if (alphaAt(doc, x, y) > 0.1f) ++count;
                    return count;
                };
                CHECK(columnHeight(290) < columnHeight(100) * 0.5f,
                      "End taper keeps late-stroke dabs small, full size mid-stroke");
                CHECK(columnHeight(100) > 30,
                      "End taper does not shrink mid-stroke dabs");
            }

            // Dual brush: primary right-half tip plus dual left-half tip both paint.
            {
                auto leftTip2 = std::make_shared<canvas::BrushTipBitmap>();
                leftTip2->width = 32; leftTip2->height = 32;
                leftTip2->alpha.assign(32u * 32u, 0);
                for (int y = 0; y < 32; ++y)
                    for (int x = 0; x < 16; ++x) leftTip2->alpha[static_cast<size_t>(y) * 32 + x] = 255;
                Document doc;
                BrushEngine eng;
                BrushSettings bs = baseSettings();
                bs.dualTip = leftTip2;
                bs.dualSize = 32.0f;
                eng.beginStroke({100.0f, 100.0f, 1.0f, 0.0f, 0.0f});
                eng.stampDab(doc.activeLayer().grid, bs, 100.0f, 100.0f, 1.0f, 0.0f, 0.0f, false, ClipRect{});
                eng.endStroke();
                CHECK(alphaAt(doc, 108, 100) > 0.1f && alphaAt(doc, 92, 100) > 0.1f,
                      "Dual brush stamps primary and dual tips at the same centre");
            }

            // Sequential pattern order cycles tips in order; random is the default.
            {
                auto leftTip = std::make_shared<canvas::BrushTipBitmap>();
                leftTip->width = 32; leftTip->height = 32;
                leftTip->alpha.assign(32u * 32u, 0);
                for (int y = 0; y < 32; ++y)
                    for (int x = 0; x < 16; ++x) leftTip->alpha[static_cast<size_t>(y) * 32 + x] = 255;
                Document doc;
                BrushEngine eng;
                BrushSettings bs = baseSettings();
                bs.customTip = nullptr;
                bs.customTips = {leftTip, rightTip};
                bs.patternSequential = true;
                eng.beginStroke({50.0f, 50.0f, 1.0f, 0.0f, 0.0f});
                eng.stampDab(doc.activeLayer().grid, bs, 50.0f, 50.0f, 1.0f, 0.0f, 0.0f, false, ClipRect{});
                eng.stampDab(doc.activeLayer().grid, bs, 150.0f, 50.0f, 1.0f, 0.0f, 0.0f, false, ClipRect{});
                eng.endStroke();
                CHECK(alphaAt(doc, 42, 50) > 0.1f && alphaAt(doc, 58, 50) < 0.01f,
                      "Sequential pattern: first dab uses first tip (left half)");
                CHECK(alphaAt(doc, 158, 50) > 0.1f && alphaAt(doc, 142, 50) < 0.01f,
                      "Sequential pattern: second dab uses second tip (right half)");
            }
        }

        // Custom tips stamp their full rectangle: corners outside the inscribed
        // circle must still paint (CSP pattern behavior).
        {
            auto fullTip = std::make_shared<canvas::BrushTipBitmap>();
            fullTip->width = 32;
            fullTip->height = 32;
            fullTip->alpha.assign(32u * 32u, 255);
            Document rectDoc;
            BrushEngine rectEngine;
            BrushSettings rbs;
            rbs.tip = BrushTipKind::SoftRound;
            rbs.customTip = fullTip;
            rbs.size = 32.0f;
            rbs.opacity = 1.0f;
            rbs.flow = 1.0f;
            rbs.angleDeg = 0.0f;
            rbs.roundness = 1.0f;
            rectEngine.beginStroke({16.0f, 16.0f, 1.0f, 0.0f, 0.0f});
            rectEngine.stampDab(rectDoc.activeLayer().grid, rbs, 16.0f, 16.0f, 1.0f,
                                0.0f, 0.0f, false, ClipRect{});
            // Pixel near the stamp square corner: normalized dist > 1 (outside the
            // inscribed circle) but inside the rectangle — painted only with
            // rectangular clipping.
            CHECK(rectDoc.activeLayer().grid.getPixel(3, 3).a != 0,
                  "Custom tip corner outside inscribed circle is stamped");
            CHECK(rectDoc.activeLayer().grid.getPixel(16, 16).a != 0,
                  "Custom tip center is stamped");
        }

        // BrushPatternImageArray order/weights and the remaining CSP brush parameters.
        {
            auto put32 = [](std::vector<uint8_t>& b, uint32_t v) {
                b.push_back(static_cast<uint8_t>(v >> 24));
                b.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
                b.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
                b.push_back(static_cast<uint8_t>(v & 0xFF));
            };
            auto putText = [&](std::vector<uint8_t>& b, const std::string& s) {
                put32(b, static_cast<uint32_t>(s.size() * 2));
                for (char c : s) {
                    b.push_back(static_cast<uint8_t>(c));
                    b.push_back(0);
                }
            };
            auto makeEntry = [&](const std::string& name, const std::string& uuid) {
                std::vector<uint8_t> e;
                put32(e, 0); // entry length placeholder
                putText(e, ".:00:00:" + uuid + ":data:material_0.layer");
                put32(e, 2);
                putText(e, name);
                put32(e, 1);
                putText(e, ".:00:00:" + uuid);
                put32(e, 0);
                const uint32_t len = static_cast<uint32_t>(e.size());
                e[0] = static_cast<uint8_t>(len >> 24);
                e[1] = static_cast<uint8_t>((len >> 16) & 0xFF);
                e[2] = static_cast<uint8_t>((len >> 8) & 0xFF);
                e[3] = static_cast<uint8_t>(len & 0xFF);
                return e;
            };
            const std::string uuidA = "aaaaaaaa-1111-2222-3333-444444444444";
            const std::string uuidB = "bbbbbbbb-5555-6666-7777-888888888888";
            std::vector<uint8_t> arr;
            put32(arr, 8);
            put32(arr, 3);
            for (const auto& e : {makeEntry("stretch", uuidA),
                                  makeEntry("puff", uuidB),
                                  makeEntry("stretch", uuidA)}) {
                arr.insert(arr.end(), e.begin(), e.end());
            }
            auto uuids = canvas::features::brush_import_detail::sutPatternUuids(arr);
            CHECK(uuids.size() == 3 && uuids[0] == uuidA && uuids[1] == uuidB &&
                  uuids[2] == uuidA,
                  "BrushPatternImageArray preserves order and duplicate pattern weights");

            BrushSettings pb;
            pb.tip = BrushTipKind::SoftRound;
            pb.size = 100.0f;
            pb.pressureSize = true;
            pb.pressureSizeMin = 0.5f;
            pb.pressureSizeMax = 1.0f;
            CHECK(std::abs(BrushEngine::effectiveBrushSize(pb, 0.0f) - 50.0f) < 0.5f,
                  "Pressure size minimum is honored");
            CHECK(std::abs(BrushEngine::effectiveBrushSize(pb, 1.0f) - 100.0f) < 0.5f,
                  "Pressure size maximum is honored");

            // Cursor dab outline must follow the same geometry stampDab paints.
            {
                std::vector<std::array<float, 2>> pts;
                auto outlineDiameter = [&](const BrushSettings& b, float p, float tx, float ty) {
                    return BrushEngine::dabOutline(b, p, tx, ty, 48, pts).diameter;
                };
                CHECK(std::abs(outlineDiameter(pb, 0.0f, 0.0f, 0.0f) - 50.0f) < 0.5f,
                      "Cursor outline uses pressure-sized diameter, not authored size");
                CHECK(std::abs(outlineDiameter(pb, 1.0f, 0.0f, 0.0f) - 100.0f) < 0.5f,
                      "Cursor outline reaches authored size at full pressure");

                BrushSettings pencil;
                pencil.tip = BrushTipKind::GraphitePencil;
                pencil.size = 100.0f;
                pencil.roundness = 1.0f;
                // Tilt widens the graphite dab (x2.4 at full tilt) and squashes it.
                CHECK(std::abs(outlineDiameter(pencil, 1.0f, 1.0f, 0.0f) - 240.0f) < 1.0f,
                      "Cursor outline reflects graphite tilt widening");
                auto tilted = BrushEngine::dabOutline(pencil, 1.0f, 1.0f, 0.0f, 48, pts);
                CHECK(std::abs(tilted.roundness - 0.53f) < 0.01f,
                      "Cursor outline reflects tilt-squashed pencil roundness");
                CHECK(std::abs(tilted.angleRad) < 0.001f,
                      "Cursor outline follows tilt azimuth angle");
                // Rocky lobe edge extends past the nominal radius somewhere.
                float maxMag = 0.0f;
                for (const auto& q : pts) maxMag = std::max(maxMag, std::hypot(q[0], q[1]));
                CHECK(maxMag > tilted.diameter * 0.5f * 1.05f && maxMag < tilted.diameter * 0.5f * 1.45f,
                      "Cursor outline traces the graphite lobe edge");
                // Flat calligraphy is clamped by the engine cap, cursor included.
                BrushSettings flat;
                flat.tip = BrushTipKind::FlatCalligraphy;
                flat.size = 100.0f;
                flat.roundness = 1.0f;
                flat.pressureSize = false;
                auto flatOutline = BrushEngine::dabOutline(flat, 1.0f, 0.0f, 0.0f, 48, pts);
                CHECK(std::abs(flatOutline.roundness - 0.35f) < 0.001f,
                      "Cursor outline clamps flat calligraphy roundness like the stamp");

                // Custom tip: a circle inscribed in the tip square outlines at the
                // circle edge (~62% of the radius), not the stamp rectangle corner.
                auto circleTip = std::make_shared<BrushTipBitmap>();
                circleTip->width = 64;
                circleTip->height = 64;
                circleTip->alpha.assign(64 * 64, 0);
                for (int y = 0; y < 64; ++y) {
                    for (int x = 0; x < 64; ++x) {
                        const float dx = static_cast<float>(x) - 31.5f;
                        const float dy = static_cast<float>(y) - 31.5f;
                        if (dx * dx + dy * dy <= 20.0f * 20.0f) {
                            circleTip->alpha[static_cast<size_t>(y) * 64 + x] = 255;
                        }
                    }
                }
                BrushSettings roundTip;
                roundTip.tip = BrushTipKind::SoftRound;
                roundTip.customTip = circleTip;
                roundTip.size = 100.0f;
                roundTip.roundness = 1.0f;
                roundTip.pressureSize = false;
                BrushEngine::dabOutline(roundTip, 1.0f, 0.0f, 0.0f, 48, pts);
                CHECK(pts.size() == 48, "Custom-tip outline has the requested segments");
                const auto diag = pts[6]; // 45 degrees
                const float diagMag = std::hypot(diag[0], diag[1]);
                CHECK(diagMag > 26.0f && diagMag < 38.0f,
                      "Custom-tip cursor traces the alpha silhouette, not the stamp rectangle");
            }

            // Canvas direction -> screen direction must mirror/rotate with the view.
            {
                Camera cam;
                cam.rotation = 3.14159265f * 0.5f;
                Vec2 v = cam.canvasVectorToScreen({1.0f, 0.0f});
                CHECK(std::abs(v.x) < 0.001f && std::abs(v.y - 1.0f) < 0.001f,
                      "Cursor outline rotates with the canvas view");
                Camera flipped;
                flipped.flipX = true;
                Vec2 fv = flipped.canvasVectorToScreen({1.0f, 0.0f});
                CHECK(std::abs(fv.x + 1.0f) < 0.001f && std::abs(fv.y) < 0.001f,
                      "Cursor outline mirrors with the canvas flip");
            }

            // Sensitivity curve: piecewise-linear points replace the gamma curve when active.
            {
                BrushSettings cb;
                cb.pressureGamma = 1.8f;
                // Authored gamma/curve applies exactly; hand sensitivity lives in
                // the separate global pen calibration layer.
                CHECK(std::abs(BrushEngine::curvedPressure(cb, 0.5f) - std::pow(0.5f, 1.8f)) < 0.001f,
                      "Gamma curve applies exactly while sensitivity curve is inactive");
                cb.pressureCurveActive = true;
                for (int i = 0; i < 5; ++i) {
                    const float cx = i * 0.25f;
                    cb.pressureCurve[i][0] = cx;
                    cb.pressureCurve[i][1] = std::pow(cx, 1.3f);
                }
                CHECK(std::abs(BrushEngine::curvedPressure(cb, 0.5f) - std::pow(0.5f, 1.3f)) < 0.001f,
                      "Sensitivity curve point is honored exactly at p=0.5");
                CHECK(std::abs(BrushEngine::curvedPressure(cb, 0.3f) -
                               BrushEngine::evalPressureCurve(cb.pressureCurve, 0.3f)) < 0.001f,
                      "Sensitivity curve interpolates between points");
                CHECK(BrushEngine::curvedPressure(cb, 0.0f) == 0.0f &&
                      BrushEngine::curvedPressure(cb, 1.0f) == 1.0f,
                      "Sensitivity curve endpoints stay pinned");
            }

            // Light-press sensitivity (dialed down one notch from the old
            // response): normal handwriting pressure (~30% of tablet max) must
            // still land a substantial line, just a lighter one.
            {
                BrushSettings hb;
                hb.tip = BrushTipKind::SoftRound;
                hb.size = 100.0f;
                hb.pressureSize = true;
                hb.pressureSizeMin = 0.25f;
                hb.pressureSizeMax = 1.0f;
                hb.pressureCurveActive = true;
                for (int i = 0; i < 5; ++i) {
                    const float cx = i * 0.25f;
                    hb.pressureCurve[i][0] = cx;
                    hb.pressureCurve[i][1] = std::pow(cx, 0.65f); // bundled HB curve
                }
                CHECK(BrushEngine::curvedPressure(hb, 0.3f) > 0.44f && BrushEngine::curvedPressure(hb, 0.3f) < 0.48f,
                      "HB curve x^0.65 keeps ~46% effective pressure at a 30% touch");
                CHECK(BrushEngine::effectiveBrushSize(hb, 0.3f) > 55.0f,
                      "HB dab is over 55% size at a 30% touch, no hard press needed");
                CHECK(BrushEngine::effectiveBrushSize(hb, 1.0f) == 100.0f,
                      "HB dab still reaches authored size at full pressure");

                BrushSettings graphite;
                graphite.tip = BrushTipKind::GraphitePencil;
                graphite.size = 100.0f;
                graphite.pressureGamma = 0.7f;
                CHECK(BrushEngine::effectiveBrushSize(graphite, 0.0f) >= 29.0f,
                      "Graphite light-press size floor is 30% (dialed down a notch)");
                CHECK(BrushEngine::effectiveBrushSize(graphite, 0.3f) > 55.0f,
                      "Graphite dab is over 55% size at a 30% touch");
            }

            // Pen calibration: global raw->mapped pressure anchors + auto-fit.
            {
                PenCalibration identity;
                CHECK(std::abs(mapCalibratedPressure(identity, 0.3f) - 0.3f) < 0.001f,
                      "Uncalibrated mapping is identity");
                PenCalibration cal;
                cal.calibrated = true;
                cal.soft = 0.05f;
                cal.usual = 0.30f;
                cal.hard = 0.70f;
                CHECK(std::abs(mapCalibratedPressure(cal, 0.0f)) < 0.001f &&
                      std::abs(mapCalibratedPressure(cal, 0.05f) - 0.06f) < 0.001f &&
                      std::abs(mapCalibratedPressure(cal, 0.30f) - 0.38f) < 0.001f &&
                      std::abs(mapCalibratedPressure(cal, 0.70f) - 0.90f) < 0.001f &&
                      std::abs(mapCalibratedPressure(cal, 1.0f) - 1.0f) < 0.001f,
                      "Calibration anchors map soft/usual/hard to 6/38/90 percent");
                // Flat reset semantics: a default-constructed (uncalibrated) mapping
                // is a true identity line at every pressure.
                {
                    bool flat = true;
                    for (int i = 0; i <= 20; ++i) {
                        const float r = static_cast<float>(i) / 20.0f;
                        if (std::abs(mapCalibratedPressure(PenCalibration{}, r) - r) > 0.001f) flat = false;
                    }
                    CHECK(flat, "Reset calibration is a flat identity line");
                }
                // Convex upper segment: midway between usual and hard, the response
                // stays well below the linear midpoint (medium press != hard press).
                {
                    const float mid = mapCalibratedPressure(cal, 0.50f); // t=0.5 usual->hard
                    CHECK(mid > 0.38f && mid < 0.60f,
                          "Midway usual->hard stays below the linear midpoint (no early saturation)");
                }
                bool monotonic = true;
                float prev = -1.0f;
                for (int i = 0; i <= 100; ++i) {
                    const float m = mapCalibratedPressure(cal, static_cast<float>(i) / 100.0f);
                    if (m < prev - 1e-6f) monotonic = false;
                    prev = m;
                }
                CHECK(monotonic, "Calibration mapping stays monotonic across the range");
                CHECK(std::abs(penCalibrationGainAtUsual(cal) - 0.38f / 0.3f) < 0.001f,
                      "Gain at usual touch reports the sensitivity multiplier");
                CHECK(std::abs(pen_calibration_detail::averageOf({0.1f, 0.2f, 0.3f}, 0.0f) - 0.2f) < 0.001f,
                      "Stage average is the mean pressure drawn in that stage");
                CHECK(std::abs(pen_calibration_detail::trimmedMeanOf({0.0f, 0.2f, 0.2f, 0.2f, 0.9f}, 0.0f) - 0.2f) < 0.001f,
                      "Trimmed average ignores pen-down/up spikes at the ends");
                {
                    auto spiked = calibratePenFromSamples(
                        {0.05f, 0.05f, 0.06f, 0.05f, 0.95f, 0.05f, 0.06f},
                        {0.30f, 0.31f, 0.29f, 0.30f, 0.30f},
                        {0.70f, 0.72f, 0.68f, 0.71f, 0.70f});
                    CHECK(spiked.soft < 0.09f,
                          "Robust stage average rejects a wild spike mixed into soft samples");
                }

                auto fitted = calibratePenFromSamples(
                    {0.04f, 0.05f, 0.06f, 0.08f, 0.9f},
                    {0.28f, 0.30f, 0.31f, 0.33f, 0.29f},
                    {0.55f, 0.62f, 0.70f, 0.74f, 0.68f});
                CHECK(fitted.calibrated && fitted.soft < fitted.usual && fitted.usual < fitted.hard,
                      "Auto-calibration orders soft < usual < hard");
                CHECK(fitted.soft <= 0.10f && fitted.usual > 0.25f && fitted.usual < 0.38f &&
                      fitted.hard >= 0.55f,
                      "Auto-calibration recovers soft/usual/hard anchors from samples");
                auto degenerate = calibratePenFromSamples({}, {0.3f, 0.3f, 0.3f, 0.3f}, {0.3f, 0.3f, 0.3f});
                CHECK(degenerate.calibrated && degenerate.hard > degenerate.usual + 0.05f,
                      "Auto-calibration expands a usable spread from degenerate samples");
                auto empty = calibratePenFromSamples({}, {}, {});
                CHECK(empty.calibrated && empty.soft >= 0.01f && empty.soft < empty.usual &&
                      empty.usual < empty.hard && empty.hard <= 1.0f,
                      "Auto-calibration falls back to sane defaults when a stage is missing");

                // Persisted with the session state.
                AtelierSessionState session;
                session.penCalibration = cal;
                const std::string sessionPath = (tmpDir / "session.json").string();
                CHECK(saveAtelierSession(session, sessionPath), "Session state saves calibration");
                AtelierSessionState loaded;
                CHECK(loadAtelierSession(loaded, sessionPath) && loaded.penCalibration.calibrated &&
                      std::abs(loaded.penCalibration.usual - 0.30f) < 0.001f &&
                      std::abs(loaded.penCalibration.hard - 0.70f) < 0.001f,
                      "Calibration round-trips through the session state file");

                // Live refinement: too few samples = no change; anchors move
                // slowly toward the observed usage distribution; repeated
                // strokes converge and uncalibrated users ramp in gradually.
                {
                    PenCalibration start;
                    std::vector<float> few(50, 0.2f);
                    CHECK(penCalibrationNearlyEqual(refineCalibrationFromUsage(start, few), start),
                          "Live refinement waits for enough usage samples");

                    std::vector<float> usage;
                    for (int i = 0; i < 600; ++i) usage.push_back(0.12f + 0.001f * static_cast<float>(i % 200));
                    PenCalibration oneStep = refineCalibrationFromUsage(cal, usage);
                    CHECK(oneStep.calibrated && oneStep.strength == 1.0f &&
                          std::abs(oneStep.usual - cal.usual) <= 0.0201f,
                          "Live refinement rate-limits anchor movement per stroke");

                    PenCalibration live;
                    for (int stroke = 0; stroke < 300; ++stroke) {
                        live = refineCalibrationFromUsage(live, usage, 6000);
                    }
                    CHECK(live.calibrated && live.strength > 0.95f,
                          "Live learning activates and ramps strength to full with use");
                    const float mappedUsual = mapCalibratedPressure(live, live.usual);
                    CHECK(mappedUsual > 0.33f && mappedUsual < 0.43f,
                          "Live-refined usual touch converges to the 38% anchor (below mid-range)");
                    CHECK(live.soft < live.usual && live.usual < live.hard,
                          "Live-refined anchors stay ordered");
                }
            }

            // Frame picker sizes: paper/photo print math, canvas ratios,
            // saved-custom dedupe/clamping, and session persistence.
            {
                auto findPaper = [](const char* name) -> const PaperSpec* {
                    int n = 0;
                    const PaperSpec* specs = paperSpecs(n);
                    for (int i = 0; i < n; ++i) {
                        if (std::string(specs[i].name) == name) return &specs[i];
                    }
                    return nullptr;
                };
                const PaperSpec* a4 = findPaper("A4");
                CHECK(a4 != nullptr, "Paper sizes include A4");
                const FrameSizePreset a4at300 = paperFramePreset(*a4, 300, false);
                CHECK(a4at300.width == 2480 && a4at300.height == 3508,
                      "A4 at 300 DPI is 2480x3508");
                const FrameSizePreset a4at150 = paperFramePreset(*a4, 150, false);
                CHECK(a4at150.width == 1240 && a4at150.height == 1754,
                      "A4 at 150 DPI is 1240x1754");
                const FrameSizePreset a4Land = paperFramePreset(*a4, 300, true);
                CHECK(a4Land.width == 3508 && a4Land.height == 2480,
                      "Landscape swaps paper width and height");
                const PaperSpec* letter = findPaper("Letter");
                const FrameSizePreset letter300 = paperFramePreset(*letter, 300, false);
                CHECK(letter300.width == 2550 && letter300.height == 3300,
                      "Letter at 300 DPI is 2550x3300 (8.5x11in)");
                CHECK(findPaper("A6") && findPaper("A3") && findPaper("Tabloid"),
                      "Paper sizes include A6, A3, and Tabloid");
                CHECK(sanitizeFramePaperDpi(150) == 150 && sanitizeFramePaperDpi(72) == 300 &&
                          sanitizeFramePaperDpi(300) == 300,
                      "Only 150/300 DPI print sizes are offered");

                int photoCount = 0;
                const PhotoSpec* photos = photoSpecs(photoCount);
                CHECK(photoCount >= 4 && std::string(photos[0].name).find("4") != std::string::npos,
                      "Photo sizes start at 4x6");
                const FrameSizePreset photo46 = photoFramePreset(photos[0], 300, false);
                CHECK(photo46.width == 1200 && photo46.height == 1800,
                      "Photo 4x6 at 300 DPI is 1200x1800");
                const FrameSizePreset photo46Land = photoFramePreset(photos[0], 300, true);
                CHECK(photo46Land.width == 1800 && photo46Land.height == 1200,
                      "Landscape swaps photo width and height");

                int canvasCount = 0;
                const CanvasRatioSpec* canvases = canvasRatioSpecs(canvasCount);
                auto findCanvas = [&](const char* name) -> FrameSizePreset {
                    for (int i = 0; i < canvasCount; ++i) {
                        if (std::string(canvases[i].name) == name) return canvasFramePreset(canvases[i]);
                    }
                    return {};
                };
                const FrameSizePreset sq = findCanvas("Square 1:1");
                CHECK(sq.width == 3000 && sq.height == 3000, "Square canvas is 3000x3000");
                const FrameSizePreset p45 = findCanvas("Portrait 4:5");
                CHECK(p45.width == 2400 && p45.height == 3000, "Portrait 4:5 canvas is 2400x3000");
                const FrameSizePreset l169 = findCanvas("Landscape 16:9");
                CHECK(l169.width == 3000 && l169.height == 1688, "Landscape 16:9 canvas is 3000x1688");

                // Saved customs: add, dedupe by dimensions, clamp, remove.
                std::vector<FrameSizePreset> saved;
                CHECK(addCustomFrameSize(saved, makeCustomFrameSizePreset("Sketchbook", 4200, 2970)) &&
                          saved.size() == 1,
                      "Custom frame size saves");
                CHECK(!addCustomFrameSize(saved, makeCustomFrameSizePreset("Same size, other name", 4200, 2970)) &&
                          saved.size() == 1,
                      "Custom frame size dedupes by width x height");
                CHECK(addCustomFrameSize(saved, makeCustomFrameSizePreset("", 1, 99999)) &&
                          saved[1].width == kMinFrameSize && saved[1].height == kMaxFrameSize &&
                          saved[1].name.find("Custom") == 0,
                      "Custom frame size clamps to limits and gets a default name");
                CHECK(removeCustomFrameSize(saved, 0) && saved.size() == 1 &&
                          saved[0].width == kMinFrameSize,
                      "Custom frame size removes by index");
                CHECK(!removeCustomFrameSize(saved, 42), "Removing a missing custom size fails cleanly");

                // Saved customs and picker prefs round-trip through the session file.
                AtelierSessionState frameSession;
                frameSession.customFrameSizes = {{"Sketchbook", 4200, 2970}, {"Portrait study", 2550, 3300}};
                frameSession.framePaperDpi = 150;
                frameSession.framePaperLandscape = true;
                const std::string frameSessionPath = (tmpDir / "frame_session.json").string();
                CHECK(saveAtelierSession(frameSession, frameSessionPath), "Session saves custom frame sizes");
                AtelierSessionState frameLoaded;
                CHECK(loadAtelierSession(frameLoaded, frameSessionPath) &&
                          frameLoaded.customFrameSizes.size() == 2 &&
                          frameLoaded.customFrameSizes[0].name == "Sketchbook" &&
                          frameLoaded.customFrameSizes[0].width == 4200 &&
                          frameLoaded.customFrameSizes[0].height == 2970 &&
                          frameLoaded.customFrameSizes[1].name == "Portrait study" &&
                          frameLoaded.framePaperDpi == 150 && frameLoaded.framePaperLandscape,
                      "Custom frame sizes and picker prefs round-trip through the session file");
            }

            // Frame-tool grabbing: classifyFrameHit / hitTestFrame decide
            // whether a drag on the Frame tool moves a frame (inside),
            // resizes it (border), or creates a new one (off every frame).
            {
                Artboard ab;
                ab.x = 100; ab.y = 100; ab.width = 400; ab.height = 300; // spans x100..500, y100..400
                const float b = 8.0f;
                CHECK(classifyFrameHit(ab, 300, 250, b).kind == FrameHitKind::Inside,
                      "Point well inside a frame classifies as Inside (move)");
                const FrameHit left = classifyFrameHit(ab, 102, 250, b);
                CHECK(left.kind == FrameHitKind::Border && left.handleIdx == 7,
                      "Left edge classifies as Border handle 7 (resize)");
                const FrameHit top = classifyFrameHit(ab, 300, 101, b);
                CHECK(top.kind == FrameHitKind::Border && top.handleIdx == 1,
                      "Top edge classifies as Border handle 1 (resize)");
                const FrameHit tl = classifyFrameHit(ab, 101, 101, b);
                CHECK(tl.kind == FrameHitKind::Border && tl.handleIdx == 0,
                      "Top-left corner classifies as Border handle 0");
                const FrameHit br = classifyFrameHit(ab, 499, 399, b);
                CHECK(br.kind == FrameHitKind::Border && br.handleIdx == 4,
                      "Bottom-right corner classifies as Border handle 4");
                const FrameHit justOut = classifyFrameHit(ab, 95, 250, b);
                CHECK(justOut.kind == FrameHitKind::Border && justOut.handleIdx == 7,
                      "Point just outside within the border band still grabs the edge");
                CHECK(classifyFrameHit(ab, 91, 250, b).kind == FrameHitKind::None,
                      "Point beyond the border band misses the frame");
                CHECK(classifyFrameHit(ab, 0, 0, b).kind == FrameHitKind::None,
                      "Far point misses the frame");

                Artboard lower = ab;
                Artboard upper;
                upper.x = 200; upper.y = 150; upper.width = 400; upper.height = 300;
                const std::vector<Artboard> frames = {lower, upper};
                FrameHit hit;
                CHECK(hitTestFrame(frames, 300, 250, b, hit) == 1 &&
                          hit.kind == FrameHitKind::Inside,
                      "Overlapping frames: topmost (last created) wins inside");
                CHECK(hitTestFrame(frames, 150, 200, b, hit) == 0 &&
                          hit.kind == FrameHitKind::Inside,
                      "Point only in the lower frame hits the lower frame");
                CHECK(hitTestFrame(frames, 202, 250, b, hit) == 1 &&
                          hit.kind == FrameHitKind::Border && hit.handleIdx == 7,
                      "Border of the topmost frame wins over interior of the frame below");
                CHECK(hitTestFrame(frames, 50, 50, b, hit) == -1 &&
                          hit.kind == FrameHitKind::None,
                      "Point off every frame hits nothing (drag creates a new frame)");
                const std::vector<Artboard> noFrames;
                CHECK(hitTestFrame(noFrames, 300, 250, b, hit) == -1 &&
                          hit.kind == FrameHitKind::None,
                      "No frames: hit test misses cleanly");
            }

            // Frame background layers: solid fill under adopted content, moves
            // with the frame, refills on resize, and persists its flag.
            {
                auto pxIs = [](const RGBA16F& px, float r, float g, float b) {
                    float pr, pg, pb, pa;
                    px.toLinear(pr, pg, pb, pa);
                    return std::abs(pr - r) < 0.02f && std::abs(pg - g) < 0.02f &&
                           std::abs(pb - b) < 0.02f && pa > 0.99f;
                };
                Document fdoc;
                auto& fab = fdoc.addArtboard("Page", 100, 100, 300, 200); // x100..400, y100..300
                fdoc.activeLayer().grid.setPixel(150, 150, RGBA16F::fromLinear(1, 0, 0, 1));
                fdoc.adoptOverlappingLayersToFrame(fab);
                Layer* bg = addFrameBackgroundLayer(fdoc, fab, RGBA16F::fromLinear(0, 0, 1, 1));
                CHECK(bg && bg->isFrameBackground && bg->frameId == fab.id,
                      "Frame background layer is created, flagged, and owned by the frame");
                CHECK(pxIs(bg->grid.getPixel(100, 100), 0, 0, 1) &&
                          pxIs(bg->grid.getPixel(399, 299), 0, 0, 1) &&
                          pxIs(bg->grid.getPixel(250, 200), 0, 0, 1),
                      "Frame background fills the whole frame rect");
                CHECK(bg->grid.getPixel(99, 200).a == 0 && bg->grid.getPixel(400, 200).a == 0 &&
                          bg->grid.getPixel(250, 300).a == 0,
                      "Frame background stops exactly at the frame edges");
                size_t bgIdx = fdoc.layers().size(), contentIdx = fdoc.layers().size();
                for (size_t i = 0; i < fdoc.layers().size(); ++i) {
                    if (fdoc.layers()[i] && fdoc.layers()[i]->id == bg->id) bgIdx = i;
                    if (fdoc.layers()[i] && fdoc.layers()[i]->frameId == fab.id &&
                        !fdoc.layers()[i]->isFrameBackground) contentIdx = i;
                }
                CHECK(contentIdx < fdoc.layers().size() &&
                          pxIs(fdoc.layers()[contentIdx]->grid.getPixel(150, 150), 1, 0, 0),
                      "Adopted content pixels survive background creation");
                CHECK(bgIdx < contentIdx, "Frame background sits below the frame's content layers");
                CHECK(pxIs(fdoc.compositeGrid().getPixel(150, 150), 1, 0, 0),
                      "Composite shows adopted content on top of the background");
                const size_t layerCountBefore = fdoc.layers().size();
                CHECK(addFrameBackgroundLayer(fdoc, fab, RGBA16F::fromLinear(0, 1, 0, 1)) == bg &&
                          fdoc.layers().size() == layerCountBefore,
                      "Adding a background twice returns the existing layer");

                // Rect fill across a tile boundary on a scratch layer.
                Layer& scratch = fdoc.addLayer("Scratch");
                fillLayerRectWithColor(fdoc, scratch, 200, 200, 200, 200,
                                       RGBA16F::fromLinear(0, 1, 0, 1));
                CHECK(pxIs(scratch.grid.getPixel(255, 255), 0, 1, 0) &&
                          pxIs(scratch.grid.getPixel(256, 256), 0, 1, 0) &&
                          pxIs(scratch.grid.getPixel(399, 399), 0, 1, 0) &&
                          scratch.grid.getPixel(199, 255).a == 0 &&
                          scratch.grid.getPixel(400, 255).a == 0,
                      "Rect fill crosses tile boundaries and stops at its edges");

                // Moving the frame carries its background (and content) along.
                fdoc.translateFrameContents(fab.id, 50, 25);
                CHECK(pxIs(bg->grid.getPixel(150, 125), 0, 0, 1) &&
                          bg->grid.getPixel(100, 100).a == 0 &&
                          pxIs(fdoc.layers()[contentIdx]->grid.getPixel(200, 175), 1, 0, 0),
                      "Frame contents (including background) translate with a frame move");

                // Resizing the frame rect then refilling covers the new area
                // with the background's existing color.
                fab.x += 50; fab.y += 25; fab.width = 500; fab.height = 400;
                refillFrameBackground(fdoc, fab);
                CHECK(pxIs(bg->grid.getPixel(649, 524), 0, 0, 1) &&
                          pxIs(bg->grid.getPixel(620, 500), 0, 0, 1),
                      "Background refill covers a grown frame with its current color");

                // The background flag, ownership, and pixels round-trip to disk.
                const std::string bgPath = (tmpDir / "frame_bg.icdraw").string();
                CHECK(saveProjectICDraw(fdoc, Camera{}, bgPath), "Project with frame background saves");
                Document loadedBg;
                Camera loadedCam;
                CHECK(loadProjectICDraw(loadedBg, loadedCam, bgPath) &&
                          loadedBg.artboards().size() == 1,
                      "Project with frame background loads");
                Layer* loadedBgLayer = findFrameBackgroundLayer(loadedBg, loadedBg.artboards()[0].id);
                CHECK(loadedBgLayer && pxIs(loadedBgLayer->grid.getPixel(200, 175), 0, 0, 1),
                      "Frame background layer, flag, and pixels survive save/load");
            }

            // Uniform 50% stabilization default.
            {
                BrushSettings fresh;
                CHECK(std::abs(fresh.stabilizer - 0.5f) < 0.001f,
                      "New brushes default to 50% stabilization");
            }

            auto centerAlpha = [](bool darken) {
                Document d;
                BrushEngine e;
                BrushSettings bs;
                bs.tip = BrushTipKind::SoftRound;
                bs.size = 40.0f;
                bs.spacing = 0.1f;
                bs.opacity = 1.0f;
                bs.flow = 1.0f;
                bs.blendByDarken = darken;
                e.beginStroke({20.0f, 20.0f, 1.0f, 0.0f, 0.0f});
                e.stampDab(d.activeLayer().grid, bs, 20.0f, 20.0f, 1.0f, 0.0f, 0.0f, false,
                           ClipRect{});
                return halfToFloat(d.activeLayer().grid.getPixel(20, 20).a);
            };
            CHECK(centerAlpha(true) < centerAlpha(false),
                  "Blend tips with darken avoids per-dab opacity buildup");
        }

        // Imported tip actually paints through the brush engine.
        Document brushDoc;
        BrushEngine brushEngine;
        BrushSettings bs = sutBrushes.empty() ? BrushSettings{} : sutBrushes[0].settings;
        bs.size = 32.0f;
        bs.opacity = 1.0f;
        bs.flow = 1.0f;
        brushEngine.beginStroke({16.0f, 16.0f, 1.0f, 0.0f, 0.0f});
        brushEngine.stampDab(brushDoc.activeLayer().grid, bs, 16.0f, 16.0f, 1.0f, 0.0f, 0.0f, false, ClipRect{});
        CHECK(brushDoc.activeLayer().grid.getPixel(20, 16).a != 0, "Imported brush tip stamps pixels");

        // Small-size downscale filtering: a 1px-stripe tip at brush size 4 must area-average
        // to ~50% gray instead of point-sampling into black/white strands.
        {
            auto stripeTip = std::make_shared<BrushTipBitmap>();
            stripeTip->width = 32;
            stripeTip->height = 32;
            stripeTip->alpha.resize(32u * 32u);
            for (int y = 0; y < 32; ++y)
                for (int x = 0; x < 32; ++x)
                    stripeTip->alpha[static_cast<size_t>(y) * 32 + x] = (x % 2 == 0) ? 255 : 0;
            Document smallDoc;
            BrushEngine smallEngine;
            BrushSettings sbs;
            sbs.tip = BrushTipKind::SoftRound;
            sbs.customTip = stripeTip;
            sbs.size = 4.0f;
            sbs.opacity = 1.0f;
            sbs.flow = 1.0f;
            smallEngine.beginStroke({16.0f, 16.0f, 1.0f, 0.0f, 0.0f});
            smallEngine.stampDab(smallDoc.activeLayer().grid, sbs, 16.0f, 16.0f, 1.0f, 0.0f, 0.0f, false, ClipRect{});
            const float centerA = halfToFloat(smallDoc.activeLayer().grid.getPixel(16, 16).a);
            CHECK(centerA > 0.25f && centerA < 0.75f,
                  "Small-size tip stamp area-averages instead of aliasing into strands");
        }

        // ABR texture pattern (patt section) + texture descriptor parameters.
        {
            auto putU32At = [](std::vector<uint8_t>& b, size_t pos, uint32_t v) {
                b[pos] = static_cast<uint8_t>(v >> 24);
                b[pos + 1] = static_cast<uint8_t>(v >> 16);
                b[pos + 2] = static_cast<uint8_t>(v >> 8);
                b[pos + 3] = static_cast<uint8_t>(v);
            };
            std::vector<uint8_t> patt;
            be32(patt, 0); // total length placeholder
            be32(patt, 1); // pattern count
            be32(patt, 3); // mode (RGB)
            be16(patt, 4); be16(patt, 4); // width/height (u16)
            be32(patt, 0); // name chars
            patt.push_back(4);
            for (char ch : {'g', 'u', 'i', 'd'}) patt.push_back(static_cast<uint8_t>(ch));
            be32(patt, 3); // mode again
            const size_t blockLenPos = patt.size();
            be32(patt, 0); // block length placeholder
            const size_t blockStart = patt.size();
            be16(patt, 0); be16(patt, 0); be32(patt, 0); // compression/reserved
            be32(patt, 4); be32(patt, 4); // width/height (u32)
            be32(patt, 24); be32(patt, 1); be32(patt, 16); be32(patt, 8);
            be32(patt, 0); be32(patt, 0); be32(patt, 4); be32(patt, 4); // bounds
            be16(patt, 8); patt.push_back(0);
            for (int y = 0; y < 4; ++y)
                for (int x = 0; x < 4; ++x) {
                    const uint8_t v = x < 2 ? 0 : 255;
                    patt.push_back(v); patt.push_back(v); patt.push_back(v);
                }
            putU32At(patt, blockLenPos, static_cast<uint32_t>(patt.size() - blockStart));
            putU32At(patt, 0, static_cast<uint32_t>(patt.size() - 4));

            auto putStr2 = [](std::vector<uint8_t>& b, const char* s) {
                while (*s) b.push_back(static_cast<uint8_t>(*s++));
            };
            auto putDbl2 = [&](std::vector<uint8_t>& b, double v) {
                uint64_t bits = 0;
                std::memcpy(&bits, &v, sizeof(bits));
                for (int i = 7; i >= 0; --i) b.push_back(static_cast<uint8_t>(bits >> (i * 8)));
            };
            std::vector<uint8_t> texDesc;
            putStr2(texDesc, "DmtrUntF#Pxl"); putDbl2(texDesc, 10.0);
            putStr2(texDesc, "useTexturebool"); texDesc.push_back(1);
            putStr2(texDesc, "textureDepthUntF#Prc"); putDbl2(texDesc, 100.0);
            putStr2(texDesc, "minimumDepthUntF#Prc"); putDbl2(texDesc, 0.0);
            putStr2(texDesc, "textureScaleUntF#Prc"); putDbl2(texDesc, 100.0);
            putStr2(texDesc, "textureBrightnesslong"); be32(texDesc, 0);
            putStr2(texDesc, "textureContrastlong"); be32(texDesc, 0);
            putStr2(texDesc, "textureBlendModeenum");
            be32(texDesc, 0); putStr2(texDesc, "BlnM"); be32(texDesc, 0); putStr2(texDesc, "Nrml");
            putStr2(texDesc, "IdntTEXT"); be32(texDesc, 5);
            for (char ch : {'g', 'u', 'i', 'd'}) { texDesc.push_back(0); texDesc.push_back(static_cast<uint8_t>(ch)); }
            texDesc.push_back(0); texDesc.push_back(0);
            putStr2(texDesc, "protectTexturebool"); texDesc.push_back(1);
            putStr2(texDesc, "InvTbool"); texDesc.push_back(0);

            std::vector<uint8_t> abrTex = abr;
            abrTex.insert(abrTex.end(), {'8', 'B', 'I', 'M', 'p', 'a', 't', 't'});
            be32(abrTex, static_cast<uint32_t>(patt.size()));
            abrTex.insert(abrTex.end(), patt.begin(), patt.end());
            abrTex.insert(abrTex.end(), {'8', 'B', 'I', 'M', 'd', 'e', 's', 'c'});
            be32(abrTex, static_cast<uint32_t>(texDesc.size()));
            abrTex.insert(abrTex.end(), texDesc.begin(), texDesc.end());
            std::string abrTexPath = (tmpDir / "tex.abr").string();
            { std::ofstream f(abrTexPath, std::ios::binary); f.write(reinterpret_cast<const char*>(abrTex.data()), abrTex.size()); }
            auto texBrushes = canvas::features::importBrushFile(abrTexPath);
            CHECK(texBrushes.size() == 1 && texBrushes[0].settings.texture &&
                  texBrushes[0].settings.texture->valid() &&
                  texBrushes[0].settings.texture->width == 4 &&
                  texBrushes[0].settings.texture->tileW == 4.0f &&
                  std::abs(texBrushes[0].settings.textureDepthPct - 100.0f) < 0.01f,
                  "ABR patt pattern + texture descriptor import onto brush settings");

            // Engine modulation: black pattern columns erase the dab, white keep it.
            if (!texBrushes.empty() && texBrushes[0].settings.texture) {
                Document texDoc;
                BrushEngine texEngine;
                BrushSettings tbs = texBrushes[0].settings;
                auto solidTip = std::make_shared<BrushTipBitmap>();
                solidTip->width = 4;
                solidTip->height = 4;
                solidTip->alpha.assign(16u, 255);
                tbs.customTip = solidTip;
                tbs.size = 32.0f;
                texEngine.beginStroke({16.0f, 16.0f, 1.0f, 0.0f, 0.0f});
                texEngine.stampDab(texDoc.activeLayer().grid, tbs, 16.0f, 16.0f, 1.0f, 0.0f, 0.0f,
                                   false, ClipRect{});
                const float darkA = halfToFloat(texDoc.activeLayer().grid.getPixel(16, 16).a);
                const float liteA = halfToFloat(texDoc.activeLayer().grid.getPixel(18, 16).a);
                CHECK(darkA < 0.1f && liteA > 0.8f,
                      "Texture pattern modulates dab alpha (black pattern = no ink)");
            }

            // Photoshop Height mode: result = clamp(12.5 * depth * dab - tex). At the
            // Ballpoint-style depth of 7% with a solid dab and mid-gray texture this is
            // still strong subtract-like grain, not a faint tint.
            auto solidTexBrush = [](uint8_t gray) {
                BrushSettings bs;
                bs.tip = BrushTipKind::SoftRound; // custom-tip engine path
                auto tip = std::make_shared<BrushTipBitmap>();
                tip->width = 4; tip->height = 4; tip->alpha.assign(16u, 255);
                bs.customTip = tip;
                auto tex = std::make_shared<BrushTextureBitmap>();
                tex->width = 1; tex->height = 1; tex->tileW = 1.0f; tex->tileH = 1.0f;
                tex->rgb = {gray, gray, gray};
                bs.texture = tex;
                bs.textureBlendMode = static_cast<int>(BrushTextureBlend::Height);
                bs.textureDepthPct = 7.0f;
                bs.size = 32.0f;
                bs.opacity = 1.0f;
                bs.flow = 1.0f;
                return bs;
            };
            {
                Document hDoc;
                BrushEngine hEngine;
                BrushSettings hbs = solidTexBrush(77); // tex ~= 0.302
                hEngine.beginStroke({16.0f, 16.0f, 1.0f, 0.0f, 0.0f});
                hEngine.stampDab(hDoc.activeLayer().grid, hbs, 16.0f, 16.0f, 1.0f, 0.0f, 0.0f,
                                 false, ClipRect{});
                const float hA = halfToFloat(hDoc.activeLayer().grid.getPixel(16, 16).a);
                // Photoshop Height: 12 * round255(0.07) * 1 - 0.302 = 0.847 - 0.302 = 0.545
                CHECK(hA > 0.45f && hA < 0.72f, "Height texture mode follows clamp(w*dab - tex) at depth 7%");

                Document wDoc;
                BrushSettings wbs = solidTexBrush(255);
                hEngine.beginStroke({16.0f, 16.0f, 1.0f, 0.0f, 0.0f});
                hEngine.stampDab(wDoc.activeLayer().grid, wbs, 16.0f, 16.0f, 1.0f, 0.0f, 0.0f,
                                 false, ClipRect{});
                CHECK(halfToFloat(wDoc.activeLayer().grid.getPixel(16, 16).a) < 0.05f,
                      "Height texture mode erases dab under white texture at depth 7%");

                // Depth dynamics (Photoshop scalar model): depth *= lerp(minimum, 1, cv).
                // At p=0.5 with min 16% / depth 7%, effective depth ~= 4.1% (w ~= 0.59), so
                // a mid-gray texture still subtracts visibly (alpha ~0.29 * effAlpha).
                Document dDoc;
                BrushSettings dbs = solidTexBrush(77);
                dbs.textureEachTip = true;
                dbs.textureDepthControl = 2;
                dbs.textureDepthPct = 7.0f;
                dbs.textureMinDepthPct = 16.0f;
                hEngine.beginStroke({16.0f, 16.0f, 0.5f, 0.0f, 0.0f});
                hEngine.stampDab(dDoc.activeLayer().grid, dbs, 16.0f, 16.0f, 0.5f, 0.0f, 0.0f,
                                 false, ClipRect{});
                const float dA = halfToFloat(dDoc.activeLayer().grid.getPixel(16, 16).a);
                // Expected ~0.09 (0.169 textured * 0.524 effAlpha); absolute-depth model
                // would give ~0.52, no-dynamics would give ~0.30 -- both excluded.
                CHECK(dA > 0.05f && dA < 0.3f,
                      "Texture depth dynamics scale depth by lerp(minimum, 1, pressure)");
            }
        }

        // Brush library persistence: tips, generated icon and settings round-trip.
        {
            const fs::path libDir = tmpDir / "brush_library";
            canvas::BrushLibraryEntry entry;
            entry.id = 7;
            entry.name = "Test cloud";
            entry.settings.size = 123.0f;
            entry.settings.spacing = 0.45f;
            entry.settings.randomRotation = 0.8f;
            entry.settings.sizeJitter = 0.2f;
            entry.settings.blendByDarken = true;
            auto libTip = std::make_shared<canvas::BrushTipBitmap>();
            libTip->width = 16;
            libTip->height = 16;
            libTip->alpha.assign(16u * 16u, 200);
            entry.settings.customTip = libTip;
            entry.settings.customTips = {libTip};
            auto libTex = std::make_shared<canvas::BrushTextureBitmap>();
            libTex->width = 2;
            libTex->height = 2;
            libTex->tileW = 17.0f;
            libTex->tileH = 17.0f;
            libTex->rgb.assign(12u, 128);
            entry.settings.texture = libTex;
            entry.settings.textureDepthPct = 42.0f;
            entry.settings.pressureCurveActive = true;
            entry.settings.pressureCurve[2][1] = 0.42f;

            CHECK(canvas::persistBrushFiles(libDir.string(), entry),
                  "Brush library writes tip and icon files");
            CHECK(!entry.iconFile.empty() && !entry.tipFiles.empty(),
                  "Brush library records icon and tip filenames");
            CHECK(fs::exists(libDir / entry.iconFile),
                  "Brush library icon exists on disk");
            CHECK(canvas::saveBrushLibrary(libDir.string(), {entry}),
                  "Brush library index saved");

            std::vector<canvas::BrushLibraryEntry> loaded;
            CHECK(canvas::loadBrushLibrary(libDir.string(), loaded) && loaded.size() == 1,
                  "Brush library index loaded");
            CHECK(!loaded.empty() && loaded[0].name == "Test cloud" &&
                  std::abs(loaded[0].settings.size - 123.0f) < 0.01f &&
                  std::abs(loaded[0].settings.spacing - 0.45f) < 0.001f &&
                  loaded[0].settings.blendByDarken,
                  "Brush library restores name and settings");
            CHECK(!loaded.empty() && loaded[0].settings.customTips.size() == 1 &&
                  loaded[0].settings.customTips[0]->width == 16,
                  "Brush library restores the tip bitmap");
            CHECK(!loaded.empty() && loaded[0].settings.texture &&
                  loaded[0].settings.texture->valid() &&
                  loaded[0].settings.texture->width == 2 &&
                  std::abs(loaded[0].settings.texture->tileW - 17.0f) < 0.01f &&
                  std::abs(loaded[0].settings.textureDepthPct - 42.0f) < 0.01f,
                  "Brush library restores the texture pattern and depth");
            CHECK(!loaded.empty() && loaded[0].settings.pressureCurveActive &&
                  std::abs(loaded[0].settings.pressureCurve[2][1] - 0.42f) < 0.001f,
                  "Brush library restores the pressure sensitivity curve");
        }

        // Straight-alpha round-trip: bright colored brush edges must not turn teal after reload.
        {
            Document alphaDoc;
            BrushSettings abs;
            abs.tip = BrushTipKind::SoftRound;
            abs.size = 40.0f;
            abs.opacity = 1.0f;
            abs.flow = 1.0f;
            abs.colorR = 0.03f;
            abs.colorG = 0.39f;
            abs.colorB = 1.0f;
            abs.pressureSize = false;
            abs.pressureOpacity = false;
            BrushEngine abe;
            abe.beginStroke({40.0f, 40.0f, 1.0f, 0.0f, 0.0f});
            abe.stampDab(alphaDoc.activeLayer().grid, abs, 40.0f, 40.0f, 1.0f, 0.0f, 0.0f,
                         false, ClipRect{});
            abe.endStroke();

            int edgeX = -1, edgeY = -1;
            for (int y = 0; y < 80 && edgeX < 0; ++y) {
                for (int x = 0; x < 80; ++x) {
                    const RGBA16F p = alphaDoc.activeLayer().grid.getPixel(x, y);
                    const float a = halfToFloat(p.a);
                    if (a > 0.25f && a < 0.75f) {
                        edgeX = x;
                        edgeY = y;
                        break;
                    }
                }
            }
            CHECK(edgeX >= 0, "brush produces a partial-alpha edge");

            const std::string alphaPath = (tmpDir / "alpha_roundtrip.icdraw").string();
            Camera alphaCam;
            CHECK(saveProjectICDraw(alphaDoc, alphaCam, alphaPath, nullptr),
                  "straight-alpha project saved");
            Document reloaded;
            Camera reloadedCam;
            CHECK(loadProjectICDraw(reloaded, reloadedCam, alphaPath, nullptr),
                  "straight-alpha project reloaded");
            if (edgeX >= 0 && !reloaded.layers().empty()) {
                const RGBA16F rp = reloaded.activeLayer().grid.getPixel(edgeX, edgeY);
                const float ra = halfToFloat(rp.a);
                const float rb = halfToFloat(rp.b);
                CHECK(ra > 0.2f && ra < 0.8f, "edge alpha survives reload");
                CHECK(rb > 0.9f, "bright brush edge stays blue after reload (no teal fringe)");
            }
        }

        fs::remove_all(tmpDir);
    }

    // 9. FreeType Text Layer + zstd .icdraw Save/Load + PNG8/PNG16/JPEG/WebP Export & Import
    {
        Document doc;
        doc.addArtboard("ExportBoard", 0, 0, 160, 96);
        auto& tl = doc.addLayer("Title");
        tl.textData.isTextLayer = true;
        tl.textData.text = "100x";
        tl.textData.x = 12.0f;
        tl.textData.y = 12.0f;
        tl.textData.fontSize = 40.0f;
        bool textOk = rasterizeTextLayer(tl);
        CHECK(textOk && tl.grid.tileCount() > 0, "FreeType text layer rasterizes glyphs into tiles");

        fs::path tmpDir = fs::temp_directory_path() / "infinite_canvas_tests";
        fs::create_directories(tmpDir);
        std::string projPath = (tmpDir / "test.icdraw").string();
        Camera saveCam; saveCam.x = 42.0f; saveCam.zoom = 1.5f;
        CHECK(atomicAutosaveICDraw(doc, saveCam, projPath), "Atomic zstd .icdraw save succeeds");

        Document loaded;
        Camera loadedCam;
        CHECK(loadProjectICDraw(loaded, loadedCam, projPath), "zstd .icdraw load succeeds");
        CHECK(loaded.layers().size() == doc.layers().size(), "Loaded layer count matches");
        CHECK(loaded.artboards().size() == 1 && std::abs(loadedCam.x - 42.0f) < 0.01f, "Loaded artboards & camera match");

        // Regression (v10 zoom dialect): a pre-v10 (v9) file must still load through
        // the zstd raster path and migrate its zoom (x0.55 legacy base). Simulate a
        // v9 file by patching the header version of a current save back to 9 (the
        // payload layout is unchanged); stored zoom was 1.5, so the loader must
        // report 1.5 * 0.55.
        {
            std::string v9Path = (tmpDir / "test_v9.icdraw").string();
            CHECK(saveProjectICDraw(doc, saveCam, v9Path), "Save project for v9-header regression");
            {
                std::fstream f(v9Path, std::ios::binary | std::ios::in | std::ios::out);
                CHECK(f.good(), "v9 regression file reopened for header patch");
                f.seekp(4);
                const uint32_t v9 = 9;
                f.write(reinterpret_cast<const char*>(&v9), sizeof(v9));
            }
            Document v9Loaded;
            Camera v9Cam;
            CHECK(loadProjectICDraw(v9Loaded, v9Cam, v9Path), "Pre-v10 (v9) project still loads");
            CHECK(v9Loaded.layers().size() == doc.layers().size(), "v9 project layer count matches");
            CHECK(std::abs(v9Cam.zoom - 1.5f * 0.55f) < 0.01f,
                  "Pre-v10 zoom migrates by the legacy 0.55 base");
            CHECK(std::abs(v9Cam.x - 42.0f) < 0.01f, "v9 project camera position matches");
        }

        std::string p8 = (tmpDir / "out8.png").string();
        std::string p16 = (tmpDir / "out16.png").string();
        std::string jpg = (tmpDir / "out.jpg").string();
        std::string webp = (tmpDir / "out.webp").string();
        CHECK(exportArtboardImage(loaded, 0, p8, ExportImageFormat::PNG8) && fs::file_size(p8) > 100, "PNG 8-bit export");
        CHECK(exportArtboardImage(loaded, 0, p16, ExportImageFormat::PNG16) && fs::file_size(p16) > 100, "PNG 16-bit export");
        CHECK(exportArtboardImage(loaded, 0, jpg, ExportImageFormat::JPEG) && fs::file_size(jpg) > 100, "JPEG export");
        CHECK(exportArtboardImage(loaded, 0, webp, ExportImageFormat::WebP) && fs::file_size(webp) > 50, "WebP export");

        CHECK(importImageAsLayer(loaded, p8, 0, 0), "PNG import as layer");
        CHECK(importImageAsLayer(loaded, webp, 0, 0), "WebP import as layer");

        // Regression: image layers must keep movable source/metadata across save + reopen
        {
            std::string imgProjPath = (tmpDir / "image_layer.icdraw").string();
            CHECK(saveProjectICDraw(loaded, loadedCam, imgProjPath), "Save project containing image layers");
            Document imgReloaded;
            Camera imgCam;
            CHECK(loadProjectICDraw(imgReloaded, imgCam, imgProjPath), "Reopen project containing image layers");
            CHECK(!imgReloaded.layers().empty() && imgReloaded.layers().back()->imageData.isImageLayer,
                  "Image layer stays an image layer after reopen");
            auto& imgLayer = *imgReloaded.layers().back();
            CHECK(imgLayer.imageData.srcW > 0 && imgLayer.imageData.srcH > 0 &&
                  imgLayer.imageData.srcRGBA.size() ==
                      static_cast<size_t>(imgLayer.imageData.srcW) * static_cast<size_t>(imgLayer.imageData.srcH) * 4u,
                  "Reopened image layer keeps source pixels");
            CHECK(imgLayer.imageData.width > 0.0f && imgLayer.imageData.height > 0.0f,
                  "Reopened image layer keeps its transform box");
            imgLayer.imageData.width *= 0.5f;
            imgLayer.imageData.height *= 0.5f;
            rasterizeImageLayer(imgLayer);
            CHECK(imgLayer.grid.tileCount() > 0, "Reopened image layer can still be transformed and rasterized");
        }

        // Regression: image transforms are undoable/redoable after reopening a project
        {
            auto& layer = *loaded.layers().back();
            const float ox = layer.imageData.x, oy = layer.imageData.y;
            const float ow = layer.imageData.width, oh = layer.imageData.height;
            const float nx = ox + 24.0f, ny = oy + 12.0f;
            layer.imageData.x = nx;
            layer.imageData.y = ny;
            rasterizeImageLayer(layer);
            loaded.recordImageTransform(layer.id, ox, oy, ow, oh, nx, ny, ow, oh);
            CHECK(loaded.undo(), "Image transform undo succeeds");
            CHECK(std::abs(loaded.layers().back()->imageData.x - ox) < 0.01f &&
                  std::abs(loaded.layers().back()->imageData.y - oy) < 0.01f,
                  "Undo restores the image transform box");
            CHECK(loaded.redo(), "Image transform redo succeeds");
            CHECK(std::abs(loaded.layers().back()->imageData.x - nx) < 0.01f,
                  "Redo reapplies the image transform box");
            CHECK(loaded.layers().back()->grid.tileCount() > 0, "Undo/redo image transform keeps pixels");
        }

        // Regression: layer add/delete are undoable/redoable
        {
            const size_t before = loaded.layers().size();
            loaded.addLayerRecorded("Undo Layer");
            CHECK(loaded.layers().size() == before + 1, "Recorded layer add creates a layer");
            CHECK(loaded.undo() && loaded.layers().size() == before, "Undo removes the added layer");
            CHECK(loaded.redo() && loaded.layers().size() == before + 1, "Redo restores the added layer");
            CHECK(loaded.deleteLayerRecorded(loaded.layers().size() - 1), "Recorded layer delete succeeds");
            CHECK(loaded.layers().size() == before, "Recorded delete removes the layer");
            CHECK(loaded.undo() && loaded.layers().size() == before + 1, "Undo restores the deleted layer");
            CHECK(loaded.redo() && loaded.layers().size() == before, "Redo removes the deleted layer again");
        }

        // Regression: the last (bottom/background) layer can be removed for real,
        // leaving a zero-layer document that still saves/loads and can grow again.
        {
            Document zd;
            auto& only = zd.activeLayer();
            only.grid.setPixel(3, 3, RGBA16F::fromLinear(1.0f, 0.0f, 0.0f, 1.0f));
            const uint64_t onlyId = only.id;
            CHECK(zd.deleteLayerRecorded(0), "Recorded delete removes the last layer");
            CHECK(zd.layers().empty(), "Deleting the last layer leaves zero layers");
            CHECK(!zd.hasActiveLayer() && zd.activeLayerPtr() == nullptr,
                  "No active layer in a zero-layer document");
            CHECK(zd.undo() && zd.layers().size() == 1 && zd.layers()[0]->id == onlyId &&
                  zd.layers()[0]->grid.getPixel(3, 3).a != 0,
                  "Undo restores the deleted last layer with its pixels");
            CHECK(zd.redo() && zd.layers().empty(), "Redo removes the last layer again");
            CHECK(!zd.deleteLayer(0), "Deleting from an empty document fails cleanly");
            CHECK(floodFill(zd, 0, 0, 1.0f, 1.0f, 1.0f, 1.0f) == 0,
                  "Flood fill on a zero-layer document is a no-op");
            BrushEngine zbe;
            BrushSettings zbs;
            rasterizeLine(zd, zbe, zbs, 0.0f, 0.0f, 10.0f, 10.0f);
            rasterizeRect(zd, zbe, zbs, 0.0f, 0.0f, 10.0f, 10.0f, true);
            rasterizeEllipse(zd, zbe, zbs, 0.0f, 0.0f, 10.0f, 10.0f, true);
            CHECK(zd.layers().empty(), "Shape tools on a zero-layer document create nothing");

            ProjectToolState zts;
            zts.valid = true;
            zts.showCanvasBg = false;
            const std::string zeroPath = (tmpDir / "zero_layers.icdraw").string();
            Camera zeroCam;
            CHECK(saveProjectICDraw(zd, zeroCam, zeroPath, &zts), "Zero-layer project saves");
            Document zr;
            Camera zrCam;
            ProjectToolState zrTs;
            CHECK(loadProjectICDraw(zr, zrCam, zeroPath, &zrTs), "Zero-layer project reloads");
            CHECK(zr.layers().empty(), "Zero-layer project reloads with zero layers");
            CHECK(zrTs.valid && !zrTs.showCanvasBg, "Removed background persists in tool state");

            auto& newLayer = zr.addLayer("Back Again");
            CHECK(zr.layers().size() == 1 && zr.hasActiveLayer() && zr.activeLayerPtr() == &newLayer,
                  "A layer can be added again after deleting the last one");
            zr.deleteOrClearLayer(0);
            CHECK(zr.layers().empty(), "deleteOrClearLayer removes the last layer too");
        }

        // Regression: duplicate layer (right-click menu) is a deep copy above the
        // original with a fresh id, recorded as one undoable step; deleting a
        // layer below the active one keeps the same layer active.
        {
            Document dd;
            dd.layers()[0]->name = "Base";
            dd.layers()[0]->grid.setPixel(7, 7, RGBA16F::fromLinear(0.0f, 1.0f, 0.0f, 1.0f));
            const uint64_t baseId = dd.layers()[0]->id;
            CHECK(dd.duplicateLayerRecorded(0), "Duplicate layer succeeds");
            CHECK(dd.layers().size() == 2, "Duplicate adds one layer");
            CHECK(dd.layers()[1]->name == "Base copy", "Duplicate is named '<name> copy'");
            CHECK(dd.layers()[1]->id != baseId, "Duplicate gets a fresh id");
            CHECK(dd.layers()[1]->grid.getPixel(7, 7).a != 0, "Duplicate carries the pixels");
            CHECK(dd.activeLayerIndex() == 1, "Duplicate becomes the active layer");
            dd.layers()[1]->grid.setPixel(7, 7, RGBA16F{});
            CHECK(dd.layers()[0]->grid.getPixel(7, 7).a != 0, "Editing the copy leaves the original intact");
            CHECK(dd.undo() && dd.layers().size() == 1, "Undo removes the duplicate");
            CHECK(dd.redo() && dd.layers().size() == 2 && dd.layers()[1]->name == "Base copy",
                  "Redo restores the duplicate");

            dd.setActiveLayerIndex(1);
            CHECK(dd.deleteLayer(0), "Delete below the active layer succeeds");
            CHECK(dd.layers().size() == 1 && dd.activeLayer().name == "Base copy",
                  "Active layer stays active when a layer below it is deleted");
            CHECK(!dd.duplicateLayerRecorded(99), "Duplicate out of range fails cleanly");
        }

        // Regression: deleting a frame that holds the only layer also leaves a
        // valid zero-layer document (no replacement layer is invented).
        {
            Document fd;
            auto& ab = fd.addArtboard("OnlyFrame", 0, 0, 128, 128);
            auto& fl = fd.activeLayer();
            fl.frameId = ab.id;
            fl.grid.setPixel(5, 5, RGBA16F::fromLinear(0.0f, 1.0f, 0.0f, 1.0f));
            CHECK(fd.deleteFrameRecorded(0), "Deleting the frame holding the last layer succeeds");
            CHECK(fd.layers().empty() && fd.artboards().empty(),
                  "Frame deletion can leave zero layers");
            CHECK(fd.undo() && fd.layers().size() == 1 && fd.artboards().size() == 1 &&
                  fd.layers()[0]->grid.getPixel(5, 5).a != 0,
                  "Undo of frame deletion restores the only layer");
            CHECK(fd.redo() && fd.layers().empty() && fd.artboards().empty(),
                  "Redo of frame deletion leaves zero layers again");
        }

        // Regression: clearActiveLayer (Background row clicked) deselects every
        // layer: tools no-op, delete preserves the none-selected state, and the
        // state round-trips through save/load until a layer is clicked again.
        {
            Document nd;
            nd.addLayer("Second");
            nd.clearActiveLayer();
            CHECK(!nd.hasActiveLayer() && nd.activeLayerPtr() == nullptr,
                  "-clearing the active layer leaves none selected");
            CHECK(floodFill(nd, 0, 0, 1.0f, 1.0f, 1.0f, 1.0f) == 0,
                  "Flood fill with no layer selected is a no-op");
            BrushEngine nbe;
            BrushSettings nbs;
            rasterizeLine(nd, nbe, nbs, 0.0f, 0.0f, 10.0f, 10.0f);
            CHECK(nd.layers()[0]->grid.tileCount() == 0 && nd.layers()[1]->grid.tileCount() == 0,
                  "Shape tools with no layer selected paint nothing");
            CHECK(!nd.deleteLayerRecorded(nd.activeLayerIndex()),
                  "Recorded delete with no layer selected fails cleanly");
            CHECK(nd.deleteLayer(0) && !nd.hasActiveLayer() && nd.layers().size() == 1,
                  "Deleting below a cleared selection keeps none selected");
            nd.setActiveLayerIndex(0);
            CHECK(nd.hasActiveLayer(), "Selecting a layer again restores the active layer");

            nd.clearActiveLayer();
            const std::string nonePath = (tmpDir / "none_selected.icdraw").string();
            Camera noneCam;
            CHECK(saveProjectICDraw(nd, noneCam, nonePath, nullptr), "None-selected project saves");
            Document nr;
            Camera nrCam;
            CHECK(loadProjectICDraw(nr, nrCam, nonePath, nullptr), "None-selected project reloads");
            CHECK(nr.layers().size() == 1 && !nr.hasActiveLayer(),
                  "None-selected state round-trips through save/load");
        }

        // Regression: frame transform and frame lifetime are undoable/redoable
        {
            Document fd;
            auto& ab = fd.addArtboard("UndoFrame", 0, 0, 128, 128);
            const uint64_t frameId = ab.id;
            auto& fl = fd.addLayer("Frame Content");
            fl.frameId = frameId;
            fl.grid.setPixel(5, 5, RGBA16F{floatToHalf(1.0f), floatToHalf(1.0f), floatToHalf(1.0f), floatToHalf(1.0f)});
            fd.recordFrameAdded(fd.artboards().size() - 1);
            CHECK(fd.undo(), "Undo of frame creation succeeds");
            CHECK(fd.artboards().empty(), "Undo removes the created frame");
            CHECK(fd.layers().size() == 2, "Undo keeps adopted frame contents");
            CHECK(fd.redo(), "Redo of frame creation succeeds");
            CHECK(fd.artboards().size() == 1, "Redo restores the created frame");
            CHECK(fd.layers().size() == 2, "Redo restores frame contents");
            CHECK(fd.layers().back()->frameId == frameId, "Redo re-adopts frame contents");

            const Artboard before = fd.artboards()[0];
            fd.artboards()[0].x += 40;
            fd.artboards()[0].y += 10;
            fd.translateFrameContents(fd.artboards()[0].id, 40, 10);
            fd.recordFrameTransform(fd.artboards()[0].id, before, fd.artboards()[0], 40, 10);
            auto frameLayer = [&]() -> Layer* {
                for (auto& l : fd.layers()) {
                    if (l->frameId == before.id) return l.get();
                }
                return nullptr;
            };
            CHECK(fd.undo(), "Frame transform undo succeeds");
            CHECK(fd.artboards()[0].x == before.x && fd.artboards()[0].y == before.y,
                  "Undo restores the frame rect");
            CHECK(frameLayer() && frameLayer()->grid.getPixel(5, 5).a != 0, "Undo moves frame contents back");
            CHECK(fd.redo(), "Frame transform redo succeeds");
            CHECK(fd.artboards()[0].x == before.x + 40, "Redo reapplies the frame rect");
            CHECK(frameLayer() && frameLayer()->grid.getPixel(45, 15).a != 0, "Redo moves frame contents forward");
        }

        // Regression F1: compositeGrid monotonic version after markAllCompositeDirty()
        uint64_t v1 = loaded.compositeGrid().getTile({0, 0})->version;
        loaded.activeLayer().opacity = 0.5f;
        loaded.markAllCompositeDirty();
        uint64_t v2 = loaded.compositeGrid().getTile({0, 0})->version;
        CHECK(v2 > v1, "Composite tile version increases monotonically after full dirty rebuild");

        // Regression F4: Post-load addLayer assigns unique ID and Undo works without collision
        auto& postLayer = loaded.addLayer("PostLoadLayer");
        uint64_t postId = postLayer.id;
        int idMatches = 0;
        for (const auto& l : loaded.layers()) if (l->id == postId) idMatches++;
        CHECK(idMatches == 1, "Post-load addLayer produces unique layer ID");

        // Regression F4: Corrupt .icdraw file does not wipe open document
        std::string corruptPath = (tmpDir / "corrupt.icdraw").string();
        { std::FILE* cf = std::fopen(corruptPath.c_str(), "wb"); std::fwrite("ICDR\x01\x00\x00\x00\xFF\xFF\xFF\xFF", 1, 12, cf); std::fclose(cf); }
        size_t beforeCount = loaded.layers().size();
        CHECK(!loadProjectICDraw(loaded, loadedCam, corruptPath), "Corrupt .icdraw cleanly rejected");
        CHECK(loaded.layers().size() == beforeCount, "Open document preserved on corrupt load");

        // Regression F6 + F8: Negative-coordinate strokeTo and near-target floodFill
        Document negDoc;
        BrushEngine negBe;
        BrushSettings negBs;
        negBs.size = 18.0f; negBs.opacity = 1.0f; negBs.flow = 1.0f; negBs.colorR = 0.5f; negBs.colorG = 0.5f; negBs.colorB = 0.5f;
        negBe.beginStroke({-300.0f, -300.0f, 0.6f, 0.0f, 0.0f});
        negBe.strokeTo(negDoc.activeLayer().grid, negBs, {-260.0f, -260.0f, 0.8f, 0.0f, 0.0f}, false, ClipRect{});
        CHECK(negDoc.activeLayer().grid.getPixel(-280, -280).a != 0, "Negative-coordinate strokeTo paints cleanly");
        size_t nearFilled = floodFill(negDoc, -280, -280, 0.52f, 0.50f, 0.50f, 1.0f, 0.08f, 64);
        CHECK(nearFilled > 0, "Near-target floodFill succeeds instead of silently exiting");

        // Regression R2 F1: Cold-evicted tiles still composite AND survive Undo/Redo losslessly
        {
            Document coldDoc(2, 10);
            BrushEngine cb;
            BrushSettings cbs;
            cbs.size = 16.0f; cbs.opacity = 1.0f; cbs.flow = 1.0f; cbs.colorR = 0.8f; cbs.colorG = 0.3f; cbs.colorB = 0.2f;
            coldDoc.beginTransaction("ColdStroke");
            for (int t = 0; t < 4; ++t) {
                cb.stampDab(coldDoc.activeLayer().grid, cbs, static_cast<float>(t * kTileSize + 32), 32.0f, 1.0f, 0.0f, 0.0f, false, ClipRect{},
                            [&](const TileKey& tk) { coldDoc.snapshotTileBeforeEdit(tk); });
            }
            coldDoc.commitTransaction();
            CHECK(coldDoc.activeLayer().grid.coldCount() >= 2, "Tiles spilled to cold store");
            coldDoc.markAllCompositeDirty();
            const SparseTileGrid& comp = coldDoc.compositeGrid();
            CHECK(comp.getPixel(32, 32).a != 0, "Cold-backed tile renders in compositeGrid");
            CHECK(coldDoc.undo(), "Undo with cold-backed tiles succeeds");
            CHECK(coldDoc.activeLayer().grid.getPixel(32, 32).a == 0, "Undo clears cold-backed tile");
            CHECK(coldDoc.redo(), "Redo restores cold-backed tile");
            CHECK(coldDoc.activeLayer().grid.getPixel(32, 32).a != 0, "Redo pixel intact after cold spill");
        }

        // Regression R2 F4: Malformed JSON manifest field types return false without throwing
        {
            std::string badTypePath = (tmpDir / "bad_types.icdraw").string();
            Document td; Camera tc;
            std::string badJson = "{\"version\":1,\"camera\":\"wrong\",\"layers\":123}";
            // Write valid header + zstd-compressed badJson
            size_t bnd = ZSTD_compressBound(badJson.size());
            std::vector<uint8_t> cb(bnd);
            size_t csz = ZSTD_compress(cb.data(), bnd, badJson.data(), badJson.size(), 1);
            std::FILE* bf = std::fopen(badTypePath.c_str(), "wb");
            uint32_t ver = 1, rawSz = static_cast<uint32_t>(badJson.size()), cmpSz = static_cast<uint32_t>(csz), tiles = 0;
            std::fwrite("ICDR", 1, 4, bf);
            std::fwrite(&ver, 4, 1, bf);
            std::fwrite(&rawSz, 4, 1, bf);
            std::fwrite(&cmpSz, 4, 1, bf);
            std::fwrite(cb.data(), 1, csz, bf);
            std::fwrite(&tiles, 4, 1, bf);
            std::fclose(bf);
            CHECK(!loadProjectICDraw(td, tc, badTypePath), "Malformed JSON field types rejected safely without throw");
        }

        // Live stroke feedback regression: second dab in same tile during open transaction updates compositeGrid immediately
        {
            Document liveDoc;
            BrushEngine liveBe;
            BrushSettings liveBs;
            liveBs.size = 16.0f; liveBs.opacity = 1.0f; liveBs.flow = 1.0f; liveBs.colorR = 0.9f; liveBs.colorG = 0.5f; liveBs.colorB = 0.1f;
            liveDoc.beginTransaction("LiveDrag");
            liveBe.stampDab(liveDoc.activeLayer().grid, liveBs, 20.0f, 20.0f, 1.0f, 0.0f, 0.0f, false, ClipRect{},
                            [&](const TileKey& tk) { liveDoc.snapshotTileBeforeEdit(tk); });
            (void)liveDoc.compositeGrid(); // Flush frame 1
            liveBe.stampDab(liveDoc.activeLayer().grid, liveBs, 80.0f, 80.0f, 1.0f, 0.0f, 0.0f, false, ClipRect{},
                            [&](const TileKey& tk) { liveDoc.snapshotTileBeforeEdit(tk); });
            const SparseTileGrid& frame2 = liveDoc.compositeGrid(); // Must reflect dab 2 BEFORE commitTransaction()
            CHECK(frame2.getPixel(80, 80).a != 0, "Second drag dab in same tile renders immediately before mouse release");
            liveDoc.commitTransaction();
        }

        // GraphitePencil paper-tooth texture & pressure-response check
        {
            SparseTileGrid lightGrid(8), heavyGrid(8);
            BrushEngine pe;
            BrushSettings pbs;
            pbs.tip = BrushTipKind::GraphitePencil;
            pbs.size = 24.0f; pbs.opacity = 1.0f; pbs.flow = 0.7f;
            pbs.colorR = 0.1f; pbs.colorG = 0.1f; pbs.colorB = 0.1f;
            pe.stampDab(lightGrid, pbs, 40.0f, 40.0f, 0.2f, 0.0f, 0.0f, false, ClipRect{});
            pe.stampDab(heavyGrid, pbs, 40.0f, 40.0f, 1.0f, 0.0f, 0.0f, false, ClipRect{});
            double sumLight = 0.0, sumHeavy = 0.0;
            bool hasVariation = false;
            float firstA = -1.0f;
            for (int y = 34; y <= 46; ++y) {
                for (int x = 34; x <= 46; ++x) {
                    float r, g, b, al, ah;
                    lightGrid.getPixel(x, y).toLinear(r, g, b, al);
                    heavyGrid.getPixel(x, y).toLinear(r, g, b, ah);
                    sumLight += al;
                    sumHeavy += ah;
                    if (firstA < 0.0f) firstA = ah;
                    else if (std::abs(ah - firstA) > 0.02f) hasVariation = true;
                }
            }
            CHECK(hasVariation, "GraphitePencil shows non-uniform world-space paper tooth");
            CHECK(sumHeavy > sumLight * 1.5, "GraphitePencil density increases significantly with pressure");

            // 3-level tonal sensitivity test on continuous HB Sketch strokes (p = 0.12, 0.45, 0.95)
            auto measureStrokeCenter = [&](float p, float& outAvg, float& outMax) {
                SparseTileGrid strokeGrid(8);
                BrushEngine se;
                BrushSettings hb; // Default 300-DPI HB Sketch
                se.beginStroke({0.0f, 0.0f, p, 0.0f, 0.0f});
                se.stampDab(strokeGrid, hb, 0.0f, 0.0f, p, 0.0f, 0.0f, false, ClipRect{});
                se.strokeTo(strokeGrid, hb, {80.0f, 0.0f, p, 0.0f, 0.0f}, false, ClipRect{});
                se.endStroke();
                double sum = 0.0;
                outMax = 0.0f;
                int count = 0;
                for (int x = 10; x <= 70; ++x) {
                    float r, g, b, a;
                    strokeGrid.getPixel(x, 0).toLinear(r, g, b, a);
                    sum += a;
                    outMax = std::max(outMax, a);
                    count++;
                }
                outAvg = static_cast<float>(sum / std::max(1, count));
            };

            float avgLight = 0.0f, maxLight = 0.0f;
            float avgMed = 0.0f,   maxMed = 0.0f;
            float avgHeavy = 0.0f, maxHeavy = 0.0f;
            measureStrokeCenter(0.12f, avgLight, maxLight);
            measureStrokeCenter(0.45f, avgMed,   maxMed);
            measureStrokeCenter(0.95f, avgHeavy, maxHeavy);
            CHECK(avgLight >= 0.03f && avgLight <= 0.45f, "Light (0.12) HB Sketch stroke is visible yet subtle (softened notch)");
            CHECK(avgMed > avgLight * 1.4f && avgMed < 0.88f, "Medium (0.45) HB Sketch stroke is distinct mid-tone");
            CHECK(avgHeavy > avgMed * 1.15f && maxHeavy >= 0.82f, "Heavy (0.95) HB Sketch stroke reaches rich dark");

            // Uniqueness check: HB Sketch, 6B Soft, and 0.5 Mech tips yield distinct pixel textures
            auto stampTipGrid = [&](BrushTipKind tk) {
                SparseTileGrid g(8);
                BrushEngine te;
                BrushSettings tbs;
                tbs.tip = tk; tbs.size = 20.0f; tbs.opacity = 1.0f; tbs.flow = 0.85f;
                te.beginStroke({0.0f, 0.0f, 0.7f, 0.0f, 0.0f});
                te.stampDab(g, tbs, 32.0f, 32.0f, 0.7f, 0.0f, 0.0f, false, ClipRect{});
                te.endStroke();
                return g;
            };
            SparseTileGrid gHB = stampTipGrid(BrushTipKind::GraphitePencil);
            SparseTileGrid g6B = stampTipGrid(BrushTipKind::Graphite6B);
            SparseTileGrid gMech = stampTipGrid(BrushTipKind::GraphiteMech);
            double diffHB6B = 0.0, diffHBMech = 0.0, diff6BMech = 0.0;
            for (int y = 20; y <= 44; ++y) {
                for (int x = 20; x <= 44; ++x) {
                    float r, g, b, a1, a2, a3;
                    gHB.getPixel(x, y).toLinear(r, g, b, a1);
                    g6B.getPixel(x, y).toLinear(r, g, b, a2);
                    gMech.getPixel(x, y).toLinear(r, g, b, a3);
                    diffHB6B += std::abs(a1 - a2);
                    diffHBMech += std::abs(a1 - a3);
                    diff6BMech += std::abs(a2 - a3);
                }
            }
            CHECK(diffHB6B > 1.0 && diffHBMech > 1.0 && diff6BMech > 1.0,
                  "Each pencil preset (HB, 6B, Mech) produces a unique brush texture");
        }

        // Ctrl+Space scrubby zoom anchor preservation check
        {
            Camera zcam;
            zcam.x = 120.0f; zcam.y = -40.0f; zcam.zoom = 1.0f;
            Vec2 vp{1440.0f, 900.0f};
            Vec2 anchor{520.0f, 380.0f};
            Vec2 canvasBefore = zcam.screenToCanvas(anchor, vp);
            zcam.zoomAtScreenPoint(std::pow(1.007f, 80.0f), anchor, vp);
            CHECK(zcam.zoom > 1.5f, "Positive horizontal drag zooms camera in");
            Vec2 canvasAfterIn = zcam.screenToCanvas(anchor, vp);
            CHECK(std::abs(canvasBefore.x - canvasAfterIn.x) < 0.05f &&
                  std::abs(canvasBefore.y - canvasAfterIn.y) < 0.05f,
                  "Scrubby zoom in preserves canvas point under anchor");
            zcam.zoomAtScreenPoint(std::pow(1.007f, -120.0f), anchor, vp);
            CHECK(zcam.zoom < 1.0f, "Negative horizontal drag zooms camera out");
            Vec2 canvasAfterOut = zcam.screenToCanvas(anchor, vp);
            CHECK(std::abs(canvasBefore.x - canvasAfterOut.x) < 0.05f &&
                  std::abs(canvasBefore.y - canvasAfterOut.y) < 0.05f,
                  "Scrubby zoom out preserves canvas point under anchor");
        }

        // Regression: a 2048x2048 image layer must save and reopen quickly (no lossless-WebP stall)
        {
            const int32_t w = 2048, h = 2048;
            std::vector<uint8_t> pixels(static_cast<size_t>(w) * h * 4u);
            for (int32_t y = 0; y < h; ++y) {
                for (int32_t x = 0; x < w; ++x) {
                    size_t i = (static_cast<size_t>(y) * w + x) * 4u;
                    pixels[i + 0] = static_cast<uint8_t>(x & 0xFF);
                    pixels[i + 1] = static_cast<uint8_t>(y & 0xFF);
                    pixels[i + 2] = static_cast<uint8_t>((x + y) & 0xFF);
                    pixels[i + 3] = 255;
                }
            }
            auto t0 = std::chrono::steady_clock::now();
            Document bigDoc;
            Camera bigCam;
            CHECK(importImageFromMemoryAsLayer(bigDoc, pixels.data(), w, h, -w / 2, -h / 2, "Big Image"),
                  "Large image imports as a layer");
            auto t1 = std::chrono::steady_clock::now();
            auto tDrag0 = std::chrono::steady_clock::now();
            canvas::translateLayerGrid(*bigDoc.layers().back(), 3, 5);
            canvas::translateLayerGrid(*bigDoc.layers().back(), -3, -5);
            auto tDrag1 = std::chrono::steady_clock::now();
            std::string bigPath = (tmpDir / "big_image.icdraw").string();
            auto tSave0 = std::chrono::steady_clock::now();
            CHECK(saveProjectICDraw(bigDoc, bigCam, bigPath), "Large image project saves");
            auto t2 = std::chrono::steady_clock::now();
            Document bigLoaded;
            Camera bigLoadedCam;
            CHECK(loadProjectICDraw(bigLoaded, bigLoadedCam, bigPath), "Large image project reopens");
            auto t3 = std::chrono::steady_clock::now();
            CHECK(!bigLoaded.layers().empty() && bigLoaded.layers().back()->imageData.isImageLayer &&
                  bigLoaded.layers().back()->grid.tileCount() > 0,
                  "Large image layer survives reopen with pixels");
            auto ms = [](auto a, auto b) {
                return std::chrono::duration_cast<std::chrono::milliseconds>(b - a).count();
            };
            std::printf("PERF 2048 image: import %lldms save %lldms load %lldms drag-translate %lldms\n",
                        static_cast<long long>(ms(t0, t1)),
                        static_cast<long long>(ms(tSave0, t2)),
                        static_cast<long long>(ms(t2, t3)),
                        static_cast<long long>(ms(tDrag0, tDrag1)));
            CHECK(ms(tSave0, t2) < 500, "Large image save stays under 500ms");
            CHECK(ms(t2, t3) < 1000, "Large image reopen stays under 1s");
            CHECK(ms(tDrag0, tDrag1) < 100, "Large image drag translation stays under 100ms");
        }

        // Export sharpness regression: Lanczos-2 resampling + output sharpening
        // must keep enlarged edges crisp without ringing ghosts, 1x must stay
        // exact, and viewport minification must anti-alias instead of the old
        // point-sample moire.
        {
            auto loadPng = [](const std::string& path, int& w, int& h) {
                return stbi_load(path.c_str(), &w, &h, nullptr, 4);
            };
            // Hard black/white edge: exact at 1x, steep and ghost-free at 4x
            {
                Document doc;
                for (int32_t y = 0; y < 64; ++y)
                    for (int32_t x = 0; x < 64; ++x) {
                        float v = (x < 32) ? 0.0f : 1.0f;
                        doc.activeLayer().grid.setPixel(x, y, RGBA16F::fromLinear(v, v, v, 1.0f));
                    }
                std::string p1 = (tmpDir / "edge1x.png").string();
                CHECK(exportRegionImage(doc, 0, 0, 64, 64, p1, ExportImageFormat::PNG8, 92, nullptr, 1), "1x edge export");
                {
                    int w = 0, h = 0;
                    unsigned char* img = loadPng(p1, w, h);
                    CHECK(img != nullptr && w == 64, "1x edge png loads at native size");
                    if (img) {
                        const int row = h / 2;
                        auto px = [&](int x) { return (int)img[(static_cast<size_t>(row) * w + x) * 4]; };
                        CHECK(px(31) == 0 && px(32) == 255, "1x export is pixel-exact at the edge");
                        stbi_image_free(img);
                    }
                }
                std::string p = (tmpDir / "edge4x.png").string();
                CHECK(exportRegionImage(doc, 0, 0, 64, 64, p, ExportImageFormat::PNG8, 92, nullptr, 4), "4x edge export");
                int w = 0, h = 0;
                unsigned char* img = loadPng(p, w, h);
                CHECK(img != nullptr, "4x edge png loads");
                if (img) {
                    const int row = h / 2;
                    auto px = [&](int x) { return (int)img[(static_cast<size_t>(row) * w + x) * 4]; };
                    int first10 = -1, last90 = -1, maxGrad = 0, ghostMax = 0;
                    for (int x = 0; x < w; ++x) {
                        const int v = px(x);
                        if (v > 25 && first10 < 0) first10 = x;
                        if (v < 230) last90 = x;
                        if (x > 0) maxGrad = std::max(maxGrad, std::abs(v - px(x - 1)));
                    }
                    // Samples 1.5..6 source px left of the edge must stay near
                    // black: Lanczos-3 + sharpening left a ~64/255 ghost band.
                    for (int x = w / 2 - 24; x < w / 2 - 6; ++x) ghostMax = std::max(ghostMax, px(x));
                    const int width1090 = (first10 >= 0 && last90 >= first10) ? (last90 - first10 + 1) : -1;
                    CHECK(width1090 >= 1 && width1090 <= 5 && maxGrad >= 120,
                          "4x edge stays steep (old bicubic: width 3px but maxGrad only 82)");
                    CHECK(ghostMax <= 30, "4x edge has no ringing ghost band on the flat side");
                    stbi_image_free(img);
                }
            }
            // 1px stripes, viewport export at zoom=0.55 scale=1 (1.82x downscale,
            // the physical framing the old zoom=1 dialect produced):
            // must average to a clean uniform grey, not point-sample moire.
            {
                Document doc;
                for (int32_t y = 0; y < 64; ++y)
                    for (int32_t x = 0; x < 256; ++x) {
                        float v = (x % 2 == 0) ? 0.0f : 1.0f;
                        doc.activeLayer().grid.setPixel(x, y, RGBA16F::fromLinear(v, v, v, 1.0f));
                    }
                Camera cam; cam.x = 128.0f; cam.y = 32.0f; cam.zoom = 0.55f;
                const float white[3] = {1.0f, 1.0f, 1.0f};
                {
                    std::string p = (tmpDir / "stripes1x.png").string();
                    CHECK(exportViewportImage(doc, cam, 140, 64, white, p, ExportImageFormat::PNG8, 92, 1), "viewport stripes export");
                    int w = 0, h = 0;
                    unsigned char* img = loadPng(p, w, h);
                    CHECK(img != nullptr, "viewport stripes png loads");
                    if (img) {
                        const int row = h / 2;
                        double mean = 0.0; int n = 0;
                        for (int x = 10; x < w - 10; ++x) { mean += img[(static_cast<size_t>(row) * w + x) * 4]; ++n; }
                        mean /= std::max(1, n);
                        double var = 0.0;
                        for (int x = 10; x < w - 10; ++x) { double d = img[(static_cast<size_t>(row) * w + x) * 4] - mean; var += d * d; }
                        var /= std::max(1, n);
                        // Old point-sample bicubic: mean ~168, var ~5824 (moire).
                        CHECK(mean > 178.0 && mean < 198.0 && var < 100.0,
                              "Viewport minification anti-aliases 1px stripes to clean grey");
                        stbi_image_free(img);
                    }
                }
                // Rotated viewport takes the 2D kernel path; PNG16 viewport
                // export used to fall through and fail outright.
                {
                    Camera rotCam = cam; rotCam.rotation = 0.5f;
                    std::string p = (tmpDir / "stripes_rot.png").string();
                    CHECK(exportViewportImage(doc, rotCam, 140, 64, white, p, ExportImageFormat::PNG8, 92, 2) &&
                              fs::file_size(p) > 100,
                          "Rotated viewport export succeeds");
                    std::string p16 = (tmpDir / "stripes16.png").string();
                    CHECK(exportViewportImage(doc, cam, 140, 64, white, p16, ExportImageFormat::PNG16, 92, 1) &&
                              fs::file_size(p16) > 100,
                          "Viewport PNG16 export succeeds");
                }
            }
            // 1px black line on white, region 4x: the sharpened resample must
            // keep the line dark instead of washing it out to grey.
            {
                Document doc;
                for (int32_t y = 0; y < 16; ++y)
                    for (int32_t x = 0; x < 64; ++x) {
                        float v = (x == 32) ? 0.0f : 1.0f;
                        doc.activeLayer().grid.setPixel(x, y, RGBA16F::fromLinear(v, v, v, 1.0f));
                    }
                std::string p = (tmpDir / "line4x.png").string();
                CHECK(exportRegionImage(doc, 0, 0, 64, 16, p, ExportImageFormat::PNG8, 92, nullptr, 4), "4x line export");
                int w = 0, h = 0;
                unsigned char* img = loadPng(p, w, h);
                CHECK(img != nullptr, "4x line png loads");
                if (img) {
                    int mn = 255;
                    for (int x = 0; x < w; ++x) mn = std::min(mn, (int)img[(static_cast<size_t>(h / 2) * w + x) * 4]);
                    CHECK(mn <= 10, "4x 1px line keeps full contrast (old bicubic washed it to 53)");
                    stbi_image_free(img);
                }
            }
            // Image layers export from their full-resolution source, not from
            // the baked 1:1 tiles: a 1px checkerboard shrunk to 1/4 on canvas
            // must still be a checkerboard in the 4x export.
            {
                Document doc;
                std::vector<uint8_t> px(128u * 128u * 4u);
                for (int32_t y = 0; y < 128; ++y)
                    for (int32_t x = 0; x < 128; ++x) {
                        const size_t i = (static_cast<size_t>(y) * 128u + static_cast<size_t>(x)) * 4u;
                        const uint8_t v = ((x + y) % 2 == 0) ? 0 : 255;
                        px[i + 0] = px[i + 1] = px[i + 2] = v;
                        px[i + 3] = 255;
                    }
                CHECK(importImageFromMemoryAsLayer(doc, px.data(), 128, 128, 0, 0, "Checker"), "checker image imports");
                auto& layer = *doc.layers().back();
                layer.imageData.width = 32.0f;
                layer.imageData.height = 32.0f;
                rasterizeImageLayer(layer); // baked tiles are now ~uniform grey
                std::string p = (tmpDir / "checker4x.png").string();
                CHECK(exportRegionImage(doc, 0, 0, 32, 32, p, ExportImageFormat::PNG8, 92, nullptr, 4),
                      "checker 4x export");
                int w = 0, h = 0;
                unsigned char* img = loadPng(p, w, h);
                CHECK(img != nullptr && w == 128 && h == 128, "checker 4x png loads at 4x size");
                if (img) {
                    const int row = h / 2;
                    double diffSum = 0.0;
                    int n = 0;
                    for (int x = 10; x < w - 11; ++x) {
                        const int a = img[(static_cast<size_t>(row) * w + x) * 4];
                        const int b = img[(static_cast<size_t>(row) * w + x + 1) * 4];
                        diffSum += std::abs(a - b);
                        ++n;
                    }
                    CHECK(diffSum / std::max(1, n) > 120.0,
                          "4x export of a shrunk image layer keeps source checker detail");
                    stbi_image_free(img);
                }
            }
            // Supersampled dab stamping: a hard round dab stamps true area
            // coverage at its edge instead of centre point samples.
            {
                SparseTileGrid grid(8);
                BrushEngine e;
                BrushSettings bs;
                bs.tip = BrushTipKind::HardRound;
                bs.size = 16.0f;
                bs.opacity = 1.0f;
                bs.flow = 1.0f;
                bs.pressureSize = false;
                bs.pressureOpacity = false;
                e.stampDab(grid, bs, 32.25f, 32.25f, 1.0f, 0.0f, 0.0f, false, ClipRect{});
                auto alphaAt = [&](int32_t x, int32_t y) {
                    float r, g, b, a;
                    grid.getPixel(x, y).toLinear(r, g, b, a);
                    return a;
                };
                CHECK(alphaAt(32, 32) > 0.99f, "HardRound dab centre is fully covered");
                // Pixel (39,32) straddles the r=8 edge: point sampling gave a
                // flat 1.0 here; area coverage must land strictly inside.
                const float edgeA = alphaAt(39, 32);
                CHECK(edgeA > 0.75f && edgeA < 0.97f, "HardRound edge pixel carries partial area coverage");
                // Pixel (40,32) centre is outside the dab (point sample = 0)
                // but a sliver of the pixel area is inside.
                const float sliverA = alphaAt(40, 32);
                CHECK(sliverA > 0.005f && sliverA < 0.30f, "HardRound dab edge includes the outside sliver pixel");
            }
            // Custom tip sampling is bicubic: steeper than bilinear at a step,
            // exact at texel centres, never overshooting [0,1].
            {
                BrushTipBitmap tip;
                tip.width = 4;
                tip.height = 4;
                tip.alpha.assign(16, 0);
                for (int32_t y = 0; y < 4; ++y)
                    for (int32_t x = 0; x < 4; ++x)
                        tip.alpha[static_cast<size_t>(y) * 4u + static_cast<size_t>(x)] = (x < 2) ? 0 : 255;
                const float step = BrushEngine::sampleCustomTipAlpha(tip, 1.0f / 6.0f, 0.0f); // fx = 1.75
                CHECK(step > 0.76f && step < 0.85f, "Bicubic tip step beats bilinear (0.75) at fx=1.75");
                CHECK(std::abs(BrushEngine::sampleCustomTipAlpha(tip, 1.0f / 3.0f, 0.0f) - 1.0f) < 0.001f,
                      "Bicubic tip sample is exact at texel centres");
                const float nearStep = BrushEngine::sampleCustomTipAlpha(tip, 0.2666667f, 0.0f); // fx = 1.9
                CHECK(nearStep > 0.85f && nearStep <= 1.0f, "Bicubic tip sample stays within [0,1] near the step");
            }
            // Non-square custom tips stamp aspect-preserved (long side spans the
            // dab), not squashed into the square dab.
            {
                SparseTileGrid grid(8);
                BrushEngine e;
                BrushSettings bs;
                auto tip = std::make_shared<BrushTipBitmap>();
                tip->width = 4;
                tip->height = 2;
                tip->alpha = {255, 255, 0, 0, 255, 255, 0, 0}; // left half white
                bs.tip = BrushTipKind::SoftRound; // custom-tip engine path (no graphite nib jitter rotation)
                bs.customTip = tip;
                bs.size = 40.0f;
                bs.opacity = 1.0f;
                bs.flow = 1.0f;
                bs.pressureSize = false;
                bs.pressureOpacity = false;
                e.stampDab(grid, bs, 20.0f, 20.0f, 1.0f, 0.0f, 0.0f, false, ClipRect{});
                auto alphaAt = [&](int32_t x, int32_t y) {
                    float r, g, b, a;
                    grid.getPixel(x, y).toLinear(r, g, b, a);
                    return a;
                };
                CHECK(alphaAt(5, 20) > 0.5f, "Aspect tip: left (white) half paints at dab centre height");
                CHECK(alphaAt(35, 20) < 0.1f, "Aspect tip: right (black) half stays clear");
                // Tip is 4:2, so the painted band is only the middle ~half of
                // the 40px dab vertically; rows near the dab top stay clear.
                CHECK(alphaAt(10, 4) < 0.1f && alphaAt(10, 36) < 0.1f,
                      "Aspect tip: short axis does not stretch to the full dab (was squashed square)");
            }
            // CSP tip blur is Gaussian now (was a detail-destroying box blur):
            // an impulse peaks at the centre and falls off smoothly.
            {
                auto tip = std::make_shared<BrushTipBitmap>();
                tip->width = 16;
                tip->height = 16;
                tip->alpha.assign(256, 0);
                tip->alpha[8 * 16 + 8] = 255;
                auto blurred = canvas::features::brush_import_detail::blurTipAlpha(tip, 4);
                CHECK(blurred && blurred->valid(), "Gaussian tip blur produces a valid tip");
                if (blurred) {
                    auto at = [&](int x, int y) { return (int)blurred->alpha[static_cast<size_t>(y) * 16u + static_cast<size_t>(x)]; };
                    double sum = 0.0;
                    for (uint8_t v : blurred->alpha) sum += v;
                    CHECK(at(8, 8) > 0 && at(9, 8) < at(8, 8) && at(10, 8) < at(9, 8) &&
                              at(12, 8) < at(10, 8) && at(12, 8) > 0,
                          "Gaussian tip blur falls off peaky, not flat like a box blur");
                    CHECK(sum > 0.85 * 255.0 && sum < 1.15 * 255.0, "Gaussian tip blur preserves alpha mass");
                }
            }
        }

        fs::remove_all(tmpDir);
    }

    if (gFailures == 0) {
        std::printf("PASS: all 9 suites of core_tests passed\n");
        return 0;
    }
    std::fprintf(stderr, "FAILED: %d checks failed\n", gFailures);
    return 1;
}
