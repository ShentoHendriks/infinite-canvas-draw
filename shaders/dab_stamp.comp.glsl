#version 450
// GPU dab stamp (Vulkan/SPIR-V twin of dab_stamp.comp.hlsl): rasterises one
// ResolvedDab into one premultiplied RGBA16F tile texture. Uniform layout
// (12 vec4s) is packed by DabStamper::packUniforms.
layout(local_size_x = 16, local_size_y = 16) in;
// SDL SPIR-V compute sets: 0 = sampled (+RO storage), 1 = RW storage, 2 = uniforms.
layout(std140, binding = 0, set = 2) uniform DabU { vec4 u[12]; };
layout(rgba16f, binding = 0, set = 1) uniform image2D dstImg;
layout(binding = 0, set = 0) uniform sampler2D tipTex;
layout(binding = 1, set = 0) uniform sampler2D patTex;

float hashNoise(ivec2 p) {
    uint h = uint(p.x) * 374761393u + uint(p.y) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= (h >> 16);
    return float(h & 0xFFFFu) / 65535.0;
}

float smoothNoise2D(vec2 p) {
    ivec2 i = ivec2(floor(p));
    vec2 f = p - vec2(i);
    vec2 uv = f * f * (3.0 - 2.0 * f);
    float a = hashNoise(i);
    float b = hashNoise(i + ivec2(1, 0));
    float c = hashNoise(i + ivec2(0, 1));
    float d = hashNoise(i + ivec2(1, 1));
    return mix(mix(a, b, uv.x), mix(c, d, uv.x), uv.y);
}

float tipLobe(float kind, float theta) {
    if (kind == 5.0) {
        return 1.0 + 0.16 * sin(theta * 3.0 + 0.7) + 0.11 * cos(theta * 5.0 - 1.3) +
               0.08 * sin(theta * 7.0 + 2.1);
    }
    if (kind == 6.0) {
        return 1.0 + 0.18 * cos(theta * 2.0 + 0.4) + 0.12 * sin(theta * 4.0 - 0.9) +
               0.09 * cos(theta * 6.0 + 1.5);
    }
    if (kind == 7.0) {
        return 1.0 + 0.05 * sin(theta * 4.0 + 0.3) + 0.04 * cos(theta * 7.0 - 0.8);
    }
    return 1.0;
}

float evalTipMask(float kind, float rx, float ry, float dist, float hardness, float pressure,
                  ivec2 px, vec2 sub) {
    float base = 1.0;
    if (dist > hardness && dist < 1.0) {
        float t = (dist - hardness) / (1.0 - hardness);
        base = 1.0 - (t * t * (3.0 - 2.0 * t));
    } else if (dist >= 1.0) {
        base = 0.0;
    }
    if (kind == 1.0) {
        return (dist < 0.92) ? 1.0 : (1.0 - (dist - 0.92) / 0.08);
    }
    if (kind == 2.0) {
        float grain = 0.55 + 0.45 * hashNoise(ivec2(px.x / 2, px.y / 2));
        float fine = 0.7 + 0.3 * hashNoise(px);
        return clamp(base * grain * fine * 1.15, 0.0, 1.0);
    }
    if (kind == 4.0) {
        float n = hashNoise(px);
        return (n > (0.35 + dist * 0.55)) ? base : 0.0;
    }
    if (kind == 5.0) {
        float theta = atan(ry, rx);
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
        vec2 f = vec2(px) + sub;
        float micro = hashNoise(px);
        float fine = smoothNoise2D(f * 0.62 + vec2(3.1, -5.7));
        float paper = smoothNoise2D(f * 0.28 + vec2(-9.4, 4.2));
        float grit = 0.52 * micro + 0.28 * fine + 0.20 * paper;
        float pBoost = pow(clamp(pressure, 0.02, 1.0), 0.75);
        float threshold = 0.48 - 0.34 * pBoost + dEff * 0.30;
        float tooth = clamp((grit - threshold) * 3.8 + 0.32 + 0.46 * pBoost, 0.0, 1.0);
        if (dEff > 0.48) {
            float rim = hashNoise(ivec2(px.x * 3 + 7, px.y * 3 - 11));
            tooth *= clamp(0.35 + 0.65 * rim, 0.0, 1.0);
        }
        return clamp(radial * tooth, 0.0, 1.0);
    }
    if (kind == 6.0) {
        float theta = atan(ry, rx);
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
        vec2 f = vec2(px) + sub;
        float coarse = smoothNoise2D(f * 0.16 + vec2(11.7, -3.3));
        float mid = smoothNoise2D(f * 0.36 + vec2(17.3, -9.1));
        float crumb = hashNoise(px);
        float toothv = 0.48 * coarse + 0.28 * mid + 0.24 * crumb;
        float pBoost = pow(clamp(pressure, 0.02, 1.0), 0.70);
        float threshold = 0.50 - 0.32 * pBoost + dEff * 0.30;
        float tooth = clamp((toothv - threshold) * 3.0 + 0.24 + 0.52 * pBoost, 0.0, 1.0);
        if (dEff > 0.52) {
            float rim = hashNoise(ivec2((px.x / 2) * 5 - 3, (px.y / 2) * 5 + 13));
            tooth *= clamp(0.40 + 0.60 * rim, 0.0, 1.0);
        }
        return clamp(radial * tooth, 0.0, 1.0);
    }
    if (kind == 7.0) {
        float theta = atan(ry, rx);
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
        vec2 f = vec2(px) + sub;
        float tight = hashNoise(ivec2(px.x * 2 + 13, px.y * 2 - 7));
        float fine = smoothNoise2D(f * 0.85 + vec2(-4.2, 8.6));
        float grit = 0.68 * tight + 0.32 * fine;
        float pBoost = pow(clamp(pressure, 0.02, 1.0), 0.80);
        float tooth = clamp(0.38 + 0.36 * pBoost + (grit - 0.45) * 1.15 - dEff * 0.18, 0.0, 1.0);
        return clamp(radial * tooth, 0.0, 1.0);
    }
    return base;
}

