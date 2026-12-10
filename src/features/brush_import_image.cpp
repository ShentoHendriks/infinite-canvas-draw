#include "features/brush_import_internal.hpp"
#include <cctype>
#include <stb_image.h>
#include <algorithm>
#include <cstring>
#include <memory>

namespace canvas::features {

namespace brush_import_detail {

std::vector<ImportedBrush> importImageTip(const std::string& path)
{
    std::vector<ImportedBrush> result;
    int w = 0, h = 0, channels = 0;
    uint8_t* decoded = stbi_load(path.c_str(), &w, &h, &channels, 4);
    if (!decoded || w <= 0 || h <= 0) {
        if (decoded) stbi_image_free(decoded);
        return result;
    }
    auto tip = std::make_shared<BrushTipBitmap>();
    tip->width = w;
    tip->height = h;
    tip->alpha.resize(static_cast<size_t>(w) * static_cast<size_t>(h));
    bool hasAlpha = false;
    for (size_t i = 0; i < tip->alpha.size(); ++i) {
        if (decoded[i * 4 + 3] != 0 && decoded[i * 4 + 3] != 255) hasAlpha = true;
    }
    for (size_t i = 0; i < tip->alpha.size(); ++i) {
        if (hasAlpha) {
            tip->alpha[i] = decoded[i * 4 + 3];
        } else {
            const int luma = (decoded[i * 4 + 0] * 77 + decoded[i * 4 + 1] * 150 +
                              decoded[i * 4 + 2] * 29) >> 8;
            tip->alpha[i] = static_cast<uint8_t>(255 - luma);
        }
    }
    stbi_image_free(decoded);
    ImportedBrush brush;
    const size_t slash = path.find_last_of("/\\");
    brush.name = slash == std::string::npos ? path : path.substr(slash + 1);
    brush.settings = importedTipSettings(tip);
    result.push_back(std::move(brush));
    return result;
}

std::vector<ImportedBrush> importBrushFile(const std::string& path)
{
    std::vector<uint8_t> data = readFile(path);
    if (data.empty()) return {};
    std::string lower = path;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    if (lower.size() >= 4 && lower.substr(lower.size() - 4) == ".abr") {
        return importAbr(path, data);
    }
    if (lower.size() >= 4 && lower.substr(lower.size() - 4) == ".sut") {
        return importSut(path, data);
    }
    if ((lower.size() >= 9 && lower.substr(lower.size() - 9) == ".brushset") ||
        (lower.size() >= 6 && lower.substr(lower.size() - 6) == ".brush")) {
        return importProcreateBrush(path, data);
    }
    if (lower.size() >= 4 &&
        (lower.substr(lower.size() - 4) == ".png" || lower.substr(lower.size() - 4) == ".jpg" ||
         lower.substr(lower.size() - 4) == ".jpeg" || lower.substr(lower.size() - 5) == ".webp")) {
        return importImageTip(path);
    }
    // Sniff ABR magic and SQLite header for extensionless files.
    if (data.size() >= 4 && std::memcmp(data.data(), "8BIM", 4) == 0) {
        return importAbr(path, data);
    }
    if (data.size() >= 4 && std::memcmp(data.data(), "PK\x03\x04", 4) == 0) {
        auto procreate = importProcreateBrush(path, data);
        if (!procreate.empty()) return procreate;
    }
    return {};
}

} // namespace brush_import_detail

std::vector<ImportedBrush> importBrushFile(const std::string& path)
{
    return brush_import_detail::importBrushFile(path);
}

} // namespace canvas::features
