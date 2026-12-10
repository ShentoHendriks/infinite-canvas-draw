#include "core/brush_library.hpp"
#include "core/half_float.hpp"

#include <nlohmann/json.hpp>
#include <stb_image.h>
#include <stb_image_write.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace canvas {
namespace {

namespace fs = std::filesystem;

constexpr uint32_t kTipMagic = 0x41544254u; // "ATBT"
constexpr uint32_t kTipVersion = 1u;

bool writeTipFile(const std::string& path, const BrushTipBitmap& tip) {
    if (!tip.valid()) return false;
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    f.write(reinterpret_cast<const char*>(&kTipMagic), 4);
    f.write(reinterpret_cast<const char*>(&kTipVersion), 4);
    const uint32_t w = static_cast<uint32_t>(tip.width);
    const uint32_t h = static_cast<uint32_t>(tip.height);
    f.write(reinterpret_cast<const char*>(&w), 4);
    f.write(reinterpret_cast<const char*>(&h), 4);
    f.write(reinterpret_cast<const char*>(tip.alpha.data()),
            static_cast<std::streamsize>(tip.alpha.size()));
    return f.good();
}

std::shared_ptr<BrushTipBitmap> readTipFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return nullptr;
    uint32_t magic = 0, version = 0, w = 0, h = 0;
    f.read(reinterpret_cast<char*>(&magic), 4);
    f.read(reinterpret_cast<char*>(&version), 4);
    f.read(reinterpret_cast<char*>(&w), 4);
    f.read(reinterpret_cast<char*>(&h), 4);
    if (!f || magic != kTipMagic || version != kTipVersion) return nullptr;
    if (w == 0 || h == 0 || static_cast<uint64_t>(w) * h > 64ull * 1024ull * 1024ull) {
        return nullptr;
    }
    auto tip = std::make_shared<BrushTipBitmap>();
    tip->width = static_cast<int32_t>(w);
    tip->height = static_cast<int32_t>(h);
    tip->alpha.resize(static_cast<size_t>(w) * h);
    f.read(reinterpret_cast<char*>(tip->alpha.data()),
           static_cast<std::streamsize>(tip->alpha.size()));
    if (!f) return nullptr;
    return tip;
}

nlohmann::json settingsToJson(const BrushSettings& b) {
    nlohmann::json s;
    s["size"] = b.size;
    s["hardness"] = b.hardness;
    s["opacity"] = b.opacity;
    s["flow"] = b.flow;
    s["spacing"] = b.spacing;
    s["scatter"] = b.scatter;
    s["angleDeg"] = b.angleDeg;
    s["roundness"] = b.roundness;
    s["stabilizer"] = b.stabilizer;
    s["pressureGamma"] = b.pressureGamma;
    s["pressureSize"] = b.pressureSize;
    s["pressureOpacity"] = b.pressureOpacity;
    s["tiltAngle"] = b.tiltAngle;
    s["eraser"] = b.eraser;
    s["tip"] = static_cast<int>(b.tip);
    s["randomRotation"] = b.randomRotation;
    s["sizeJitter"] = b.sizeJitter;
    s["pressureSizeMin"] = b.pressureSizeMin;
    s["pressureSizeMax"] = b.pressureSizeMax;
    s["pressureOpacityMin"] = b.pressureOpacityMin;
    s["pressureOpacityMax"] = b.pressureOpacityMax;
    s["blendByDarken"] = b.blendByDarken;
    s["textureDepthPct"] = b.textureDepthPct;
    s["textureMinDepthPct"] = b.textureMinDepthPct;
    s["textureDepthControl"] = b.textureDepthControl;
    s["textureDepthJitterPct"] = b.textureDepthJitterPct;
    s["textureFadeSteps"] = b.textureFadeSteps;
    s["textureBlendMode"] = b.textureBlendMode;
    s["textureBrightness"] = b.textureBrightness;
    s["textureContrast"] = b.textureContrast;
    s["textureInvert"] = b.textureInvert;
    s["textureEachTip"] = b.textureEachTip;
    s["pressureCurveActive"] = b.pressureCurveActive;
    {
        nlohmann::json pts = nlohmann::json::array();
        for (const auto& pt : b.pressureCurve) pts.push_back({pt[0], pt[1]});
        s["pressureCurve"] = pts;
    }
    s["barrelAngle"] = b.barrelAngle;
    s["initialDirection"] = b.initialDirection;
    s["directionRotation"] = b.directionRotation;
    s["angleFadeSteps"] = b.angleFadeSteps;
    s["angleSweep"] = b.angleSweep;
    s["angleSweepMin"] = b.angleSweepMin;
    s["dualSize"] = b.dualSize;
    s["dualAngleDeg"] = b.dualAngleDeg;
    s["dualRoundness"] = b.dualRoundness;
    s["dualBlendMode"] = b.dualBlendMode;
    s["tiltSize"] = b.tiltSize;
    s["tiltRoundness"] = b.tiltRoundness;
    s["roundnessMin"] = b.roundnessMin;
    s["taperInPx"] = b.taperInPx;
    s["taperRatio"] = b.taperRatio;
    s["taperOutPx"] = b.taperOutPx;
    s["taperOutRatio"] = b.taperOutRatio;
    s["patternSequential"] = b.patternSequential;
    return s;
}