float texelTip(int x, int y, int lvl) {
    ivec2 dims = textureSize(tipTex, lvl);
    x = clamp(x, 0, dims.x - 1);
    y = clamp(y, 0, dims.y - 1);
    return texelFetch(tipTex, ivec2(x, y), lvl).x;
}

float cubic1(float p0, float p1, float p2, float p3, float t) {
    return 0.5 * ((2.0 * p1) + (-p0 + p2) * t +
                  (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3) * t * t +
                  (-p0 + 3.0 * p1 - 3.0 * p2 + p3) * t * t * t);
}

float sampleTip(float uu, float vv) {
    float foot = u[4].w;
    if (foot <= 2.0) {
        float fx = uu * (u[8].z - 1.0);
        float fy = vv * (u[8].w - 1.0);
        ivec2 base = ivec2(floor(vec2(fx, fy)));
        vec2 t = vec2(fx, fy) - vec2(base);
        float rows[4];
        for (int j = -1; j <= 2; ++j) {
            rows[j + 1] = cubic1(texelTip(base.x - 1, base.y + j, 0), texelTip(base.x, base.y + j, 0),
                                 texelTip(base.x + 1, base.y + j, 0), texelTip(base.x + 2, base.y + j, 0), t.x);
        }
        return clamp(cubic1(rows[0], rows[1], rows[2], rows[3], t.y), 0.0, 1.0);
    }
    int lvl = int(u[11].x + 0.5);
    ivec2 dims = textureSize(tipTex, lvl);
    float gx = uu * (float(dims.x) - 1.0);
    float gy = vv * (float(dims.y) - 1.0);
    ivec2 base = ivec2(floor(vec2(gx, gy)));
    vec2 t = vec2(gx, gy) - vec2(base);
    float v00 = texelTip(base.x, base.y, lvl);
    float v10 = texelTip(base.x + 1, base.y, lvl);
    float v01 = texelTip(base.x, base.y + 1, lvl);
    float v11 = texelTip(base.x + 1, base.y + 1, lvl);
    return clamp(mix(mix(v00, v10, t.x), mix(v01, v11, t.x), t.y), 0.0, 1.0);
}

float textureMaskCombine(int mode, float v, float t, float d) {
    float r = v;
    if (mode == 1) {
        r = v * (1.0 - d + d * t);
    } else if (mode == 11) {
        r = max(v - d * (1.0 - t), 0.0);
    } else if (mode == 3) {
        r = min(v, 1.0 - d + d * t);
    } else if (mode == 5) {
        float o = v < 0.5 ? 2.0 * v * t : 1.0 - 2.0 * (1.0 - v) * (1.0 - t);
        r = mix(v, o, d);
    } else if (mode == 6) {
        r = mix(v, min(v / max(1.0 - t, 1e-3), 1.0), d);
    } else if (mode == 7) {
        r = mix(v, 1.0 - min((1.0 - v) / max(t, 1e-3), 1.0), d);
    } else if (mode == 9) {
        r = mix(v, max(v + t - 1.0, 0.0), d);
    } else if (mode == 10) {
        r = mix(v, (v + t > 1.0 ? 1.0 : 0.0), d);
    } else if (mode == 2) {
        r = mix(v, 1.0 - (1.0 - v) * (1.0 - t), d);
    } else if (mode == 4) {
        r = mix(v, max(v, t), d);
    } else if (mode == 8) {
        r = mix(v, min(v + t, 1.0), d);
    } else if (mode == 14) {
        float o = t <= 0.5 ? v - (1.0 - 2.0 * t) * v * (1.0 - v)
                           : v + (2.0 * t - 1.0) * (sqrt(max(v, 0.0)) - v);
        r = mix(v, o, d);
    } else if (mode == 15) {
        float o = t < 0.5 ? 2.0 * v * t : 1.0 - 2.0 * (1.0 - v) * (1.0 - t);
        r = mix(v, o, d);
    } else {
        r = v * (1.0 - d + d * t);
    }
    return clamp(r, 0.0, 1.0);
}

