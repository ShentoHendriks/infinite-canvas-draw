#include "test_harness.hpp"

void runExportTests() {
    using namespace canvas;

    const fs::path tmpDir = fs::temp_directory_path() / "infinite_canvas_tests";
    fs::create_directories(tmpDir);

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
