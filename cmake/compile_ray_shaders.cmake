
cmake_minimum_required(VERSION 3.25)

file(READ "${SOURCE}" glsl_text)

set(kPiece 8000)
set(kJoin ")glsl\"\n    R\"glsl(")

if(CHECK)
    file(READ "${OUTPUT}" committed)
    string(REPLACE "${kJoin}" "" committed "${committed}")
    string(FIND "${committed}" "R\"glsl(" start)
    string(FIND "${committed}" ")glsl\"" end REVERSE)
    if(start EQUAL -1 OR end EQUAL -1)
        message(FATAL_ERROR "${OUTPUT} has no GLSL; regenerate it")
    endif()
    math(EXPR start "${start} + 7")
    math(EXPR length "${end} - ${start}")
    string(SUBSTRING "${committed}" ${start} ${length} committed_glsl)
    if(NOT committed_glsl STREQUAL glsl_text)
        message(FATAL_ERROR "${OUTPUT} is out of date with ${SOURCE}; run "
                            "\"cmake --build --preset dev --target shaders\" and commit it")
    endif()
    return()
endif()

if(NOT EXISTS "${GLSLANG}")
    message(FATAL_ERROR "compiling shaders needs glslangValidator: install glslang-tools (apt) or "
                        "glslang (brew)")
endif()

file(MAKE_DIRECTORY "${WORKDIR}")
get_filename_component(base "${SOURCE}" NAME_WE)
set(spirv "${WORKDIR}/${base}.spv")
execute_process(COMMAND "${GLSLANG}" -V --target-env vulkan1.2 "${SOURCE}" -o "${spirv}"
                RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "glslang failed for ${SOURCE}:\n${output}")
endif()

file(READ "${spirv}" hex HEX)
string(REGEX REPLACE "(..)" "0x\\1, " hex "${hex}")
string(REPEAT "0x[0-9a-f][0-9a-f], " 11 line)
string(REGEX REPLACE "(${line}0x[0-9a-f][0-9a-f],) " "\\1\n    " hex "${hex}")
string(REGEX REPLACE ",\n    $" ",\n" hex "${hex}")
string(REGEX REPLACE ", $" ",\n" hex "${hex}")

string(LENGTH "${glsl_text}" glsl_length)
set(glsl_pieces "")
set(at 0)
while(at LESS glsl_length)
    string(SUBSTRING "${glsl_text}" ${at} ${kPiece} piece)
    if(at GREATER 0)
        string(APPEND glsl_pieces "${kJoin}")
    endif()
    string(APPEND glsl_pieces "${piece}")
    math(EXPR at "${at} + ${kPiece}")
endwhile()

file(RELATIVE_PATH shown "${CMAKE_CURRENT_LIST_DIR}/.." "${SOURCE}")
set(header "// clang-format off
#pragma once

namespace slash::render::shaders {

alignas(4) inline constexpr unsigned char k${NAME}Spirv[] = {
    ${hex}};

inline constexpr char k${NAME}Glsl[] = R\"glsl(${glsl_pieces})glsl\";

}
")
file(WRITE "${OUTPUT}" "${header}")
