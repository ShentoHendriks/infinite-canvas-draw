#pragma once
#include "core/brush_engine.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace canvas {

// One imported brush stored in the user's global brush library. Lives outside projects so
// every project sees the same imported brushes.
struct BrushLibraryEntry {
    uint32_t id = 0;
    std::string name;
    BrushSettings settings;
    std::string iconFile;             // relative to the library directory
    std::vector<std::string> tipFiles; // relative to the library directory
    // Transient GPU texture + size (not serialized). Stored as uintptr_t so the core layer
    // does not depend on ImGui/SDL types.
    uintptr_t iconTex = 0;
    int32_t iconW = 0;
    int32_t iconH = 0;
};

// User-wide library folder (LOCALAPPDATA/Atelier/brushes on Windows, exe-relative fallback).
std::string defaultBrushLibraryDir(const std::string& exeDir);

// Writes all of a brush's tips and its generated icon into `dir`, filling iconFile/tipFiles.
bool persistBrushFiles(const std::string& dir, BrushLibraryEntry& entry);

// Reads/writes index.json (and loads every referenced tip file).
bool saveBrushLibrary(const std::string& dir, const std::vector<BrushLibraryEntry>& entries);
bool loadBrushLibrary(const std::string& dir, std::vector<BrushLibraryEntry>& out);

// Renders a small stroke preview from the brush settings, and reads/writes RGBA PNG icons.
std::vector<uint8_t> makeBrushIconRGBA(const BrushSettings& settings, int size, int& outW, int& outH);
bool saveIconRGBA(const std::string& path, const uint8_t* rgba, int w, int h);
bool loadIconRGBA(const std::string& path, std::vector<uint8_t>& rgba, int& w, int& h);

} // namespace canvas
