add_library(slash_editor
    src/code_panel.cpp
    src/commands.cpp
    src/editor.cpp
    src/frame.cpp
    src/history_panel.cpp
    src/live_link.cpp
    src/palette.cpp
    src/prompt.cpp
    src/scenes.cpp
    src/viewport.cpp)
add_library(slash::editor ALIAS slash_editor)

target_include_directories(slash_editor PUBLIC include)
target_link_libraries(slash_editor
    PUBLIC slash::ai slash::asset slash::canvas slash::command slash::core slash::debug slash::input
        slash::render slash::scene3d slash::world
    PRIVATE slash::ai_commands slash::history slash::platform slash::ui)
slash_engine_target(slash_editor)
