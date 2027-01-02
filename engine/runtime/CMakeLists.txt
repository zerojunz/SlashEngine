add_library(slash_runtime
    src/game.cpp
    src/gameplay.cpp
    src/icon.cpp
    src/plugins.cpp
    src/project.cpp
    src/render_thread.cpp)
add_library(slash::runtime ALIAS slash_runtime)

target_include_directories(slash_runtime PUBLIC include)
target_link_libraries(slash_runtime
    PUBLIC slash::accessibility slash::animation slash::asset slash::audio slash::canvas slash::core slash::gameplay slash::input slash::l10n slash::navigation slash::net slash::npc slash::physics2d slash::physics3d slash::platform slash::plugin slash::procedural
           slash::render slash::services slash::ui slash::world slash::xr
    PRIVATE SDL3::SDL3-static)
slash_engine_target(slash_runtime)
set_source_files_properties(src/icon.cpp PROPERTIES
    COMPILE_OPTIONS "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>")

add_library(slash_game_main INTERFACE)
add_library(slash::game_main ALIAS slash_game_main)
target_sources(slash_game_main INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp)
target_link_libraries(slash_game_main INTERFACE slash::runtime slash::ai SDL3::SDL3-static)
