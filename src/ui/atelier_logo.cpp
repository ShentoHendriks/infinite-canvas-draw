#include "ui/atelier_logo.hpp"

#include <algorithm>
#include <cmath>

namespace canvas::ui {
namespace {

// Mark geometry in a unit square (0..1, y down). The tapered legs give the mark a
// calligraphic brush/nib feel; the amber crossbar is the brand accent.
constexpr float kApexX = 0.50f;
constexpr float kApexY = 0.10f;
constexpr float kLeftX = 0.06f;
constexpr float kLeftY = 0.92f;
constexpr float kRightX = 0.94f;
constexpr float kRightY = 0.92f;
constexpr float kApexW = 0.085f;
constexpr float kFootW = 0.205f;
constexpr float kBarY = 0.585f;
constexpr float kBarX0 = 0.285f;
constexpr float kBarX1 = 0.715f;
constexpr float kBarW = 0.075f;
constexpr float kTileRadius = 0.225f;

struct Col {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
};

constexpr Col kBlue{55, 142, 240};     // Spectrum blue #378EF0
constexpr Col kDeepBlue{38, 128, 235}; // PS blue #2680EB
constexpr Col kAmber{122, 184, 255};   // light Spectrum blue (was amber; logo stays blue)

ImU32 toU32(Col c, float alpha) {
    return IM_COL32(c.r, c.g, c.b,
                    static_cast<int>(std::lround(std::clamp(alpha, 0.0f, 1.0f) * 255.0f)));
}

void quadPoints(ImVec2 a, ImVec2 b, float wa, float wb, ImVec2 q[4]) {
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len < 1e-6f) {
        q[0] = q[1] = q[2] = q[3] = a;
        return;
    }
    const float nx = -dy / len;
    const float ny = dx / len;
    q[0] = ImVec2(a.x + nx * wa * 0.5f, a.y + ny * wa * 0.5f);
    q[1] = ImVec2(b.x + nx * wb * 0.5f, b.y + ny * wb * 0.5f);
    q[2] = ImVec2(b.x - nx * wb * 0.5f, b.y - ny * wb * 0.5f);
    q[3] = ImVec2(a.x - nx * wa * 0.5f, a.y - ny * wa * 0.5f);
}

void taperedStroke(ImDrawList* dl, ImVec2 a, ImVec2 b, float wa, float wb, ImU32 col) {
    ImVec2 q[4];
    quadPoints(a, b, wa, wb, q);
    dl->AddConvexPolyFilled(q, 4, col);
    dl->AddCircleFilled(a, wa * 0.5f, col, 12);
    dl->AddCircleFilled(b, wb * 0.5f, col, 16);
}

// --- Software rasterizer helpers (unit-square space) ---

float cross2(float ax, float ay, float bx, float by, float px, float py) {
    return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

bool pointInQuad(float x, float y, const ImVec2 q[4]) {
    const float s0 = cross2(q[0].x, q[0].y, q[1].x, q[1].y, x, y);
    const float s1 = cross2(q[1].x, q[1].y, q[2].x, q[2].y, x, y);
    const float s2 = cross2(q[2].x, q[2].y, q[3].x, q[3].y, x, y);
    const float s3 = cross2(q[3].x, q[3].y, q[0].x, q[0].y, x, y);
    const bool hasNeg = (s0 < 0.0f) || (s1 < 0.0f) || (s2 < 0.0f) || (s3 < 0.0f);
    const bool hasPos = (s0 > 0.0f) || (s1 > 0.0f) || (s2 > 0.0f) || (s3 > 0.0f);
    return !(hasNeg && hasPos);
}

bool inCircle(float x, float y, ImVec2 c, float r) {
    const float dx = x - c.x;
    const float dy = y - c.y;
    return dx * dx + dy * dy <= r * r;
}

struct MarkShapes {
    ImVec2 rightA, rightB, leftA, leftB, barA, barB;
    float rightWA = 0.0f, rightWB = 0.0f;
    float leftWA = 0.0f, leftWB = 0.0f;
    float barWA = 0.0f, barWB = 0.0f;
    ImVec2 rightQ[4], leftQ[4], barQ[4];
};

MarkShapes makeShapes(float scale) {
    MarkShapes m;
    auto P = [&](float x, float y) {
        return ImVec2(0.5f + (x - 0.5f) * scale, 0.5f + (y - 0.5f) * scale);
    };
    m.rightA = P(kApexX, kApexY);
    m.rightB = P(kRightX, kRightY);
    m.leftA = P(kApexX, kApexY);
    m.leftB = P(kLeftX, kLeftY);
    m.barA = P(kBarX0, kBarY);
    m.barB = P(kBarX1, kBarY);
    m.rightWA = kApexW * scale;
    m.rightWB = kFootW * scale;
    m.leftWA = kApexW * scale;
    m.leftWB = kFootW * scale;
    m.barWA = kBarW * scale;
    m.barWB = kBarW * scale;
    quadPoints(m.rightA, m.rightB, m.rightWA, m.rightWB, m.rightQ);
    quadPoints(m.leftA, m.leftB, m.leftWA, m.leftWB, m.leftQ);
    quadPoints(m.barA, m.barB, m.barWA, m.barWB, m.barQ);
    return m;
}

bool sampleMark(const MarkShapes& m, float x, float y, Col& out) {
    // Topmost first: crossbar, then left leg, then right leg.
    if (pointInQuad(x, y, m.barQ) ||
        inCircle(x, y, m.barA, m.barWA * 0.5f) ||
        inCircle(x, y, m.barB, m.barWB * 0.5f)) {
        out = kAmber;
        return true;
    }
    if (pointInQuad(x, y, m.leftQ) ||
        inCircle(x, y, m.leftA, m.leftWA * 0.5f) ||
        inCircle(x, y, m.leftB, m.leftWB * 0.5f)) {
        out = kBlue;
        return true;
    }
    if (pointInQuad(x, y, m.rightQ) ||
        inCircle(x, y, m.rightA, m.rightWA * 0.5f) ||
        inCircle(x, y, m.rightB, m.rightWB * 0.5f)) {
        out = kDeepBlue;
        return true;
    }
    return false;
}

float tileSdf(float x, float y, float radius) {
    const float qx = std::abs(x - 0.5f) - (0.5f - radius);
    const float qy = std::abs(y - 0.5f) - (0.5f - radius);
    const float ax = std::max(qx, 0.0f);
    const float ay = std::max(qy, 0.0f);
    return std::sqrt(ax * ax + ay * ay) + std::min(std::max(qx, qy), 0.0f) - radius;
}

Col tileBackground(float y, float sdf) {
    // Warm graphite gradient with a subtle inner rim highlight.
    const float t = std::clamp(y, 0.0f, 1.0f);
    const float topR = 38.0f, topG = 37.0f, topB = 46.0f;
    const float botR = 21.0f, botG = 20.0f, botB = 25.0f;
    float r = topR + (botR - topR) * t;
    float g = topG + (botG - topG) * t;
    float b = topB + (botB - topB) * t;
    if (sdf > -0.010f) {
        // Inner rim: lift toward the ink color just inside the edge.
        r += 18.0f;
        g += 18.0f;
        b += 22.0f;
    }
    return Col{static_cast<uint8_t>(std::lround(std::clamp(r, 0.0f, 255.0f))),
               static_cast<uint8_t>(std::lround(std::clamp(g, 0.0f, 255.0f))),
               static_cast<uint8_t>(std::lround(std::clamp(b, 0.0f, 255.0f)))};
}

} // namespace

void drawAtelierLogo(ImDrawList* dl, ImVec2 center, float size, float alpha) {
    if (dl == nullptr || size <= 0.0f) return;
    auto P = [&](float x, float y) {
        return ImVec2(center.x + (x - 0.5f) * size, center.y + (y - 0.5f) * size);
    };

    const ImVec2 apex = P(kApexX, kApexY);
    // Right leg first, then the brighter left leg so the apex reads as a clean blue tip.
    taperedStroke(dl, apex, P(kRightX, kRightY), kApexW * size, kFootW * size,
                  toU32(kDeepBlue, alpha));
    taperedStroke(dl, apex, P(kLeftX, kLeftY), kApexW * size, kFootW * size,
                  toU32(kBlue, alpha));
    // Amber crossbar sits on top at the junctions.
    taperedStroke(dl, P(kBarX0, kBarY), P(kBarX1, kBarY), kBarW * size, kBarW * size,
                  toU32(kAmber, alpha));
}

std::vector<uint8_t> rasterizeAtelierLogo(int size, bool withTile) {
    size = std::clamp(size, 8, 512);
    std::vector<uint8_t> out(static_cast<size_t>(size) * size * 4u, 0);
    constexpr int kSS = 4;
    constexpr float kInvSS = 1.0f / static_cast<float>(kSS);
    const float invSize = 1.0f / static_cast<float>(size);
    const MarkShapes mark = makeShapes(withTile ? 0.72f : 1.0f);
    const float samples = static_cast<float>(kSS * kSS);

    for (int py = 0; py < size; ++py) {
        for (int px = 0; px < size; ++px) {
            float sumR = 0.0f, sumG = 0.0f, sumB = 0.0f, sumA = 0.0f;
            for (int sy = 0; sy < kSS; ++sy) {
                for (int sx = 0; sx < kSS; ++sx) {
                    const float x = (static_cast<float>(px) + (sx + 0.5f) * kInvSS) * invSize;
                    const float y = (static_cast<float>(py) + (sy + 0.5f) * kInvSS) * invSize;

                    Col color{0, 0, 0};
                    float a = 0.0f;
                    if (withTile) {
                        const float sdf = tileSdf(x, y, kTileRadius);
                        if (sdf <= 0.0f) {
                            color = tileBackground(y, sdf);
                            a = 1.0f;
                        }
                    }
                    Col markColor{0, 0, 0};
                    if (sampleMark(mark, x, y, markColor)) {
                        color = markColor;
                        a = 1.0f;
                    }
                    sumR += static_cast<float>(color.r) * a;
                    sumG += static_cast<float>(color.g) * a;
                    sumB += static_cast<float>(color.b) * a;
                    sumA += a;
                }
            }
            const float a = sumA / samples;
            uint8_t* p = &out[(static_cast<size_t>(py) * size + px) * 4u];
            if (a > 0.0001f) {
                const float invA = 1.0f / a;
                p[0] = static_cast<uint8_t>(std::lround(std::clamp(sumR / samples * invA, 0.0f, 255.0f)));
                p[1] = static_cast<uint8_t>(std::lround(std::clamp(sumG / samples * invA, 0.0f, 255.0f)));
                p[2] = static_cast<uint8_t>(std::lround(std::clamp(sumB / samples * invA, 0.0f, 255.0f)));
                p[3] = static_cast<uint8_t>(std::lround(std::clamp(a, 0.0f, 1.0f) * 255.0f));
            }
        }
    }
    return out;
}

} // namespace canvas::ui