BrushSettings settingsFromJson(const nlohmann::json& s) {
    BrushSettings b;
    if (!s.is_object()) return b;
    auto getF = [&](const char* key, float fallback) {
        return s.contains(key) && s[key].is_number() ? s[key].get<float>() : fallback;
    };
    auto getB = [&](const char* key, bool fallback) {
        return s.contains(key) && s[key].is_boolean() ? s[key].get<bool>() : fallback;
    };
    b.size = getF("size", b.size);
    b.hardness = getF("hardness", b.hardness);
    b.opacity = getF("opacity", b.opacity);
    b.flow = getF("flow", b.flow);
    b.spacing = getF("spacing", b.spacing);
    b.scatter = getF("scatter", b.scatter);
    b.angleDeg = getF("angleDeg", b.angleDeg);
    b.roundness = getF("roundness", b.roundness);
    b.stabilizer = getF("stabilizer", b.stabilizer);
    b.pressureGamma = getF("pressureGamma", b.pressureGamma);
    b.pressureSize = getB("pressureSize", b.pressureSize);
    b.pressureOpacity = getB("pressureOpacity", b.pressureOpacity);
    b.tiltAngle = getB("tiltAngle", b.tiltAngle);
    b.eraser = getB("eraser", b.eraser);
    if (s.contains("tip") && s["tip"].is_number_integer()) {
        const int tip = s["tip"].get<int>();
        if (tip >= 0 && tip <= static_cast<int>(BrushTipKind::GraphiteMech)) {
            b.tip = static_cast<BrushTipKind>(tip);
        }
    }
    b.randomRotation = getF("randomRotation", b.randomRotation);
    b.sizeJitter = getF("sizeJitter", b.sizeJitter);
    b.pressureSizeMin = getF("pressureSizeMin", b.pressureSizeMin);
    b.pressureSizeMax = getF("pressureSizeMax", b.pressureSizeMax);
    b.pressureOpacityMin = getF("pressureOpacityMin", b.pressureOpacityMin);
    b.pressureOpacityMax = getF("pressureOpacityMax", b.pressureOpacityMax);
    b.blendByDarken = getB("blendByDarken", b.blendByDarken);
    b.textureDepthPct = getF("textureDepthPct", b.textureDepthPct);
    b.textureMinDepthPct = getF("textureMinDepthPct", b.textureMinDepthPct);
    b.textureDepthControl = static_cast<int>(getF("textureDepthControl", static_cast<float>(b.textureDepthControl)));
    b.textureDepthJitterPct = getF("textureDepthJitterPct", b.textureDepthJitterPct);
    b.textureFadeSteps = static_cast<int>(getF("textureFadeSteps", static_cast<float>(b.textureFadeSteps)));
    b.textureBlendMode = static_cast<int>(getF("textureBlendMode", static_cast<float>(b.textureBlendMode)));
    b.textureBrightness = getF("textureBrightness", b.textureBrightness);
    b.textureContrast = getF("textureContrast", b.textureContrast);
    b.textureInvert = getB("textureInvert", b.textureInvert);
    b.textureEachTip = getB("textureEachTip", b.textureEachTip);
    b.pressureCurveActive = getB("pressureCurveActive", b.pressureCurveActive);
    b.barrelAngle = getB("barrelAngle", b.barrelAngle);
    b.initialDirection = getB("initialDirection", b.initialDirection);
    b.directionRotation = std::clamp(getF("directionRotation", b.directionRotation), -1.0f, 1.0f);
    b.angleFadeSteps = static_cast<int>(getF("angleFadeSteps", static_cast<float>(b.angleFadeSteps)));
    b.angleSweep = static_cast<int>(getF("angleSweep", static_cast<float>(b.angleSweep)));
    b.angleSweepMin = std::clamp(getF("angleSweepMin", b.angleSweepMin), 0.0f, 1.0f);
    b.dualSize = std::max(0.0f, getF("dualSize", b.dualSize));
    b.dualAngleDeg = getF("dualAngleDeg", b.dualAngleDeg);
    b.dualRoundness = std::clamp(getF("dualRoundness", b.dualRoundness), 0.1f, 1.0f);
    b.dualBlendMode = static_cast<int>(getF("dualBlendMode", static_cast<float>(b.dualBlendMode)));
    b.tiltSize = getB("tiltSize", b.tiltSize);
    b.tiltRoundness = getB("tiltRoundness", b.tiltRoundness);
    b.roundnessMin = std::clamp(getF("roundnessMin", b.roundnessMin), 0.1f, 1.0f);
    b.taperInPx = std::max(0.0f, getF("taperInPx", b.taperInPx));
    b.taperRatio = std::clamp(getF("taperRatio", b.taperRatio), 0.05f, 1.0f);
    b.taperOutPx = std::max(0.0f, getF("taperOutPx", b.taperOutPx));
    b.taperOutRatio = std::clamp(getF("taperOutRatio", b.taperOutRatio), 0.05f, 1.0f);
    b.patternSequential = getB("patternSequential", b.patternSequential);
    if (s.contains("pressureCurve") && s["pressureCurve"].is_array() &&
        s["pressureCurve"].size() == 5) {
        for (size_t i = 0; i < 5; ++i) {
            const auto& pt = s["pressureCurve"][i];
            if (pt.is_array() && pt.size() == 2 && pt[0].is_number() && pt[1].is_number()) {
                b.pressureCurve[i][0] = std::clamp(pt[0].get<float>(), 0.0f, 1.0f);
                b.pressureCurve[i][1] = std::clamp(pt[1].get<float>(), 0.0f, 1.0f);
            }
        }
    }
    return b;
}

