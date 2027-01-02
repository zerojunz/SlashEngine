
cmake_minimum_required(VERSION 3.25)

if(NOT DXC OR NOT EXISTS "${DXC}")
    message(FATAL_ERROR "compile_ray_dxil.cmake needs -DDXC=<path to dxc>")
endif()
if(NOT ROOT)
    get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
endif()
set(work "${ROOT}/build/dxil")
file(MAKE_DIRECTORY "${work}")

set(kJoin ")hlsl\",\n    R\"hlsl(")
file(GLOB sources "${ROOT}/engine/render/src/*_hlsl.hpp")
if(NOT sources)
    message(STATUS "no HLSL headers to compile")
endif()
foreach(source IN LISTS sources)
    get_filename_component(file_name "${source}" NAME)
    string(REGEX REPLACE "_hlsl\\.hpp$" "" base "${file_name}")
    file(READ "${source}" text)
    if(NOT text MATCHES "inline constexpr (const )?char\\*? k([A-Za-z0-9]+)Hlsl\\[\\]")
        message(FATAL_ERROR "${source} has no k<Name>Hlsl")
    endif()
    set(name "${CMAKE_MATCH_2}")
    if(NOT text MATCHES "// profile: ([a-z]+_[0-9]+_[0-9]+)")
        message(FATAL_ERROR "${source} names no profile")
    endif()
    set(profile "${CMAKE_MATCH_1}")
    if(NOT text MATCHES "// passes: ([0-9]+)")
        message(FATAL_ERROR "${source} names no passes")
    endif()
    set(passes "${CMAKE_MATCH_1}")

    string(REPLACE "${kJoin}" "" joined "${text}")
    string(FIND "${joined}" "R\"hlsl(" start)
    string(FIND "${joined}" ")hlsl\"" end REVERSE)
    math(EXPR start "${start} + 7")
    math(EXPR length "${end} - ${start}")
    string(SUBSTRING "${joined}" ${start} ${length} hlsl)
    string(SHA256 from "${hlsl}")
    file(WRITE "${work}/${base}.hlsl" "${hlsl}")

    execute_process(COMMAND "${DXC}" --version OUTPUT_VARIABLE version ERROR_VARIABLE version)
    string(STRIP "${version}" version)
    string(REPLACE "\n" "; " version "${version}")

    set(arrays "")
    set(table "")
    math(EXPR last "${passes} - 1")
    foreach(pass RANGE ${last})
        set(dxil "${work}/${base}_${pass}.dxil")
        execute_process(
            COMMAND "${DXC}" -T ${profile} -E main -HV 2021 -O3 -Qstrip_debug -Qstrip_reflect
                -D SPIRV_CROSS_CONSTANT_ID_0=${pass}u -Fo "${dxil}" "${work}/${base}.hlsl"
            RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
        if(NOT result EQUAL 0)
            message(FATAL_ERROR "DXC failed for ${file_name}'s pass ${pass}:\n${output}")
        endif()

        file(READ "${dxil}" hex HEX)
        string(SUBSTRING "${hex}" 0 8 magic)
        string(SUBSTRING "${hex}" 8 32 digest)
        if(NOT magic STREQUAL "44584243")
            message(FATAL_ERROR "DXC wrote no DXIL container for ${file_name}'s pass ${pass}")
        endif()
        if(digest MATCHES "^0+$")
            message(FATAL_ERROR "the DXIL of ${file_name} isn't signed: put libdxil (DXC's "
                                "dxildll target) beside DXC's libdxcompiler")
        endif()

        string(REGEX REPLACE "(..)" "0x\\1, " hex "${hex}")
        string(REPEAT "0x[0-9a-f][0-9a-f], " 11 line)
        string(REGEX REPLACE "(${line}0x[0-9a-f][0-9a-f],) " "\\1\n    " hex "${hex}")
        string(REGEX REPLACE ",\n    $" ",\n" hex "${hex}")
        string(REGEX REPLACE ", $" ",\n" hex "${hex}")
        string(APPEND arrays "alignas(4) inline constexpr unsigned char k${name}Dxil${pass}[] = {
    ${hex}};

")
        string(APPEND table "    std::span<const unsigned char>(k${name}Dxil${pass}),\n")
    endforeach()

    file(WRITE "${ROOT}/engine/render/src/${base}_dxil.hpp" "// clang-format off
#pragma once

#include <array>
#include <span>

namespace slash::render::shaders {

${arrays}inline constexpr std::array<std::span<const unsigned char>, ${passes}> k${name}Dxil = {
${table}};

inline constexpr char k${name}DxilFrom[] = \"${from}\";

}
")
    message(STATUS "compiled ${file_name}'s ${passes} passes for ${profile}")
endforeach()
