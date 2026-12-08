cmake_minimum_required(VERSION 3.24)
project(infinite_canvas_draw VERSION 0.1.0 LANGUAGES C CXX)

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

FetchContent_MakeAvailable(SDL3 imgui)

# --- Dear ImGui static library (with SDL3 + SDL_GPU3 backends) ---
add_library(imgui_lib STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdlgpu3.cpp
)
target_include_directories(imgui_lib PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
)
target_link_libraries(imgui_lib PUBLIC SDL3::SDL3-static)

# --- Pure Core Engine Library (zero GPU/UI dependencies) ---
add_library(canvas_core INTERFACE)
target_include_directories(canvas_core INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src)

# --- Shader Compilation (HLSL -> DXIL & SPIR-V via DXC) ---
find_program(DXC_EXECUTABLE
    NAMES dxc dxc.exe
    HINTS
        "C:/Program Files (x86)/Windows Kits/10/bin/10.0.26100.0/x64"
        "C:/Program Files (x86)/Windows Kits/10/bin/10.0.22621.0/x64"
        "C:/Program Files (x86)/Windows Kits/10/bin/10.0.19041.0/x64"
)

set(SHADER_OUT_DIR "${CMAKE_BINARY_DIR}/shaders")
file(MAKE_DIRECTORY "${SHADER_OUT_DIR}")

set(COMPILED_SHADERS "")

function(compile_hlsl_shader SRC_FILE STAGE_PROFILE OUT_NAME)
    set(SRC_PATH "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${SRC_FILE}")
    if(DXC_EXECUTABLE)
        set(DXIL_OUT "${SHADER_OUT_DIR}/${OUT_NAME}.dxil")
        add_custom_command(
            OUTPUT "${DXIL_OUT}"
            COMMAND "${DXC_EXECUTABLE}" -T "${STAGE_PROFILE}" -E main -Fo "${DXIL_OUT}" "${SRC_PATH}"
            DEPENDS "${SRC_PATH}"
            COMMENT "Compiling HLSL -> DXIL: ${SRC_FILE}"
        )
        list(APPEND COMPILED_SHADERS "${DXIL_OUT}")

        # Also attempt SPIR-V compilation when supported by dxc (Vulkan)
        if(NOT WIN32)
            set(SPV_OUT "${SHADER_OUT_DIR}/${OUT_NAME}.spv")
            add_custom_command(
                OUTPUT "${SPV_OUT}"
                COMMAND "${DXC_EXECUTABLE}" -spirv -T "${STAGE_PROFILE}" -E main -Fo "${SPV_OUT}" "${SRC_PATH}"
                DEPENDS "${SRC_PATH}"
                COMMENT "Compiling HLSL -> SPIR-V: ${SRC_FILE}"
            )
            list(APPEND COMPILED_SHADERS "${SPV_OUT}")
        endif()
    else()
        message(WARNING "DXC not found; skipping build-time HLSL compilation for ${SRC_FILE}")
    endif()
    set(COMPILED_SHADERS "${COMPILED_SHADERS}" PARENT_SCOPE)
endfunction()

compile_hlsl_shader("tile_quad.vert.hlsl" "vs_6_0" "tile_quad.vert")
compile_hlsl_shader("tile_quad.frag.hlsl" "ps_6_0" "tile_quad.frag")

add_custom_target(compile_shaders ALL DEPENDS ${COMPILED_SHADERS})

# --- Main Application ---
add_executable(infinite_canvas
    src/main.cpp
    src/gpu/gpu_renderer.cpp
    src/ui/studio_ui.cpp
)
add_dependencies(infinite_canvas compile_shaders)

target_link_libraries(infinite_canvas PRIVATE
    canvas_core
    imgui_lib
    SDL3::SDL3-static
)

if(MSVC)
    target_compile_options(infinite_canvas PRIVATE /W3 /permissive- /utf-8)
    target_compile_definitions(infinite_canvas PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
else()
    target_compile_options(infinite_canvas PRIVATE -Wall -Wextra)
endif()

# --- Headless Core Tests ---
if(BUILD_TESTING)
    add_executable(core_tests tests/core_tests.cpp)
    target_link_libraries(core_tests PRIVATE canvas_core)
    if(MSVC)
        target_compile_options(core_tests PRIVATE /W3 /permissive- /utf-8)
    endif()
    add_test(NAME core_tests COMMAND core_tests)
endif()