constexpr uint32_t kTextureMagic = 0x41544258u; // "ATBX"
constexpr uint32_t kTextureVersion = 1u;

bool writeTextureFile(const std::string& path, const BrushTextureBitmap& tex) {
    if (!tex.valid()) return false;
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    const uint32_t w = static_cast<uint32_t>(tex.width);
    const uint32_t h = static_cast<uint32_t>(tex.height);
    f.write(reinterpret_cast<const char*>(&kTextureMagic), 4);
    f.write(reinterpret_cast<const char*>(&kTextureVersion), 4);
    f.write(reinterpret_cast<const char*>(&w), 4);
    f.write(reinterpret_cast<const char*>(&h), 4);
    f.write(reinterpret_cast<const char*>(&tex.tileW), 4);
    f.write(reinterpret_cast<const char*>(&tex.tileH), 4);
    f.write(reinterpret_cast<const char*>(tex.rgb.data()), static_cast<std::streamsize>(tex.rgb.size()));
    return f.good();
}

std::shared_ptr<BrushTextureBitmap> readTextureFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return nullptr;
    uint32_t magic = 0, version = 0, w = 0, h = 0;
    float tileW = 0, tileH = 0;
    f.read(reinterpret_cast<char*>(&magic), 4);
    f.read(reinterpret_cast<char*>(&version), 4);
    f.read(reinterpret_cast<char*>(&w), 4);
    f.read(reinterpret_cast<char*>(&h), 4);
    f.read(reinterpret_cast<char*>(&tileW), 4);
    f.read(reinterpret_cast<char*>(&tileH), 4);
    if (!f || magic != kTextureMagic || version != kTextureVersion) return nullptr;
    if (w == 0 || h == 0 || static_cast<uint64_t>(w) * h > 64ull * 1024ull * 1024ull) return nullptr;
    auto tex = std::make_shared<BrushTextureBitmap>();
    tex->width = static_cast<int32_t>(w);
    tex->height = static_cast<int32_t>(h);
    tex->tileW = tileW;
    tex->tileH = tileH;
    tex->rgb.resize(static_cast<size_t>(w) * h * 3u);
    f.read(reinterpret_cast<char*>(tex->rgb.data()), static_cast<std::streamsize>(tex->rgb.size()));
    if (!f || !tex->valid()) return nullptr;
    return tex;
}

std::string tipFileName(uint32_t id, size_t index) {
    return "brush_" + std::to_string(id) + "_tip" + std::to_string(index) + ".btip";
}

std::string iconFileName(uint32_t id) {
    return "brush_" + std::to_string(id) + "_icon.png";
}

std::string textureFileName(uint32_t id) {
    return "brush_" + std::to_string(id) + "_texture.btex";
}

std::string dualTipFileName(uint32_t id) {
    return "brush_" + std::to_string(id) + "_dual.btip";
}

} // namespace

