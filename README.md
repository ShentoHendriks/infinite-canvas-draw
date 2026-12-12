# Infinite Canvas Studio (C++20 / RGBA16F)

A blazing-fast, cross-platform desktop raster drawing application written in **C++20** with an **infinite sparse-tiled `256×256` `RGBA16F` canvas**, optional named **Artboards**, **SDL3 (`SDL_GPU`)** hardware rendering, and a dockable **Dear ImGui** dark studio UI.

## Features
- **Infinite Sparse-Tiled `RGBA16F` Engine:** `256×256` linear half-float tiles across negative and positive coordinates with LRU residency eviction backed by a lossless cold store, synced to `SDL_GPU` (`Direct3D 12` / `Metal` / `Vulkan`) hardware tile textures for 140–265 FPS pan/zoom/rotate/flip presentation.
- **Brush & Drawing Engine:** CPU `RGBA16F` textured stamp engine (Soft Round, Hard Round, Charcoal, Flat Calligraphy, Speckle Grain; size, hardness, opacity, flow, spacing, scatter, angle, roundness, lazy-mouse stabilizer, Eraser, Eyedropper) with SDL3 stylus pressure, tilt, and eraser-tip support.
- **Layers, Blend Modes & Layer Styles (Photoshop-style):** Unlimited layer stack (add, duplicate, delete, drag-reorder, rename, visibility, **Alt-click eye to Solo**) with the full blend-mode set — Normal, Dissolve, Darken, Multiply, Color Burn, Linear Burn, Darker Color, Lighten, Screen, Color Dodge, Linear Dodge (Add), Lighter Color, Overlay, Soft Light, Hard Light, Vivid Light, Linear Light, Pin Light, Hard Mix, Difference, Exclusion, Hue, Saturation, Color, Luminosity — in exact linear space, plus separate **Opacity** and **Fill Opacity**, **clipping masks** (clip a layer to the one below), Lock Transparent Pixels, and a Layer Style (`fx`) stack: **Drop Shadow, Inner Shadow, Outer Glow, Inner Glow, Stroke (outside/center/inside), Color Overlay, Gradient Overlay, Bevel & Emboss**. Clipped layers indent with an arrow badge; `fx` marks styled layers. Simple documents (Normal/Multiply/Screen/Add only) stay on the GPU path; anything else composites on CPU tile-by-tile, identically for display, export, and the eyedropper.
- **Color & History:** HSV Color Wheel and perceptual OKLCH sliders + 12 curated studio palette swatches; Copy-on-Write tile-delta Undo/Redo stack (`Ctrl+Z` / `Ctrl+Y`).
- **Brush Import:** Photoshop `.abr` sampled tips (v1/v2/v6+), Clip Studio Paint `.sut` brush tips, and PNG/JPG/WebP image tips, with custom alpha-mask stamping. Bundled defaults include the HB Sketch pencil and the **Ballpoint Pen** ink brush (Pen tool group).
- **Artboards:** Named `W×H` px frames anywhere on the infinite canvas with optional per-artboard **Clip to Artboard** toggle and one-click Focus/Export. The Frame tool (`F`) swaps the Layers panel for a drawing size picker — Paper (A-series/Letter/Legal/Tabloid) and Photo print sizes at 150 or 300 DPI, common canvas ratios, and your own custom sizes, which are saved across sessions. Creating a frame closes the picker, fits it to the screen, and gives it its own background (paper) layer whose color is set from the frame section of the Layers panel; while a frame is selected everything outside it is fully hidden behind an opaque backdrop (focus mode: no frame outlines, labels, guides, or transform handles drawn — handles appear only under the Transform tool), and the frame stays selected until you press Exit Frame in the titlebar or `Esc`. Entering a frame from the Layers panel, clicking it with the Select tool, or creating one centers and fits it to the screen; camera pan/zoom is unbounded while a frame is active, so you can move/view as far as you like. `Ctrl+0` refits the frame to the viewport at any time. Dragging inside a frame moves it, dragging its edge resizes it.
- **Selection, Transform, Shapes, Guides & Text:** Rectangular and Lasso selection, Move/Scale/Rotate transform, bounded Flood Fill, Line/Rect/Ellipse shapes, Vertical/Horizontal/Quad/Radial Symmetry rulers, 1-Point & 2-Point Perspective + Dot/Square grids, and editable FreeType text layers.
- **Persistence & I/O:** Fast custom binary project format (`.icdraw` — zstd-compressed JSON manifest + zstd-compressed sparse `RGBA16F` tiles), crash-safe atomic autosave, and PNG (8-bit & 16-bit), JPEG, and WebP export/import.
- **Zen Mode:** Press `Tab` for an instant distraction-free canvas.

## Build & Run
Requires CMake 3.24+ and Ninja, plus a C++20 compiler (Visual Studio 2022/2026 BuildTools on Windows). All C++ dependencies (`SDL3`, `Dear ImGui`, `nlohmann/json`, `zstd`, `FreeType`, `stb`, `libwebp`, `zlib`) are fetched automatically via CMake `FetchContent`, pinned to exact tags/commits.

Windows (auto-detects Visual Studio via `vswhere`, builds, tests, runs):
```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-and-run.ps1 -Run
```

To run automated GPU screenshot capture without leaving a window open:
```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-and-run.ps1 -CaptureDemo shots
```

