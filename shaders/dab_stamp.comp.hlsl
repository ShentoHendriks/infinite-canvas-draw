// GPU dab stamp: rasterises a batch of ResolvedDabs into one tile texture
// (premultiplied RGBA16F), mirroring BrushEngine::stampResolvedDab's math
// (analytic tip profiles incl. graphite grain, bicubic/box custom-tip
// sampling, canvas-anchored pattern texture, SrcOver/eraser/alpha-lock).
// Each dab occupies 12 float4s in dabBuf; per-tile dispatch uniform passes
// (tileX0, tileY0, dabStart, dabCount).
// SDL D3D12 compute binding convention: sampled + RO buffers t[n],space0;
// RW storage u[n],space1; uniforms b[n],space2.
RWTexture2D<float4> dstTex : register(u0, space1);
Texture2D<float> tipTex : register(t0, space0);
Texture2D<float4> patTex : register(t1, space0);
StructuredBuffer<float4> dabBuf : register(t2, space0);
SamplerState tipSampler : register(s0, space0);
SamplerState patSampler : register(s1, space0);
cbuffer TileDispatchU : register(b0, space2) { float4 tileInfo; }

float hashNoise(int2 p) {
    uint h = uint(p.x) * 374761393u + uint(p.y) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= (h >> 16);
    return float(h & 0xFFFFu) / 65535.0;
}

float smoothNoise2D(float2 p) {
    int2 i = int2(floor(p));
    float2 f = p - float2(i);
    float2 uv = f * f * (3.0 - 2.0 * f);
    float a = hashNoise(i);
    float b = hashNoise(i + int2(1, 0));
    float c = hashNoise(i + int2(0, 1));
    float d = hashNoise(i + int2(1, 1));
    return lerp(lerp(a, b, uv.x), lerp(c, d, uv.x), uv.y);
}

float tipLobe(float kind, float theta) {
    if (kind == 5.0) { // GraphitePencil
        return 1.0 + 0.16 * sin(theta * 3.0 + 0.7) + 0.11 * cos(theta * 5.0 - 1.3) +
               0.08 * sin(theta * 7.0 + 2.1);
    }
    if (kind == 6.0) { // Graphite6B
        return 1.0 + 0.18 * cos(theta * 2.0 + 0.4) + 0.12 * sin(theta * 4.0 - 0.9) +
               0.09 * cos(theta * 6.0 + 1.5);
    }
    if (kind == 7.0) { // GraphiteMech
        return 1.0 + 0.05 * sin(theta * 4.0 + 0.3) + 0.04 * cos(theta * 7.0 - 0.8);
    }
    return 1.0;
}

