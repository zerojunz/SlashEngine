add_library(slash_command
    src/builtin.cpp
    src/command.cpp
    src/cpp_outline.cpp
    src/lighting.cpp
    src/lightmap.cpp
    src/live.cpp
    src/mcp.cpp
    src/mesh_maps.cpp
    src/paint.cpp
    src/staging.cpp
    src/model_cleanup.cpp
    src/model_export.cpp
    src/code.cpp
    src/navigation.cpp
    src/npc.cpp
    src/perf.cpp
    src/place.cpp
    src/procedural.cpp
    src/texture_tools.cpp
    src/physics_debug.cpp
    src/ragdoll.cpp
    src/skeleton2d.cpp
    src/character.cpp
    src/character_brief.cpp
    src/character_prefabs.cpp
    src/character_sheet.cpp
    src/character_sprites.cpp
    src/prop.cpp
    src/face.cpp
    src/animation_layers.cpp
    src/creature.cpp
    src/damage.cpp
    src/pcg.cpp
    src/scatter.cpp
    src/hair.cpp
    src/playtest.cpp
    src/project_map.cpp
    src/reference.cpp
    src/replay.cpp
    src/rpc.cpp
    src/aseprite.cpp
    src/hlod.cpp
    src/crash.cpp
    src/save.cpp
    src/schema.cpp
    src/subtitles.cpp
    src/l10n.cpp
    src/l10n_check.cpp
    src/l10n_extract.cpp
    src/net.cpp
    src/face_capture.cpp
    src/history.cpp
    src/history_diff.cpp
    src/xr.cpp
    src/services.cpp
    src/session.cpp
    src/style.cpp
    src/terrain.cpp
    src/vehicle.cpp
    src/vfx.cpp
    src/fluid.cpp
    src/grains.cpp
    src/water.cpp
    src/test.cpp
    src/work.cpp
    src/work_view.cpp
    src/portrait.cpp
    src/sheet.cpp
    src/checkpoints.cpp
    src/thumbnail.cpp)
add_library(slash::command ALIAS slash_command)

target_include_directories(slash_command PUBLIC include)
target_link_libraries(slash_command PUBLIC slash::asset slash::core slash::history slash::world
    PRIVATE slash::ai slash::animation slash::audio slash::canvas slash::gameplay slash::input slash::l10n slash::navigation slash::net slash::npc slash::physics2d slash::physics3d slash::platform slash::plugin slash::procedural slash::render
            slash::scene3d slash::services slash::soundtrack slash::storyboard slash::ui slash::xr)
slash_engine_target(slash_command)
# terrain.import reads EXR heightmaps where the tools' tinyexr is built.
if(TARGET slash_tinyexr)
    target_link_libraries(slash_command PRIVATE slash_tinyexr)
    target_compile_definitions(slash_command PRIVATE SLASH_HAS_TINYEXR=1)
endif()
# Placing is the same everywhere, as the navigation geometry it reads, and so are
# lighting.check's measures, generated characters, faces and creatures, and character sheets'
# portraits, layout and sprite frames.
set_source_files_properties(src/place.cpp src/lighting.cpp src/character.cpp src/character_brief.cpp src/character_sheet.cpp src/face.cpp src/creature.cpp
    src/animation_layers.cpp src/skeleton2d.cpp src/portrait.cpp src/character_sprites.cpp src/character_prefabs.cpp src/prop.cpp
    src/sheet.cpp PROPERTIES
    COMPILE_OPTIONS "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>")
