// ResolvedDab sink equivalence: dabs collected through BrushEngine's sink
// (the GPU compute path's input) must replay through stampResolvedDab to
// exactly the pixels direct CPU stamping produces, side effects included
// (dab counters, RNG draws, texture-fade increments, taper queueing).
#include "test_harness.hpp"
#include <algorithm>

using namespace canvas;

namespace {

uint64_t gridChecksum(const SparseTileGrid& grid) {
    std::vector<TileKey> keys;
    keys.reserve(grid.tiles().size());
    for (const auto& [tk, t] : grid.tiles()) {
        (void)t;
        keys.push_back(tk);
    }
    std::sort(keys.begin(), keys.end(), [](const TileKey& a, const TileKey& b) {
        return a.ty != b.ty ? a.ty < b.ty : a.tx < b.tx;
    });
    uint64_t h = 1469598103934665603ULL;
    auto mix = [&](uint64_t v) {
        h ^= v;
        h *= 1099511628211ULL;
    };
    for (const TileKey& tk : keys) {
        mix(static_cast<uint64_t>(static_cast<uint32_t>(tk.tx) * 2654435761u ^
                                  static_cast<uint32_t>(tk.ty)));
        const Tile* t = grid.getTile(tk);
        for (const auto& px : t->pixels) {
            mix(px.r);
            mix(px.g);
            mix(px.b);
            mix(px.a);
        }
    }
    return h;
}

struct StrokeResult {
    uint64_t checksum = 0;
    size_t dabCount = 0;
};

StrokeResult runStroke(const canvas::BrushSettings& bs, bool useSink, bool alphaLock, bool prefill) {
    using namespace canvas;
    Document doc;
    BrushEngine e;
    if (prefill) {
        BrushSettings fill = bs;
        fill.eraser = false;
        fill.opacity = 1.0f;
        fill.flow = 1.0f;
        fill.size = 160.0f;
        e.beginStroke({0.0f, 0.0f, 1.0f, 0.0f, 0.0f});
        e.stampDab(doc.activeLayer().grid, fill, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, false, ClipRect{});
        e.endStroke();
    }
    std::vector<BrushEngine::ResolvedDab> collected;
    if (useSink) {
        e.setDabSink([&](const BrushEngine::ResolvedDab& rd) { collected.push_back(rd); });
    }
    for (int i = 0; i <= 40; ++i) {
        const float t = static_cast<float>(i) / 40.0f;
        StrokeSample s{-300.0f + t * 600.0f, 40.0f * std::sin(t * 6.28f), 1.0f, 0.0f, 0.0f};
        if (i == 0) e.beginStroke(s);
        e.strokeTo(doc.activeLayer().grid, bs, s, alphaLock, ClipRect{});
    }
    e.endStroke(); // flushes taper-queued dabs through the sink when set
    if (useSink) {
        e.setDabSink(nullptr);
        for (const auto& rd : collected) {
            e.stampResolvedDab(doc.activeLayer().grid, rd);
        }
    }
    return {gridChecksum(doc.activeLayer().grid), collected.size()};
}

void checkCase(const canvas::BrushSettings& bs, bool alphaLock, bool prefill, const char* name) {
    const StrokeResult direct = runStroke(bs, false, alphaLock, prefill);
    const StrokeResult sink = runStroke(bs, true, alphaLock, prefill);
    CHECK(sink.dabCount > 0, name);
    CHECK(sink.checksum == direct.checksum, name);
}

} // namespace

