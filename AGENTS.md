# AGENTS.md

Rules for humans and AI agents working in this repo. Read `docs/ARCHITECTURE.md`
for the full layout rationale; this file is the enforceable summary.

## What this is

Infinite Canvas Studio — C++20 desktop raster drawing app (infinite
sparse-tiled `RGBA16F` canvas, SDL3 GPU, Dear ImGui studio UI).
`.icdraw` is the project format. See `README.md` for features.

## Build & verify (always run before finishing a change)

```powershell
# Windows (vswhere-based, builds + tests):
powershell -ExecutionPolicy Bypass -File scripts/build-and-run.ps1
```

```bash
cmake --preset <windows-release|linux-release|macos-release>
cmake --build --preset <preset> --parallel
ctest --preset <preset>                 # 9 suites; run one: core_tests <suite>
```

- UI/app changes: also run the headless smoke test and confirm exit 0 + shots:
  `infinite_canvas --capture-demo <dir>`
- The build must finish with **zero warnings** (`/W4` MSVC,
  `-Wall -Wextra -Wpedantic` elsewhere). Fix warnings, don't suppress
  them globally. `CANVAS_WARNINGS_AS_ERRORS=ON` must also pass.

## Target / module map (where new code belongs)

Dependency direction is one-way:
`canvas_core <- canvas_io <- canvas_ui <- app`, `canvas_gpu -> app`, `tests -> canvas_io`.

| You are adding… | Put it in | Pattern to copy |
|---|---|---|
| Brush engine / tip / texture math | `src/core/` | declaration in `brush_engine.hpp`, body in `brush_engine.cpp` or `brush_tips.cpp` |
| Document model, layers, undo, compositing | `src/core/document*.cpp`, `core/blend_modes.*`, `core/layer_effects.hpp` | one responsibility per file (model / undo / compositor) |
| Tools (fill, shapes, selection) | `src/core/tools_selection.cpp`, `tools_fill_shapes.cpp` | free functions declared in `tools_engine.hpp` |
| Save/load, session, image import/export | `src/io/` | `project_save.cpp` / `project_load.cpp` / `image_*.cpp` / `session_state.cpp`; shared helpers via `project_io_internal.hpp` |
| Brush file format importer (`.abr`, `.sut`, `.brush`, …) | `src/features/brush_import_<format>.cpp` | `brush_import_abr.cpp` / `_csp.cpp` / `_procreate.cpp`; shared bits in `brush_import_internal.hpp`, public API only in `brush_import.hpp` |
| GPU rendering | `src/gpu/gpu_renderer.cpp` | — |
| UI panel / widget / overlay / modal | `src/ui/studio_<panel>.cpp` | declarations in `studio_internal.hpp`; `studio_ui.cpp` stays a thin orchestrator |
| Event handling, shortcuts, actions | `src/app/canvas_app_events.cpp` (dispatch), `canvas_app_pointer*.cpp` (pointer), `canvas_app_actions.cpp` (StudioActions), `canvas_app_selection.cpp` (selection/frame previews), `canvas_app_frame.cpp` (per-frame update/present) | `CanvasApp` methods; shared state is fields/references on `CanvasApp` |
| Native dialogs / clipboard / diagnostics | `src/app/platform_dialogs.cpp`, `clipboard.cpp`, `brush_diagnostics.cpp` | Win32 code lives **only** in these `.cpp`s, guarded by `#ifdef _WIN32` with a stub fallback |
| Tests | `tests/test_<area>.cpp` | `test_harness.hpp` (CHECK macro + helpers); register the suite in `tests/CMakeLists.txt` + `test_main.cpp` |

When adding sources: register the file in the owning target's
`CMakeLists.txt` (`src/CMakeLists.txt`, `src/app/CMakeLists.txt`, or
`tests/CMakeLists.txt`). Never glob sources.

## HARD RULE: no monoliths

New features must **never** create or grow a monolith file. Enforced limits:

- **File size:** keep every `.cpp`/`.hpp` under ~800 lines (hard cap),
  target under ~600. Before adding code to a file near the cap, split it
  first (new file in the same module + CMake registration) and move the
  feature there.
- **Function size:** keep functions under ~150 lines where feasible.
  Dispatch chains (event/tool/panel dispatch) must delegate to one
  method per case — never grow a dispatch function with inline bodies.
  Long sequential parsers are the only tolerated exception, and only
  with a comment at the definition explaining why.
