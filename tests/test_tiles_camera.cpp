#include "test_harness.hpp"

void runTilesCameraTests() {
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

}
