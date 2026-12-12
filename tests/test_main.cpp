#include "test_harness.hpp"
#include <cstdio>
#include <cstring>

void runTilesCameraTests();
void runBlendTests();
void runDocumentTests();
void runBrushAbrTests();
void runBrushSutTests();
void runBrushProcreateCspTests();
void runBrushCalibrationTests();
void runPersistenceTests();
void runExportTests();
void runBrushLargeTests();

int main(int argc, char** argv) {
    struct Suite { const char* name; void (*fn)(); };
    static const Suite kSuites[] = {
        {"tiles_camera", runTilesCameraTests},
        {"blend", runBlendTests},
        {"document", runDocumentTests},
        {"brush_abr", runBrushAbrTests},
        {"brush_sut", runBrushSutTests},
        {"brush_procreate_csp", runBrushProcreateCspTests},
        {"brush_calibration", runBrushCalibrationTests},
        {"persistence", runPersistenceTests},
        {"export", runExportTests},
        {"brush_large", runBrushLargeTests}
    };
    const char* filter = (argc > 1) ? argv[1] : nullptr;
    int ran = 0;
    for (const Suite& suite : kSuites) {
        if (filter && std::strcmp(filter, suite.name) != 0) continue;
        const int before = test_harness::gFailures;
        suite.fn();
        ++ran;
        std::printf("[%s] %s\n", test_harness::gFailures == before ? "PASS" : "FAIL", suite.name);
        std::fflush(stdout);
    }
    if (ran == 0) {
        std::fprintf(stderr, "FAILED: no suite named '%s'\n", filter ? filter : "");
        return 2;
    }
    if (test_harness::gFailures == 0) {
        std::printf("PASS: all %d suites of core_tests passed (%d checks)\n", ran, test_harness::gChecks);
        return 0;
    }
    std::fprintf(stderr, "FAILED: %d checks failed\n", test_harness::gFailures);
    return 1;
}
