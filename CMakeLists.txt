cmake_minimum_required(VERSION 3.24)
project(infinite_canvas_draw VERSION 0.2.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)
include(CTest)

# --- SDL3 ---
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    SDL3
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG release-3.2.10
    GIT_SHALLOW TRUE
)

# --- Dear ImGui (docking branch) ---
FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG docking
    GIT_SHALLOW TRUE
)

# --- nlohmann/json ---
set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3
    GIT_SHALLOW TRUE
)

# --- zstd ---
set(ZSTD_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_STATIC ON CACHE BOOL "" FORCE)
FetchContent_Declare(
    zstd
    GIT_REPOSITORY https://github.com/facebook/zstd.git
    GIT_TAG v1.5.7
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR build/cmake
)

# --- zlib (inflate for CSP tile extraction) ---
FetchContent_Declare(
    zlib
    GIT_REPOSITORY https://github.com/madler/zlib.git
    GIT_TAG v1.3.1
    GIT_SHALLOW TRUE
)

# --- FreeType ---
set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
FetchContent_Declare(
    freetype
    GIT_REPOSITORY https://github.com/freetype/freetype.git
    GIT_TAG VER-2-13-3
    GIT_SHALLOW TRUE
)

# --- stb (header-only PNG/JPEG read/write) ---
FetchContent_Declare(
    stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG master
    GIT_SHALLOW TRUE
)

# --- libwebp ---
set(WEBP_BUILD_ANIM_UTILS OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_CWEBP OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_DWEBP OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_GIF2WEBP OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_IMG2WEBP OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_VWEBP OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_WEBPINFO OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_LIBWEBPMUX OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_WEBPMUX OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_EXTRAS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    libwebp
    GIT_REPOSITORY https://github.com/webmproject/libwebp.git
    GIT_TAG v1.5.0
    GIT_SHALLOW TRUE
)

FetchContent_MakeAvailable(SDL3 imgui nlohmann_json zstd freetype stb libwebp zlib)

# --- Dear ImGui static library (with SDL3 + SDL_GPU3 backends) ---
add_library(imgui_lib STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/misc/freetype/imgui_freetype.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdlgpu3.cpp
)
target_include_directories(imgui_lib PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
    ${imgui_SOURCE_DIR}/misc/freetype
)
target_compile_definitions(imgui_lib PUBLIC IMGUI_ENABLE_FREETYPE)
target_link_libraries(imgui_lib PUBLIC SDL3::SDL3-static freetype)

# --- Pure Core + I/O Engine Library (zero GPU/UI dependencies) ---
add_library(canvas_engine STATIC
    src/core/text_renderer.cpp
    src/core/brush_library.cpp
    src/core/brush_engine.cpp
    src/core/brush_tips.cpp
    src/core/blend_modes.cpp
    src/core/document.cpp
    src/core/document_undo.cpp
    src/core/document_compositor.cpp
    src/core/tools_selection.cpp
    src/core/tools_fill_shapes.cpp
    src/io/project_io.cpp
)
target_include_directories(canvas_engine PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${stb_SOURCE_DIR}
    ${libwebp_SOURCE_DIR}/src
)
target_link_libraries(canvas_engine PUBLIC
    nlohmann_json::nlohmann_json
    libzstd_static
    freetype
    webp
    zlibstatic
)
if(MSVC)
    target_compile_options(canvas_engine PRIVATE /W3 /permissive- /utf-8)
    target_compile_definitions(canvas_engine PUBLIC _CRT_SECURE_NO_WARNINGS NOMINMAX)
endif()

# --- Shader Compilation (HLSL -> DXIL / SPIR-V via DXC) ---
find_program(DXC_EXECUTABLE
    NAMES dxc dxc.exe
    HINTS
        "C:/Program Files (x86)/Windows Kits/10/bin/10.0.26100.0/x64"
        "C:/Program Files (x86)/Windows Kits/10/bin/10.0.22621.0/x64"
        "C:/Program Files (x86)/Windows Kits/10/bin/10.0.19041.0/x64"
)
find_program(GLSLANG_EXECUTABLE NAMES glslangValidator glslang)

set(SHADER_OUT_DIR "${CMAKE_BINARY_DIR}/shaders")
file(MAKE_DIRECTORY "${SHADER_OUT_DIR}")

set(COMPILED_SHADERS "")

