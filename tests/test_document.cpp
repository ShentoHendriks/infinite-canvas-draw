#include "test_harness.hpp"

void runDocumentTests() {
    using namespace canvas;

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

}
