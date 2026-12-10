#pragma once
#include "core/document.hpp"
#include <cstdint>

namespace canvas::app {

// Paste a clipboard image (Win32 clipboard today) as a new image layer
// centered at the given canvas point. Returns false when unavailable/empty.
bool pasteImageFromClipboard(Document& doc, int32_t centerX, int32_t centerY);

} // namespace canvas::app
