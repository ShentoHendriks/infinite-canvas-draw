#include "test_harness.hpp"

void runBrushAbrTests() {
    using namespace canvas;

    // 8b. Photoshop ABR / Clip Studio SUT / image brush tip import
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
        CHECK(abrBrushes.size() == 1 && abrBrushes[0].settings.customTip->alpha[0] == 0 &&
              abrBrushes[0].settings.customTip->alpha[1] == 64 &&
              abrBrushes[0].settings.customTip->alpha[2] == 128 &&
              abrBrushes[0].settings.customTip->alpha[3] == 255,
              "ABR grayscale tip is converted to alpha");

        // ABR descriptor dynamics: Pen Pressure size/paint dynamics, minimum diameter and
        // authored smoothing (the configuration a real Photoshop ink brush ships with).
        {
            auto putStr = [](std::vector<uint8_t>& b, const char* s) {
                while (*s) b.push_back(static_cast<uint8_t>(*s++));
            };
            auto putDouble = [&](std::vector<uint8_t>& b, double v) {
                uint64_t bits = 0;
                std::memcpy(&bits, &v, sizeof(bits));
                for (int i = 7; i >= 0; --i) b.push_back(static_cast<uint8_t>(bits >> (i * 8)));
            };
            auto putLong = [](std::vector<uint8_t>& b, int32_t v) { be32(b, static_cast<uint32_t>(v)); };
            std::vector<uint8_t> dynDesc;
            auto putDyn = [&](const char* obj, int32_t control, double minPct) {
                putStr(dynDesc, obj); putStr(dynDesc, "Objc");
                putStr(dynDesc, "bVTylong"); putLong(dynDesc, control);
                putStr(dynDesc, "jitterUntF#Prc"); putDouble(dynDesc, 0.0);
                putStr(dynDesc, "Mnm UntF#Prc"); putDouble(dynDesc, minPct);
            };
            putStr(dynDesc, "DmtrUntF#Pxl"); putDouble(dynDesc, 10.0);
            putStr(dynDesc, "SpcnUntF#Prc"); putDouble(dynDesc, 5.0);
            putStr(dynDesc, "minimumDiameterUntF#Prc"); putDouble(dynDesc, 66.0);
            putDyn("szVr", 2, 0.0);
            putDyn("angleDynamics", 7, 0.0); // Direction: follow stroke direction
            putDyn("prVr", 2, 60.0);
            putDyn("opVr", 2, 0.0);
            putStr(dynDesc, "useScatterbool"); dynDesc.push_back(0);
            putStr(dynDesc, "usePressureOverridesSizebool"); dynDesc.push_back(0);
            putStr(dynDesc, "usePressureOverridesOpacitybool"); dynDesc.push_back(0);
            putStr(dynDesc, "flowlong"); putLong(dynDesc, 100);
            putStr(dynDesc, "Opctlong"); putLong(dynDesc, 100);
            putStr(dynDesc, "toolOptionsObjc");
            putStr(dynDesc, "smoothingbool"); dynDesc.push_back(1);
            putStr(dynDesc, "smoothingValuedoub"); putDouble(dynDesc, 0.0);

            std::vector<uint8_t> abrDyn = abr;
            abrDyn.insert(abrDyn.end(), {'8', 'B', 'I', 'M', 'd', 'e', 's', 'c'});
            be32(abrDyn, static_cast<uint32_t>(dynDesc.size()));
            abrDyn.insert(abrDyn.end(), dynDesc.begin(), dynDesc.end());
            std::string abrDynPath = (tmpDir / "dyn.abr").string();
            { std::ofstream f(abrDynPath, std::ios::binary); f.write(reinterpret_cast<const char*>(abrDyn.data()), abrDyn.size()); }
            auto dynBrushes = canvas::features::importBrushFile(abrDynPath);
            CHECK(dynBrushes.size() == 1, "ABR with descriptor dynamics imports");
            if (!dynBrushes.empty()) {
                const BrushSettings& ds = dynBrushes[0].settings;
                CHECK(ds.pressureSize && std::abs(ds.pressureSizeMin - 0.66f) < 0.01f,
                      "Size dynamics (Pen Pressure) + minimum diameter map to pressureSizeMin");
                CHECK(ds.pressureOpacity && std::abs(ds.pressureOpacityMin - 0.05f) < 0.01f,
                      "Paint dynamics (Pen Pressure) map to pressureOpacityMin");
                CHECK(std::abs(ds.stabilizer - 0.5f) < 0.001f,
                      "Imported ABR brushes default to 50% stabilization");
                CHECK(std::abs(ds.size - 10.0f) < 0.01f && std::abs(ds.spacing - 0.05f) < 0.001f,
                      "Descriptor diameter/spacing still applied with dynamics present");
                CHECK(std::abs(ds.directionRotation - 1.0f) < 0.001f && !ds.initialDirection,
                      "Angle dynamics control 7 (Direction) maps to stroke-direction following");
                CHECK(std::abs(ds.pressureGamma - 1.0f) < 0.001f,
                      "ABR imported brushes use authored linear pressure response (gamma 1)");

                // Angle control 2 (Pen Pressure sweep) with a 20% minimum.
                dynDesc.clear();
                putStr(dynDesc, "DmtrUntF#Pxl"); putDouble(dynDesc, 10.0);
                putDyn("angleDynamics", 2, 20.0);
                std::vector<uint8_t> abrDyn2 = abr;
                abrDyn2.insert(abrDyn2.end(), {'8', 'B', 'I', 'M', 'd', 'e', 's', 'c'});
                be32(abrDyn2, static_cast<uint32_t>(dynDesc.size()));
                abrDyn2.insert(abrDyn2.end(), dynDesc.begin(), dynDesc.end());
                std::string abrDyn2Path = (tmpDir / "dyn2.abr").string();
                { std::ofstream f(abrDyn2Path, std::ios::binary); f.write(reinterpret_cast<const char*>(abrDyn2.data()), abrDyn2.size()); }
                auto dyn2Brushes = canvas::features::importBrushFile(abrDyn2Path);
                CHECK(dyn2Brushes.size() == 1, "ABR with angle sweep dynamics imports");
                if (!dyn2Brushes.empty()) {
                    const BrushSettings& ds2 = dyn2Brushes[0].settings;
                    CHECK(ds2.angleSweep == 1 && std::abs(ds2.angleSweepMin - 0.2f) < 0.001f,
                          "Angle control 2 maps to pressure sweep with authored minimum");
                }

                // Dual brush: two sampled tips; descriptor enables dual with the
                // second tip (resolved by sampledData UUID), size/angle/roundness.
                {
                    auto makeRecord = [&](const std::string& uuid, const uint8_t px[4]) {
                        std::vector<uint8_t> rec;
                        for (char c : uuid) rec.push_back(static_cast<uint8_t>(c));
                        rec.push_back(0);                        // 37th key byte
                        rec.insert(rec.end(), 10, 0u);           // v6 subversion-1 padding
                        be32(rec, 0); be32(rec, 0); be32(rec, 2); be32(rec, 2);
                        be16(rec, 8);
                        rec.push_back(0);
                        rec.insert(rec.end(), px, px + 4);
                        return rec;
                    };
                    const uint8_t px1[4] = {255, 255, 255, 255};
                    const uint8_t px2[4] = {10, 20, 30, 40};
                    const std::string uuid1 = "11111111-2222-3333-4444-555555555555";
                    const std::string uuid2 = "aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee";
                    const auto rec1 = makeRecord(uuid1, px1);
                    const auto rec2 = makeRecord(uuid2, px2);
                    std::vector<uint8_t> dualPayload;
                    be32(dualPayload, static_cast<uint32_t>(rec1.size()));
                    dualPayload.insert(dualPayload.end(), rec1.begin(), rec1.end());
                    while (dualPayload.size() % 4 != 0) dualPayload.push_back(0);
                    be32(dualPayload, static_cast<uint32_t>(rec2.size()));
                    dualPayload.insert(dualPayload.end(), rec2.begin(), rec2.end());
                    while (dualPayload.size() % 4 != 0) dualPayload.push_back(0);

                    std::vector<uint8_t> abrDual;
                    abrDual.insert(abrDual.end(), {'8', 'B', 'I', 'M'});
                    be16(abrDual, 6); be16(abrDual, 1);
                    abrDual.insert(abrDual.end(), {'8', 'B', 'I', 'M', 's', 'a', 'm', 'p'});
                    be32(abrDual, static_cast<uint32_t>(dualPayload.size()));
                    abrDual.insert(abrDual.end(), dualPayload.begin(), dualPayload.end());

                    std::vector<uint8_t> dualDesc;
                    putStr(dualDesc, "DmtrUntF#Pxl"); putDouble(dualDesc, 10.0);
                    putStr(dualDesc, "useDualBrushbool"); dualDesc.push_back(1);
                    putStr(dualDesc, "dualBrushObjc");
                    putStr(dualDesc, "DmtrUntF#Pxl"); putDouble(dualDesc, 20.0);
                    putStr(dualDesc, "AnglUntF#Ang"); putDouble(dualDesc, 30.0);
                    putStr(dualDesc, "RndnUntF#Prc"); putDouble(dualDesc, 50.0);
                    putStr(dualDesc, "flipXbool"); dualDesc.push_back(0);
                    putStr(dualDesc, "flipYbool"); dualDesc.push_back(0);
                    putStr(dualDesc, "BlnMenum");
                    be32(dualDesc, 0); putStr(dualDesc, "BlnM"); be32(dualDesc, 0); putStr(dualDesc, "Nrml");
                    putStr(dualDesc, "sampledDataTEXT");
                    be32(dualDesc, 36);
                    for (char c : uuid2) { dualDesc.push_back(0); dualDesc.push_back(static_cast<uint8_t>(c)); }
                    abrDual.insert(abrDual.end(), {'8', 'B', 'I', 'M', 'd', 'e', 's', 'c'});
                    be32(abrDual, static_cast<uint32_t>(dualDesc.size()));
                    abrDual.insert(abrDual.end(), dualDesc.begin(), dualDesc.end());
                    std::string abrDualPath = (tmpDir / "dual.abr").string();
                    { std::ofstream f(abrDualPath, std::ios::binary); f.write(reinterpret_cast<const char*>(abrDual.data()), abrDual.size()); }
                    auto dualBrushes = canvas::features::importBrushFile(abrDualPath);
                    CHECK(dualBrushes.size() == 2, "ABR with dual brush imports both sampled tips");
                    if (!dualBrushes.empty()) {
                        const BrushSettings& dbs = dualBrushes[0].settings;
                        CHECK(dbs.dualTip && dbs.dualTip->valid() && dbs.dualTip->alpha[0] == 10 && dbs.dualTip->alpha[3] == 40,
                              "Dual tip resolved by sampledData UUID to the second sampled tip");
                        CHECK(std::abs(dbs.dualSize - 20.0f) < 0.01f && std::abs(dbs.dualAngleDeg - 30.0f) < 0.01f &&
                              std::abs(dbs.dualRoundness - 0.5f) < 0.001f,
                              "Dual size/angle/roundness mapped from dualBrush descriptor");
                    }
                }
            }
        }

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
}