std::string defaultBrushLibraryDir(const std::string& exeDir) {
    std::error_code ec;
#ifdef _WIN32
    if (const char* local = std::getenv("LOCALAPPDATA")) {
        const fs::path p = fs::path(local) / "Atelier" / "brushes";
        fs::create_directories(p, ec);
        if (!ec) return p.string();
    }
#endif
    const fs::path fallback = fs::path(exeDir) / ".atelier_brushes";
    fs::create_directories(fallback, ec);
    return fallback.string();
}

std::vector<uint8_t> makeBrushIconRGBA(const BrushSettings& settings, int size,
                                       int& outW, int& outH) {
    size = std::clamp(size, 8, 256);
    outW = size;
    outH = size;
    std::vector<uint8_t> rgba(static_cast<size_t>(size) * size * 4u, 0);

    // Render a small S-curve stroke so the icon shows the brush's actual character
    // (spacing, rotation and pattern), not just a raw tip silhouette.
    SparseTileGrid grid(8);
    BrushEngine engine;
    BrushSettings b = settings;
    b.eraser = false;
    b.stabilizer = 0.0f;
    b.colorR = 1.0f;
    b.colorG = 1.0f;
    b.colorB = 1.0f;
    const float span = static_cast<float>(size) - 6.0f;
    const float target = std::clamp(span * 0.55f, 4.0f, span);
    b.size = std::clamp(b.size, 2.0f, target);
    const ClipRect clip{true, 0, 0, size, size};
    constexpr int kSteps = 48;
    for (int i = 0; i <= kSteps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kSteps);
        const float x = 3.0f + t * span;
        const float y = static_cast<float>(size) * 0.5f +
                        std::sin(t * 6.2831853f) * static_cast<float>(size) * 0.16f;
        const float p = 0.45f + 0.55f * std::sin(t * 3.14159265f);
        const StrokeSample s{x, y, p, 0.0f, 0.0f};
        if (i == 0) {
            engine.beginStroke(s);
            engine.stampDab(grid, b, x, y, p, 0.0f, 0.0f, false, clip);
        } else {
            engine.strokeTo(grid, b, s, false, clip);
        }
    }
    engine.endStroke();

    size_t painted = 0;
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const RGBA16F c = grid.getPixel(x, y);
            const float a = std::clamp(halfToFloat(c.a), 0.0f, 1.0f);
            if (a <= 0.002f) continue;
            uint8_t* p = &rgba[(static_cast<size_t>(y) * size + x) * 4];
            p[0] = 236;
            p[1] = 239;
            p[2] = 246;
            p[3] = static_cast<uint8_t>(std::lround(a * 255.0f));
            ++painted;
        }
    }
    if (painted == 0) {
        // Fallback: a soft dot so every library entry still has a visible icon.
        const float r = static_cast<float>(size) * 0.32f;
        const float cx = static_cast<float>(size) * 0.5f;
        const float cy = static_cast<float>(size) * 0.5f;
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                const float dx = static_cast<float>(x) + 0.5f - cx;
                const float dy = static_cast<float>(y) + 0.5f - cy;
                const float d = std::sqrt(dx * dx + dy * dy) / r;
                if (d >= 1.0f) continue;
                const float a = 1.0f - d * d;
                uint8_t* p = &rgba[(static_cast<size_t>(y) * size + x) * 4];
                p[0] = 236;
                p[1] = 239;
                p[2] = 246;
                p[3] = static_cast<uint8_t>(std::lround(a * 235.0f));
            }
        }
    }
    return rgba;
}

bool saveIconRGBA(const std::string& path, const uint8_t* rgba, int w, int h) {
    if (rgba == nullptr || w <= 0 || h <= 0) return false;
    return stbi_write_png(path.c_str(), w, h, 4, rgba, w * 4) != 0;
}

bool loadIconRGBA(const std::string& path, std::vector<uint8_t>& rgba, int& w, int& h) {
    int channels = 0;
    unsigned char* data = stbi_load(path.c_str(), &w, &h, &channels, 4);
    if (data == nullptr || w <= 0 || h <= 0) {
        if (data != nullptr) stbi_image_free(data);
        return false;
    }
    rgba.assign(data, data + static_cast<size_t>(w) * h * 4u);
    stbi_image_free(data);
    return true;
}

