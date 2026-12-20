add_library(slash_history_zlib STATIC src/object_zlib.c)
target_include_directories(slash_history_zlib SYSTEM PRIVATE ${stb_SOURCE_DIR})
target_compile_options(slash_history_zlib PRIVATE
    "$<$<NOT:$<C_COMPILER_ID:MSVC>>:-w;-ffp-contract=off>")

add_library(slash_history
    src/diff.cpp
    src/index.cpp
    src/log.cpp
    src/merge.cpp
    src/open_scenes.cpp
    src/recorder.cpp
    src/remote.cpp
    src/revert.cpp
    src/server.cpp
    src/settings.cpp
    src/shared.cpp
    src/snapshot.cpp
    src/store.cpp
    src/text_diff.cpp)
add_library(slash::history ALIAS slash_history)

target_include_directories(slash_history PUBLIC include)
target_link_libraries(slash_history PUBLIC slash::core slash::platform)
target_link_libraries(slash_history PRIVATE slash_history_zlib)
if(NOT EMSCRIPTEN)
    target_link_libraries(slash_history PRIVATE slash_httplib)
endif()
slash_engine_target(slash_history)