Desktop shortcut (Windows): create it once with
`powershell -ExecutionPolicy Bypass -File scripts/launch-desktop.ps1 -InstallShortcut`.
The shortcut launches via that script — which finds the newest built exe under
`build/<preset>/` (building `windows-release` if none exists) and takes its
icon from `assets/branding/atelier.ico` — so it survives rebuilds and wiped build trees.

macOS / Linux (or any platform, via presets):
```bash
cmake --preset linux-release        # macos-release / windows-release also exist
cmake --build --preset linux-release --parallel
ctest --preset linux-release        # 9 headless suites; filter: core_tests <suite>
./build/linux-release/infinite_canvas
```

See `docs/ARCHITECTURE.md` for the target/module layout and invariants.

## Keyboard Shortcuts
| Key | Action |
|---|---|
| `Tab` | Toggle Zen Mode |
| `B` / `A` / `P` / `E` / `I` / `G` | Pencil / Brush / Pen / Eraser / Eyedropper / Flood Fill |
| `L` / `U` / `O` | Line / Rectangle / Ellipse |
| `M` / `W` / `T` / `X` | Rect Select / Lasso / Transform / Text Layer |
| `Space` / Middle-drag | Pan infinite canvas |
| Scroll wheel | Zoom at cursor |
| `Q` / `R` / `H` | Rotate CCW / Rotate CW / Flip Horizontal |
| `0` / `1` | Zoom to 100% around the viewport center |
| `Shift+0` | Reset view (center, zoom, rotation, flips) |
| `Ctrl+0` | Fit the selected frame to the viewport (all frames if none selected) |
| `[` / `]` | Decrease / Increase brush size |
| `Alt+click` layer eye | Solo that layer (others hidden) |
| `Ctrl+Z` / `Ctrl+Y` | Undo / Redo |
| `Ctrl+S` | Save project (`.icdraw`) |

## Honest Limits
- Hardware stylus pressure/tilt is wired via SDL3 `SDL_EVENT_PEN_AXIS`; when no tablet is attached, mouse input uses full pressure (`1.0`).
- Photoshop `.abr` import maps the sampled tip plus size/paint/angle dynamics (Pen Pressure, Pen Tilt size/roundness, barrel Rotation, Initial Direction, Direction) and minimum diameter onto brush settings, with jitter as a percentage of a full turn on top of the driving control. Angle Fade rotates over its authored step count. Texture blends with the dab alpha using Photoshop's measured mode formulas (Height/LinearHeight reach included), canvas-anchored sampling, Texture-Each-Tip depth dynamics, and the texture brightness/contrast level curve; brushes without Texture Each Tip approximate Photoshop's per-stroke application per dab. Angle sweep by pen pressure and by stylus wheel is rendered. Dual brush (second tip resolved by sampledData UUID, with flips) renders as a sequential second stamp pass — exact for Normal mode, approximated for other authored blend modes.
- Clip Studio Paint `.sut` import reads the live Variant (by `NodeVariantID`), pattern tips at full resolution from the layer tiles (validated against the thumbnail, never the 300px preview alone), effector min/max ranges and pressure graphs, rotation controllers (pen direction / barrel / stroke direction bitmask), pattern order (in-order vs random) and reverse flags, flow folded into the opacity range, and the stroke-start ("In") taper. Brush size with `BrushSizeUnit` 2 is stored in 10px units (verified in CSP itself: its Ground brush stores 30.0 and displays 300.0px); unit 0 is pixels. Pattern layers written by very old CSP (1.5-era) fall back to the thumbnail instead of full-resolution tiles. Both In and Out tapers are rendered (Out via delayed dabs).
- Procreate `.brush`/`.brushset` import maps shape/grain images at full resolution (grain kept at 2048px), pressure opacity/size strengths and curves, azimuth (pen-tilt angle), shape rotation following the stroke (including inverse), randomise scatter, and start+end tapers. Wet-mix, smudge accumulation, and speed effects have no engine equivalent yet.
- Authored pressure curves apply exactly as written in each source format; hand/tablet sensitivity is tuned separately by the global **Calibrate Sensitivity** mapping (File menu), which runs before every brush's own curve. Hidden diagnostics: `infinite_canvas --brush-dump <file>` prints imported settings, and `--brush-sheet <file> <out.png>` paints pressure/direction/tilt test strokes for comparison.
- Layer Styles approximate Photoshop: Gaussian blurs are three box-blur passes, Spread is an alpha remap, Bevel & Emboss is derived from the alpha silhouette gradient (no contour curves / gloss contour), and Gradient Overlay is measured over the layer's tile bounds. Styles, clipping masks, Fill Opacity, Dissolve and the non-GPU blend modes render through the CPU compositor (dirty tiles only), so heavily styled documents composite slower than the GPU fast path. Layer groups and layer masks are not implemented; clipping masks cover the common "clip to below" case (a clipped layer with nothing below it renders unclipped, and Dissolve dithers deterministically per pixel).
- Flood Fill is bounded to the active Artboard or a `±1024px` cap around the click point so filling an infinite empty canvas never hangs.
- Shader compilation uses `dxc` (DXIL on Windows, SPIR-V on Linux/macOS); pre-compiling Metal `.msl` requires `SDL_shadercross` or `spirv-cross` in CI.
