add_library(slash_editor
    src/commands.cpp
    src/editor.cpp
    src/frame.cpp)
add_library(slash::editor ALIAS slash_editor)

target_include_directories(slash_editor PUBLIC include)
target_link_libraries(slash_editor
    PUBLIC slash::asset slash::canvas slash::command slash::core slash::input slash::render
        slash::world
    PRIVATE slash::ui)
slash_engine_target(slash_editor)
