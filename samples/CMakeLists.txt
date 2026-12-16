# Every folder here is a sample game: a whole project, with its own C++ code, scenes and tests.
# Each is checked as a test, sample_<folder>, the way an agent checks a game: slash-cli project
# validate, slash-cli build (its code), slash-cli test (its .test.json files) and a headless run of
# its main scene. Their code builds into game.so, so they run on macOS and Linux only, as the
# examples with gameplay code do (test_gameplay.cpp covers Windows).

if(NOT (APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux") OR IOS OR ANDROID)
    return()
endif()
file(GLOB samples LIST_DIRECTORIES true CONFIGURE_DEPENDS RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/*)
foreach(name IN LISTS samples)
    if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${name}/project.json)
        continue()
    endif()
    add_test(NAME sample_${name}
        COMMAND ${CMAKE_COMMAND} -DSAMPLE=${CMAKE_CURRENT_SOURCE_DIR}/${name}
            -DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}/${name} -DCLI=$<TARGET_FILE:slash-cli>
            -P ${CMAKE_CURRENT_SOURCE_DIR}/run_sample.cmake)
endforeach()

# No test writes the person's own ~/.slash (the machine's history ID): SLASH_HOME points into the
# build tree for every test here.
get_property(slash_home_tests DIRECTORY PROPERTY TESTS)
if(slash_home_tests)
    set_property(TEST ${slash_home_tests} APPEND PROPERTY ENVIRONMENT
        "SLASH_HOME=${CMAKE_BINARY_DIR}/slash-home")
endif()