void runBrushSinkTests() {
    using namespace canvas;

    { // Graphite pencil: lobe/noise tip, pressure-shaped alpha.
        BrushSettings bs;
        bs.tip = BrushTipKind::GraphitePencil;
        bs.size = 60.0f;
        bs.spacing = 0.1f;
        bs.opacity = 0.97f;
        bs.flow = 0.9f;
        checkCase(bs, false, false, "Sink replay matches direct stamping (graphite)");
    }
    for (float size : {90.0f, 300.0f}) { // custom tip: minified (integral) and magnified (bicubic)
        auto tip = std::make_shared<BrushTipBitmap>();
        tip->width = 128;
        tip->height = 128;
        tip->alpha.resize(128u * 128u);
        for (int32_t y = 0; y < 128; ++y) {
            for (int32_t x = 0; x < 128; ++x) {
                const float dx = (x - 64.0f) / 64.0f;
                const float dy = (y - 64.0f) / 64.0f;
                const float d = std::sqrt(dx * dx + dy * dy);
                const float fall = std::clamp(1.15f - d, 0.0f, 1.0f);
                const uint32_t grain = (static_cast<uint32_t>(x * 31 + y * 17) % 61u);
                tip->alpha[static_cast<size_t>(y * 128 + x)] =
                    static_cast<uint8_t>(255.0f * fall * (0.75f + grain / 244.0f));
            }
        }
        BrushSettings bs;
        bs.tip = BrushTipKind::SoftRound;
        bs.customTip = tip;
        bs.size = size;
        bs.spacing = 0.25f;
        bs.opacity = 0.9f;
        bs.flow = 0.8f;
        checkCase(bs, false, false, "Sink replay matches direct stamping (custom tip)");
    }
    { // Pattern texture with Fade depth control (dabIndex side effects).
        auto tex = std::make_shared<BrushTextureBitmap>();
        tex->width = 64;
        tex->height = 64;
        tex->tileW = 48.0f;
        tex->tileH = 48.0f;
        tex->rgb.resize(64u * 64u * 3u);
        for (size_t i = 0; i < tex->rgb.size(); ++i) {
            tex->rgb[i] = static_cast<uint8_t>((i * 37u + 11u) % 256u);
        }
        BrushSettings bs;
        bs.tip = BrushTipKind::SoftRound;
        bs.size = 50.0f;
        bs.spacing = 0.2f;
        bs.opacity = 0.95f;
        bs.flow = 0.9f;
        bs.texture = tex;
        bs.textureDepthPct = 80.0f;
        bs.textureMinDepthPct = 20.0f;
        bs.textureDepthControl = 1; // Fade
        bs.textureFadeSteps = 25;
        bs.textureEachTip = true;
        bs.textureBlendMode = static_cast<int>(BrushTextureBlend::Multiply);
        checkCase(bs, false, false, "Sink replay matches direct stamping (pattern texture)");
    }
    { // Stroke-end taper: dabs queued and flushed at endStroke through the sink.
        BrushSettings bs;
        bs.tip = BrushTipKind::SoftRound;
        bs.size = 40.0f;
        bs.spacing = 0.15f;
        bs.opacity = 0.9f;
        bs.flow = 0.9f;
        bs.taperOutPx = 120.0f;
        bs.taperOutRatio = 0.3f;
        checkCase(bs, false, false, "Sink replay matches direct stamping (end taper)");
    }
    { // Dual brush: second tip emitted as its own resolved dab, in order.
        auto dual = std::make_shared<BrushTipBitmap>();
        dual->width = 64;
        dual->height = 64;
        dual->alpha.assign(64u * 64u, 255);
        BrushSettings bs;
        bs.tip = BrushTipKind::HardRound;
        bs.size = 46.0f;
        bs.spacing = 0.2f;
        bs.opacity = 0.9f;
        bs.flow = 0.9f;
        bs.dualTip = dual;
        bs.dualSize = 18.0f;
        checkCase(bs, false, false, "Sink replay matches direct stamping (dual tip)");
    }
    { // Eraser + alpha lock flags ride along in the resolved dab.
        BrushSettings bs;
        bs.tip = BrushTipKind::SoftRound;
        bs.size = 54.0f;
        bs.spacing = 0.2f;
        bs.opacity = 0.9f;
        bs.flow = 0.9f;
        bs.eraser = true;
        checkCase(bs, true, true, "Sink replay matches direct stamping (eraser alpha-lock)");
    }
}
