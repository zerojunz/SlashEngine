
set(run_example ${CMAKE_CURRENT_SOURCE_DIR}/run_example.cmake)
file(GLOB examples LIST_DIRECTORIES true CONFIGURE_DEPENDS RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/*)
foreach(name IN LISTS examples)
    set(dir ${CMAKE_CURRENT_SOURCE_DIR}/${name})
    if(NOT IS_DIRECTORY ${dir})
        continue()
    endif()
    set(gameplay OFF)
    if(EXISTS ${dir}/main.cpp)
        file(READ ${dir}/main.cpp main_text)
        string(FIND "${main_text}" "gameplay.build" builds)
        if(NOT builds EQUAL -1)
            set(gameplay ON)
        endif()
    endif()
    if(EXISTS ${dir}/src OR gameplay)
        set(gameplay ON)
        if(NOT (APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux") OR IOS OR ANDROID)
            continue()
        endif()
    endif()
    set(program "")
    set(openxr "")
    if(TARGET slash_openxr)
        set(openxr -DOPENXR=${CMAKE_BINARY_DIR}/tests/fake_openxr.json)
    endif()
    if(EXISTS ${dir}/main.cpp)
        add_executable(example-${name} ${name}/main.cpp)
        target_link_libraries(example-${name} PRIVATE
            slash::ai slash::ai_commands slash::animation slash::audio slash::autopilot slash::canvas slash::command slash::core slash::debug slash::editor slash::exporter slash::gameplay slash::importer slash::input slash::library_commands
            slash::navigation slash::net slash::npc slash::physics2d slash::physics3d slash::platform slash::procedural slash::render slash::runtime slash::server slash::services slash::shader_compiler slash::text slash::ui slash::video slash::video_encoder slash::world slash::xr
            slash_httplib)
        target_compile_options(example-${name} PRIVATE
            $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>)
        slash_target_warnings(example-${name})
        if(gameplay)
            slash_gameplay_host(example-${name})
        endif()
        set(program -DPROGRAM=$<TARGET_FILE:example-${name}>)
    endif()
    set(plugins "")
    file(GLOB plugin_sources ${dir}/addons/*/*.c)
    foreach(source IN LISTS plugin_sources)
        get_filename_component(plugin ${source} NAME_WE)
        get_filename_component(folder ${source} DIRECTORY)
        get_filename_component(folder ${folder} NAME)
        if(NOT plugin STREQUAL folder)
            continue()
        endif()
        add_library(example-${name}-${plugin} MODULE ${source})
        target_include_directories(example-${name}-${plugin} PRIVATE
            ${PROJECT_SOURCE_DIR}/engine/plugin/include)
        set(bin ${CMAKE_CURRENT_BINARY_DIR}/${name}-plugins/addons/${plugin}/bin)
        set(suffix .so)
        if(WIN32)
            set(suffix .dll)
        endif()
        set_target_properties(example-${name}-${plugin} PROPERTIES OUTPUT_NAME ${plugin} PREFIX ""
            SUFFIX ${suffix} C_STANDARD 11 C_VISIBILITY_PRESET hidden
            LIBRARY_OUTPUT_DIRECTORY ${bin} RUNTIME_OUTPUT_DIRECTORY ${bin})
        target_compile_options(example-${name}-${plugin} PRIVATE
            $<$<NOT:$<C_COMPILER_ID:MSVC>>:-ffp-contract=off>)
        if(NOT WIN32)
            target_link_libraries(example-${name}-${plugin} PRIVATE m)
        endif()
        if(NOT TARGET example-${name})
            add_custom_target(example-${name})
        endif()
        add_dependencies(example-${name} example-${name}-${plugin})
        set(plugins -DPLUGINS=${CMAKE_CURRENT_BINARY_DIR}/${name}-plugins)
    endforeach()
    add_test(NAME example_${name}
        COMMAND ${CMAKE_COMMAND} -DEXAMPLE=${dir} -DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}/${name}
            -DCLI=$<TARGET_FILE:slash-cli> -DASSETRIPPER=$<TARGET_FILE:fake-assetripper>
            -DBLENDER=$<TARGET_FILE:fake-blender> -DUNREAL=$<TARGET_FILE:fake-unreal>
            ${openxr} ${plugins} ${program} -P ${run_example})
endforeach()

add_test(NAME examples_index
    COMMAND ${CMAKE_COMMAND} -DEXAMPLES=${CMAKE_CURRENT_SOURCE_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/check_index.cmake)

get_property(slash_home_tests DIRECTORY PROPERTY TESTS)
if(slash_home_tests)
    set_property(TEST ${slash_home_tests} APPEND PROPERTY ENVIRONMENT
        "SLASH_HOME=${CMAKE_BINARY_DIR}/slash-home"
        "SLASH_DATA_DIR=${CMAKE_BINARY_DIR}/slash-data")
endif()
