#pragma once
#include "core/document.hpp"
#include "io/project_io.hpp"
#include <string>

namespace canvas::app {

// Native file dialogs (Win32 GetOpenFileName/GetSaveFileNameA today;
// return an empty string when no dialog is available on the platform).
std::string showOpenICDrawDialog();
std::string showSaveICDrawDialog(const char* currentPath);
std::string showExportFileDialog(const char* defaultName, ExportImageFormat exportFmt);
std::string showBrushImportDialog();

} // namespace canvas::app
