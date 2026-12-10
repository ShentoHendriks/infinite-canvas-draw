#pragma once

namespace canvas::app {

// Hidden CLI diagnostics: --brush-dump <file> prints imported brush settings,
// --brush-sheet <file> <out.png> paints pressure/direction/tilt test strokes.
// Returns the process exit code, or -1 when no diagnostic flag was given.
int runBrushDiagnostics(int argc, char** argv);

} // namespace canvas::app
