#pragma once
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>

namespace canvas {

// IEEE-754 binary32 <-> binary16 (half-float) conversion
inline uint16_t floatToHalf(float value) noexcept {
    uint32_t bits = std::bit_cast<uint32_t>(value);
    uint32_t sign = (bits >> 16) & 0x8000u;
    int32_t exp = static_cast<int32_t>((bits >> 23) & 0xFFu) - 127 + 15;
    uint32_t mant = bits & 0x007FFFFFu;

    if (exp <= 0) {
        if (exp < -10) return static_cast<uint16_t>(sign);
        mant |= 0x00800000u;
        uint32_t shift = static_cast<uint32_t>(14 - exp);
        uint32_t roundBit = 1u << (shift - 1);
        return static_cast<uint16_t>(sign | ((mant + roundBit) >> shift));
    }
    if (exp >= 31) {
        if (exp == 143 && mant != 0) return static_cast<uint16_t>(sign | 0x7E00u); // NaN
        return static_cast<uint16_t>(sign | 0x7C00u); // Inf
    }
    return static_cast<uint16_t>(sign | (static_cast<uint32_t>(exp) << 10) | ((mant + 0x1000u) >> 13));
}

inline float halfToFloat(uint16_t h) noexcept {
    uint32_t sign = (static_cast<uint32_t>(h & 0x8000u)) << 16;
    uint32_t exp = (h >> 10) & 0x1Fu;
    uint32_t mant = h & 0x03FFu;

    uint32_t bits = 0;
    if (exp == 0) {
        if (mant == 0) {
            bits = sign;
        } else {
            exp = 127 - 14;
            while ((mant & 0x0400u) == 0) {
                mant <<= 1;
                --exp;
            }
            mant &= 0x03FFu;
            bits = sign | (exp << 23) | (mant << 13);
        }
    } else if (exp == 31) {
        bits = sign | 0x7F800000u | (mant << 13);
    } else {
        bits = sign | ((exp + (127 - 15)) << 23) | (mant << 13);
    }
    return std::bit_cast<float>(bits);
}

inline float srgbToLinear(float c) noexcept {
    c = std::clamp(c, 0.0f, 1.0f);
    return (c <= 0.04045f) ? (c / 12.92f) : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

inline float linearToSrgb(float c) noexcept {
    c = std::max(0.0f, c);
    float s = (c <= 0.0031308f) ? (c * 12.92f) : (1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f);
    return std::clamp(s, 0.0f, 1.0f);
}

struct RGBA16F {
    uint16_t r = 0;
    uint16_t g = 0;
    uint16_t b = 0;
    uint16_t a = 0;

    static RGBA16F fromLinear(float rf, float gf, float bf, float af) noexcept {
        return {floatToHalf(rf), floatToHalf(gf), floatToHalf(bf), floatToHalf(af)};
    }

    static RGBA16F fromSRGB(float rs, float gs, float bs, float a) noexcept {
        return fromLinear(srgbToLinear(rs), srgbToLinear(gs), srgbToLinear(bs), a);
    }

    void toLinear(float& rf, float& gf, float& bf, float& af) const noexcept {
        rf = halfToFloat(r);
        gf = halfToFloat(g);
        bf = halfToFloat(b);
        af = halfToFloat(a);
    }

    bool operator==(const RGBA16F& o) const noexcept {
        return r == o.r && g == o.g && b == o.b && a == o.a;
    }
};

static_assert(sizeof(RGBA16F) == 8, "RGBA16F must be 8 bytes per pixel");

} // namespace canvas
