cmake_minimum_required(VERSION 3.24)
project(infinite_canvas_draw
    VERSION 0.2.0
    DESCRIPTION "Infinite sparse-tiled RGBA16F drawing canvas (SDL3 + Dear ImGui)"
    LANGUAGES C CXX)

list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake)

include(CTest)              # BUILD_TESTING option + enable_testing()
include(ProjectOptions)     # CANVAS_* options + canvas_project_warnings
include(Dependencies)       # pinned FetchContent deps + imgui_lib
include(Shaders)            # compile_shaders target

add_subdirectory(src)

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

# Packaging: `cpack -G ZIP` produces a portable app bundle with assets+shaders.
set(CPACK_PACKAGE_NAME "InfiniteCanvasStudio")
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_GENERATOR "ZIP")
include(CPack)
