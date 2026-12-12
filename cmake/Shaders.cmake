# Shader compilation: HLSL -> DXIL via dxc on Windows, GLSL -> SPIR-V via
# glslangValidator elsewhere (dxc -spirv as fallback), Metal sources are
# staged as-is for SDL_GPU. When no compiler is found on Windows, the
# prebuilt DXIL files under shaders/prebuilt/ are staged instead.
set(SHADER_OUT_DIR "${CMAKE_BINARY_DIR}/shaders")
file(MAKE_DIRECTORY "${SHADER_OUT_DIR}")

# Locate dxc without hardcoding a Windows SDK version: probe every
# installed SDK's x64 bin directory (PATH / DXC_DIR take precedence).
set(_dxc_hints "$ENV{DXC_DIR}")
if(WIN32)
    file(GLOB _sdk_bin_dirs "C:/Program Files (x86)/Windows Kits/10/bin/10.*")
    foreach(_d IN LISTS _sdk_bin_dirs)
        list(APPEND _dxc_hints "${_d}/x64")
    endforeach()
endif()
find_program(DXC_EXECUTABLE NAMES dxc dxc.exe HINTS ${_dxc_hints})
find_program(GLSLANG_EXECUTABLE NAMES glslangValidator glslang)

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
compile_hlsl_shader("dab_quad.vert.hlsl" "vs_6_0" "dab_quad.vert")
compile_hlsl_shader("dab_quad.frag.hlsl" "ps_6_0" "dab_quad.frag")

# Always stage native Metal (.msl) shaders for macOS SDL_GPU
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/shaders/tile_quad.vert.msl" "${SHADER_OUT_DIR}/tile_quad.vert.msl" COPYONLY)
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/shaders/tile_quad.frag.msl" "${SHADER_OUT_DIR}/tile_quad.frag.msl" COPYONLY)
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/shaders/dab_quad.vert.msl" "${SHADER_OUT_DIR}/dab_quad.vert.msl" COPYONLY)
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/shaders/dab_quad.frag.msl" "${SHADER_OUT_DIR}/dab_quad.frag.msl" COPYONLY)

add_custom_target(compile_shaders ALL DEPENDS ${COMPILED_SHADERS})
