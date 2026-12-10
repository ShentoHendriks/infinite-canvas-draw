#include "app/brush_diagnostics.hpp"
#include "app/canvas_app.hpp"

int main(int argc, char** argv) {
    const int diag = canvas::app::runBrushDiagnostics(argc, argv);
    if (diag >= 0) return diag;
    return canvas::app::runCanvasApp(argc, argv);
}
