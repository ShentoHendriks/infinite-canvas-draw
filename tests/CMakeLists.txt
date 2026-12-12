# Headless core & I/O test suites (one binary, per-suite ctest entries).
# Run a single suite with: core_tests <suite-name>
add_executable(core_tests
    test_main.cpp
    test_tiles_camera.cpp
    test_blend.cpp
    test_document.cpp
    test_brush_abr.cpp
    test_brush_sut.cpp
    test_brush_procreate_csp.cpp
    test_brush_calibration.cpp
    test_persistence.cpp
    test_export.cpp
    test_brush_large.cpp
)
target_compile_features(core_tests PRIVATE cxx_std_20)
set_target_properties(core_tests PROPERTIES CXX_EXTENSIONS OFF)
target_include_directories(core_tests PRIVATE ${stb_SOURCE_DIR})
target_link_libraries(core_tests PRIVATE canvas_io canvas_project_warnings libzstd_static zlibstatic)
foreach(suite tiles_camera blend document brush_abr brush_sut brush_procreate_csp
              brush_calibration brush_large persistence export)
    add_test(NAME core_tests_${suite} COMMAND core_tests ${suite})
endforeach()
