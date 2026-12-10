#include "test_harness.hpp"

void runBrushProcreateCspTests() {
    using namespace canvas;

    const fs::path tmpDir = test_harness::brushTestTmpDir();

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

}
