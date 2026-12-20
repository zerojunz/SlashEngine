add_executable(slash-cli main.cpp init.cpp)
target_link_libraries(slash-cli PRIVATE
    slash::ai slash::ai_commands slash::animation slash::audio slash::autopilot slash::bench slash::runtime_bench slash::canvas slash::command slash::core slash::debug slash::editor slash::exporter slash::importer slash::input slash::l10n slash::library slash::library_commands slash::navigation slash::npc slash::physics2d slash::platform slash::procedural slash::render slash::runtime slash::scene3d slash::server slash::shader_compiler
    slash::soundtrack slash::soundtrack_commands slash::video_commands slash::storyboard slash::text slash::ui slash::world slash::xr)
slash_target_warnings(slash-cli)
slash_gameplay_host(slash-cli)
