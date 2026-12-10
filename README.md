# Infinite Canvas Studio (C++20 / RGBA16F)

A blazing-fast, cross-platform desktop raster drawing application written in **C++20** with an **infinite sparse-tiled `256×256` `RGBA16F` canvas**, optional named **Artboards**, **SDL3 (`SDL_GPU`)** hardware rendering, and a dockable **Dear ImGui** dark studio UI.

## Features
- **Infinite Sparse-Tiled `RGBA16F` Engine:** `256×256` linear half-float tiles across negative and positive coordinates with LRU residency eviction backed by a lossless cold store, synced to `SDL_GPU` (`Direct3D 12` / `Metal` / `Vulkan`) hardware tile textures for 140–265 FPS pan/zoom/rotate/flip presentation.
- **Brush & Drawing Engine:** CPU `RGBA16F` textured stamp engine (Soft Round, Hard Round, Charcoal, Flat Calligraphy, Speckle Grain; size, hardness, opacity, flow, spacing, scatter, angle, roundness, lazy-mouse stabilizer, Eraser, Eyedropper) with SDL3 stylus pressure, tilt, and eraser-tip support.
- **Layers & Blend Modes:** Unlimited layer stack (add, delete, reorder, visibility, opacity, alpha-lock) with exact linear-space `Normal`, `Multiply`, `Screen`, `Overlay`, and `Add` compositing.
- **Color & History:** HSV Color Wheel and perceptual OKLCH sliders + 12 curated studio palette swatches; Copy-on-Write tile-delta Undo/Redo stack (`Ctrl+Z` / `Ctrl+Y`).
- **Brush Import:** Photoshop `.abr` sampled tips (v1/v2/v6+), Clip Studio Paint `.sut` brush tips, and PNG/JPG/WebP image tips, with custom alpha-mask stamping. Bundled defaults include the HB Sketch pencil and the **Ballpoint Pen** ink brush (Pen tool group).
- **Artboards:** Named `W×H` px frames anywhere on the infinite canvas with optional per-artboard **Clip to Artboard** toggle and one-click Focus/Export.
- **Selection, Transform, Shapes, Guides & Text:** Rectangular and Lasso selection, Move/Scale/Rotate transform, bounded Flood Fill, Line/Rect/Ellipse shapes, Vertical/Horizontal/Quad/Radial Symmetry rulers, 1-Point & 2-Point Perspective + Dot/Square grids, and editable FreeType text layers.
- **Persistence & I/O:** Fast custom binary project format (`.icdraw` — zstd-compressed JSON manifest + zstd-compressed sparse `RGBA16F` tiles), crash-safe atomic autosave, and PNG (8-bit & 16-bit), JPEG, and WebP export/import.
- **Zen Mode:** Press `Tab` for an instant distraction-free canvas.

## Build & Run (Windows)
Requires Visual Studio 2022 BuildTools (MSVC), CMake 3.24+, and Ninja (bundled with VS BuildTools). All C++ dependencies (`SDL3`, `Dear ImGui`, `nlohmann/json`, `zstd`, `FreeType`, `stb`, `libwebp`) are fetched automatically via CMake `FetchContent`.

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-and-run.ps1 -Run
```

To run automated GPU screenshot capture without leaving a window open:
```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-and-run.ps1 -CaptureDemo .100x/shots
```

## Build & Run (macOS / Linux)
```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
./build/infinite_canvas
```

## Keyboard Shortcuts
| Key | Action |
|---|---|
| `Tab` | Toggle Zen Mode |
| `B` / `E` / `I` / `G` | Brush / Eraser / Eyedropper / Flood Fill |
| `L` / `U` / `O` | Line / Rectangle / Ellipse |
| `M` / `W` / `T` / `X` | Rect Select / Lasso / Transform / Text Layer |
| `Space` / Middle-drag | Pan infinite canvas |
| Scroll wheel | Zoom at cursor |
| `Q` / `R` / `H` | Rotate CCW / Rotate CW / Flip Horizontal |
| `0` / `1` | Zoom to 100% around the viewport center |
| `Shift+0` | Reset view (center, zoom, rotation, flips) |
| `[` / `]` | Decrease / Increase brush size |
| `Ctrl+Z` / `Ctrl+Y` | Undo / Redo |
| `Ctrl+S` | Save project (`.icdraw`) |

## Honest Limits
- Hardware stylus pressure/tilt is wired via SDL3 `SDL_EVENT_PEN_AXIS`; when no tablet is attached, mouse input uses full pressure (`1.0`).
- Photoshop `.abr` import maps the sampled tip plus size/paint/angle dynamics (Pen Pressure), minimum diameter, scatter, authored smoothing, and the texture pattern (`patt`) onto brush settings. Texture blends with the dab alpha using Photoshop's measured mode formulas (Height/LinearHeight reach included), canvas-anchored sampling, Texture-Each-Tip depth dynamics, and the texture brightness/contrast level curve; brushes without Texture Each Tip approximate Photoshop's per-stroke application per dab. Dual-brush and tilt/roundness dynamics are not rendered yet.
- Flood Fill is bounded to the active Artboard or a `±1024px` cap around the click point so filling an infinite empty canvas never hangs.
- Shader compilation uses `dxc` (DXIL on Windows, SPIR-V on Linux/macOS); pre-compiling Metal `.msl` requires `SDL_shadercross` or `spirv-cross` in CI.
