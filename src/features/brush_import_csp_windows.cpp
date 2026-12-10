#include "features/brush_import_internal.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace canvas::features {

namespace brush_import_detail {

#ifdef _WIN32
static std::vector<ImportedBrush> importSutWindows(const std::string& path)
{
    std::vector<ImportedBrush> result;
    HMODULE lib = LoadLibraryA("winsqlite3.dll");
    if (!lib) lib = LoadLibraryA("sqlite3.dll");
    if (!lib) return result;

    using OpenFn = int(*)(const char*, void**, int, const char*);
    using PrepareFn = int(*)(void*, const char*, int, void**, const char**);
    using StepFn = int(*)(void*);
    using ColumnBlobFn = const void*(*)(void*, int);
    using ColumnBytesFn = int(*)(void*, int);
    using ColumnDoubleFn = double(*)(void*, int);
    using ColumnTextFn = const unsigned char*(*)(void*, int);
    using FinalizeFn = int(*)(void*);
    using CloseFn = int(*)(void*);

    auto openFn = reinterpret_cast<OpenFn>(reinterpret_cast<void*>(GetProcAddress(lib, "sqlite3_open_v2")));
    auto prepareFn = reinterpret_cast<PrepareFn>(reinterpret_cast<void*>(GetProcAddress(lib, "sqlite3_prepare_v2")));
    auto stepFn = reinterpret_cast<StepFn>(reinterpret_cast<void*>(GetProcAddress(lib, "sqlite3_step")));
    auto blobFn = reinterpret_cast<ColumnBlobFn>(reinterpret_cast<void*>(GetProcAddress(lib, "sqlite3_column_blob")));
    auto bytesFn = reinterpret_cast<ColumnBytesFn>(reinterpret_cast<void*>(GetProcAddress(lib, "sqlite3_column_bytes")));
    auto doubleFn = reinterpret_cast<ColumnDoubleFn>(reinterpret_cast<void*>(GetProcAddress(lib, "sqlite3_column_double")));
    auto textFn = reinterpret_cast<ColumnTextFn>(reinterpret_cast<void*>(GetProcAddress(lib, "sqlite3_column_text")));
    auto finalizeFn = reinterpret_cast<FinalizeFn>(reinterpret_cast<void*>(GetProcAddress(lib, "sqlite3_finalize")));
    auto closeFn = reinterpret_cast<CloseFn>(reinterpret_cast<void*>(GetProcAddress(lib, "sqlite3_close")));
    if (!openFn || !prepareFn || !stepFn || !blobFn || !bytesFn || !doubleFn || !textFn ||
        !finalizeFn || !closeFn) {
        FreeLibrary(lib);
        return result;
    }

    void* db = nullptr;
    if (openFn(path.c_str(), &db, 0x00000001, nullptr) != 0 || !db) {
        FreeLibrary(lib);
        return result;
    }

    std::string brushName;
    void* nodeStmt = nullptr;
    if (prepareFn(db, "SELECT NodeName FROM Node LIMIT 1;", -1, &nodeStmt, nullptr) == 0 && nodeStmt) {
        if (stepFn(nodeStmt) == 100) {
            const unsigned char* txt = textFn(nodeStmt, 0);
            if (txt) brushName = reinterpret_cast<const char*>(txt);
        }
        finalizeFn(nodeStmt);
    }
    if (brushName.empty()) {
        brushName = path;
        const size_t slash = brushName.find_last_of("/\\");
        if (slash != std::string::npos) brushName = brushName.substr(slash + 1);
        const size_t dot = brushName.find_last_of('.');
        if (dot != std::string::npos) brushName = brushName.substr(0, dot);
    }
    if (brushName.empty()) brushName = "Clip Studio Brush";

    double brushSize = 0.0, interval = 0.0, opacity = 1.0, flow = 1.0, hardness = 1.0;
    double rotation = 0.0, rotationRandom = 0.0, blur = 0.0, thickness = 100.0;
    double rotationEffector = 0.0, patternOrderType = 3.0;
    double reverseH = 0.0, reverseV = 0.0;
    double useIn = 0.0, inLength = 0.0, inLengthUnit = 0.0, inRatio = 100.0;
    double brushSizeUnit = 0.0;
    double useOut = 0.0, outLength = 0.0, outLengthUnit = 0.0, outRatio = 100.0;
    int usePatternImage = 0, blendByDarken = 0;
    std::vector<uint8_t> patternArray;
    float pressureSizeMin = 0.18f, pressureSizeMax = 1.0f;
    float pressureOpacityMin = 0.08f, pressureOpacityMax = 1.0f;
    bool opacityRangeRead = false, flowRangeRead = false;
    float flowMin = 0.0f, flowMax = 1.0f;
    bool curveActive = false;
    std::array<std::array<float, 2>, 5> pressureCurve{};
    // The Node row points at the live Variant (NodeVariantID); the init variant is
    // the reset-to-default copy and a sparse override row may sort first, so
    // select by ID when available and fall back to the first full row.
    double nodeVariantId = -1.0;
    {
        void* nodeVarStmt = nullptr;
        if (prepareFn(db, "SELECT NodeVariantID FROM Node LIMIT 1;", -1, &nodeVarStmt, nullptr) == 0 && nodeVarStmt) {
            if (stepFn(nodeVarStmt) == 100) nodeVariantId = doubleFn(nodeVarStmt, 0);
            finalizeFn(nodeVarStmt);
        }
    }
    void* varStmt = nullptr;
    const char* kVariantCols =
        "BrushSize, BrushInterval, Opacity, BrushFlow, BrushHardness, "
        "BrushRotation, BrushRotationRandomScale, BrushBlur, BrushThickness, "
        "BrushUsePatternImage, BrushPatternImageArray, BrushBlendPatternByDarken, "
        "BrushSizeEffector, BrushOpacityEffector, BrushFlowEffector, "
        "BrushRotationEffector, BrushPatternOrderType, BrushPatternReverseHorizontal, "
        "BrushPatternReverseVertical, BrushUseIn, BrushInLength, BrushInLengthUnit, BrushInRatio, "
        "BrushSizeUnit, BrushUseOut, BrushOutLength, BrushOutLengthUnit, BrushOutRatio";
    std::string variantSql;
    if (nodeVariantId > 0.0) {
        char idBuf[32];
        std::snprintf(idBuf, sizeof(idBuf), "%lld", static_cast<long long>(nodeVariantId));
        variantSql = std::string("SELECT ") + kVariantCols + " FROM Variant WHERE VariantID=" + idBuf + " LIMIT 1;";
    } else {
        variantSql = std::string("SELECT ") + kVariantCols +
                     " FROM Variant WHERE BrushSize IS NOT NULL ORDER BY _PW_ID LIMIT 1;";
    }
    if (prepareFn(db, variantSql.c_str(), -1, &varStmt, nullptr) != 0 || !varStmt) {
        // Older exports may lack the newer columns; retry with the legacy set.
        varStmt = nullptr;
        if (prepareFn(db, "SELECT BrushSize, BrushInterval, Opacity, BrushFlow, BrushHardness, "
                           "BrushRotation, BrushRotationRandomScale, BrushBlur, BrushThickness, "
                           "BrushUsePatternImage, BrushPatternImageArray, BrushBlendPatternByDarken, "
                           "BrushSizeEffector, BrushOpacityEffector "
                           "FROM Variant WHERE BrushSize IS NOT NULL ORDER BY _PW_ID LIMIT 1;",
                      -1, &varStmt, nullptr) != 0 || !varStmt) {
            varStmt = nullptr;
        }
    }
    if (varStmt) {
        if (stepFn(varStmt) == 100) {
            brushSize = doubleFn(varStmt, 0);
            interval = doubleFn(varStmt, 1);
            opacity = doubleFn(varStmt, 2) / 100.0;
            flow = doubleFn(varStmt, 3) / 100.0;
            hardness = doubleFn(varStmt, 4) / 100.0;
            rotation = doubleFn(varStmt, 5);
            rotationRandom = doubleFn(varStmt, 6) / 100.0;
            blur = doubleFn(varStmt, 7);
            thickness = doubleFn(varStmt, 8);
            usePatternImage = static_cast<int>(doubleFn(varStmt, 9));
            if (const void* pa = blobFn(varStmt, 10)) {
                const int n = bytesFn(varStmt, 10);
                if (n > 0) {
                    patternArray.resize(static_cast<size_t>(n));
                    std::memcpy(patternArray.data(), pa, static_cast<size_t>(n));
                }
            }
            blendByDarken = static_cast<int>(doubleFn(varStmt, 11));
            rotationEffector = doubleFn(varStmt, 15);
            patternOrderType = doubleFn(varStmt, 16);
            reverseH = doubleFn(varStmt, 17);
            reverseV = doubleFn(varStmt, 18);
            useIn = doubleFn(varStmt, 19);
            inLength = doubleFn(varStmt, 20);
            inLengthUnit = doubleFn(varStmt, 21);
            inRatio = doubleFn(varStmt, 22);
            brushSizeUnit = doubleFn(varStmt, 23);
            useOut = doubleFn(varStmt, 24);
            outLength = doubleFn(varStmt, 25);
            outLengthUnit = doubleFn(varStmt, 26);
            outRatio = doubleFn(varStmt, 27);
            // Effector blobs (big-endian): [len][240][flags][min][max]... then a graph
            // object [len][type][inputMax][12][count][16][(double x, double y) * count].
            // Flags bit 0x10 selects pen pressure as the input. The graph maps pressure
            // across the min..max range; an identity graph leaves the range linear.
            auto readEffector = [&](int col, float& lo, float& hi, bool& rangeRead,
                                    std::array<std::array<float, 2>, 5>& graph, bool& graphSet) {
                const void* p = blobFn(varStmt, col);
                const int n = bytesFn(varStmt, col);
                if (!p || n < 20) return;
                const uint8_t* q = static_cast<const uint8_t*>(p);
                auto be32at = [&](size_t o) -> int32_t {
                    if (o + 4 > static_cast<size_t>(n)) return -1;
                    const uint32_t v = (static_cast<uint32_t>(q[o]) << 24) |
                                       (static_cast<uint32_t>(q[o + 1]) << 16) |
                                       (static_cast<uint32_t>(q[o + 2]) << 8) |
                                       static_cast<uint32_t>(q[o + 3]);
                    return static_cast<int32_t>(v);
                };
                const int32_t flags = be32at(8);
                if (!(flags & 0x10)) return; // pen-pressure input not enabled
                const int32_t a = be32at(12), b = be32at(16);
                if (a >= 0 && b >= 0 && a <= 100 && b <= 100 && b > a) {
                    lo = std::clamp(static_cast<float>(a) / 100.0f, 0.01f, 1.0f);
                    hi = std::clamp(static_cast<float>(b) / 100.0f, lo, 1.0f);
                    rangeRead = true;
                }
                // Graph object at offset 32; validate its fixed sub-header, then sample.
                if (n < 56 || be32at(44) != 12 || be32at(52) != 16) return;
                const int32_t count = be32at(48);
                if (count < 2 || count > 64 || 56 + static_cast<size_t>(count) * 16 > static_cast<size_t>(n)) return;
                auto beDouble = [&](size_t o) {
                    uint64_t bits = 0;
                    for (int i = 0; i < 8; ++i) bits = (bits << 8) | q[o + static_cast<size_t>(i)];
                    double v = 0.0;
                    std::memcpy(&v, &bits, sizeof(v));
                    return static_cast<float>(v);
                };
                std::vector<std::pair<float, float>> pts;
                for (int32_t i = 0; i < count; ++i) {
                    const size_t o = 56 + static_cast<size_t>(i) * 16;
                    const float gx = beDouble(o), gy = beDouble(o + 8);
                    if (!std::isfinite(gx) || !std::isfinite(gy)) return;
                    pts.emplace_back(std::clamp(gx, 0.0f, 1.0f), std::clamp(gy, 0.0f, 1.0f));
                }
                std::sort(pts.begin(), pts.end());
                bool nonIdentity = false;
                const float xs[5] = {0.0f, 0.25f, 0.5f, 0.75f, 1.0f};
                for (int i = 0; i < 5; ++i) {
                    float y = pts.back().second;
                    if (xs[i] <= pts.front().first) {
                        y = pts.front().second;
                    } else {
                        for (size_t k = 1; k < pts.size(); ++k) {
                            if (xs[i] <= pts[k].first) {
                                const float span = pts[k].first - pts[k - 1].first;
                                const float t = span > 1e-6f ? (xs[i] - pts[k - 1].first) / span : 0.0f;
                                y = pts[k - 1].second + (pts[k].second - pts[k - 1].second) * t;
                                break;
                            }
                        }
                    }
                    graph[static_cast<size_t>(i)] = {xs[i], std::clamp(y, 0.0f, 1.0f)};
                    if (std::fabs(graph[static_cast<size_t>(i)][1] - xs[i]) > 0.01f) nonIdentity = true;
                }
                if (nonIdentity) graphSet = true;
            };
            {
                std::array<std::array<float, 2>, 5> sizeGraph{}, opacityGraph{};
                bool sizeGraphSet = false, opacityGraphSet = false, discardRange = false;
                std::array<std::array<float, 2>, 5> discardGraph;
                bool discardGraphSet = false;
                readEffector(12, pressureSizeMin, pressureSizeMax, discardRange, sizeGraph, sizeGraphSet);
                readEffector(13, pressureOpacityMin, pressureOpacityMax, opacityRangeRead, opacityGraph, opacityGraphSet);
                readEffector(14, flowMin, flowMax, flowRangeRead, discardGraph, discardGraphSet);
                // The engine has one shared pressure curve; CSP authors separate size and
                // opacity graphs. Prefer the size graph, then opacity (flow graph noted).
                if (sizeGraphSet) { pressureCurve = sizeGraph; curveActive = true; }
                else if (opacityGraphSet) { pressureCurve = opacityGraph; curveActive = true; }
            }
        }
        finalizeFn(varStmt);
    }

    // Clip Studio pattern brushes store every pattern image as a separate MaterialFile row;
    // follow BrushPatternImageArray so duplicate entries weight patterns exactly like CSP.
    struct TipEntry {
        std::string uuid;
        std::shared_ptr<const BrushTipBitmap> tip;
        bool fullRes = false; // true when extracted from the layer payload, not the thumbnail
    };
    std::vector<TipEntry> entries;
    void* fileStmt = nullptr;
    if (prepareFn(db, "SELECT FileData, CatalogPath FROM MaterialFile ORDER BY _PW_ID;",
                  -1, &fileStmt, nullptr) == 0 && fileStmt) {
        while (stepFn(fileStmt) == 100) {
            const void* blob = blobFn(fileStmt, 0);
            const int blobBytes = bytesFn(fileStmt, 0);
            if (!blob || blobBytes <= 0) continue;
            std::vector<uint8_t> tarBytes(static_cast<size_t>(blobBytes));
            std::memcpy(tarBytes.data(), blob, static_cast<size_t>(blobBytes));
            std::vector<uint8_t> pngBytes;
            if (!tarLargestPng(tarBytes, pngBytes)) continue;
            auto tip = decodePngTip(pngBytes.data(), pngBytes.size());
            if (!tip) continue;
            // Prefer the full-resolution tile payload over the small thumbnail when the
            // layer file carries one (validated against the thumbnail before use).
            bool fullRes = false;
            if (auto full = extractCspFullResTip(tarBytes, *tip)) {
                tip = std::move(full);
                fullRes = true;
            }
            // CSP "reverse pattern horizontally/vertically" flips the stamp image.
            if (reverseH > 0.5 || reverseV > 0.5) {
                auto flipped = std::make_shared<BrushTipBitmap>();
                flipped->width = tip->width;
                flipped->height = tip->height;
                flipped->alpha.resize(tip->alpha.size());
                for (int32_t yy = 0; yy < tip->height; ++yy) {
                    const int32_t sy = reverseV > 0.5 ? (tip->height - 1 - yy) : yy;
                    const uint8_t* srcRow = &tip->alpha[static_cast<size_t>(sy) * tip->width];
                    uint8_t* dstRow = &flipped->alpha[static_cast<size_t>(yy) * tip->width];
                    for (int32_t xx = 0; xx < tip->width; ++xx) {
                        const int32_t sx = reverseH > 0.5 ? (tip->width - 1 - xx) : xx;
                        dstRow[xx] = srcRow[sx];
                    }
                }
                tip = std::move(flipped);
            }
            // CSP's "blur" softens the pattern edges; scale it into the tip's resolution.
            if (blur > 0.0) {
                const int maxDim = std::max(tip->width, tip->height);
                int radius = static_cast<int>(std::lround(blur * 0.01 * static_cast<double>(maxDim)));
                radius = std::clamp(radius, 0, 32);
                tip = blurTipAlpha(tip, radius);
            }
            std::string catalog;
            if (const unsigned char* txt = textFn(fileStmt, 1)) {
                catalog = reinterpret_cast<const char*>(txt);
            }
            const std::string uuid =
                catalog.size() >= 36 ? catalog.substr(catalog.size() - 36) : std::string();
            entries.push_back({uuid, std::shared_ptr<const BrushTipBitmap>(std::move(tip)), fullRes});
        }
        finalizeFn(fileStmt);
    }

    std::vector<std::shared_ptr<const BrushTipBitmap>> patternSequence;
    bool firstTipFullRes = false;
    for (const auto& uuid : sutPatternUuids(patternArray)) {
        for (const auto& entry : entries) {
            if (!uuid.empty() && entry.uuid == uuid) {
                if (patternSequence.empty()) firstTipFullRes = entry.fullRes;
                patternSequence.push_back(entry.tip);
                break;
            }
        }
    }
    if (patternSequence.empty()) {
        for (const auto& entry : entries) {
            if (patternSequence.empty()) firstTipFullRes = entry.fullRes;
            patternSequence.push_back(entry.tip);
        }
    }

    if (!patternSequence.empty()) {
        ImportedBrush brush;
        brush.name = brushName;
        brush.settings = importedTipSettings(patternSequence.front());
        brush.settings.customTip = patternSequence.front();
        brush.settings.customTips = patternSequence;
        if (patternSequence.size() > 1) brush.settings.customTip.reset();
        float defaultSize = static_cast<float>(brushSize);
        if (usePatternImage != 0 && brushSizeUnit > 1.5 && brushSizeUnit < 2.5) {
            // BrushSizeUnit 2 stores the size in 10px units, verified against CSP
            // itself: its Ground brush on a 2363px pattern stores 30.0 and CSP
            // displays (and stamps) 300.0px; Light crosshatch stores 50.0 and
            // displays 500.0. (Editing the size in CSP rewrites it as unit-0 px.)
            defaultSize *= 10.0f;
        }
        if (defaultSize > 0.0f) {
            brush.settings.size = std::clamp(defaultSize, 4.0f, 2000.0f);
        }
        if (interval > 0.0) {
            float spacing = static_cast<float>(interval / 100.0);
            if (usePatternImage != 0 && !firstTipFullRes) {
                // CSP pattern tips are soft; the embedded thumbnail is a hard silhouette, so wider
                // spacing keeps the individual cloud puffs visible instead of merging into a line.
                // Full-resolution tips carry their own soft detail, so the authored spacing stands.
                spacing = std::max(spacing, 0.45f);
            }
            brush.settings.spacing = std::clamp(spacing, 0.02f, 1.0f);
        }
        brush.settings.opacity = std::clamp(static_cast<float>(opacity), 0.05f, 1.0f);
        brush.settings.flow = std::clamp(static_cast<float>(flow), 0.05f, 1.0f);
        brush.settings.hardness = std::clamp(static_cast<float>(hardness), 0.0f, 1.0f);
        brush.settings.angleDeg = static_cast<float>(rotation);
        brush.settings.randomRotation =
            std::clamp(static_cast<float>(rotationRandom), 0.0f, 1.0f);
        brush.settings.sizeJitter = std::min(0.30f, brush.settings.randomRotation * 0.30f);
        brush.settings.roundness = std::clamp(static_cast<float>(thickness / 100.0), 0.1f, 1.0f);
        // CSP effector ranges/graphs are the authored pressure response (linear
        // between min/max unless a graph bends it), so no extra gamma shaping.
        brush.settings.pressureGamma = 1.0f;
        if (curveActive) {
            brush.settings.pressureCurve = pressureCurve;
            brush.settings.pressureCurveActive = true;
        }
        // Angle controllers (BrushRotationEffector bits): 0x10 pen direction (tilt
        // azimuth), 0x20 barrel rotation, 0x40 stroke direction (direction of line).
        const int rotEff = static_cast<int>(rotationEffector);
        if (rotEff & 0x10) brush.settings.tiltAngle = true;
        if (rotEff & 0x20) brush.settings.barrelAngle = true;
        if (rotEff & 0x40) brush.settings.directionRotation = 1.0f;
        // Pattern order type 0 cycles the pattern images in order; 3 picks randomly.
        if (patternOrderType < 0.5) brush.settings.patternSequential = true;
        // Stroke-start taper ("In"): size ramps from InRatio up over InLength.
        if (useIn > 0.5 && inLength > 0.0) {
            brush.settings.taperInPx = inLengthUnit < 0.5
                ? static_cast<float>(inLength)
                : static_cast<float>(inLength / 100.0) * brush.settings.size;
            brush.settings.taperRatio = std::clamp(static_cast<float>(inRatio / 100.0), 0.05f, 1.0f);
        }
        // Stroke-end taper ("Out"): size ramps down to OutRatio over OutLength.
        if (useOut > 0.5 && outLength > 0.0) {
            brush.settings.taperOutPx = outLengthUnit < 0.5
                ? static_cast<float>(outLength)
                : static_cast<float>(outLength / 100.0) * brush.settings.size;
            brush.settings.taperOutRatio = std::clamp(static_cast<float>(outRatio / 100.0), 0.05f, 1.0f);
        }
        brush.settings.pressureSizeMin = pressureSizeMin;
        brush.settings.pressureSizeMax = pressureSizeMax;
        // CSP multiplies opacity and flow effector responses; fold the flow range
        // into the opacity range (endpoints exact, middle linearised).
        if (flowRangeRead && opacityRangeRead) {
            pressureOpacityMin = std::clamp(pressureOpacityMin * flowMin, 0.01f, 1.0f);
            pressureOpacityMax = std::clamp(pressureOpacityMax * flowMax, pressureOpacityMin, 1.0f);
        }
        brush.settings.pressureOpacityMin = pressureOpacityMin;
        brush.settings.pressureOpacityMax = pressureOpacityMax;
        brush.settings.blendByDarken = (blendByDarken != 0);
        result.push_back(std::move(brush));
    }

    closeFn(db);
    FreeLibrary(lib);
    return result;
}
#endif // _WIN32

std::vector<ImportedBrush> importSut(const std::string& path,
                                            const std::vector<uint8_t>& data)
{
#ifdef _WIN32
    auto native = importSutWindows(path);
    if (!native.empty()) return native;
#endif
    std::vector<ImportedBrush> result;
    std::string baseName = path;
    const size_t slash = baseName.find_last_of("/\\");
    if (slash != std::string::npos) baseName = baseName.substr(slash + 1);
    const size_t dot = baseName.find_last_of('.');
    if (dot != std::string::npos) baseName = baseName.substr(0, dot);
    if (baseName.empty()) baseName = "CSP Brush";

    std::shared_ptr<BrushTipBitmap> bestTip;
    size_t bestPixels = 0;
    for (size_t i = 0; i + 8 < data.size(); ++i) {
        if (!isPngAt(data, i)) continue;
        const size_t end = pngEnd(data, i);
        if (end == 0) continue;
        auto tip = decodePngTip(data.data() + i, end - i);
        if (tip) {
            const size_t pixels = static_cast<size_t>(tip->width) * static_cast<size_t>(tip->height);
            if (pixels > bestPixels) {
                bestPixels = pixels;
                bestTip = tip;
            }
        }
    }

    if (bestTip) {
        ImportedBrush brush;
        brush.name = baseName;
        brush.settings = importedTipSettings(bestTip);
        result.push_back(std::move(brush));
    }
    return result;
}

} // namespace brush_import_detail

} // namespace canvas::features
