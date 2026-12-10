#include "core/brush_engine.hpp"
#include "core/brush_library.hpp"
#include "core/camera.hpp"
#include "core/color_space.hpp"
#include "core/document.hpp"
#include "core/half_float.hpp"
#include "core/sparse_tile_grid.hpp"
#include "core/text_renderer.hpp"
#include "core/tools_engine.hpp"
#include "features/brush_import.hpp"
#include "io/project_io.hpp"
#include <zstd.h>
#include <stb_image_write.h>
#include <chrono>
#include <cmath>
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
          std::abs(cam.physicalScale() - 0.55f) < 0.001f,
          "Camera initializes at 100% display zoom (0.55 physical scale)");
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
    CHECK(std::abs(cam.zoom - 1.0f) < 0.001f && std::abs(cam.physicalScale() - 0.55f) < 0.001f,
          "Camera::reset restores 100% default zoom (0.55 physical scale)");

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
        CHECK(abrBrushes.size() == 1 && abrBrushes[0].settings.customTip->alpha[0] == 255 &&
              abrBrushes[0].settings.customTip->alpha[1] == 191 &&
              abrBrushes[0].settings.customTip->alpha[2] == 127 &&
              abrBrushes[0].settings.customTip->alpha[3] == 0,
              "ABR grayscale tip is converted to alpha");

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
            CHECK(avgLight >= 0.06f && avgLight <= 0.45f, "Light (0.12) HB Sketch stroke is visible yet subtle");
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

        fs::remove_all(tmpDir);
    }

    if (gFailures == 0) {
        std::printf("PASS: all 9 suites of core_tests passed\n");
        return 0;
    }
    std::fprintf(stderr, "FAILED: %d checks failed\n", gFailures);
    return 1;
}
