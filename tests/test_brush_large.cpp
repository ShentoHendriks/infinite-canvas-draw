// Large-brush regression suite: huge dabs must stay inside a bounded tile
// footprint (upload-budget precondition) and inside a sane time budget, and
// the empty-destination fast path must match SrcOver exactly.
#include "test_harness.hpp"

void runBrushLargeTests() {
    using namespace canvas;

    // A 2000px graphite dab is the largest brush the UI allows
    // (studio_tool_property.cpp slider max). Its disk spans ~6.2M pixels; the
    // old loop allocated every tile in the square bounding box (144 tiles) and
    // took ~290ms. Nothing outside the disk may be created now, and the count
    // must stay under the GPU upload budget (128 tiles/frame) or tiles show
    // stale content for frames at a time -- the "square patches" artifact.
    {
        Document doc;
        BrushEngine e;
        BrushSettings bs;
        bs.tip = BrushTipKind::Graphite6B;
        bs.size = 2000.0f;
        bs.spacing = 0.25f;
        bs.opacity = 1.0f;
        bs.flow = 1.0f;
        e.beginStroke({0.0f, 0.0f, 1.0f, 0.0f, 0.0f});
        auto t0 = std::chrono::steady_clock::now();
        e.stampDab(doc.activeLayer().grid, bs, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, false, ClipRect{});
        auto t1 = std::chrono::steady_clock::now();
        const long long ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
        const size_t tiles = doc.activeLayer().grid.tileCount();
        std::printf("PERF 2000px graphite dab: %zu tiles, %lldms\n", tiles, ms);
        CHECK(tiles > 0, "Huge dab paints pixels");
        CHECK(tiles <= 128, "Huge dab stays within the 128-tile upload budget");
        CHECK(ms < 250, "Huge dab stays under 250ms (was ~290ms serial)");
    }

    // Tiles outside the dab disk are never allocated: a dab centred at (0,0)
    // with radius 500 must not create any tile beyond its own footprint.
    {
        Document doc;
        BrushEngine e;
        BrushSettings bs;
        bs.tip = BrushTipKind::SoftRound;
        bs.size = 1000.0f;
        bs.opacity = 1.0f;
        bs.flow = 1.0f;
        e.beginStroke({0.0f, 0.0f, 1.0f, 0.0f, 0.0f});
        e.stampDab(doc.activeLayer().grid, bs, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, false, ClipRect{});
        CHECK(doc.activeLayer().grid.getTile(TileKey{2, 2}) == nullptr,
              "Tiles far outside the dab disk are not allocated");
        CHECK(doc.activeLayer().grid.getTile(TileKey{0, 0}) != nullptr,
              "Tiles under the dab disk are allocated");
    }

    // Empty-destination fast path: over transparent pixels SrcOver reduces to
    // the source colour at coverage sa, so the stored pixel must carry the
    // brush colour with alpha in (0,1] -- not a blend against nothing.
    {
        Document doc;
        BrushEngine e;
        BrushSettings bs;
        bs.tip = BrushTipKind::HardRound;
        bs.size = 200.0f;
        bs.opacity = 1.0f;
        bs.flow = 1.0f;
        bs.colorR = 0.25f;
        bs.colorG = 0.50f;
        bs.colorB = 0.75f;
        e.beginStroke({0.0f, 0.0f, 1.0f, 0.0f, 0.0f});
        e.stampDab(doc.activeLayer().grid, bs, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, false, ClipRect{});
        float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
        doc.activeLayer().grid.getPixel(0, 0).toLinear(r, g, b, a);
        CHECK(std::fabs(r - 0.25f) < 0.002f && std::fabs(g - 0.50f) < 0.002f &&
                  std::fabs(b - 0.75f) < 0.002f,
              "Fast path stores the brush colour over empty pixels");
        CHECK(a > 0.99f, "Fast path keeps full centre coverage");

        // Painting the same spot twice must not darken beyond opacity 1.
        e.stampDab(doc.activeLayer().grid, bs, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, false, ClipRect{});
        doc.activeLayer().grid.getPixel(0, 0).toLinear(r, g, b, a);
        CHECK(std::fabs(r - 0.25f) < 0.002f && a > 0.99f,
              "Repainting over opaque colour stays stable");
    }

    // Deferred (preview) strokes must commit to exactly the same pixels as
    // immediate stamping, so the preview can never change the document.
    {
        auto checksum = [](const Document& d) {
            uint64_t h = 1469598103934665603ULL;
            for (const auto& [tk, t] : d.activeLayer().grid.tiles()) {
                (void)tk;
                for (const auto& px : t->pixels) {
                    h ^= px.r; h *= 1099511628211ULL;
                    h ^= px.g; h *= 1099511628211ULL;
                    h ^= px.b; h *= 1099511628211ULL;
                    h ^= px.a; h *= 1099511628211ULL;
                }
            }
            return h;
        };
        auto runStroke = [&](bool deferred) {
            Document d;
            BrushEngine e;
            BrushSettings bs;
            bs.tip = BrushTipKind::SoftRound;
            bs.size = 180.0f;
            bs.spacing = 0.25f;
            bs.opacity = 0.9f;
            bs.flow = 0.6f;
            bs.sizeJitter = 0.0f;
            bs.scatter = 0.0f;
            bs.randomRotation = 0.0f;
            bs.stabilizer = 0.0f;
            if (deferred) e.beginDeferredStroke();
            for (int i = 0; i <= 40; ++i) {
                const float t = static_cast<float>(i) / 40.0f;
                StrokeSample s{-300.0f + t * 600.0f, 40.0f * std::sin(t * 6.28f), 1.0f, 0.0f, 0.0f};
                if (i == 0) e.beginStroke(s);
                e.strokeTo(d.activeLayer().grid, bs, s, false, ClipRect{});
            }
            e.endStroke();
            if (deferred) {
                const size_t pending = e.pendingDeferredDabs();
                CHECK(pending > 0, "Deferred stroke recorded dabs");
                CHECK(e.previewDabs().size() == pending,
                      "One preview dab per recorded dab");
                while (e.commitDeferredDabs(d.activeLayer().grid, bs, false, ClipRect{}, nullptr,
                                            7) > 0) {
                }
                CHECK(e.pendingDeferredDabs() == 0, "Deferred stroke fully commits");
                e.endDeferredStroke();
            }
            return checksum(d);
        };
        const uint64_t immediate = runStroke(false);
        const uint64_t deferred = runStroke(true);
        CHECK(deferred == immediate, "Deferred commit matches immediate stamping bit-for-bit");
    }
}
