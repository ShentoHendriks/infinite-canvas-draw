#include "core/text_renderer.hpp"
#include "core/half_float.hpp"
#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>

namespace fs = std::filesystem;

namespace canvas {

std::string findDefaultSystemFont() {
    const char* candidates[] = {
        "C:/Windows/Fonts/segoeui.ttf",
        "C:/Windows/Fonts/arial.ttf",
        "C:/Windows/Fonts/consola.ttf",
        "/System/Library/Fonts/SFNS.ttf",
        "/System/Library/Fonts/Helvetica.ttc",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf"
    };
    for (const char* p : candidates) {
        if (fs::exists(p)) return std::string(p);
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

    FT_Library ft = nullptr;
    if (FT_Init_FreeType(&ft) != 0) return false;

    FT_Face face = nullptr;
    if (FT_New_Face(ft, fontPath.c_str(), 0, &face) != 0) {
        FT_Done_FreeType(ft);
        return false;
    }

    int pxSize = std::clamp(static_cast<int>(std::round(layer.textData.fontSize)), 8, 512);
    FT_Set_Pixel_Sizes(face, 0, static_cast<FT_UInt>(pxSize));

    layer.grid.clear();
    float linR = srgbToLinear(layer.textData.colorSRGB[0]);
    float linG = srgbToLinear(layer.textData.colorSRGB[1]);
    float linB = srgbToLinear(layer.textData.colorSRGB[2]);

    float penX = layer.textData.x;
    float penY = layer.textData.y + static_cast<float>(pxSize);
    float lineHeight = static_cast<float>(pxSize) * 1.25f;

    for (unsigned char ch : layer.textData.text) {
        if (ch == '\n') {
            penX = layer.textData.x;
            penY += lineHeight;
            continue;
        }
        if (FT_Load_Char(face, ch, FT_LOAD_RENDER) != 0) continue;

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

    FT_Done_Face(face);
    FT_Done_FreeType(ft);
    return true;
}

} // namespace canvas
