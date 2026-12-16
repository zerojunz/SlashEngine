add_library(slash_history
    src/diff.cpp
    src/index.cpp
    src/log.cpp
    src/recorder.cpp
    src/settings.cpp
    src/store.cpp
    src/text_diff.cpp)
add_library(slash::history ALIAS slash_history)

target_include_directories(slash_history PUBLIC include)
target_link_libraries(slash_history PUBLIC slash::core slash::platform)
slash_engine_target(slash_history)
