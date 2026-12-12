# Architecture

Infinite Canvas Studio is a C++20 desktop raster drawing app: an infinite
sparse-tiled `256x256` `RGBA16F` (linear half-float) canvas rendered through
SDL3's GPU API with a Dear ImGui studio UI. This document describes how the
code is organized after the 2026 monolith cleanup and the invariants that
must hold.

## Layout

```
CMakeLists.txt          thin root: project(), modules, subdirectories, CPack
CMakePresets.json       windows/linux/macos release+debug, linux-asan
cmake/
  Dependencies.cmake    pinned FetchContent deps + imgui_lib target
  ProjectOptions.cmake  CANVAS_* options + canvas_project_warnings (interface)
  Shaders.cmake         dxc/glslang discovery + compile_shaders target
src/
  CMakeLists.txt        canvas_core / canvas_io / canvas_gpu / canvas_ui targets
  core/                 document model, brush engine, tools, text (no GPU/UI)
  io/                   .icdraw persistence, image import/export, session
  features/             brush file import per format (ABR/CSP/Procreate/image)
  gpu/                  SDL_GPU tile renderer
  ui/                   studio panels (one .cpp per panel + studio_ui.cpp orchestrator)
  app/                  thin main.cpp + CanvasApp (event loop, actions, dialogs)
tests/                  one executable, 9 suites, per-suite ctest entries
assets/                 fonts + bundled brushes + branding
shaders/                tile_quad shaders (HLSL/GLSL/MSL) + prebuilt DXIL fallback
scripts/                build-and-run.ps1 (vswhere + preset on Windows)
.github/workflows/      windows/linux/macos + ASan CI
docs/                   this file
```

## Targets and dependency direction

```
canvas_core  (src/core)                freetype/json/stb PRIVATE
    ^
canvas_io    (src/io, src/features)    zstd/webp/zlib/json PRIVATE, core PUBLIC
    ^
canvas_ui    (src/ui)                  imgui_lib PUBLIC, canvas_io PUBLIC
canvas_gpu   (src/gpu)                 SDL3 PUBLIC
    ^
infinite_canvas (src/app)              links ui + gpu + io + SDL3
core_tests   (tests)                   links canvas_io
```

Rules:

- Headers declare, `.cpp` files define. No implementation-only headers:
  `*_internal.hpp` files are visible only inside their own module
  (`io/project_io_internal.hpp`, `features/brush_import_internal.hpp`,
  `ui/studio_internal.hpp`) and are never installed.
- Include what you use: every header compiles standalone (this caught a
  missing `camera.hpp` include in `tools_engine.hpp` during the cleanup).
