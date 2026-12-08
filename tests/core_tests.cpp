#include "core/brush_engine.hpp"
#include "core/camera.hpp"
#include "core/half_float.hpp"
#include "core/sparse_tile_grid.hpp"
#include <cassert>
#include <cmath>
#include <cstdio>

static int gFailures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::fprintf(stderr, "FAIL: %s\n", msg); gFailures++; } } while (0)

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

    // 3. SparseTileGrid LRU eviction cap
    SparseTileGrid grid(4);
    for (int i = 0; i < 10; ++i) {
        grid.setPixel(i * kTileSize + 5, -i * kTileSize - 5, RGBA16F::fromLinear(1.0f, 0.5f, 0.0f, 1.0f));
    }
    CHECK(grid.residentCount() <= 4, "LRU residentCount respects cap");
    CHECK(grid.evictedCount() == 6, "LRU evictedCount matches overflow");

    // 4. Camera screen <-> canvas round-trip with rotation + flip + zoom
    Camera cam;
    cam.x = -120.5f;
    cam.y = 340.25f;
    cam.zoom = 2.35f;
    cam.rotation = 0.72f;
    cam.flipX = true;
    Vec2 vp{1440.0f, 900.0f};
    Vec2 sp{512.0f, 333.0f};
    Vec2 cp = cam.screenToCanvas(sp, vp);
    Vec2 sp2 = cam.canvasToScreen(cp, vp);
    CHECK(std::abs(sp2.x - sp.x) < 0.01f && std::abs(sp2.y - sp.y) < 0.01f, "Camera round-trip");

    // 5. Brush stamping across negative tile boundary
    SparseTileGrid paintGrid(64);
    BrushEngine be;
    BrushSettings bs;
    bs.size = 20.0f;
    bs.opacity = 1.0f;
    bs.flow = 1.0f;
    bs.colorR = 1.0f; bs.colorG = 0.2f; bs.colorB = 0.1f;
    be.stampDab(paintGrid, bs, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, false, ClipRect{});
    CHECK(paintGrid.tileCount() == 4, "Brush at origin spans 4 tiles (-1..0, -1..0)");
    float r, g, b, a;
    paintGrid.getPixel(-1, -1).toLinear(r, g, b, a);
    CHECK(a > 0.5f && r > 0.8f, "Negative pixel (-1, -1) painted");

    if (gFailures == 0) {
        std::printf("PASS: all core_tests passed\n");
        return 0;
    }
    std::fprintf(stderr, "FAILED: %d checks failed\n", gFailures);
    return 1;
}
