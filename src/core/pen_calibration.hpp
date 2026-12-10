#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

namespace canvas {

// Global pen-pressure calibration: one mapping applied to raw tablet pressure
// BEFORE any per-brush pressure curve, so a calibration found for the artist's
// hand and tablet works identically for every brush (built-in or imported).
// `soft`/`usual`/`hard` are raw pressures (0..1 of tablet max) measured while
// drawing at the softest comfortable touch, the usual writing touch, and the
// hardest press. Uncalibrated = identity mapping (per-brush curves only).
struct PenCalibration {
    bool calibrated = false;
    float soft = 0.05f;  // lightest comfortable stroke
    float usual = 0.30f; // normal writing pressure
    float hard = 0.70f;  // hardest press the artist actually uses
    // 0..1 blend between raw pressure and the anchored map. Wizard calibration
    // uses 1; live learning starts low and ramps up as usage evidence grows,
    // so automatic calibration never changes the feel in one sudden jump.
    float strength = 1.0f;
};

inline PenCalibration sanitizePenCalibration(PenCalibration c) noexcept {
    c.soft = std::clamp(c.soft, 0.01f, 0.45f);
    // Minimum gaps keep the mapping from compressing into a steep wall: with a
    // narrow usual->hard raw span, a medium press would saturate like a hard one.
    c.usual = std::clamp(c.usual, c.soft + 0.05f, 0.85f);
    c.hard = std::clamp(c.hard, c.usual + 0.12f, 1.0f);
    c.strength = std::clamp(c.strength, 0.0f, 1.0f);
    return c;
}

inline bool penCalibrationNearlyEqual(const PenCalibration& a, const PenCalibration& b) noexcept {
    return a.calibrated == b.calibrated && std::abs(a.soft - b.soft) < 1e-5f &&
           std::abs(a.usual - b.usual) < 1e-5f && std::abs(a.hard - b.hard) < 1e-5f &&
           std::abs(a.strength - b.strength) < 1e-5f;
}

// Map anchor pressures to the brush range: the softest touch stays a light
// taper (6%), the usual touch lands below mid-range (38%, where per-brush
// curves take over), and the hardest real press reaches 90% — deliberately not
// saturated, so the top of the range keeps headroom and a medium press still
// reads as medium. Segments are convex (t^1.15 soft->usual, t^1.5 usual->hard):
// response rises gently through the middle and only steepens near the top.
inline float mapCalibratedPressure(const PenCalibration& calIn, float raw) noexcept {
    const float r = std::clamp(raw, 0.0f, 1.0f);
    if (!calIn.calibrated) return r;
    const PenCalibration c = sanitizePenCalibration(calIn);
    const float xs[5] = {0.0f, c.soft, c.usual, c.hard, 1.0f};
    const float ys[5] = {0.0f, 0.06f, 0.38f, 0.90f, 1.0f};
    const float exps[4] = {1.0f, 1.15f, 1.5f, 1.0f};
    float anchored = 1.0f;
    for (int i = 1; i < 5; ++i) {
        if (r <= xs[i]) {
            const float span = xs[i] - xs[i - 1];
            const float t = span > 1e-6f ? (r - xs[i - 1]) / span : 0.0f;
            const float tc = std::pow(std::clamp(t, 0.0f, 1.0f), exps[i - 1]);
            anchored = std::clamp(ys[i - 1] + (ys[i] - ys[i - 1]) * tc, 0.0f, 1.0f);
            break;
        }
    }
    return r + (anchored - r) * c.strength;
}

// Effective gain at the usual touch (1.0 = identity). >1 means a lighter press
// does the same work as an uncalibrated usual press did before.
inline float penCalibrationGainAtUsual(const PenCalibration& cal) noexcept {
    if (!cal.calibrated) return 1.0f;
    const PenCalibration c = sanitizePenCalibration(cal);
    return c.usual > 1e-4f ? 0.38f / c.usual : 1.0f;
}

namespace pen_calibration_detail {

inline float percentileOf(std::vector<float> values, float q, float fallback) {
    if (values.empty()) return fallback;
    std::sort(values.begin(), values.end());
    const float idx = std::clamp(q, 0.0f, 1.0f) * static_cast<float>(values.size() - 1);
    const size_t lo = static_cast<size_t>(std::floor(idx));
    const size_t hi = std::min(values.size() - 1, lo + 1);
    const float t = idx - static_cast<float>(lo);
    return values[lo] + (values[hi] - values[lo]) * t;
}

// Plain arithmetic average of a stage's samples while the artist draws it.
// This is the number the calibration dialog shows live per stage.
inline float averageOf(const std::vector<float>& values, float fallback) {
    if (values.empty()) return fallback;
    float sum = 0.0f;
    for (float v : values) sum += v;
    return sum / static_cast<float>(values.size());
}

// Trimmed average: drops the bottom and top 20% before averaging, so
// pen-down/up transitions and pressure spikes don't skew the anchor.
inline float trimmedMeanOf(std::vector<float> values, float fallback) {
    if (values.empty()) return fallback;
    std::sort(values.begin(), values.end());
    const size_t n = values.size();
    const size_t trim = n >= 5 ? n / 5 : 0;
    float sum = 0.0f;
    for (size_t i = trim; i < n - trim; ++i) sum += values[i];
    return sum / static_cast<float>(n - 2 * trim);
}

// Robust stage average: MAD-based outlier rejection (samples beyond
// median ± 3.5·1.4826·MAD are dropped as spikes/taps at the wrong pressure),
// then a trimmed mean of the survivors. Stable for small sample counts and
// immune to a few wild presses mixed into a stage.
inline float robustStageAverage(const std::vector<float>& values, float fallback) {
    if (values.empty()) return fallback;
    const float med = percentileOf(values, 0.50f, fallback);
    std::vector<float> deviations;
    deviations.reserve(values.size());
    for (float v : values) deviations.push_back(std::abs(v - med));
    const float mad = percentileOf(deviations, 0.50f, 0.0f);
    const float sigma = std::max(1.4826f * mad, 0.01f);
    std::vector<float> kept;
    kept.reserve(values.size());
    for (float v : values) {
        if (std::abs(v - med) <= 3.5f * sigma) kept.push_back(v);
    }
    if (kept.size() < 3) kept = values;
    return trimmedMeanOf(kept, med);
}

} // namespace pen_calibration_detail

// Automatic calibration from sampled strokes: each stage's anchor is the
// robust average pressure of the strokes drawn at that stage (MAD outlier
// rejection, then trimmed mean), matching the live average the dialog shows
// while drawing. Stages with too few samples keep sane defaults;
// ordering/gaps are then enforced so the mapping is always monotonic.
inline PenCalibration calibratePenFromSamples(const std::vector<float>& softSamples,
                                              const std::vector<float>& usualSamples,
                                              const std::vector<float>& hardSamples) {
    using pen_calibration_detail::robustStageAverage;
    PenCalibration c;
    c.calibrated = true;
    if (softSamples.size() >= 3) {
        c.soft = std::clamp(robustStageAverage(softSamples, c.soft), 0.01f, 0.45f);
    }
    if (usualSamples.size() >= 3) {
        c.usual = std::clamp(robustStageAverage(usualSamples, c.usual), 0.05f, 0.90f);
    }
    if (hardSamples.size() >= 3) {
        c.hard = std::clamp(robustStageAverage(hardSamples, c.hard), 0.10f, 1.0f);
    }
    // Enforce a usable spread even if two stages were pressed alike.
    c.usual = std::max(c.usual, c.soft + 0.03f);
    if (c.hard < c.usual + 0.08f) {
        c.hard = std::min(1.0f, c.usual * 1.6f + 0.02f);
    }
    c.strength = 1.0f;
    return sanitizePenCalibration(c);
}

// Live refinement from ordinary drawing: `samples` are raw pressures recorded
// during real strokes (unlabeled, rolling window); `totalUsageCount` is the
// lifetime sample count driving confidence. The samples' distribution
// describes the artist's actual hand - lightest touches (p10), typical
// pressure (median), hardest presses (p90) - so anchors blend toward those
// observations and improve the more the artist draws. Safeguards:
//  - nothing changes until at least 120 window samples exist;
//  - wizard-calibrated anchors keep authority (blend weight capped at 60%);
//  - uncalibrated users activate gradually via `strength` (ramps with lifetime
//    count, max +0.05 per stroke, never decays) instead of snapping to the
//    anchored map in one jump; wizard strength 1 always stays 1;
//  - each anchor moves at most 0.02 per call (per finished stroke), so the
//    feel converges smoothly and never oscillates. Raw samples are unaffected
//    by the mapping, so there is no feedback loop.
inline PenCalibration refineCalibrationFromUsage(const PenCalibration& currentIn,
                                                 const std::vector<float>& samples,
                                                 uint32_t totalUsageCount = 0) {
    using pen_calibration_detail::percentileOf;
    if (samples.size() < 120) return currentIn;

    PenCalibration base = currentIn.calibrated ? currentIn : PenCalibration{};
    if (!currentIn.calibrated) {
        base.calibrated = true;
        base.strength = 0.0f;
    }
    const float total = static_cast<float>(std::max<uint32_t>(totalUsageCount,
                                                              static_cast<uint32_t>(samples.size())));
    const float conf = std::clamp(total / 2500.0f, 0.0f, 1.0f);
    const float w = currentIn.calibrated ? (0.15f + 0.45f * conf) : (0.35f + 0.65f * conf);

    const float obsSoft = std::clamp(percentileOf(samples, 0.10f, base.soft), 0.01f, 0.45f);
    const float obsUsual = std::clamp(percentileOf(samples, 0.50f, base.usual), 0.05f, 0.90f);
    // Hard anchor from the near-maximum press (p97), not p90: grounding it at p90
    // lets ordinary firm strokes saturate the top of the range ("medium feels
    // like hard") and the anchor creeps down as the artist adapts.
    const float obsHard = std::clamp(percentileOf(samples, 0.97f, base.hard), 0.10f, 1.0f);

    auto stepToward = [](float from, float target) {
        return from + std::clamp(target - from, -0.02f, 0.02f);
    };
    PenCalibration out;
    out.calibrated = true;
    out.soft = stepToward(base.soft, base.soft + (obsSoft - base.soft) * w);
    out.usual = stepToward(base.usual, base.usual + (obsUsual - base.usual) * w);
    out.hard = stepToward(base.hard, base.hard + (obsHard - base.hard) * w);
    const float strengthTarget = std::clamp(total / 2000.0f, 0.05f, 1.0f);
    const float ramped = std::min(strengthTarget, base.strength + 0.05f);
    out.strength = std::clamp(std::max(base.strength, ramped), 0.0f, 1.0f);
    return sanitizePenCalibration(out);
}

} // namespace canvas