float evalTipMask(float kind, float rx, float ry, float dist, float hardness, float pressure,
                  int2 px, float2 sub) {
    float base = 1.0;
    if (dist > hardness && dist < 1.0) {
        float t = (dist - hardness) / (1.0 - hardness);
        base = 1.0 - (t * t * (3.0 - 2.0 * t));
    } else if (dist >= 1.0) {
        base = 0.0;
    }
    if (kind == 1.0) { // HardRound
        return (dist < 0.92) ? 1.0 : (1.0 - (dist - 0.92) / 0.08);
    }
    if (kind == 2.0) { // Charcoal
        float grain = 0.55 + 0.45 * hashNoise(int2(px.x / 2, px.y / 2));
        float fine = 0.7 + 0.3 * hashNoise(px);
        return clamp(base * grain * fine * 1.15, 0.0, 1.0);
    }
    if (kind == 4.0) { // SpeckleGrain
        float n = hashNoise(px);
        return (n > (0.35 + dist * 0.55)) ? base : 0.0;
    }
    if (kind == 5.0) { // GraphitePencil
        float theta = atan2(ry, rx);
        float dEff = dist / tipLobe(kind, theta);
        if (dEff >= 1.0) return 0.0;
        float coreStart = hardness * 0.62;
        float radial;
        if (dEff <= coreStart) {
            radial = 1.0;
        } else {
            float t = clamp((dEff - coreStart) / (1.0 - coreStart), 0.0, 1.0);
            radial = 1.0 - t * t * (3.0 - 2.0 * t);
        }
        float2 f = float2(px) + sub;
        float micro = hashNoise(px);
        float fine = smoothNoise2D(f * 0.62 + float2(3.1, -5.7));
        float paper = smoothNoise2D(f * 0.28 + float2(-9.4, 4.2));
        float grit = 0.52 * micro + 0.28 * fine + 0.20 * paper;
        float pBoost = pow(clamp(pressure, 0.02, 1.0), 0.75);
        float threshold = 0.48 - 0.34 * pBoost + dEff * 0.30;
        float tooth = clamp((grit - threshold) * 3.8 + 0.32 + 0.46 * pBoost, 0.0, 1.0);
        if (dEff > 0.48) {
            float rim = hashNoise(int2(px.x * 3 + 7, px.y * 3 - 11));
            tooth *= clamp(0.35 + 0.65 * rim, 0.0, 1.0);
        }
        return clamp(radial * tooth, 0.0, 1.0);
    }
    if (kind == 6.0) { // Graphite6B
        float theta = atan2(ry, rx);
        float dEff = dist / tipLobe(kind, theta);
        if (dEff >= 1.0) return 0.0;
        float coreStart = hardness * 0.50;
        float radial;
        if (dEff <= coreStart) {
            radial = 1.0;
        } else {
            float t = clamp((dEff - coreStart) / (1.0 - coreStart), 0.0, 1.0);
            radial = 1.0 - t * t * (3.0 - 2.0 * t);
        }
        float2 f = float2(px) + sub;
        float coarse = smoothNoise2D(f * 0.16 + float2(11.7, -3.3));
        float mid = smoothNoise2D(f * 0.36 + float2(17.3, -9.1));
        float crumb = hashNoise(px);
        float toothv = 0.48 * coarse + 0.28 * mid + 0.24 * crumb;
        float pBoost = pow(clamp(pressure, 0.02, 1.0), 0.70);
        float threshold = 0.50 - 0.32 * pBoost + dEff * 0.30;
        float tooth = clamp((toothv - threshold) * 3.0 + 0.24 + 0.52 * pBoost, 0.0, 1.0);
        if (dEff > 0.52) {
            float rim = hashNoise(int2((px.x / 2) * 5 - 3, (px.y / 2) * 5 + 13));
            tooth *= clamp(0.40 + 0.60 * rim, 0.0, 1.0);
        }
        return clamp(radial * tooth, 0.0, 1.0);
    }
    if (kind == 7.0) { // GraphiteMech
        float theta = atan2(ry, rx);
        float dEff = dist / tipLobe(kind, theta);
        if (dEff >= 1.0) return 0.0;
        float coreStart = hardness * 0.78;
        float radial;
        if (dEff <= coreStart) {
            radial = 1.0;
        } else {
            float t = clamp((dEff - coreStart) / (1.0 - coreStart), 0.0, 1.0);
            radial = 1.0 - t * t * (3.0 - 2.0 * t);
        }
        float2 f = float2(px) + sub;
        float tight = hashNoise(int2(px.x * 2 + 13, px.y * 2 - 7));
        float fine = smoothNoise2D(f * 0.85 + float2(-4.2, 8.6));
        float grit = 0.68 * tight + 0.32 * fine;
        float pBoost = pow(clamp(pressure, 0.02, 1.0), 0.80);
        float tooth = clamp(0.38 + 0.36 * pBoost + (grit - 0.45) * 1.15 - dEff * 0.18, 0.0, 1.0);
        return clamp(radial * tooth, 0.0, 1.0);
    }
    return base; // SoftRound / FlatCalligraphy
}

float texelTip(int x, int y, float tipW, float tipH) {
    x = clamp(x, 0, int(tipW) - 1);
    y = clamp(y, 0, int(tipH) - 1);
    return tipTex.Load(int3(x, y, 0)).x;
}

float cubic1(float p0, float p1, float p2, float p3, float t) {
    return 0.5 * ((2.0 * p1) + (-p0 + p2) * t +
                  (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3) * t * t +
                  (-p0 + 3.0 * p1 - 3.0 * p2 + p3) * t * t * t);
}

float sampleTip(float uu, float vv, float foot, float tipW, float tipH, float mipLvl) {
    if (foot <= 2.0) {
        // Magnification: Catmull-Rom bicubic over level-0 texels (mirrors
        // BrushEngine::sampleCustomTipAlpha).
        float fx = uu * (tipW - 1.0);
        float fy = vv * (tipH - 1.0);
        int2 base = int2(floor(float2(fx, fy)));
        float2 t = float2(fx, fy) - float2(base);
        float rows[4];
        for (int j = -1; j <= 2; ++j) {
            rows[j + 1] = cubic1(texelTip(base.x - 1, base.y + j, tipW, tipH),
                                 texelTip(base.x, base.y + j, tipW, tipH),
                                 texelTip(base.x + 1, base.y + j, tipW, tipH),
                                 texelTip(base.x + 2, base.y + j, tipW, tipH), t.x);
        }
        return clamp(cubic1(rows[0], rows[1], rows[2], rows[3], t.y), 0.0, 1.0);
    }
    // Minification: hardware sample at the matching mip level (the GPU
    // analogue of the CPU summed-area box average).
    int lvl = int(mipLvl + 0.5);
    return clamp(tipTex.SampleLevel(tipSampler, float2(uu, vv), float(lvl)).x, 0.0, 1.0);
}

