cmake_minimum_required(VERSION 3.25)

file(READ "${SOURCE}" shader)
if(CHECK)
    file(READ "${OUTPUT}" header)
    string(FIND "${header}" "R\"hlsl(${shader})hlsl\"" at)
    if(at EQUAL -1)
        message(FATAL_ERROR "${OUTPUT} is out of date with ${SOURCE}; rebuild the shaders target")
    endif()
    file(READ "${DXIL}" compiled)
    string(SHA256 digest "${shader}")
    string(FIND "${compiled}" "${digest}" match)
    if(match EQUAL -1)
        message(FATAL_ERROR "Regenerate ${DXIL} using cmake/compile_ray_dxil.cmake")
    endif()
    return()
endif()

file(MAKE_DIRECTORY "${WORKDIR}")
set(glsl "${WORKDIR}/small_raster.comp")
set(spirv "${WORKDIR}/small_raster.spv")
file(WRITE "${glsl}" "#version 460
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
#extension GL_EXT_shader_atomic_int64 : require
#define SLASH_VULKAN 1
${shader}")
execute_process(COMMAND "${GLSLANG}" -V --target-env vulkan1.2 "${glsl}" -o "${spirv}"
                COMMAND_ERROR_IS_FATAL ANY)
file(READ "${spirv}" hex HEX)
string(REGEX REPLACE "(..)" "0x\\1, " bytes "${hex}")
string(REPEAT "0x[0-9a-f][0-9a-f], " 11 line)
string(REGEX REPLACE "(${line}0x[0-9a-f][0-9a-f],) " "\\1\n    " bytes "${bytes}")
string(STRIP "${bytes}" bytes)
file(WRITE "${OUTPUT}" "// clang-format off
#pragma once

namespace slash::render::shaders {

// profile: cs_6_6
// passes: 1
inline constexpr char kSmallRasterHlsl[] = R\"hlsl(${shader})hlsl\";

alignas(4) inline constexpr unsigned char kSmallRasterSpirv[] = {
    ${bytes}};

}
")