function(compile_hlsl_shader SRC_FILE STAGE_PROFILE OUT_NAME)
    set(SRC_PATH "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${SRC_FILE}")
    if(WIN32 AND DXC_EXECUTABLE)
        set(DXIL_OUT "${SHADER_OUT_DIR}/${OUT_NAME}.dxil")
        add_custom_command(
            OUTPUT "${DXIL_OUT}"
            COMMAND "${DXC_EXECUTABLE}" -T "${STAGE_PROFILE}" -E main -Fo "${DXIL_OUT}" "${SRC_PATH}"
            DEPENDS "${SRC_PATH}"
            COMMENT "Compiling HLSL -> DXIL: ${SRC_FILE}"
        )
        list(APPEND COMPILED_SHADERS "${DXIL_OUT}")
    elseif(WIN32 AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/prebuilt/${OUT_NAME}.dxil")
        configure_file("${CMAKE_CURRENT_SOURCE_DIR}/shaders/prebuilt/${OUT_NAME}.dxil" "${SHADER_OUT_DIR}/${OUT_NAME}.dxil" COPYONLY)
    elseif(NOT WIN32 AND GLSLANG_EXECUTABLE)
        set(GLSL_SRC "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${OUT_NAME}.glsl")
        set(SPV_OUT "${SHADER_OUT_DIR}/${OUT_NAME}.spv")
        add_custom_command(
            OUTPUT "${SPV_OUT}"
            COMMAND "${GLSLANG_EXECUTABLE}" -V "${GLSL_SRC}" -o "${SPV_OUT}"
            DEPENDS "${GLSL_SRC}"
            COMMENT "Compiling GLSL -> SPIR-V: ${OUT_NAME}.glsl"
        )
        list(APPEND COMPILED_SHADERS "${SPV_OUT}")
    elseif(NOT WIN32 AND DXC_EXECUTABLE)
        set(SPV_OUT "${SHADER_OUT_DIR}/${OUT_NAME}.spv")
        add_custom_command(
            OUTPUT "${SPV_OUT}"
            COMMAND "${DXC_EXECUTABLE}" -spirv -T "${STAGE_PROFILE}" -E main -Fo "${SPV_OUT}" "${SRC_PATH}"
            DEPENDS "${SRC_PATH}"
            COMMENT "Compiling HLSL -> SPIR-V: ${SRC_FILE}"
        )
        list(APPEND COMPILED_SHADERS "${SPV_OUT}")
    endif()
    set(COMPILED_SHADERS "${COMPILED_SHADERS}" PARENT_SCOPE)
endfunction()

compile_hlsl_shader("tile_quad.vert.hlsl" "vs_6_0" "tile_quad.vert")
compile_hlsl_shader("tile_quad.frag.hlsl" "ps_6_0" "tile_quad.frag")

# Always stage native Metal (.msl) shaders for macOS SDL_GPU
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/shaders/tile_quad.vert.msl" "${SHADER_OUT_DIR}/tile_quad.vert.msl" COPYONLY)
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/shaders/tile_quad.frag.msl" "${SHADER_OUT_DIR}/tile_quad.frag.msl" COPYONLY)

add_custom_target(compile_shaders ALL DEPENDS ${COMPILED_SHADERS})

# --- Main Application ---
set(ATELIER_RC_SOURCES "")
if(WIN32)
    set(ATELIER_ICON_PATH "${CMAKE_CURRENT_SOURCE_DIR}/assets/branding/atelier.ico")
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/assets/branding/atelier.rc.in"
                   "${CMAKE_CURRENT_BINARY_DIR}/atelier.rc" @ONLY)
    list(APPEND ATELIER_RC_SOURCES "${CMAKE_CURRENT_BINARY_DIR}/atelier.rc")
endif()
add_executable(infinite_canvas WIN32
    src/main.cpp
    src/gpu/gpu_renderer.cpp
    src/ui/atelier_logo.cpp
    src/ui/studio_ui.cpp
    ${ATELIER_RC_SOURCES}
)
add_dependencies(infinite_canvas compile_shaders)

target_link_libraries(infinite_canvas PRIVATE
    canvas_engine
    imgui_lib
    SDL3::SDL3-static
)

add_custom_command(TARGET infinite_canvas POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:infinite_canvas>/assets/fonts"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/SF-Pro-Text-Regular.otf"
        "$<TARGET_FILE_DIR:infinite_canvas>/assets/fonts/SF-Pro-Text-Regular.otf"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/lucide.ttf"
        "$<TARGET_FILE_DIR:infinite_canvas>/assets/fonts/lucide.ttf"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:infinite_canvas>/assets/brushes"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/brushes/hb_sketch.abr"
        "$<TARGET_FILE_DIR:infinite_canvas>/assets/brushes/hb_sketch.abr"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/brushes/ballpoint_pen.abr"
        "$<TARGET_FILE_DIR:infinite_canvas>/assets/brushes/ballpoint_pen.abr"
    COMMENT "Bundling fonts and the default HB Sketch and Ballpoint Pen brushes"
)

if(MSVC)
    target_compile_options(infinite_canvas PRIVATE /W3 /permissive- /utf-8)
    target_compile_definitions(infinite_canvas PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
    target_link_options(infinite_canvas PRIVATE /ENTRY:mainCRTStartup)
else()
    target_compile_options(infinite_canvas PRIVATE -Wall -Wextra)
endif()

# --- Headless Core & I/O Tests ---
if(BUILD_TESTING)
    add_executable(core_tests tests/core_tests.cpp)
    target_link_libraries(core_tests PRIVATE canvas_engine)
    if(MSVC)
        target_compile_options(core_tests PRIVATE /W3 /permissive- /utf-8)
    endif()
    add_test(NAME core_tests COMMAND core_tests)
endif()
