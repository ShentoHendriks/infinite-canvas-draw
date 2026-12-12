#pragma once
#include <string>

struct SDL_Window;

namespace canvas {
class GPURenderer;
}

namespace canvas::app {

// --bench-gpu-dab: stamp one 2000px dab per tip kind on CPU and GPU and
// print timings + max pixel difference after download sync. Run after the
// renderer is initialised (from runCanvasApp). Returns a process exit code.
int runGpuDabBench(canvas::GPURenderer& renderer);
int runGpuStrokeSmoke(canvas::GPURenderer& renderer, SDL_Window* window, const std::string& outBmp);
int runProjectBench(canvas::GPURenderer& renderer, SDL_Window* window,
                    const std::string& projectPath, const std::string& outDir);

// Hidden CLI diagnostics: --brush-dump <file> prints imported brush settings,
// --brush-sheet <file> <out.png> paints pressure/direction/tilt test strokes.
// Returns the process exit code, or -1 when no diagnostic flag was given.
int runBrushDiagnostics(int argc, char** argv);

} // namespace canvas::app
