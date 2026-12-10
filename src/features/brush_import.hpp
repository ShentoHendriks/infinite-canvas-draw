#pragma once
#include "core/brush_engine.hpp"
#include <string>
#include <vector>

namespace canvas::features {

struct ImportedBrush {
    std::string name;
    BrushSettings settings;
};

// Imports a brush file (Photoshop .abr, Clip Studio Paint .sut,
// Procreate .brush/.brushset, or a PNG/JPG/WebP image tip) by extension,
// with magic-byte sniffing for extensionless files. Returns an empty
// vector when the file cannot be read or recognized.
std::vector<ImportedBrush> importBrushFile(const std::string& path);

} // namespace canvas::features
