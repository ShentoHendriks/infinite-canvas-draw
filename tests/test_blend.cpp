#include "test_harness.hpp"

void runBlendTests() {
    using namespace canvas;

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

}