bool persistBrushFiles(const std::string& dir, BrushLibraryEntry& entry) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) return false;

    std::vector<std::shared_ptr<const BrushTipBitmap>> tips = entry.settings.customTips;
    if (tips.empty() && entry.settings.customTip) tips.push_back(entry.settings.customTip);

    entry.tipFiles.clear();
    for (size_t i = 0; i < tips.size(); ++i) {
        if (!tips[i] || !tips[i]->valid()) continue;
        const std::string fileName = tipFileName(entry.id, i);
        if (!writeTipFile((fs::path(dir) / fileName).string(), *tips[i])) return false;
        entry.tipFiles.push_back(fileName);
    }

    entry.dualTipFile.clear();
    if (entry.settings.dualTip && entry.settings.dualTip->valid()) {
        const BrushTipBitmap* dualPtr = entry.settings.dualTip.get();
        bool alreadyTip = false;
        for (const auto& t : tips) if (t && t.get() == dualPtr) alreadyTip = true;
        if (!alreadyTip) {
            const std::string fileName = dualTipFileName(entry.id);
            if (!writeTipFile((fs::path(dir) / fileName).string(), *entry.settings.dualTip)) return false;
            entry.dualTipFile = fileName;
        }
    }

    entry.textureFile.clear();
    if (entry.settings.texture && entry.settings.texture->valid()) {
        const std::string fileName = textureFileName(entry.id);
        if (!writeTextureFile((fs::path(dir) / fileName).string(), *entry.settings.texture)) return false;
        entry.textureFile = fileName;
    }

    int w = 0, h = 0;
    const std::vector<uint8_t> rgba = makeBrushIconRGBA(entry.settings, 64, w, h);
    const std::string icon = iconFileName(entry.id);
    if (!saveIconRGBA((fs::path(dir) / icon).string(), rgba.data(), w, h)) return false;
    entry.iconFile = icon;
    return true;
}

bool saveBrushLibrary(const std::string& dir, const std::vector<BrushLibraryEntry>& entries) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) return false;

    nlohmann::json root;
    root["version"] = 1;
    root["brushes"] = nlohmann::json::array();
    for (const auto& entry : entries) {
        nlohmann::json j;
        j["id"] = entry.id;
        j["name"] = entry.name;
        j["icon"] = entry.iconFile;
        j["tips"] = entry.tipFiles;
        j["dualTip"] = entry.dualTipFile;
        j["texture"] = entry.textureFile;
        j["settings"] = settingsToJson(entry.settings);
        root["brushes"].push_back(std::move(j));
    }

    const fs::path path = fs::path(dir) / "index.json";
    const fs::path tmp = fs::path(dir) / "index.json.tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        const std::string text = root.dump(2);
        f.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!f.good()) return false;
    }
    fs::rename(tmp, path, ec);
    if (ec) {
        fs::remove(path, ec);
        ec.clear();
        fs::rename(tmp, path, ec);
    }
    return !ec;
}

bool loadBrushLibrary(const std::string& dir, std::vector<BrushLibraryEntry>& out) {
    out.clear();
    std::ifstream f((fs::path(dir) / "index.json").string(), std::ios::binary);
    if (!f) return false;
    nlohmann::json root;
    try {
        f >> root;
    } catch (...) {
        return false;
    }
    if (!root.contains("brushes") || !root["brushes"].is_array()) return false;

    for (const auto& j : root["brushes"]) {
        if (!j.is_object()) continue;
        BrushLibraryEntry entry;
        entry.id = j.value("id", 0u);
        entry.name = j.value("name", std::string("Imported Brush"));
        entry.iconFile = j.value("icon", std::string());
        if (j.contains("tips") && j["tips"].is_array()) {
            for (const auto& t : j["tips"]) {
                if (t.is_string()) entry.tipFiles.push_back(t.get<std::string>());
            }
        }
        entry.settings = settingsFromJson(j.value("settings", nlohmann::json::object()));

        std::vector<std::shared_ptr<const BrushTipBitmap>> tips;
        for (const auto& fileName : entry.tipFiles) {
            if (auto tip = readTipFile((fs::path(dir) / fileName).string())) {
                tips.push_back(std::move(tip));
            }
        }
        entry.settings.customTips = tips;
        if (tips.size() > 1) {
            entry.settings.customTip.reset();
        } else if (!tips.empty()) {
            entry.settings.customTip = tips.front();
        }
        entry.dualTipFile = j.value("dualTip", std::string());
        if (!entry.dualTipFile.empty()) {
            entry.settings.dualTip = readTipFile((fs::path(dir) / entry.dualTipFile).string());
        }
        entry.textureFile = j.value("texture", std::string());
        if (!entry.textureFile.empty()) {
            entry.settings.texture =
                readTextureFile((fs::path(dir) / entry.textureFile).string());
        }
        out.push_back(std::move(entry));
    }
    return true;
}

} // namespace canvas
