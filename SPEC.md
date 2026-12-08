# Infinite Canvas C++ Drawing App — Specification

## Overview
A blazing-fast, cross-platform desktop raster drawing application written in **C++20** with an **infinite sparse-tiled canvas** and optional named **Artboards** (fixed `W×H` px frames placed anywhere on the canvas).

## Core Architecture
- **Drawing Paradigm:** Raster (sparse `256×256` GPU/RAM tile engine with LRU eviction)
- **Color Pipeline:** `16-bit` half-float linear (`RGBA16F`) across tiles and GPU compositing (eliminates banding on soft gradients/brushes, HDR-ready)
- **Canvas & Artboards:**
  - Infinite workspace with optional named Artboards (`W×H` px frames placed anywhere on the canvas)
  - Global layer stack; paint freely anywhere on the infinite canvas by default, with an optional per-artboard **"Clip to Artboard"** toggle
  - Export a single Artboard (exact `W×H` px), all Artboards, or the full bounding box of the infinite canvas
- **Platforms:** Cross-platform from day one (Windows, macOS, Linux + CI builds)
- **Windowing, GPU & Input:** **SDL3** (native stylus pressure/tilt/eraser, **SDL_GPU** over D3D12/Metal/Vulkan)
- **UI Framework:** **Dear ImGui** (docking branch) — sleek dark studio UI with dockable panels (Tools, Brush, Color, Layers, Artboards) + one-key **Zen Mode (`Tab`)**
- **Build & Shaders:** C++20 + CMake + Ninja + FetchContent/CPM + HLSL shaders compiled via `SDL_shadercross` to DXIL / MSL / SPIR-V

## Features (v1)
1. **Core Drawing & Navigation:** GPU-accelerated textured stamp brush engine (size, hardness, opacity, flow, spacing, scatter, rotation, texture tips, pressure/tilt curves), Eraser, Eyedropper, smooth Pan/Zoom/Rotate/Flip canvas, Brush Stabilizer (lazy mouse).
2. **Layers & Compositing:** Layer stack (add, delete, reorder, visibility, opacity, alpha-lock) with Normal, Multiply, Screen, Overlay, and Add blend modes.
3. **Color & History:** HSV/OKLCH color wheel + palette swatches; copy-on-write GPU tile-delta Undo/Redo stack.
4. **Selection & Transform:** Rectangular/Lasso selection, Move/Scale/Rotate transform, Flood Fill (paint bucket).
5. **Shapes & Guides:** Line/Rect/Ellipse tools, Symmetry ruler (mirror/radial), Perspective/Grid overlays.
6. **Text Tool:** Editable text layers with system fonts via FreeType.
7. **Persistence & I/O:** Custom fast binary project format (zstd-compressed sparse `RGBA16F` tiles + JSON manifest for layers/artboards/text), Import/Export PNG (8/16-bit), JPEG, WebP, and crash-safe autosave.

## Phased Milestones
1. **Milestone 1 — Core Engine & Shell:** CMake/CPM + SDL3/SDL_GPU + Dear ImGui docking + Zen Mode, sparse `256×256` `RGBA16F` GPU tile pool, smooth infinite Pan/Zoom/Rotate/Flip, basic GPU stamp brush + stylus pressure.
2. **Milestone 2 — Brush Engine, Layers & Undo:** Full textured stamp brush engine + stabilizer, multi-layer GPU compositor (blend modes + alpha-lock), HSV/OKLCH color wheel, GPU tile-delta Undo/Redo.
3. **Milestone 3 — Artboards, Persistence & I/O:** Named Artboards (`W×H` px frames, clip toggle), zstd binary project save/load + crash-safe autosave, PNG/JPEG/WebP import & export.
4. **Milestone 4 — Selection, Transform, Shapes, Guides & Text:** Rect/Lasso selection, GPU transform & flood fill, shapes, symmetry/perspective/grid guides, FreeType editable text layers, cross-platform CI.