float textureCombine(int mode, float v, float t, float d, bool legacyTip) {
    if (v <= 0.0) return 0.0;
    float r = v;
    if (mode == 11) {
        r = v - d * t;
    } else if (mode == 6) {
        float tex = legacyTip ? t : t * (1.0 - (1.0 - v) / 32.0);
        r = v / max(1.0 - d * tex, 1e-3);
    } else if (mode == 7) {
        r = 1.0 - (1.0 - v) / max(1.0 - d + d * t, 1e-3);
    } else if (mode == 12) {
        float reach = 12.0 * (round(d * 255.0) / 255.0) * v;
        r = reach - t;
    } else if (mode == 13) {
        float reach = 12.0 * (round(d * 255.0) / 255.0) * v;
        r = reach < 1.0 ? reach * (1.0 - t) : reach - t;
    } else if (mode == 10) {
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

float patternValue(vec2 samplePos) {
    vec2 uv = fract(samplePos / u[6].xy);
    vec3 rgb = textureLod(patTex, uv, u[11].z).rgb;
    float lum = dot(rgb, vec3(0.299, 0.587, 0.114));
    float br = clamp(u[6].z, -150.0, 150.0) / 255.0;
    float ctRaw = u[6].w;
    float ct = ctRaw >= 0.0 ? clamp(ctRaw / 100.0, -1.0, 1.0) : clamp(ctRaw / 50.0, -1.0, 1.0);
    float x = ct >= 0.0 ? (lum + br - 0.5) / max(1.0 - ct, 1e-4) + 0.5
                        : (lum - 0.5) * (1.0 + ct * 0.5) + 0.5 + br;
    x = isfinite(x) ? clamp(x, 0.0, 1.0) : 0.5;
    return u[7].x > 0.5 ? 1.0 - x : x;
}

void main() {
    ivec2 local = ivec2(gl_GlobalInvocationID.xy);
    ivec2 canvasPx = ivec2(u[8].xy) + local;
    if (canvasPx.x < int(u[10].x) || canvasPx.x > int(u[10].z) ||
        canvasPx.y < int(u[10].y) || canvasPx.y > int(u[10].w)) {
        return;
    }
    if (u[9].z >= 0.0 &&
        (canvasPx.x < int(u[9].x) || canvasPx.y < int(u[9].y) ||
         canvasPx.x >= int(u[9].x + u[9].z) || canvasPx.y >= int(u[9].y + u[9].w))) {
        return;
    }

    int ss = int(u[7].w + 0.5);
    float ssOff[4] = float[4](0.0, 0.0, 0.0, 0.0);
    if (ss == 2) { ssOff[0] = -0.25; ssOff[1] = 0.25; }
    if (ss == 4) { ssOff[0] = -0.375; ssOff[1] = -0.125; ssOff[2] = 0.125; ssOff[3] = 0.375; }
    float invR = u[0].w;
    vec2 center = u[0].xy;
    vec2 pixC = vec2(canvasPx) + 0.5;

    float sa = 0.0;
    for (int sj = 0; sj < ss; ++sj) {
        for (int si = 0; si < ss; ++si) {
            float dx = (pixC.x + ssOff[si]) - center.x;
            float dy = (pixC.y + ssOff[sj]) - center.y;
            float rx = (dx * u[1].x - dy * u[1].y) * invR;
            float ry = ((dx * u[1].y + dy * u[1].x) / u[1].z) * invR;
            float mask;
            if (u[4].x > 0.5) {
                float uu = 0.5 + rx * 0.5 * u[4].y;
                float vv = 0.5 + ry * 0.5 * u[4].z;
                if (uu < 0.0 || uu > 1.0 || vv < 0.0 || vv > 1.0) continue;
                mask = sampleTip(uu, vv);
            } else {
                float dist = length(vec2(rx, ry));
                if (dist >= u[1].w) continue;
                mask = evalTipMask(u[3].w, rx, ry, dist, u[2].y, u[2].z, canvasPx,
                                   vec2(ssOff[si], ssOff[sj]));
            }
            float saI = mask * u[2].x;
            if (saI <= 0.0) continue;
            if (u[5].x > 0.5) {
                float tex = patternValue(pixC);
                saI = textureCombine(int(u[5].z + 0.5), mask, tex, u[5].y, u[5].w > 0.5) * u[2].x;
            }
            sa += saI;
        }
    }
    sa *= 1.0 / float(ss * ss);
    if (sa <= 0.0005) return;

    vec4 dst = imageLoad(dstImg, local);
    vec3 col = u[3].xyz;
    bool eraser = u[7].y > 0.5;
    bool alphaLock = u[7].z > 0.5;
    if (eraser) {
        if (alphaLock) return;
        imageStore(dstImg, local, dst * (1.0 - sa));
        return;
    }
    if (alphaLock) {
        if (dst.a <= 0.0001) return;
        vec3 rgb = col * (sa * dst.a) + dst.rgb * (1.0 - sa);
        imageStore(dstImg, local, vec4(rgb, dst.a));
        return;
    }
    vec3 rgb = col * sa + dst.rgb * (1.0 - sa);
    float outA = sa + dst.a * (1.0 - sa);
    imageStore(dstImg, local, vec4(rgb, outA));
}
