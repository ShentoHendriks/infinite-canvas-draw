#pragma once
// Internal shared declarations for the brush_import translation units.
// Not a public header: only src/features/brush_import_*.cpp (and tests) may include this.
#include "features/brush_import.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace canvas::features::brush_import_detail {

struct AbrPatternImage {
    std::string guid;
    int32_t width = 0;
    int32_t height = 0;
    int32_t channels = 0;
    std::vector<uint8_t> data; // width * height * channels
};

std::vector<uint8_t> readFile(const std::string& path);
void packBitsDecode(const uint8_t* src, size_t srcSize,
                           uint8_t* dst, size_t dstSize);
std::shared_ptr<BrushTipBitmap> makeTip(int32_t width, int32_t height,
                                               const std::vector<uint8_t>& gray,
                                               bool invert);
std::shared_ptr<BrushTipBitmap> decodePngTip(const uint8_t* data, size_t size);
std::shared_ptr<BrushTipBitmap> blurTipAlpha(
    const std::shared_ptr<BrushTipBitmap>& src, int radius);
BrushSettings importedTipSettings(const std::shared_ptr<const BrushTipBitmap>& tip);
bool isPngAt(const std::vector<uint8_t>& data, size_t i);
size_t pngEnd(const std::vector<uint8_t>& data, size_t start);
bool tarLargestPng(const std::vector<uint8_t>& blob, std::vector<uint8_t>& outPng);
std::shared_ptr<const BrushTextureBitmap> makeBrushTexture(const AbrPatternImage& raw,
                                                                  float scalePct);
std::vector<std::string> sutPatternUuids(const std::vector<uint8_t>& blob);
bool tarEntryData(const std::vector<uint8_t>& blob, const char* wantedSuffix,
                         std::vector<uint8_t>& out);
std::shared_ptr<BrushTipBitmap> extractCspFullResTip(const std::vector<uint8_t>& tarBytes,
                                                            const BrushTipBitmap& thumbTip);
std::vector<ImportedBrush> importAbr(const std::string& path,
                                            const std::vector<uint8_t>& data);
std::vector<ImportedBrush> importSut(const std::string& path,
                                            const std::vector<uint8_t>& data);
std::vector<ImportedBrush> importProcreateBrush(const std::string& path,
                                                       const std::vector<uint8_t>& data);
std::vector<ImportedBrush> importImageTip(const std::string& path);
std::vector<ImportedBrush> importBrushFile(const std::string& path);

} // namespace canvas::features::brush_import_detail
