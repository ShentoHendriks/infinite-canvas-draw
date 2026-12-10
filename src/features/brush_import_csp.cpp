#include "features/brush_import_internal.hpp"
#include <zlib.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <limits>

namespace canvas::features {

namespace brush_import_detail {

static uint32_t readBe32(const std::vector<uint8_t>& d, size_t off)
{
    if (off + 4 > d.size()) return 0;
    return (static_cast<uint32_t>(d[off]) << 24) |
           (static_cast<uint32_t>(d[off + 1]) << 16) |
           (static_cast<uint32_t>(d[off + 2]) << 8) |
           static_cast<uint32_t>(d[off + 3]);
}

std::vector<std::string> sutPatternUuids(const std::vector<uint8_t>& blob)
{
    std::vector<std::string> uuids;
    if (blob.size() < 8) return uuids;
    const uint32_t count = readBe32(blob, 4);
    if (count == 0 || count > 128) return uuids;
    size_t off = 8;
    for (uint32_t e = 0; e < count; ++e) {
        const size_t entryStart = off;
        const uint32_t entryLen = readBe32(blob, off); off += 4;
        if (entryLen < 16 || entryStart + entryLen > blob.size()) break;
        const uint32_t pathLen = readBe32(blob, off); off += 4;
        off += pathLen;
        off += 4; // material type (2 = material_0.layer)
        const uint32_t nameLen = readBe32(blob, off); off += 4;
        off += nameLen;
        off += 4; // value
        const uint32_t path2Len = readBe32(blob, off); off += 4;
        const size_t textEnd = std::min(off + path2Len, blob.size());
        std::string path2;
        path2.reserve(path2Len / 2);
        for (size_t i = off; i + 1 < textEnd; i += 2) {
            const uint16_t ch = static_cast<uint16_t>(blob[i]) |
                                (static_cast<uint16_t>(blob[i + 1]) << 8);
            if (ch == 0) continue;
            if (ch < 0x80) path2.push_back(static_cast<char>(ch));
        }
        if (path2.size() >= 36) uuids.push_back(path2.substr(path2.size() - 36));
        const size_t next = entryStart + entryLen;
        if (next <= entryStart) break;
        off = next;
    }
    return uuids;
}

bool tarEntryData(const std::vector<uint8_t>& blob, const char* wantedSuffix,
                         std::vector<uint8_t>& out)
{
    size_t pos = 0;
    const size_t suffixLen = std::strlen(wantedSuffix);
    while (pos + 512 <= blob.size()) {
        if (blob[pos] == 0) break;
        std::string name;
        for (size_t i = pos; i < pos + 100 && blob[i] != 0; ++i) name.push_back(static_cast<char>(blob[i]));
        if (name.empty()) break;
        size_t fileSize = 0;
        bool sizeOk = false;
        for (size_t i = pos + 124; i < pos + 136 && i < blob.size(); ++i) {
            const uint8_t c = blob[i];
            if (c == 0 || c == ' ') continue;
            if (c < '0' || c > '7') break;
            fileSize = fileSize * 8 + static_cast<size_t>(c - '0');
            sizeOk = true;
        }
        if (!sizeOk) break;
        const size_t dataStart = pos + 512;
        if (dataStart + fileSize > blob.size()) break;
        if (name.size() >= suffixLen &&
            name.compare(name.size() - suffixLen, suffixLen, wantedSuffix) == 0) {
            out.assign(blob.begin() + static_cast<ptrdiff_t>(dataStart),
                       blob.begin() + static_cast<ptrdiff_t>(dataStart + fileSize));
            return true;
        }
        pos = dataStart + ((fileSize + 511) / 512) * 512;
    }
    return false;
}

static std::vector<uint8_t> cspLargestDataChunk(const std::vector<uint8_t>& layer)
{
    std::vector<uint8_t> best;
    static const uint8_t sig[8] = {0x89, 'C', '2', 'F', 0x0D, 0x0A, 0x1A, 0x0A};
    if (layer.size() < 8 || std::memcmp(layer.data(), sig, 8) != 0) return best;
    size_t pos = 8;
    while (pos + 12 <= layer.size()) {
        const uint32_t len = static_cast<uint32_t>(layer[pos]) |
                             (static_cast<uint32_t>(layer[pos + 1]) << 8) |
                             (static_cast<uint32_t>(layer[pos + 2]) << 16) |
                             (static_cast<uint32_t>(layer[pos + 3]) << 24);
        if (pos + 8 + len + 4 > layer.size()) break;
        if (std::memcmp(layer.data() + pos + 4, "dATA", 4) == 0 && len > best.size()) {
            best.assign(layer.begin() + static_cast<ptrdiff_t>(pos + 8),
                        layer.begin() + static_cast<ptrdiff_t>(pos + 8 + len));
        }
        pos += 8 + static_cast<size_t>(len) + 4;
    }
    return best;
}

static bool findCspCounterGrid(const std::vector<uint8_t>& d2, size_t& spacing, size_t& residue)
{
    const size_t n = d2.size();
    for (size_t p = 0; p + 4 <= n; ++p) {
        if (d2[p] != 0 || d2[p + 1] != 0) continue;
        const uint32_t v0 = readBe32(d2, p);
        if (v0 == 0 || v0 > 1000) continue;
        for (const size_t S : {size_t(512), size_t(1024), size_t(2048), size_t(4096), size_t(8192)}) {
            size_t run = 1;
            uint32_t v = v0;
            for (size_t q = p + S; q + 4 <= n; q += S) {
                if (readBe32(d2, q) == v + 1) { ++run; ++v; } else break;
            }
            if (run >= 12) {
                spacing = S;
                residue = p % S;
                return true;
            }
        }
    }
    return false;
}

static std::vector<uint8_t> stripCspCounterGrid(const std::vector<uint8_t>& d2,
                                                size_t spacing, size_t residue)
{
    std::vector<uint8_t> out;
    out.reserve(d2.size());
    size_t next = residue;
    const size_t n = d2.size();
    for (size_t i = 0; i < n; ++i) {
        if (i == next && next + 4 <= n) {
            next += spacing;
            i += 3; // skip the 4 counter bytes (loop ++i makes 4)
            continue;
        }
        out.push_back(d2[i]);
    }
    return out;
}

static std::vector<std::vector<uint8_t>> extractCspTilePlanes(const std::vector<uint8_t>& stripped)
{
    std::vector<std::vector<uint8_t>> planes;
    const size_t n = stripped.size();
    std::vector<uint8_t> buf(131072);
    for (size_t i = 0; i + 1 < n; ++i) {
        if (stripped[i] != 0x78) continue;
        const unsigned hdr = (static_cast<unsigned>(stripped[i]) << 8) | stripped[i + 1];
        if (hdr % 31 != 0) continue;
        z_stream zs{};
        zs.next_in = const_cast<Bytef*>(stripped.data() + i);
        zs.avail_in = static_cast<uInt>(std::min<size_t>(n - i, size_t(1) << 20));
        zs.next_out = buf.data();
        zs.avail_out = 131072;
        if (inflateInit(&zs) != Z_OK) continue;
        const int ret = inflate(&zs, Z_FINISH);
        const unsigned long produced = zs.total_out;
        inflateEnd(&zs);
        if (ret == Z_STREAM_END && produced == 131072) {
            planes.emplace_back(buf.begin(), buf.begin() + 65536);
        }
    }
    return planes;
}

static bool cspCanvasSize(const std::vector<uint8_t>& d2, int& w, int& h)
{
    for (size_t i = 0; i + 24 <= d2.size(); ++i) {
        if (!isPngAt(d2, i)) continue;
        w = static_cast<int>(readBe32(d2, i + 16));
        h = static_cast<int>(readBe32(d2, i + 20));
        if (w > 0 && h > 0 && w <= 16384 && h <= 16384) return true;
    }
    return false;
}

static std::vector<int> hungarianAssign(const std::vector<std::vector<float>>& cost)
{
    const int n = static_cast<int>(cost.size());
    if (n == 0) return {};
    const int m = static_cast<int>(cost[0].size());
    const float INF = 1e18f;
    std::vector<float> u(n + 1, 0.0f), v(m + 1, 0.0f);
    std::vector<int> p(m + 1, 0), way(m + 1, 0);
    for (int i = 1; i <= n; ++i) {
        p[0] = i;
        int j0 = 0;
        std::vector<float> minv(m + 1, INF);
        std::vector<char> used(m + 1, false);
        do {
            used[j0] = true;
            const int i0 = p[j0];
            float delta = INF;
            int j1 = -1;
            for (int j = 1; j <= m; ++j) {
                if (used[j]) continue;
                const float cur = cost[i0 - 1][j - 1] - u[i0] - v[j];
                if (cur < minv[j]) { minv[j] = cur; way[j] = j0; }
                if (minv[j] < delta) { delta = minv[j]; j1 = j; }
            }
            for (int j = 0; j <= m; ++j) {
                if (used[j]) { u[p[j]] += delta; v[j] -= delta; }
                else minv[j] -= delta;
            }
            j0 = j1;
        } while (p[j0] != 0);
        do {
            const int j1 = way[j0];
            p[j0] = p[j1];
            j0 = j1;
        } while (j0);
    }
    std::vector<int> ans(n, -1);
    for (int j = 1; j <= m; ++j) {
        if (p[j]) ans[p[j] - 1] = j - 1;
    }
    return ans;
}

static double cspAssembledMad(const BrushTipBitmap& assembled, const BrushTipBitmap& thumb)
{
    const int W = assembled.width, H = assembled.height;
    const int tw = thumb.width, th = thumb.height;
    if (W <= 0 || H <= 0 || tw <= 0 || th <= 0) return 1e9;
    double sum = 0.0;
    long long cnt = 0;
    for (int y = 0; y < th; ++y) {
        for (int x = 0; x < tw; ++x) {
            float acc = 0.0f;
            int k = 0;
            for (int sy = 0; sy < 4; ++sy) {
                const int cy = std::min(H - 1, static_cast<int>((y + (sy + 0.5f) / 4.0f) * H / th));
                const uint8_t* row = &assembled.alpha[static_cast<size_t>(cy) * W];
                for (int sx = 0; sx < 4; ++sx) {
                    const int cx = std::min(W - 1, static_cast<int>((x + (sx + 0.5f) / 4.0f) * W / tw));
                    acc += row[cx];
                    ++k;
                }
            }
            const float got = acc / static_cast<float>(k);
            const float want = static_cast<float>(thumb.alpha[static_cast<size_t>(y) * tw + x]);
            sum += std::fabs(got - want);
            ++cnt;
        }
    }
    return cnt ? sum / static_cast<double>(cnt) : 1e9;
}

std::shared_ptr<BrushTipBitmap> extractCspFullResTip(const std::vector<uint8_t>& tarBytes,
                                                            const BrushTipBitmap& thumbTip)
{
    std::vector<uint8_t> layer;
    if (!tarEntryData(tarBytes, "material_0.layer", layer)) return nullptr;
    const std::vector<uint8_t> d2 = cspLargestDataChunk(layer);
    // Sparse tips (clouds/smoke) compress to a few KB, so a large size gate
    // rejects exactly the brushes that need full-res extraction most. The
    // structural parsers below plus the assembled-vs-thumbnail MAD check
    // (<=12) keep false positives out.
    if (d2.size() < 4096) return nullptr;
    int W = 0, H = 0;
    if (!cspCanvasSize(d2, W, H)) return nullptr;
    size_t spacing = 0, residue = 0;
    if (!findCspCounterGrid(d2, spacing, residue)) return nullptr;
    const std::vector<uint8_t> stripped = stripCspCounterGrid(d2, spacing, residue);
    const std::vector<std::vector<uint8_t>> planes = extractCspTilePlanes(stripped);
    const int COLS = (W + 255) / 256;
    const int ROWS = (H + 255) / 256;
    const int cells = COLS * ROWS;
    if (planes.empty() || static_cast<int>(planes.size()) > cells) return nullptr;
    if (!thumbTip.valid()) return nullptr;

    constexpr int N = 32;
    auto downscaleTile = [&](const std::vector<uint8_t>& plane) {
        std::array<float, N * N> out{};
        for (int oy = 0; oy < N; ++oy) {
            for (int ox = 0; ox < N; ++ox) {
                float acc = 0.0f;
                for (int dy = 0; dy < 8; ++dy) {
                    const uint8_t* row = &plane[static_cast<size_t>(oy * 8 + dy) * 256];
                    for (int dx = 0; dx < 8; ++dx) acc += row[ox * 8 + dx];
                }
                out[oy * N + ox] = acc / 64.0f;
            }
        }
        return out;
    };
    // Area-average the thumbnail over each 8x8 canvas block (matching
    // downscaleTile's averaging on the candidate planes). The old centre
    // point-sample inflated the assignment/validation error on detailed
    // tips and got valid full-resolution assemblies rejected, silently
    // falling back to the blurry thumbnail.
    auto thumbCell = [&](int cx, int cy) {
        std::array<float, N * N> out{};
        const int tw = thumbTip.width, th = thumbTip.height;
        for (int oy = 0; oy < N; ++oy) {
            int ty0 = (cy * 256 + oy * 8) * th / std::max(1, H);
            int ty1 = (cy * 256 + (oy + 1) * 8) * th / std::max(1, H);
            ty0 = std::clamp(ty0, 0, th - 1);
            ty1 = std::clamp(ty1, ty0 + 1, th);
            for (int ox = 0; ox < N; ++ox) {
                int tx0 = (cx * 256 + ox * 8) * tw / std::max(1, W);
                int tx1 = (cx * 256 + (ox + 1) * 8) * tw / std::max(1, W);
                tx0 = std::clamp(tx0, 0, tw - 1);
                tx1 = std::clamp(tx1, tx0 + 1, tw);
                uint32_t sum = 0;
                for (int yy = ty0; yy < ty1; ++yy) {
                    const uint8_t* row = &thumbTip.alpha[static_cast<size_t>(yy) * tw];
                    for (int xx = tx0; xx < tx1; ++xx) sum += row[xx];
                }
                const float count = static_cast<float>((tx1 - tx0) * (ty1 - ty0));
                out[oy * N + ox] = count > 0.0f ? static_cast<float>(sum) / count : 0.0f;
            }
        }
        return out;
    };

    std::vector<std::array<float, N * N>> tileThumbs;
    tileThumbs.reserve(planes.size());
    for (const auto& plane : planes) tileThumbs.push_back(downscaleTile(plane));
    std::vector<std::array<float, N * N>> cellThumbs;
    cellThumbs.reserve(static_cast<size_t>(cells));
    for (int cy = 0; cy < ROWS; ++cy) {
        for (int cx = 0; cx < COLS; ++cx) cellThumbs.push_back(thumbCell(cx, cy));
    }

    std::vector<std::vector<float>> cost(planes.size(), std::vector<float>(static_cast<size_t>(cells), 0.0f));
    for (size_t t = 0; t < planes.size(); ++t) {
        for (int c = 0; c < cells; ++c) {
            float s = 0.0f;
            const auto& a = tileThumbs[t];
            const auto& b = cellThumbs[static_cast<size_t>(c)];
            for (int i = 0; i < N * N; ++i) s += std::fabs(a[static_cast<size_t>(i)] - b[static_cast<size_t>(i)]);
            cost[t][static_cast<size_t>(c)] = s / static_cast<float>(N * N);
        }
    }
    const std::vector<int> assignment = hungarianAssign(cost);

    auto tip = std::make_shared<BrushTipBitmap>();
    tip->width = W;
    tip->height = H;
    tip->alpha.assign(static_cast<size_t>(W) * static_cast<size_t>(H), 0);
    for (size_t t = 0; t < planes.size(); ++t) {
        const int cell = (t < assignment.size()) ? assignment[t] : -1;
        if (cell < 0 || cell >= cells) continue;
        const int cx = cell % COLS;
        const int cy = cell / COLS;
        const int ox = cx * 256, oy = cy * 256;
        const auto& plane = planes[t];
        for (int y = 0; y < 256 && oy + y < H; ++y) {
            const uint8_t* src = &plane[static_cast<size_t>(y) * 256];
            uint8_t* dst = &tip->alpha[static_cast<size_t>(oy + y) * W + ox];
            const int copyW = std::min(256, W - ox);
            std::memcpy(dst, src, static_cast<size_t>(copyW));
        }
    }
    if (cspAssembledMad(*tip, thumbTip) > 12.0) return nullptr;
    return tip;
}

} // namespace brush_import_detail

} // namespace canvas::features
