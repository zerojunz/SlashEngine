add_library(slash_editor
    src/commands.cpp
    src/editor.cpp
    src/frame.cpp
    src/viewport.cpp)
add_library(slash::editor ALIAS slash_editor)

target_include_directories(slash_editor PUBLIC include)
target_link_libraries(slash_editor
    PUBLIC slash::asset slash::canvas slash::command slash::core slash::debug slash::input
        slash::render slash::scene3d slash::world
    PRIVATE slash::ui)
slash_engine_target(slash_editor)
