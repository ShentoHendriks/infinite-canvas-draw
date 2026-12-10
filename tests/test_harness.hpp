#pragma once
#include "core/brush_engine.hpp"
#include "core/brush_library.hpp"
#include "core/camera.hpp"
#include "core/color_space.hpp"
#include "core/document.hpp"
#include "core/frame_presets.hpp"
#include "core/half_float.hpp"
#include "core/pen_calibration.hpp"
#include "core/sparse_tile_grid.hpp"
#include "core/text_renderer.hpp"
#include "core/tools_engine.hpp"
#include "features/brush_import.hpp"
#include "features/brush_import_internal.hpp" // detail helpers exercised by tests
#include "io/project_io.hpp"
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h> // winsqlite3 SUT fixture below (previously leaked in via brush_import.hpp)
#endif
#include <zstd.h>
#include <zlib.h>
#include <stb_image_write.h>
#include <stb_image.h>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;


namespace test_harness {

inline int gFailures = 0;
inline int gChecks = 0;

inline fs::path brushTestTmpDir() {
    fs::path dir = fs::temp_directory_path() / "infinite_canvas_brush_tests";
    fs::create_directories(dir);
    return dir;
}

inline static void be16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v >> 8));
    out.push_back(static_cast<uint8_t>(v));
}

inline static void be32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v >> 24));
    out.push_back(static_cast<uint8_t>(v >> 16));
    out.push_back(static_cast<uint8_t>(v >> 8));
    out.push_back(static_cast<uint8_t>(v));
}

inline static std::vector<uint8_t> readAllBytes(const std::string& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return {};
    const auto n = f.tellg();
    std::vector<uint8_t> data(static_cast<size_t>(n));
    f.seekg(0);
    f.read(reinterpret_cast<char*>(data.data()), n);
    return data;
}

} // namespace test_harness

using test_harness::be16;
using test_harness::be32;
using test_harness::readAllBytes;

#define CHECK(cond, msg) do { test_harness::gChecks++; if (!(cond)) { std::fprintf(stderr, "FAIL: %s\n", msg); test_harness::gFailures++; } } while (0)
