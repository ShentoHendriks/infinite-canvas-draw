# Project-wide options and the shared warnings interface target.
option(CANVAS_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(CANVAS_BUILD_APP "Build the desktop application" ON)

# Interface target carrying our warning level + portability defines.
# Link it PRIVATE to every first-party target.
add_library(canvas_project_warnings INTERFACE)
if(MSVC)
    target_compile_options(canvas_project_warnings INTERFACE
        /W4 /permissive- /utf-8 $<$<BOOL:${CANVAS_WARNINGS_AS_ERRORS}>:/WX>)
    target_compile_definitions(canvas_project_warnings INTERFACE
        _CRT_SECURE_NO_WARNINGS NOMINMAX)
else()
    target_compile_options(canvas_project_warnings INTERFACE
        -Wall -Wextra -Wpedantic $<$<BOOL:${CANVAS_WARNINGS_AS_ERRORS}>:-Werror>)
endif()
