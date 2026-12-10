#include "io/project_io.hpp"
#include "io/project_io_internal.hpp"
#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>

namespace canvas {

namespace fs = std::filesystem;
using json = nlohmann::json;

bool saveAtelierSession(const AtelierSessionState& session, const std::string& path)
{
    json j;
    j["recentFiles"] = session.recentFiles;
    j["lastProjectPath"] = session.lastProjectPath;
    j["hasNamedProject"] = session.hasNamedProject;
    j["wasUnsaved"] = session.wasUnsaved;
    j["penCalibrated"] = session.penCalibration.calibrated;
    j["penSoft"] = session.penCalibration.soft;
    j["penUsual"] = session.penCalibration.usual;
    j["penHard"] = session.penCalibration.hard;
    j["penStrength"] = session.penCalibration.strength;
    j["penUsageCount"] = session.penUsageCount;
    j["penCalOptOut"] = session.penCalOptOut;
    if (session.hasWindowRect) {
        j["winX"] = session.windowX;
        j["winY"] = session.windowY;
        j["winW"] = session.windowW;
        j["winH"] = session.windowH;
        j["winMax"] = session.windowMaximized;
    }
    {
        json arr = json::array();
        for (const auto& sz : session.customFrameSizes) {
            const FrameSizePreset clean = sanitizeFrameSizePreset(sz);
            arr.push_back({{"name", clean.name}, {"w", clean.width}, {"h", clean.height}});
        }
        j["customFrameSizes"] = std::move(arr);
    }
    j["framePaperDpi"] = sanitizeFramePaperDpi(session.framePaperDpi);
    j["framePaperLandscape"] = session.framePaperLandscape;
    std::string tmpPath = path + ".tmp";
    {
        std::ofstream out(tmpPath, std::ios::binary);
        if (!out) return false;
        std::string s = j.dump(2);
        out.write(s.data(), static_cast<std::streamsize>(s.size()));
        if (!out) return false;
    }
    std::error_code ec;
    fs::rename(tmpPath, path, ec);
    if (ec) {
        fs::remove(path, ec);
        ec.clear();
        fs::rename(tmpPath, path, ec);
    }
    return !ec;
}

bool loadAtelierSession(AtelierSessionState& session, const std::string& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    json j = json::parse(content, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return false;
    session.recentFiles.clear();
    if (j.contains("recentFiles") && j["recentFiles"].is_array()) {
        for (const auto& item : j["recentFiles"]) {
            if (item.is_string()) {
                std::string p = item.get<std::string>();
                if (!p.empty() && fs::exists(p)) {
                    session.recentFiles.push_back(std::move(p));
                }
            }
        }
    }
    session.lastProjectPath = j.value("lastProjectPath", std::string("Untitled.icdraw"));
    session.hasNamedProject = j.value("hasNamedProject", false);
    session.wasUnsaved = j.value("wasUnsaved", false);
    session.penCalibration.calibrated = j.value("penCalibrated", false);
    session.penCalibration.soft = j.value("penSoft", 0.05f);
    session.penCalibration.usual = j.value("penUsual", 0.30f);
    session.penCalibration.hard = j.value("penHard", 0.70f);
    session.penCalibration.strength = j.value("penStrength", 1.0f);
    session.penUsageCount = j.value("penUsageCount", 0u);
    session.penCalOptOut = j.value("penCalOptOut", false);
    session.hasWindowRect = j.contains("winW") && j.contains("winH");
    if (session.hasWindowRect) {
        session.windowX = j.value("winX", 0);
        session.windowY = j.value("winY", 0);
        session.windowW = j.value("winW", 1440);
        session.windowH = j.value("winH", 900);
        session.windowMaximized = j.value("winMax", false);
    }
    session.customFrameSizes.clear();
    if (j.contains("customFrameSizes") && j["customFrameSizes"].is_array()) {
        for (const auto& item : j["customFrameSizes"]) {
            if (!item.is_object()) continue;
            FrameSizePreset p;
            p.name = item.value("name", std::string());
            p.width = item.value("w", 0);
            p.height = item.value("h", 0);
            addCustomFrameSize(session.customFrameSizes, std::move(p));
        }
    }
    session.framePaperDpi = sanitizeFramePaperDpi(j.value("framePaperDpi", 300));
    session.framePaperLandscape = j.value("framePaperLandscape", false);
    session.penCalibration = sanitizePenCalibration(session.penCalibration);
    return true;
}

} // namespace canvas
