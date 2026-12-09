#include "core/text_renderer.hpp"
#include "core/half_float.hpp"
#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;

namespace canvas {

namespace {

struct FreeTypeCache {
    FT_Library lib = nullptr;
    std::unordered_map<std::string, FT_Face> faces;

    FT_Face getFace(const std::string& path) {
        if (!lib && FT_Init_FreeType(&lib) != 0) return nullptr;
        auto it = faces.find(path);
        if (it != faces.end()) return it->second;
        FT_Face face = nullptr;
        if (FT_New_Face(lib, path.c_str(), 0, &face) != 0) return nullptr;
        faces.emplace(path, face);
        return face;
    }

    ~FreeTypeCache() {
        for (auto& [k, f] : faces) {
            if (f) FT_Done_Face(f);
        }
        faces.clear();
        if (lib) {
            FT_Done_FreeType(lib);
            lib = nullptr;
        }
    }
};

FreeTypeCache& ftCache() {
    static FreeTypeCache cache;
    return cache;
}

} // namespace

std::string findDefaultSystemFont() {
    std::vector<std::string> candidates = {
        "assets/fonts/SF-Pro-Text-Regular.otf",
        "assets/fonts/SF-Pro-Display-Regular.otf",
        "assets/fonts/SF-Pro.ttf",
        "assets/fonts/SFPro.ttf",
        "C:/Windows/Fonts/SF-Pro-Text-Regular.otf",
        "C:/Windows/Fonts/SF-Pro-Display-Regular.otf",
        "C:/Windows/Fonts/SF-Pro.ttf",
        "C:/Windows/Fonts/SFPro.ttf"
    };
    if (const char* localApp = std::getenv("LOCALAPPDATA")) {
        std::string userFonts = std::string(localApp) + "/Microsoft/Windows/Fonts/";
        candidates.push_back(userFonts + "SF-Pro-Text-Regular.otf");
        candidates.push_back(userFonts + "SF-Pro-Display-Regular.otf");
        candidates.push_back(userFonts + "SF-Pro.ttf");
        candidates.push_back(userFonts + "SFPro.ttf");
    }
    candidates.insert(candidates.end(), {
        "C:/Windows/Fonts/segoeui.ttf",
        "C:/Windows/Fonts/arial.ttf",
        "C:/Windows/Fonts/consola.ttf",
        "/System/Library/Fonts/SFNS.ttf",
        "/System/Library/Fonts/Helvetica.ttc",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf"
    });
    for (const auto& p : candidates) {
        if (fs::exists(p)) return p;
    }
    return "";
}

bool rasterizeTextLayer(Layer& layer, const std::string& fallbackFontPath) {
    if (!layer.textData.isTextLayer) return false;
    std::string fontPath = layer.textData.fontPath;
    if (fontPath.empty() || !fs::exists(fontPath)) {
        fontPath = !fallbackFontPath.empty() ? fallbackFontPath : findDefaultSystemFont();
    }
    if (fontPath.empty() || !fs::exists(fontPath)) {
        std::fprintf(stderr, "FreeType: no system font found\n");
        return false;
    }

    FT_Face face = ftCache().getFace(fontPath);
    if (!face) return false;

    int pxSize = std::clamp(static_cast<int>(std::round(layer.textData.fontSize)), 8, 512);
    FT_Set_Pixel_Sizes(face, 0, static_cast<FT_UInt>(pxSize));

    layer.grid.clear();
    float linR = srgbToLinear(layer.textData.colorSRGB[0]);
    float linG = srgbToLinear(layer.textData.colorSRGB[1]);
    float linB = srgbToLinear(layer.textData.colorSRGB[2]);

    float penX = layer.textData.x;
    float penY = layer.textData.y + static_cast<float>(pxSize);
    float lineHeight = static_cast<float>(pxSize) * 1.25f;

    const std::string& str = layer.textData.text;
    size_t idx = 0;
    while (idx < str.size()) {
        uint32_t cp = 0;
        uint8_t c0 = static_cast<uint8_t>(str[idx]);
        if ((c0 & 0x80u) == 0) { cp = c0; idx += 1; }
        else if ((c0 & 0xE0u) == 0xC0u && idx + 1 < str.size()) {
            cp = ((c0 & 0x1Fu) << 6) | (static_cast<uint8_t>(str[idx + 1]) & 0x3Fu); idx += 2;
        } else if ((c0 & 0xF0u) == 0xE0u && idx + 2 < str.size()) {
            cp = ((c0 & 0x0Fu) << 12) | ((static_cast<uint8_t>(str[idx + 1]) & 0x3Fu) << 6) | (static_cast<uint8_t>(str[idx + 2]) & 0x3Fu); idx += 3;
        } else if ((c0 & 0xF8u) == 0xF0u && idx + 3 < str.size()) {
            cp = ((c0 & 0x07u) << 18) | ((static_cast<uint8_t>(str[idx + 1]) & 0x3Fu) << 12) | ((static_cast<uint8_t>(str[idx + 2]) & 0x3Fu) << 6) | (static_cast<uint8_t>(str[idx + 3]) & 0x3Fu); idx += 4;
        } else { cp = '?'; idx += 1; }

        if (cp == '\n') {
            penX = layer.textData.x;
            penY += lineHeight;
            continue;
        }
        if (FT_Load_Char(face, static_cast<FT_ULong>(cp), FT_LOAD_RENDER) != 0) continue;

        FT_GlyphSlot g = face->glyph;
        const FT_Bitmap& bm = g->bitmap;
        int32_t baseX = static_cast<int32_t>(std::round(penX)) + g->bitmap_left;
        int32_t baseY = static_cast<int32_t>(std::round(penY)) - g->bitmap_top;

        for (unsigned int row = 0; row < bm.rows; ++row) {
            for (unsigned int col = 0; col < bm.width; ++col) {
                uint8_t cov = bm.buffer[row * bm.pitch + col];
                if (cov == 0) continue;
                float sa = static_cast<float>(cov) / 255.0f;
                int32_t wx = baseX + static_cast<int32_t>(col);
                int32_t wy = baseY + static_cast<int32_t>(row);

                float dr, dg, db, da;
                layer.grid.getPixel(wx, wy).toLinear(dr, dg, db, da);
                float outA = sa + da * (1.0f - sa);
                if (outA > 0.0001f) {
                    float outR = (linR * sa + dr * da * (1.0f - sa)) / outA;
                    float outG = (linG * sa + dg * da * (1.0f - sa)) / outA;
                    float outB = (linB * sa + db * da * (1.0f - sa)) / outA;
                    layer.grid.setPixel(wx, wy, RGBA16F::fromLinear(outR, outG, outB, outA));
                }
            }
        }
        penX += static_cast<float>(g->advance.x >> 6);
    }

    return true;
}

} // namespace canvas
