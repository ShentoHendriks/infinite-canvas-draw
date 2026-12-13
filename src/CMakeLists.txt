# First-party targets. Dependency direction (no cycles):
#   canvas_core <- canvas_io <- canvas_ui <- infinite_canvas (app)
#   canvas_core <- canvas_gpu <- infinite_canvas
# Headers live next to their sources; the src/ root is exported PUBLIC so
# consumers write #include "core/document.hpp", "ui/studio_ui.hpp", ...

set(CANVAS_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR})

# --- Core engine: document model, brush engine, tools, text (no GPU/UI) ---
add_library(canvas_core STATIC
    core/text_renderer.cpp
    core/brush_library.cpp
    core/brush_engine.cpp
    core/brush_stamp.cpp
    core/brush_tips.cpp
    core/blend_modes.cpp
    core/document.cpp
    core/document_undo.cpp
    core/document_compositor.cpp
    core/tools_selection.cpp
    core/tools_fill_shapes.cpp
    core/tools_magic_fill.cpp
    core/tools_magic_fill_ops.cpp
)
target_compile_features(canvas_core PUBLIC cxx_std_20)
set_target_properties(canvas_core PROPERTIES CXX_EXTENSIONS OFF)
target_include_directories(canvas_core PUBLIC ${CANVAS_INCLUDE_DIR})
# FreeType/json/stb are implementation details of the .cpp files only.
target_include_directories(canvas_core PRIVATE ${stb_SOURCE_DIR})
target_link_libraries(canvas_core
    PRIVATE canvas_project_warnings nlohmann_json::nlohmann_json freetype)

# --- I/O: .icdraw persistence, image import/export, brush file import ---
add_library(canvas_io STATIC
    io/binary_io.cpp
    io/legacy_strokes.cpp
    io/png16_writer.cpp
    io/project_save.cpp
    io/project_load.cpp
    io/project_load_tiles.cpp
    io/session_state.cpp
    io/export_composite.cpp
    io/image_export.cpp
    io/image_import.cpp
    features/brush_import_common.cpp
    features/brush_import_abr.cpp
    features/brush_import_csp.cpp
    features/brush_import_procreate.cpp
    features/brush_import_csp_windows.cpp
    features/brush_import_image.cpp
)
target_compile_features(canvas_io PUBLIC cxx_std_20)
set_target_properties(canvas_io PROPERTIES CXX_EXTENSIONS OFF)
target_include_directories(canvas_io PRIVATE ${stb_SOURCE_DIR})
# project_io.hpp exposes Document/Camera (via canvas_core PUBLIC); the
# compression/codec libraries stay private to the .cpp files.
target_link_libraries(canvas_io
    PUBLIC canvas_core
    PRIVATE canvas_project_warnings nlohmann_json::nlohmann_json
            libzstd_static webp zlibstatic)

# --- GPU renderer (SDL_GPU wrapper; header exposes SDL types) ---
add_library(canvas_gpu STATIC
    gpu/gpu_renderer.cpp
    gpu/gpu_tile_upload.cpp
    gpu/gpu_dab_stamp.cpp
    gpu/dab_stamper.cpp
)
target_compile_features(canvas_gpu PUBLIC cxx_std_20)
set_target_properties(canvas_gpu PROPERTIES CXX_EXTENSIONS OFF)
target_include_directories(canvas_gpu PUBLIC ${CANVAS_INCLUDE_DIR})
target_link_libraries(canvas_gpu
    PUBLIC SDL3::SDL3-static
    PRIVATE canvas_project_warnings imgui_lib)

# --- Studio UI panels (Dear ImGui; internal header src/ui/studio_internal.hpp) ---
add_library(canvas_ui STATIC
    ui/atelier_logo.cpp
    ui/studio_ui.cpp
    ui/studio_widgets.cpp
    ui/studio_canvas_overlay.cpp
    ui/studio_header.cpp
    ui/studio_toolbar.cpp
    ui/studio_sub_sidebar.cpp
    ui/studio_tool_property.cpp
    ui/studio_layers_panel.cpp
    ui/studio_frame_picker.cpp
    ui/studio_layer_list.cpp
    ui/studio_layer_style.cpp
    ui/studio_export_modal.cpp
    ui/studio_transform_bar.cpp
    ui/studio_brush_editor.cpp
    ui/studio_pen_calibration.cpp
)
target_compile_features(canvas_ui PUBLIC cxx_std_20)
set_target_properties(canvas_ui PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(canvas_ui
    PUBLIC canvas_io imgui_lib
    PRIVATE canvas_project_warnings)

if(CANVAS_BUILD_APP)
    add_subdirectory(app)
endif()
