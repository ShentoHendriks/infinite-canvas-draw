# Desktop application executable: thin main + CanvasApp event loop.
set(ATELIER_RC_SOURCES "")
if(WIN32)
    set(ATELIER_ICON_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../../assets/branding/atelier.ico")
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/../../assets/branding/atelier.rc.in"
                   "${CMAKE_CURRENT_BINARY_DIR}/atelier.rc" @ONLY)
    list(APPEND ATELIER_RC_SOURCES "${CMAKE_CURRENT_BINARY_DIR}/atelier.rc")
endif()

add_executable(infinite_canvas WIN32
    main.cpp
    canvas_app.cpp
    canvas_app_actions.cpp
    canvas_app_selection.cpp
    canvas_app_magic_fill.cpp
    canvas_app_pointer.cpp
    canvas_app_pointer_move.cpp
    canvas_app_events.cpp
    canvas_app_frame.cpp
    platform_dialogs.cpp
    clipboard.cpp
    capture_demo.cpp
    brush_diagnostics.cpp
    ${ATELIER_RC_SOURCES}
)
target_compile_features(infinite_canvas PRIVATE cxx_std_20)
set_target_properties(infinite_canvas PROPERTIES CXX_EXTENSIONS OFF)
# Place the exe at the preset root (build/<preset>/infinite_canvas.exe)
# instead of mirroring src/app/ under the binary dir. Per-config variants
# keep multi-config generators from appending a config subdirectory.
set_target_properties(infinite_canvas PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${CMAKE_BINARY_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${CMAKE_BINARY_DIR}")
target_link_libraries(infinite_canvas PRIVATE
    canvas_ui canvas_gpu canvas_io imgui_lib SDL3::SDL3-static canvas_project_warnings)
add_dependencies(infinite_canvas compile_shaders)
if(MSVC)
    target_link_options(infinite_canvas PRIVATE /ENTRY:mainCRTStartup)
endif()

# Stage runtime assets next to the executable for local runs.
add_custom_command(TARGET infinite_canvas POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:infinite_canvas>/shaders"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${SHADER_OUT_DIR}"
        "$<TARGET_FILE_DIR:infinite_canvas>/shaders"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:infinite_canvas>/assets/fonts"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/../../assets/fonts/SF-Pro-Text-Regular.otf"
        "$<TARGET_FILE_DIR:infinite_canvas>/assets/fonts/SF-Pro-Text-Regular.otf"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/../../assets/fonts/lucide.ttf"
        "$<TARGET_FILE_DIR:infinite_canvas>/assets/fonts/lucide.ttf"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:infinite_canvas>/assets/brushes"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/../../assets/brushes/hb_sketch.abr"
        "$<TARGET_FILE_DIR:infinite_canvas>/assets/brushes/hb_sketch.abr"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/../../assets/brushes/ballpoint_pen.abr"
        "$<TARGET_FILE_DIR:infinite_canvas>/assets/brushes/ballpoint_pen.abr"
    COMMENT "Bundling fonts and the default HB Sketch and Ballpoint Pen brushes"
)

include(GNUInstallDirs)
install(TARGETS infinite_canvas RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/../../assets/fonts/SF-Pro-Text-Regular.otf"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../assets/fonts/lucide.ttf"
    DESTINATION ${CMAKE_INSTALL_BINDIR}/assets/fonts)
install(FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/../../assets/brushes/hb_sketch.abr"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../assets/brushes/ballpoint_pen.abr"
    DESTINATION ${CMAKE_INSTALL_BINDIR}/assets/brushes)
install(DIRECTORY "${SHADER_OUT_DIR}/"
    DESTINATION ${CMAKE_INSTALL_BINDIR}/shaders)
