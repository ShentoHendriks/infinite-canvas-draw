#include "io/project_io_internal.hpp"
#include <algorithm>
#include <cmath>

namespace canvas {

bool deserializeVectorStrokesV5(const uint8_t* data, size_t size, std::vector<LegacyVectorStroke>& out)
{
    size_t off = 0;
    uint32_t paletteCount = 0;
    if (!readVarU32(data, size, off, paletteCount) || paletteCount > 100000u) return false;
    std::vector<PackedBrushKey> palette(paletteCount);
    for (uint32_t i = 0; i < paletteCount; ++i) {
        if (off + sizeof(PackedBrushKey::fvals) + 2 > size) return false;
        std::memcpy(palette[i].fvals, data + off, sizeof(PackedBrushKey::fvals));
        off += sizeof(PackedBrushKey::fvals);
        palette[i].flags = data[off++];
        palette[i].tip = data[off++];
    }

    uint32_t strokeCount = 0;
    if (!readVarU32(data, size, off, strokeCount) || strokeCount > 10000000u) return false;
    out.clear();
    out.resize(strokeCount);

    for (uint32_t si = 0; si < strokeCount; ++si) {
        uint32_t brushIdx = 0, header = 0;
        if (!readVarU32(data, size, off, brushIdx) || brushIdx >= paletteCount) return false;
        if (!readVarU32(data, size, off, header)) return false;
        const bool hasTilt = (header & 1u) != 0;
        const uint32_t nSamples = header >> 1;
        if (nSamples > 1000000u) return false;

        LegacyVectorStroke& st = out[si];
        unpackBrush(palette[brushIdx], st.brush, st.alphaLock);
        st.samples.resize(nSamples);

        int64_t prevX = 0, prevY = 0, prevP = 0;
        for (uint32_t i = 0; i < nSamples; ++i) {
            int64_t dx = 0, dy = 0, dp = 0;
            if (!readVarS64(data, size, off, dx) ||
                !readVarS64(data, size, off, dy) ||
                !readVarS64(data, size, off, dp)) {
                return false;
            }
            prevX += dx;
            prevY += dy;
            prevP += dp;
            StrokeSample& s = st.samples[i];
            s.x = static_cast<float>(prevX) / 16.0f;
            s.y = static_cast<float>(prevY) / 16.0f;
            s.pressure = static_cast<float>(prevP) / 4095.0f;
            if (hasTilt) {
                if (off + 2 > size) return false;
                s.tiltX = static_cast<float>(static_cast<int8_t>(data[off++])) / 127.0f;
                s.tiltY = static_cast<float>(static_cast<int8_t>(data[off++])) / 127.0f;
            }
        }
    }
    return off == size;
}

bool deserializeVectorStrokes(const uint8_t* data, size_t size, std::vector<LegacyVectorStroke>& out)
{
    size_t off = 0;
    auto readBytes = [&](void* dst, size_t n) -> bool {
        if (off + n > size) return false;
        std::memcpy(dst, data + off, n);
        off += n;
        return true;
    };
    uint32_t count = 0;
    if (!readBytes(&count, sizeof(count)) || count > 200000u) return false;
    out.clear();
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        LegacyVectorStroke st;
        float fvals[13]{};
        uint8_t flags = 0, tip = 0;
        uint32_t nSamples = 0;
        if (!readBytes(fvals, sizeof(fvals)) || !readBytes(&flags, 1) ||
            !readBytes(&tip, 1) || !readBytes(&nSamples, sizeof(nSamples))) {
            return false;
        }
        if (nSamples > 500000u) return false;
        BrushSettings& bs = st.brush;
        bs.size = fvals[0]; bs.hardness = fvals[1]; bs.opacity = fvals[2]; bs.flow = fvals[3];
        bs.spacing = fvals[4]; bs.scatter = fvals[5]; bs.angleDeg = fvals[6]; bs.roundness = fvals[7];
        bs.stabilizer = fvals[8]; bs.pressureGamma = fvals[9];
        bs.colorR = fvals[10]; bs.colorG = fvals[11]; bs.colorB = fvals[12];
        bs.pressureSize = (flags & 1u) != 0;
        bs.pressureOpacity = (flags & 2u) != 0;
        bs.tiltAngle = (flags & 4u) != 0;
        bs.eraser = (flags & 8u) != 0;
        st.alphaLock = (flags & 16u) != 0;
        bs.tip = static_cast<BrushTipKind>(tip);
        st.samples.resize(nSamples);
        if (nSamples > 0 && !readBytes(st.samples.data(), static_cast<size_t>(nSamples) * sizeof(StrokeSample))) {
            return false;
        }
        out.push_back(std::move(st));
    }
    return off == size;
}

void replayLegacyVectorStrokes(Layer& layer, const std::vector<LegacyVectorStroke>& strokes, const ClipRect& clip)
{
    BrushEngine engine;
    for (const auto& st : strokes) {
        if (st.samples.empty()) continue;
        engine.beginStroke(st.samples[0]);
        engine.stampDab(layer.grid, st.brush, st.samples[0].x, st.samples[0].y,
                        st.samples[0].pressure, st.samples[0].tiltX, st.samples[0].tiltY,
                        st.alphaLock, clip);
        for (size_t i = 1; i < st.samples.size(); ++i) {
            engine.strokeTo(layer.grid, st.brush, st.samples[i], st.alphaLock, clip);
        }
        engine.endStroke();
    }
}

} // namespace canvas