- **One responsibility per file.** A new file answers "what is this the
  implementation *of*?" in its name. If you can't name it narrowly, the
  design isn't ready — split the idea first.
- **Orchestrators stay thin:** `src/app/main.cpp` = dispatch only;
  `renderStudioUI` (`src/ui/studio_ui.cpp`) = ordered panel calls only;
  `runCanvasApp` = init + loop skeleton only. Logic goes in the panel /
  handler / action files listed above, never back into these.
- **Headers declare, `.cpp`s define.** No header-only implementations
  beyond trivial accessors, value types, and single-line math. New
  shared declarations between TUs of one module go in that module's
  `*_internal.hpp` (never in a public header, never installed).
- **Tests:** suites live in `tests/test_<area>.cpp` (CHECK via
  `test_harness.hpp`). Every feature gets tests in the owning suite;
  if a suite file approaches the size cap, create a new suite file and
  register it (ctest entry name = file suffix) instead of growing it.
  Suites must pass standalone (`core_tests <suite>`), not only in sequence.
- **No new dependencies without pinning:** add to
  `cmake/Dependencies.cmake` with a release tag or full commit SHA
  (branches like `master`/`docking` are forbidden), declared before the
  single `FetchContent_MakeAvailable` call.

## Invariants (breaking these corrupts user files or builds)

- `BlendMode` integer values are persisted in `.icdraw`; never renumber,
  only append (see `core/blend_modes.hpp`).
- `.icdraw` readers must accept all older format versions; bump
  `kFormatVersion` in `io/project_io_internal.hpp` only for format
  changes, and keep the migration path in `project_load.cpp`.
- Only `io/image_import.cpp` may define `STB_IMAGE_IMPLEMENTATION` and
  only `io/image_export.cpp` may define `STB_IMAGE_WRITE_IMPLEMENTATION`.
- One CPU compositor is the source of truth for display/export/eyedropper;
  GPU fast path only for `blendModeIsGpuFast` modes without effects.
- Public headers (`src/core/*.hpp`, `src/io/project_io.hpp`,
  `src/features/brush_import.hpp`, `src/ui/studio_ui.hpp`,
  `src/gpu/gpu_renderer.hpp`…) must compile standalone and must not include
  `windows.h`, ImGui, or other implementation-only headers. Platform
  code stays in `.cpp`s behind `#ifdef _WIN32` with working stubs.
- Link visibility stays honest: implementation libraries (FreeType,
  JSON, zstd, WebP, zlib) are `PRIVATE`; `PUBLIC` only where consumers
  see the types. No `include_directories()`/`link_libraries()` globals.

## Style

- Namespace `canvas` (sub: `canvas::app`, `canvas::features`, `canvas::ui`).
- Includes: prefer src-root style `"core/document.hpp"`, `"ui/studio_ui.hpp"`;
  same-directory headers may use the bare filename. Include what you use.
- 4-space indent, ~110 columns, `Type& name` / `Type* name` (see `.clang-format`).
- RAII everywhere; no raw `new`/`delete`, no C-style casts, no `printf`
  in library code (app diagnostics excepted).
- Comments explain *why* (measured behavior, format quirks, invariants),
  not *what*. Keep them concise.

## Repo hygiene

- Root contains only project files. No scratch outputs (`*.obj`, `*.bmp`,
  screenshots, dumps) — use `$TEMP` / `build/`. `build/`, `.100x/`,
  `imgui.ini` are gitignored; never commit them.
- No new binary assets without a license check (the bundled SF Pro font
  is proprietary and must not be redistributed — see `LICENSE` note).
- Deleting code? Verify with grep that it has zero callers first, then
  remove it fully (declaration + definition + CMake entry).
- Keep `README.md` features/build sections and `docs/ARCHITECTURE.md`
  current when behavior or layout changes.

## Workflow

1. Find the owning module from the table above; if the target file is
   near a size cap, split it before adding the feature.
2. Implement in `.cpp` (+ declaration in the module header/internal header).
3. Register sources in CMake; add/extend tests in the owning suite.
4. Build with zero warnings; run `ctest` (and `--capture-demo` for
   UI/app changes). Report the actual results.
5. Update docs if layout, format, or user-visible behavior changed.