float textureMaskCombine(int mode, float v, float t, float d) {
    float r = v;
    if (mode == 1) { // Multiply
        r = v * (1.0 - d + d * t);
    } else if (mode == 11) { // Subtract
        r = max(v - d * (1.0 - t), 0.0);
    } else if (mode == 3) { // Darken
        r = min(v, 1.0 - d + d * t);
    } else if (mode == 5) { // Overlay
        float o = v < 0.5 ? 2.0 * v * t : 1.0 - 2.0 * (1.0 - v) * (1.0 - t);
        r = lerp(v, o, d);
    } else if (mode == 6) { // ColorDodge
        r = lerp(v, min(v / max(1.0 - t, 1e-3), 1.0), d);
    } else if (mode == 7) { // ColorBurn
        r = lerp(v, 1.0 - min((1.0 - v) / max(t, 1e-3), 1.0), d);
    } else if (mode == 9) { // LinearBurn
        r = lerp(v, max(v + t - 1.0, 0.0), d);
    } else if (mode == 10) { // HardMix (mask form)
        r = lerp(v, (v + t > 1.0 ? 1.0 : 0.0), d);
    } else if (mode == 2) { // Screen
        r = 1.0 - (1.0 - v) * (1.0 - t);
        r = lerp(v, r, d);
    } else if (mode == 4) { // Lighten
        r = lerp(v, max(v, t), d);
    } else if (mode == 8) { // LinearDodge
        r = lerp(v, min(v + t, 1.0), d);
    } else if (mode == 14) { // SoftLight
        float o = t <= 0.5 ? v - (1.0 - 2.0 * t) * v * (1.0 - v)
                           : v + (2.0 * t - 1.0) * (sqrt(max(v, 0.0)) - v);
        r = lerp(v, o, d);
    } else if (mode == 15) { // HardLight
        float o = t < 0.5 ? 2.0 * v * t : 1.0 - 2.0 * (1.0 - v) * (1.0 - t);
        r = lerp(v, o, d);
    } else { // Normal / Dissolve: multiply-like ramp toward white
        r = v * (1.0 - d + d * t);
    }
    return clamp(r, 0.0, 1.0);
}

float textureCombine(int mode, float v, float t, float d, bool legacyTip) {
    if (v <= 0.0) return 0.0;
    float r = v;
    if (mode == 11) { // Subtract
        r = v - d * t;
    } else if (mode == 6) { // ColorDodge
        float tex = legacyTip ? t : t * (1.0 - (1.0 - v) / 32.0);
        r = v / max(1.0 - d * tex, 1e-3);
    } else if (mode == 7) { // ColorBurn
        r = 1.0 - (1.0 - v) / max(1.0 - d + d * t, 1e-3);
    } else if (mode == 12) { // Height
        float reach = 12.0 * (round(d * 255.0) / 255.0) * v;
        r = reach - t;
    } else if (mode == 13) { // LinearHeight
        float reach = 12.0 * (round(d * 255.0) / 255.0) * v;
        r = reach < 1.0 ? reach * (1.0 - t) : reach - t;
    } else if (mode == 10) { // HardMix
        float kNearBlack = 1.0 / 255.0;
        float kDarkest = 64.0 / 255.0;
        if (legacyTip || v >= 1.0 || t <= kNearBlack) {
            r = textureMaskCombine(mode, v, t, d);
        } else {
            float mixed;
            if (t < kDarkest) {
                float width = (t - kNearBlack) / (kDarkest - kNearBlack);
                float threshold = 1.0 - t;
                mixed = width > 0.0 ? threshold + 4.0 * (v - threshold) / width : v;
            } else {
                mixed = 4.0 * v - 3.0 * (1.0 - t);
            }
            mixed = clamp(mixed, 0.0, 1.0);
            r = v + (mixed - v) * d;
        }
    } else {
        r = textureMaskCombine(mode, v, t, d);
    }
    return isfinite(r) ? clamp(r, 0.0, 1.0) : 0.0;
}

float patternValue(float2 samplePos, float4 u6, float4 u7, float patLevel) {
    float2 uv = frac(samplePos / u6.xy);
    float3 rgb = patTex.SampleLevel(patSampler, uv, patLevel).rgb;
    float lum = dot(rgb, float3(0.299, 0.587, 0.114));
    float br = clamp(u6.z, -150.0, 150.0) / 255.0;
    float ctRaw = u6.w;
    float ct = ctRaw >= 0.0 ? clamp(ctRaw / 100.0, -1.0, 1.0) : clamp(ctRaw / 50.0, -1.0, 1.0);
    float x = ct >= 0.0 ? (lum + br - 0.5) / max(1.0 - ct, 1e-4) + 0.5
                        : (lum - 0.5) * (1.0 + ct * 0.5) + 0.5 + br;
    x = isfinite(x) ? clamp(x, 0.0, 1.0) : 0.5;
    return u7.x > 0.5 ? 1.0 - x : x;
}

