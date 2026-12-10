#include "app/platform_dialogs.hpp"
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#endif
#include <cstdio>

namespace canvas::app {

std::string showOpenICDrawDialog() {
#ifdef _WIN32
    char fileBuf[512] = {};
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = "Atelier Canvas (*.icdraw)\0*.icdraw\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = sizeof(fileBuf);
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameA(&ofn)) {
        return std::string(fileBuf);
    }
#endif
    return {};
}

std::string showSaveICDrawDialog(const char* currentPath) {
#ifdef _WIN32
    char fileBuf[512] = {};
    if (currentPath && currentPath[0] != '\0') {
        std::snprintf(fileBuf, sizeof(fileBuf), "%s", currentPath);
    }
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = "Atelier Canvas (*.icdraw)\0*.icdraw\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = sizeof(fileBuf);
    ofn.lpstrDefExt = "icdraw";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetSaveFileNameA(&ofn)) {
        return std::string(fileBuf);
    }
#else
    (void)currentPath;
#endif
    return {};
}

std::string showExportFileDialog(const char* defaultName, canvas::ExportImageFormat exportFmt) {
#ifdef _WIN32
    const char* defExt = "png";
    const char* filter = "PNG Image (*.png)\0*.png\0All Files (*.*)\0*.*\0";
    if (exportFmt == canvas::ExportImageFormat::JPEG) {
        defExt = "jpg";
        filter = "JPEG Image (*.jpg;*.jpeg)\0*.jpg;*.jpeg\0All Files (*.*)\0*.*\0";
    } else if (exportFmt == canvas::ExportImageFormat::PDF) {
        defExt = "pdf";
        filter = "PDF Document (*.pdf)\0*.pdf\0All Files (*.*)\0*.*\0";
    }
    char fileBuf[1024] = {};
    if (defaultName && defaultName[0] != '\0') {
        std::snprintf(fileBuf, sizeof(fileBuf), "%s.%s", defaultName, defExt);
    } else {
        std::snprintf(fileBuf, sizeof(fileBuf), "export.%s", defExt);
    }
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = sizeof(fileBuf);
    ofn.lpstrDefExt = defExt;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetSaveFileNameA(&ofn)) {
        return std::string(fileBuf);
    }
#else
    (void)defaultName;
    (void)exportFmt;
#endif
    return {};
}

std::string showBrushImportDialog() {
#ifdef _WIN32
    char fileBuf[1024] = {};
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter =
        "Brush files (*.abr;*.sut;*.brush;*.brushset;*.png;*.jpg;*.webp)\0*.abr;*.sut;*.brush;*.brushset;*.png;*.jpg;*.jpeg;*.webp\0"
        "Photoshop Brushes (*.abr)\0*.abr\0"
        "Clip Studio Brushes (*.sut)\0*.sut\0"
        "Procreate Brushes (*.brush;*.brushset)\0*.brush;*.brushset\0"
        "Brush tip images (*.png;*.jpg;*.webp)\0*.png;*.jpg;*.jpeg;*.webp\0"
        "All Files (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = sizeof(fileBuf);
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameA(&ofn)) return std::string(fileBuf);
#endif
    return {};
}


} // namespace canvas::app
