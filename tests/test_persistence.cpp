#include "test_harness.hpp"

void runPersistenceTests() {
    using namespace canvas;

    // 9. FreeType Text Layer + zstd .icdraw Save/Load + PNG8/PNG16/JPEG/WebP Export & Import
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

        // Regression (v10 zoom dialect): a pre-v10 (v9) file must still load through
        // the zstd raster path and migrate its zoom (x0.55 legacy base). Simulate a
        // v9 file by patching the header version of a current save back to 9 (the
        // payload layout is unchanged); stored zoom was 1.5, so the loader must
        // report 1.5 * 0.55.
        {
            std::string v9Path = (tmpDir / "test_v9.icdraw").string();
            CHECK(saveProjectICDraw(doc, saveCam, v9Path), "Save project for v9-header regression");
            {
                std::fstream f(v9Path, std::ios::binary | std::ios::in | std::ios::out);
                CHECK(f.good(), "v9 regression file reopened for header patch");
                f.seekp(4);
                const uint32_t v9 = 9;
                f.write(reinterpret_cast<const char*>(&v9), sizeof(v9));
            }
            Document v9Loaded;
            Camera v9Cam;
            CHECK(loadProjectICDraw(v9Loaded, v9Cam, v9Path), "Pre-v10 (v9) project still loads");
            CHECK(v9Loaded.layers().size() == doc.layers().size(), "v9 project layer count matches");
            CHECK(std::abs(v9Cam.zoom - 1.5f * 0.55f) < 0.01f,
                  "Pre-v10 zoom migrates by the legacy 0.55 base");
            CHECK(std::abs(v9Cam.x - 42.0f) < 0.01f, "v9 project camera position matches");
        }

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

        // Regression: the last (bottom/background) layer can be removed for real,
        // leaving a zero-layer document that still saves/loads and can grow again.
        {
            Document zd;
            auto& only = zd.activeLayer();
            only.grid.setPixel(3, 3, RGBA16F::fromLinear(1.0f, 0.0f, 0.0f, 1.0f));
            const uint64_t onlyId = only.id;
            CHECK(zd.deleteLayerRecorded(0), "Recorded delete removes the last layer");
            CHECK(zd.layers().empty(), "Deleting the last layer leaves zero layers");
            CHECK(!zd.hasActiveLayer() && zd.activeLayerPtr() == nullptr,
                  "No active layer in a zero-layer document");
            CHECK(zd.undo() && zd.layers().size() == 1 && zd.layers()[0]->id == onlyId &&
                  zd.layers()[0]->grid.getPixel(3, 3).a != 0,
                  "Undo restores the deleted last layer with its pixels");
            CHECK(zd.redo() && zd.layers().empty(), "Redo removes the last layer again");
            CHECK(!zd.deleteLayer(0), "Deleting from an empty document fails cleanly");
            CHECK(floodFill(zd, 0, 0, 1.0f, 1.0f, 1.0f, 1.0f) == 0,
                  "Flood fill on a zero-layer document is a no-op");
            BrushEngine zbe;
            BrushSettings zbs;
            rasterizeLine(zd, zbe, zbs, 0.0f, 0.0f, 10.0f, 10.0f);
            rasterizeRect(zd, zbe, zbs, 0.0f, 0.0f, 10.0f, 10.0f, true);
            rasterizeEllipse(zd, zbe, zbs, 0.0f, 0.0f, 10.0f, 10.0f, true);
            CHECK(zd.layers().empty(), "Shape tools on a zero-layer document create nothing");

            ProjectToolState zts;
            zts.valid = true;
            zts.showCanvasBg = false;
            const std::string zeroPath = (tmpDir / "zero_layers.icdraw").string();
            Camera zeroCam;
            CHECK(saveProjectICDraw(zd, zeroCam, zeroPath, &zts), "Zero-layer project saves");
            Document zr;
            Camera zrCam;
            ProjectToolState zrTs;
            CHECK(loadProjectICDraw(zr, zrCam, zeroPath, &zrTs), "Zero-layer project reloads");
            CHECK(zr.layers().empty(), "Zero-layer project reloads with zero layers");
            CHECK(zrTs.valid && !zrTs.showCanvasBg, "Removed background persists in tool state");

            auto& newLayer = zr.addLayer("Back Again");
            CHECK(zr.layers().size() == 1 && zr.hasActiveLayer() && zr.activeLayerPtr() == &newLayer,
                  "A layer can be added again after deleting the last one");
            zr.deleteOrClearLayer(0);
            CHECK(zr.layers().empty(), "deleteOrClearLayer removes the last layer too");
        }

        // Regression: duplicate layer (right-click menu) is a deep copy above the
        // original with a fresh id, recorded as one undoable step; deleting a
        // layer below the active one keeps the same layer active.
        {
            Document dd;
            dd.layers()[0]->name = "Base";
            dd.layers()[0]->grid.setPixel(7, 7, RGBA16F::fromLinear(0.0f, 1.0f, 0.0f, 1.0f));
            const uint64_t baseId = dd.layers()[0]->id;
            CHECK(dd.duplicateLayerRecorded(0), "Duplicate layer succeeds");
            CHECK(dd.layers().size() == 2, "Duplicate adds one layer");
            CHECK(dd.layers()[1]->name == "Base copy", "Duplicate is named '<name> copy'");
            CHECK(dd.layers()[1]->id != baseId, "Duplicate gets a fresh id");
            CHECK(dd.layers()[1]->grid.getPixel(7, 7).a != 0, "Duplicate carries the pixels");
            CHECK(dd.activeLayerIndex() == 1, "Duplicate becomes the active layer");
            dd.layers()[1]->grid.setPixel(7, 7, RGBA16F{});
            CHECK(dd.layers()[0]->grid.getPixel(7, 7).a != 0, "Editing the copy leaves the original intact");
            CHECK(dd.undo() && dd.layers().size() == 1, "Undo removes the duplicate");
            CHECK(dd.redo() && dd.layers().size() == 2 && dd.layers()[1]->name == "Base copy",
                  "Redo restores the duplicate");

            dd.setActiveLayerIndex(1);
            CHECK(dd.deleteLayer(0), "Delete below the active layer succeeds");
            CHECK(dd.layers().size() == 1 && dd.activeLayer().name == "Base copy",
                  "Active layer stays active when a layer below it is deleted");
            CHECK(!dd.duplicateLayerRecorded(99), "Duplicate out of range fails cleanly");
        }

        // Regression: deleting a frame that holds the only layer also leaves a
        // valid zero-layer document (no replacement layer is invented).
        {
            Document fd;
            auto& ab = fd.addArtboard("OnlyFrame", 0, 0, 128, 128);
            auto& fl = fd.activeLayer();
            fl.frameId = ab.id;
            fl.grid.setPixel(5, 5, RGBA16F::fromLinear(0.0f, 1.0f, 0.0f, 1.0f));
            CHECK(fd.deleteFrameRecorded(0), "Deleting the frame holding the last layer succeeds");
            CHECK(fd.layers().empty() && fd.artboards().empty(),
                  "Frame deletion can leave zero layers");
            CHECK(fd.undo() && fd.layers().size() == 1 && fd.artboards().size() == 1 &&
                  fd.layers()[0]->grid.getPixel(5, 5).a != 0,
                  "Undo of frame deletion restores the only layer");
            CHECK(fd.redo() && fd.layers().empty() && fd.artboards().empty(),
                  "Redo of frame deletion leaves zero layers again");
        }

        // Regression: clearActiveLayer (Background row clicked) deselects every
        // layer: tools no-op, delete preserves the none-selected state, and the
        // state round-trips through save/load until a layer is clicked again.
        {
            Document nd;
            nd.addLayer("Second");
            nd.clearActiveLayer();
            CHECK(!nd.hasActiveLayer() && nd.activeLayerPtr() == nullptr,
                  "-clearing the active layer leaves none selected");
            CHECK(floodFill(nd, 0, 0, 1.0f, 1.0f, 1.0f, 1.0f) == 0,
                  "Flood fill with no layer selected is a no-op");
            BrushEngine nbe;
            BrushSettings nbs;
            rasterizeLine(nd, nbe, nbs, 0.0f, 0.0f, 10.0f, 10.0f);
            CHECK(nd.layers()[0]->grid.tileCount() == 0 && nd.layers()[1]->grid.tileCount() == 0,
                  "Shape tools with no layer selected paint nothing");
            CHECK(!nd.deleteLayerRecorded(nd.activeLayerIndex()),
                  "Recorded delete with no layer selected fails cleanly");
            CHECK(nd.deleteLayer(0) && !nd.hasActiveLayer() && nd.layers().size() == 1,
                  "Deleting below a cleared selection keeps none selected");
            nd.setActiveLayerIndex(0);
            CHECK(nd.hasActiveLayer(), "Selecting a layer again restores the active layer");

            nd.clearActiveLayer();
            const std::string nonePath = (tmpDir / "none_selected.icdraw").string();
            Camera noneCam;
            CHECK(saveProjectICDraw(nd, noneCam, nonePath, nullptr), "None-selected project saves");
            Document nr;
            Camera nrCam;
            CHECK(loadProjectICDraw(nr, nrCam, nonePath, nullptr), "None-selected project reloads");
            CHECK(nr.layers().size() == 1 && !nr.hasActiveLayer(),
                  "None-selected state round-trips through save/load");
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
            CHECK(avgLight >= 0.03f && avgLight <= 0.45f, "Light (0.12) HB Sketch stroke is visible yet subtle (softened notch)");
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

}
