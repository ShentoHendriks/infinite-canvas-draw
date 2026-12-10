#include "test_harness.hpp"

void runBrushCalibrationTests() {
    using namespace canvas;

    const fs::path tmpDir = test_harness::brushTestTmpDir();
    // Re-imported here (the SUT suite writes brush.sut earlier in a full
    // run; empty result is already handled by the guarded uses below).
    const std::string sutPath = (tmpDir / "brush.sut").string();
    auto sutBrushes = canvas::features::importBrushFile(sutPath);

    // Base ABR v6 bytes (same fixture the ABR suite builds; the texture
    // test below appends patt/desc sections to a copy named abrTex).
    std::vector<uint8_t> record;
    record.insert(record.end(), 37, 0u);
    record.insert(record.end(), 10, 0u);
    be32(record, 0); be32(record, 0); be32(record, 2); be32(record, 2);
    be16(record, 8);
    record.push_back(0);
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