- Link visibility is honest: FreeType/JSON/stb/zstd/WebP/zlib are PRIVATE
  to the targets whose `.cpp` files use them; only `canvas_core` (types in
  `canvas_io`'s public header) and SDL3 (in `gpu_renderer.hpp`) leak as
  PUBLIC because consumers genuinely see those types.
- Warnings: `/W4` (MSVC) / `-Wall -Wextra -Wpedantic` via
  `canvas_project_warnings`, currently warning-clean.
  `CANVAS_WARNINGS_AS_ERRORS=ON` turns them into errors.

## Module map

| Area | Files | Responsibility |
|---|---|---|
| Document model | `core/document*.cpp`, `core/layer_effects.hpp` | Layers, artboards/frames, undo transactions, CPU compositor |
| Blending | `core/blend_modes.*` | Photoshop blend math; **enum values 0-4 are frozen** (stored in `.icdraw`) |
| Brush engine | `core/brush_engine.cpp`, `core/brush_tips.cpp`, `core/brush_settings.hpp` | Stamp engine, tip mask/texture evaluation, pressure curves |
| Tools | `core/tools_selection.cpp`, `core/tools_fill_shapes.cpp` | Selection/transform, flood fill, shapes, frame backgrounds |
| Persistence | `io/project_*.cpp`, `io/binary_io.cpp`, `io/legacy_strokes.cpp` | `.icdraw` v10 save/load (+ legacy vector replay), atomic autosave, session state |
| Image I/O | `io/image_export.cpp`, `io/image_import.cpp`, `io/image_resample.cpp`, `io/export_composite.cpp`, `io/png16_writer.cpp` | PNG/JPEG/WebP/PDF export, scaled export compositing |
| Brush import | `features/brush_import_*.cpp` | `.abr`, CSP `.sut` (SQLite via winsqlite3 on Windows), Procreate `.brush( set)`, image tips |
| GPU | `gpu/gpu_renderer.*` | SDL_GPU tile textures + quad pipelines |
| UI | `ui/studio_*.cpp` | One function per panel; `renderStudioUI` in `studio_ui.cpp` is a ~15-line orchestrator |
| App | `app/canvas_app*.cpp` | `CanvasApp` (state + methods), event dispatch, actions, dialogs, clipboard, diagnostics, capture-demo |

UI panels keep their caches in function-local `static`s inside the panel
function that owns them (one call per frame, same lifetime as before the
split). `StudioState` remains the single UI-state struct passed everywhere.

## Invariants

- **BlendMode integer values** are persisted in `.icdraw` files; append new
  modes only after `Dissolve = 24`.
- **`.icdraw` format versions** (`io/project_io_internal.hpp`): readers must
  keep accepting every older version (v1-v9 migration paths exist in
  `project_load.cpp`); write only the current version.
- One CPU compositor is the source of truth for display, export and the
  eyedropper; the GPU fast path is limited to Normal/Multiply/Screen/Add
  without effects/clipping/solo (`blendModeIsGpuFast`).
- Brush dabs stamp whole tiles independently, so large dabs run across
  hardware threads (`core/parallel_for.hpp`); the undo `onTileTouch` callback
  stays serial. Tiles outside the dab disk are never allocated, and the GPU
  uploader caps at `kUploadBudgetBytes` per frame, newest `touchedSeq` first,
  so a huge stroke cannot outrun the upload queue and leave tile-sized holes.
- The live stroke preview (`dab_quad.*` shaders, `GPURenderer::setStrokePreview`)
  is display-only: dabs recorded by `BrushEngine::beginDeferredStroke` are
  replayed through the normal stamping path on pointer-up, so tiles (and thus
  export, eyedropper and undo) never depend on preview rendering. Replay is
  bit-identical to immediate stamping.
- The stb implementations live in exactly one TU each:
  `STB_IMAGE_IMPLEMENTATION` in `io/image_import.cpp`,
  `STB_IMAGE_WRITE_IMPLEMENTATION` in `io/image_export.cpp`.

## Build & test

```powershell
# Windows (auto-detects Visual Studio via vswhere)
powershell -ExecutionPolicy Bypass -File scripts/build-and-run.ps1 -Run
```

```bash
cmake --preset linux-release        # or macos-release / windows-release
cmake --build --preset linux-release --parallel
ctest --preset linux-release        # 9 suites, individually filterable:
./build/linux-release/tests/core_tests brush_sut
```

Reproducible dependencies: all FetchContent deps are pinned (tags for
tagged releases, full SHAs for Dear ImGui `docking` and stb `master`).

## Known remaining debt

- A few long functions remain (documented at their definitions):
  `loadProjectICDraw` (~590 lines, sequential versioned parser),
  `importAbr` (~390) inside the 864-line `brush_import_abr.cpp` (one file
  per brush format, cohesive), and the large ImGui panel builders
  (`drawLayerList`, `drawStudioLayersPanel`). They are single-responsibility
  sequential algorithms; splitting them further needs new test coverage
  first (the brush suites cover the stamp engine; the pointer/actions/UI
  paths have only the capture-demo smoke test plus the headless suites).
- `SF-Pro-Text-Regular.otf` is a proprietary Apple font used as the UI
  font. It must not be redistributed; replace with a permissively licensed
  font (e.g. Inter, OFL) before publishing binaries. See LICENSE note.
- Platform dialogs, clipboard paste, and the CSP SQLite reader are
  Win32-only today (stubbed elsewhere); Metal shaders are staged but not
  compiled in CI yet (needs SDL_shadercross/spirv-cross).
