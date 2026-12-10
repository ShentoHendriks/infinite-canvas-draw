#include "app/capture_demo.hpp"
#include <algorithm>
#include <cmath>

namespace canvas::app {

void paintCaptureDemoPencilSketch(canvas::Document& doc, canvas::BrushEngine& engine) {
    doc.resetAll();
    canvas::ClipRect noClip{};
    canvas::BrushSettings pencil; // Default 300-DPI HB Sketch (GraphitePencil, darker #141519)

    // Side-by-side comparison strokes of the 3 unique pencil textures at y=-160..+20 (for 800% zoomed view & studio view)
    const canvas::BrushTipKind tips[3] = {
        canvas::BrushTipKind::GraphitePencil,
        canvas::BrushTipKind::Graphite6B,
        canvas::BrushTipKind::GraphiteMech
    };
    const float xs[3] = {-75.0f, 0.0f, 75.0f};
    for (int col = 0; col < 3; ++col) {
        canvas::BrushSettings pb = pencil;
        pb.tip = tips[col];
        pb.size = (col == 1) ? 16.0f : (col == 2 ? 7.0f : 11.0f);
        for (int i = 0; i <= 40; ++i) {
            float t = static_cast<float>(i) / 40.0f;
            float p = 0.20f + 0.72f * std::sin(t * 3.14159265f);
            canvas::StrokeSample s{xs[col] + std::sin(t * 6.283f) * 3.0f, -135.0f + t * 185.0f, p, 0.1f, 0.05f};
            if (i == 0) engine.beginStroke(s);
            engine.strokeTo(doc.activeLayer().grid, pb, s, false, noClip);
        }
        engine.endStroke();
    }

    // Four horizontal pressure-ramp strokes showing tonal progression (0.12 -> 0.35 -> 0.65 -> 0.95)
    const float pressures[4] = {0.12f, 0.35f, 0.65f, 0.95f};
    for (int row = 0; row < 4; ++row) {
        float y = 200.0f + static_cast<float>(row) * 70.0f;
        float p = pressures[row];
        for (int i = 0; i <= 50; ++i) {
            float t = static_cast<float>(i) / 50.0f;
            canvas::StrokeSample s{-560.0f + t * 1120.0f, y, p, 0.1f, 0.05f};
            if (i == 0) engine.beginStroke(s);
            engine.strokeTo(doc.activeLayer().grid, pencil, s, false, noClip);
        }
        engine.endStroke();
    }

    // Dynamic-pressure expressive tapered arc (0.08 -> 0.95 -> 0.08) at 300-DPI scale
    for (int i = 0; i <= 100; ++i) {
        float t = static_cast<float>(i) / 100.0f;
        float a = -2.5f + 4.6f * t;
        float p = 0.08f + 0.87f * std::sin(t * 3.14159265f);
        canvas::StrokeSample s{std::cos(a) * 460.0f, -120.0f + std::sin(a) * 260.0f, p, 0.2f, 0.1f};
        if (i == 0) engine.beginStroke(s);
        engine.strokeTo(doc.activeLayer().grid, pencil, s, false, noClip);
    }
    engine.endStroke();
    doc.markAllCompositeDirty();
}

} // namespace canvas::app
