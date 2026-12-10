#include "app/clipboard.hpp"
#include "io/project_io.hpp"
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#endif
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace canvas::app {

bool pasteImageFromClipboard(canvas::Document& doc, int32_t centerX, int32_t centerY) {
#ifdef _WIN32
    if (!OpenClipboard(nullptr)) return false;

    bool pasted = false;
    if (IsClipboardFormatAvailable(CF_DIB)) {
        HANDLE hDib = GetClipboardData(CF_DIB);
        if (hDib) {
            const uint8_t* ptr = static_cast<const uint8_t*>(GlobalLock(hDib));
            if (ptr) {
                const SIZE_T totalBytes = GlobalSize(hDib);
                if (totalBytes >= sizeof(BITMAPINFOHEADER)) {
                    const auto* bih = reinterpret_cast<const BITMAPINFOHEADER*>(ptr);
                    const int32_t w = bih->biWidth;
                    const int32_t h = std::abs(bih->biHeight);
                    const bool topDown = (bih->biHeight < 0);
                    const uint16_t bpp = bih->biBitCount;
                    if (w > 0 && h > 0 && (bpp == 24 || bpp == 32) &&
                        (bih->biCompression == BI_RGB || bih->biCompression == BI_BITFIELDS)) {
                        size_t offset = bih->biSize;
                        if (bih->biCompression == BI_BITFIELDS && bih->biSize == sizeof(BITMAPINFOHEADER)) {
                            offset += 12; // 3 DWORD channel masks
                        } else if (bih->biClrUsed > 0) {
                            offset += static_cast<size_t>(bih->biClrUsed) * 4u;
                        }
                        const size_t stride = ((static_cast<size_t>(w) * bpp + 31u) / 32u) * 4u;
                        if (offset + stride * static_cast<size_t>(h) <= totalBytes) {
                            const uint8_t* pixels = ptr + offset;
                            std::vector<uint8_t> rgba(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
                            bool anyNonZeroAlpha = false;
                            if (bpp == 32) {
                                for (int32_t y = 0; y < h; ++y) {
                                    const int32_t srcY = topDown ? y : (h - 1 - y);
                                    const uint8_t* row = pixels + static_cast<size_t>(srcY) * stride;
                                    for (int32_t x = 0; x < w; ++x) {
                                        if (row[x * 4 + 3] != 0) { anyNonZeroAlpha = true; break; }
                                    }
                                    if (anyNonZeroAlpha) break;
                                }
                            }
                            for (int32_t y = 0; y < h; ++y) {
                                const int32_t srcY = topDown ? y : (h - 1 - y);
                                const uint8_t* row = pixels + static_cast<size_t>(srcY) * stride;
                                for (int32_t x = 0; x < w; ++x) {
                                    const size_t di = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4u;
                                    if (bpp == 32) {
                                        rgba[di + 0] = row[x * 4 + 2];
                                        rgba[di + 1] = row[x * 4 + 1];
                                        rgba[di + 2] = row[x * 4 + 0];
                                        rgba[di + 3] = anyNonZeroAlpha ? row[x * 4 + 3] : 255;
                                    } else {
                                        rgba[di + 0] = row[x * 3 + 2];
                                        rgba[di + 1] = row[x * 3 + 1];
                                        rgba[di + 2] = row[x * 3 + 0];
                                        rgba[di + 3] = 255;
                                    }
                                }
                            }
                            pasted = canvas::importImageFromMemoryAsLayer(
                                doc, rgba.data(), w, h, centerX - w / 2, centerY - h / 2, "Pasted Image");
                        }
                    }
                }
                GlobalUnlock(hDib);
            }
        }
    } else if (IsClipboardFormatAvailable(CF_HDROP)) {
        HDROP hDrop = static_cast<HDROP>(GetClipboardData(CF_HDROP));
        if (hDrop) {
            UINT count = DragQueryFileA(hDrop, 0xFFFFFFFF, nullptr, 0);
            for (UINT i = 0; i < count; ++i) {
                char filePath[1024] = {};
                if (DragQueryFileA(hDrop, i, filePath, sizeof(filePath)) > 0) {
                    if (canvas::importImageAsLayer(doc, filePath, centerX, centerY)) {
                        // Re-center image layer around viewport center
                        auto& layer = doc.activeLayer();
                        if (layer.imageData.isImageLayer) {
                            layer.imageData.x = static_cast<float>(centerX) - layer.imageData.width * 0.5f;
                            layer.imageData.y = static_cast<float>(centerY) - layer.imageData.height * 0.5f;
                            canvas::rasterizeImageLayer(layer);
                            doc.markAllCompositeDirty();
                        }
                        pasted = true;
                        break;
                    }
                }
            }
        }
    }

    CloseClipboard();
    return pasted;
#else
    (void)doc; (void)centerX; (void)centerY;
    return false;
#endif
}

} // namespace canvas::app