[numthreads(16, 16, 1)]
void main(uint2 id : SV_DispatchThreadID) {
    int2 local = int2(id.xy);
    int2 canvasPx = int2(tileInfo.xy) + local;
    uint dabStart = uint(tileInfo.z + 0.5);
    uint dabCount = uint(tileInfo.w + 0.5);

    float4 dst = float4(0.0, 0.0, 0.0, 0.0);
    bool dstLoaded = false;
    bool dstDirty = false;
    float2 pixC = float2(canvasPx) + 0.5;

    for (uint di = 0u; di < dabCount; ++di) {
        uint baseIdx = (dabStart + di) * 12u;
        float4 u10 = dabBuf[baseIdx + 10u];
        if (canvasPx.x < int(u10.x) || canvasPx.x > int(u10.z) ||
            canvasPx.y < int(u10.y) || canvasPx.y > int(u10.w)) {
            continue;
        }
        float4 u9 = dabBuf[baseIdx + 9u];
        if (u9.z >= 0.0 &&
            (canvasPx.x < int(u9.x) || canvasPx.y < int(u9.y) ||
             canvasPx.x >= int(u9.x + u9.z) || canvasPx.y >= int(u9.y + u9.w))) {
            continue;
        }

        float4 u0 = dabBuf[baseIdx + 0u];
        float4 u1 = dabBuf[baseIdx + 1u];
        float4 u2 = dabBuf[baseIdx + 2u];
        float4 u3 = dabBuf[baseIdx + 3u];
        float4 u4 = dabBuf[baseIdx + 4u];
        float4 u5 = dabBuf[baseIdx + 5u];
        float4 u6 = dabBuf[baseIdx + 6u];
        float4 u7 = dabBuf[baseIdx + 7u];
        float4 u8 = dabBuf[baseIdx + 8u];
        float4 u11 = dabBuf[baseIdx + 11u];

        int ss = int(u7.w + 0.5);
        float ssOff[4] = {0.0, 0.0, 0.0, 0.0};
        if (ss == 2) { ssOff[0] = -0.25; ssOff[1] = 0.25; }
        if (ss == 4) { ssOff[0] = -0.375; ssOff[1] = -0.125; ssOff[2] = 0.125; ssOff[3] = 0.375; }
        float invR = u0.w;
        float2 center = u0.xy;

        float sa = 0.0;
        for (int sj = 0; sj < ss; ++sj) {
            for (int si = 0; si < ss; ++si) {
                float dx = (pixC.x + ssOff[si]) - center.x;
                float dy = (pixC.y + ssOff[sj]) - center.y;
                float rx = (dx * u1.x - dy * u1.y) * invR;
                float ry = ((dx * u1.y + dy * u1.x) / u1.z) * invR;
                float mask;
                if (u4.x > 0.5) {
                    float uu = 0.5 + rx * 0.5 * u4.y;
                    float vv = 0.5 + ry * 0.5 * u4.z;
                    if (uu < 0.0 || uu > 1.0 || vv < 0.0 || vv > 1.0) continue;
                    mask = sampleTip(uu, vv, u4.w, u8.z, u8.w, u11.x);
                } else {
                    float dist = length(float2(rx, ry));
                    if (dist >= u1.w) continue;
                    mask = evalTipMask(u3.w, rx, ry, dist, u2.y, u2.z, canvasPx,
                                       float2(ssOff[si], ssOff[sj]));
                }
                float saI = mask * u2.x;
                if (saI <= 0.0) continue;
                if (u5.x > 0.5) {
                    float tex = patternValue(pixC, u6, u7, u11.z);
                    saI = textureCombine(int(u5.z + 0.5), mask, tex, u5.y, u5.w > 0.5) * u2.x;
                }
                sa += saI;
            }
        }
        sa *= 1.0 / float(ss * ss);
        if (sa <= 0.0005) continue;

        if (!dstLoaded) {
            dst = dstTex[local];
            dstLoaded = true;
        }
        float3 col = u3.rgb;
        bool eraser = u7.y > 0.5;
        bool alphaLock = u7.z > 0.5;
        if (eraser) {
            if (alphaLock) continue;
            dst = dst * (1.0 - sa);
            dstDirty = true;
        } else if (alphaLock) {
            if (dst.a <= 0.0001) continue;
            float3 rgb = col * (sa * dst.a) + dst.rgb * (1.0 - sa);
            dst = float4(rgb, dst.a);
            dstDirty = true;
        } else {
            float3 rgb = col * sa + dst.rgb * (1.0 - sa);
            float outA = sa + dst.a * (1.0 - sa);
            dst = float4(rgb, outA);
            dstDirty = true;
        }
    }
    if (dstDirty) {
        dstTex[local] = dst;
    }
}
