# A web build (emcmake) has only the drawing tests, run in Node on Dawn's WebGPU by
# web/run.mjs, so the WebGPU device is held to the software device's pixels as the others are.
if(EMSCRIPTEN)
    add_executable(slash_web_tests
        test_main.cpp
        test_alpha_hash.cpp
        test_clusters.cpp
        test_decal.cpp
        test_forward_post.cpp
        test_frame_generation.cpp
        test_fsr2.cpp
        test_fsr3.cpp
        test_gpu_particles.cpp
        test_gpu_skinning.cpp
        test_mesh_cull.cpp
        test_light.cpp
        test_particle_compute_3d.cpp
        test_mesh.cpp
        test_post.cpp
        test_ray_tracing.cpp
        test_reflection.cpp
        test_render.cpp
        test_sdfgi.cpp
        test_shadow.cpp
        test_sky.cpp
        test_ssao.cpp
        test_ssr.cpp
        test_mesh_blend.cpp
        test_subsurface.cpp
        test_taa.cpp
        test_texture_graph_gpu.cpp
        test_upscaler.cpp
        test_volumetric_fog.cpp
        test_websocket_web.cpp)
    target_link_libraries(slash_web_tests PRIVATE slash::core slash::platform slash::render
        slash::net doctest::doctest SDL3::SDL3-static)
    target_compile_definitions(slash_web_tests PRIVATE DOCTEST_CONFIG_USE_STD_HEADERS
        SLASH_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
    slash_target_warnings(slash_web_tests)
    # Reading pixels back waits for the GPU, which takes Asyncify; Node's own files stand in for
    # Emscripten's, and web/run.mjs starts the module and exits with the tests' code.
    target_link_options(slash_web_tests PRIVATE
        "SHELL:-s MODULARIZE=1"
        "SHELL:-s ASYNCIFY=1"
        "SHELL:-s ASYNCIFY_STACK_SIZE=1048576"
        "SHELL:-s ALLOW_MEMORY_GROWTH=1"
        "SHELL:-s STACK_SIZE=4194304"
        "SHELL:-s ENVIRONMENT=node"
        "SHELL:-s NODERAWFS=1"
        "SHELL:-s EXIT_RUNTIME=1"
        "SHELL:-s EXPORTED_RUNTIME_METHODS=ENV"
        "SHELL:-s MIN_WEBGL_VERSION=2"
        "SHELL:-s MAX_WEBGL_VERSION=2")
    add_test(NAME web COMMAND node ${CMAKE_CURRENT_SOURCE_DIR}/web/run.mjs
        $<TARGET_FILE:slash_web_tests> WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    return()
endif()

add_executable(slash_tests
    test_main.cpp
    test_abilities.cpp
    test_aliases.cpp
    test_ai.cpp
    test_alpha_hash.cpp
    test_analytics_endpoint.cpp
    test_android_library.cpp
    test_animation.cpp
    test_animation_tree.cpp
    test_api_search.cpp
    test_asset.cpp
    test_audio.cpp
    test_audio_analysis.cpp
    test_bench.cpp
    test_blend.cpp
    test_blender_nodes.cpp
    test_bone_attachment.cpp
    test_camera2d.cpp
    test_canvas_layer.cpp
    test_canvas.cpp
    test_clusters.cpp
    test_code.cpp
    test_command.cpp
    test_compositor.cpp
    test_crowd.cpp
    test_csg.cpp
    test_debug.cpp
    test_editor.cpp
    test_decal.cpp
    test_damage.cpp
    test_damage_effects.cpp
    test_deform.cpp
    test_destruction.cpp
    test_streaming.cpp
    test_virtual_geometry.cpp
    test_easing.cpp
    test_exporter.cpp
    test_expression.cpp
    test_fixed_step.cpp
    test_forward_post.cpp
    test_fsr2.cpp
    test_fsr3.cpp
    test_frame_generation.cpp
    test_generated_frames.cpp
    test_denoiser.cpp
    test_frame_generator.cpp
    test_frame_summary.cpp
    test_gameplay.cpp
    test_gaussian_splats.cpp
    test_generators.cpp
    test_godot_pack.cpp
    test_gpu_particles.cpp
    test_gpu_particles_2d.cpp
    test_gridmap.cpp
    test_terrain.cpp
    test_import_godot.cpp
    test_import_unity.cpp
    test_import_unreal.cpp
    test_gui.cpp
    test_icons.cpp
    test_ik.cpp
    test_input.cpp
    test_jobs.cpp
    test_json.cpp
    test_json_schema.cpp
    test_l10n.cpp
    test_latency.cpp
    test_aseprite.cpp
    test_sprite_sheet.cpp
    test_crash.cpp
    test_save_data.cpp
    test_subtitles.cpp
    test_gamepad.cpp
    test_http.cpp
    test_history_commands.cpp
    test_history_diff.cpp
    test_history_merge.cpp
    test_history_outside.cpp
    test_history_recorder.cpp
    test_history_revert.cpp
    test_history_session.cpp
    test_history_snapshot.cpp
    test_history_snapshots.cpp
    test_history_store.cpp
    test_skeleton2d.cpp
    test_library.cpp
    test_library_music.cpp
    test_library_team.cpp
    test_light.cpp
    test_lightmap.cpp
    test_line_edit.cpp
    test_lod.cpp
    test_log.cpp
    test_material.cpp
    test_mcp.cpp
    test_mesh.cpp
    test_mesh_maps.cpp
    test_paint.cpp
    test_model.cpp
    test_motion_matching.cpp
    test_multiplayer.cpp
    test_replication.cpp
    test_net_commands.cpp
    test_video.cpp
    test_video_sound.cpp
    test_face_capture.cpp
    test_xr.cpp
    test_accessibility.cpp
    test_accesskit.cpp
    test_accessibility_mobile.cpp
    test_accessibility_web.cpp
    test_websocket.cpp
    test_navigation.cpp
    test_npc.cpp
    test_npc_stories.cpp
    test_perception.cpp
    test_pipelines.cpp
    test_prediction.cpp
    test_spline_mesh.cpp
    test_sound_graph.cpp
    test_net.cpp
    test_occlusion.cpp
    test_online.cpp
    test_openxr.cpp
    test_prop.cpp
    test_recipe.cpp
    test_standard_material.cpp
    test_particle_graphs.cpp
    test_particle_compute_3d.cpp
    test_particles.cpp
    test_gpu_particles_3d.cpp
    test_gpu_skinning.cpp
    test_frame_graph.cpp
    test_mesh_cull.cpp
    test_particle_sim.cpp
    test_particles_3d.cpp
    test_path.cpp
    test_path_trace.cpp
    test_physics.cpp
    test_physics3d.cpp
    test_physics_debug.cpp
    test_cloth.cpp
    test_fluid.cpp
    test_foliage.cpp
    test_animation_layers.cpp
    test_hair.cpp
    test_hlod.cpp
    test_virtual_texture.cpp
    test_webrtc.cpp
    test_grains.cpp
    test_character.cpp
    test_character_sheet.cpp
    test_flesh.cpp
    test_face.cpp
    test_face_tools.cpp
    test_fauna.cpp
    test_vehicle.cpp
    test_vfx.cpp
    test_water.cpp
    test_light_tools.cpp
    test_light_projectors.cpp
    test_reflection_2d.cpp
    test_physics_fields.cpp
    test_playtest.cpp
    test_autopilot.cpp
    test_autopilot_agent.cpp
    test_platform.cpp
    test_plugin.cpp
    test_post.cpp
    test_precision.cpp
    test_pcg.cpp
    test_procedural.cpp
    test_project_map.cpp
    test_publish.cpp
    test_ragdoll.cpp
    test_ragdoll_profiles.cpp
    test_ray_records.cpp
    test_ray_tracing.cpp
    test_sdfgi.cpp
    test_reflect.cpp
    test_reference.cpp
    test_reflection.cpp
    test_render.cpp
    test_render_scale.cpp
    test_replay.cpp
    test_result.cpp
    test_retarget.cpp
    test_rpc.cpp
    test_runtime.cpp
    test_scene.cpp
    test_scene3d.cpp
    test_score.cpp
    test_soundtrack_arrange.cpp
    test_soundtrack_check.cpp
    test_soundtrack_plan.cpp
    test_soundtrack_render.cpp
    test_sdk.cpp
    test_server.cpp
    test_steamworks.cpp
    test_eos.cpp
    test_galaxy.cpp
    test_work.cpp
    test_services.cpp
    test_shader.cpp
    test_spatial_shader.cpp
    test_shadow.cpp
    test_sky.cpp
    test_ssao.cpp
    test_ssr.cpp
    test_mesh_blend.cpp
    test_mesh_blend_world.cpp
    test_subsurface.cpp
    test_storyboard.cpp
    test_style.cpp
    test_syntax_highlighter.cpp
    test_taa.cpp
    test_temporal_upscaler.cpp
    test_test_run.cpp
    test_text.cpp
    test_text_edit.cpp
    test_texture_forms.cpp
    test_texture_graph.cpp
    test_texture_graph_gpu.cpp
    test_texture_graph_live.cpp
    test_textures.cpp
    test_tilemap.cpp
    test_tree2d.cpp
    test_ui.cpp
    test_ui_containers.cpp
    test_ui_controls.cpp
    test_ui_menus.cpp
    test_ui_drag.cpp
    test_ui_scroll.cpp
    test_unity_build.cpp
    test_upscaler.cpp
    test_volumetric_fog.cpp
    test_voxel_gi.cpp
    test_world.cpp)
target_link_libraries(slash_tests PRIVATE
    slash::ai slash::ai_commands slash::animation slash::asset slash::audio slash::autopilot slash::bench slash::canvas slash::command slash::core slash::debug slash::editor slash::exporter slash::history slash::importer slash::input slash::l10n slash::library slash::library_commands slash::navigation slash::net slash::npc slash::physics2d slash::physics3d slash::plugin
    slash::platform slash::procedural slash::render slash::runtime slash::scene3d slash::server slash::services slash::shader_compiler slash::soundtrack slash::soundtrack_commands slash::storyboard slash::text slash::texture_encoder slash::ui slash::video slash::video_commands slash::video_encoder slash::world slash::xr doctest::doctest SDL3::SDL3-static
    slash_httplib # a stand-in model server for the AI provider tests
    webp) # WebP textures for the Godot unpacking tests
# JPEG files for the image and model tests, made with stb_image_write's encoder.
add_library(slash_test_jpeg STATIC jpeg_write.c)
target_include_directories(slash_test_jpeg SYSTEM PRIVATE ${stb_SOURCE_DIR})
target_compile_options(slash_test_jpeg PRIVATE "$<$<NOT:$<C_COMPILER_ID:MSVC>>:-w;-ffp-contract=off>")
target_link_libraries(slash_tests PRIVATE slash_test_jpeg)
# EXR heightmaps for terrain.import's test, written with tinyexr.
if(TARGET slash_tinyexr)
    target_link_libraries(slash_tests PRIVATE slash_tinyexr)
    target_compile_definitions(slash_tests PRIVATE SLASH_HAS_TINYEXR=1)
endif()
# Vulkan's headers, which SDL carries, for the temporal upscaler test's native copy.
target_include_directories(slash_tests SYSTEM PRIVATE ${SDL3_SOURCE_DIR}/src/video/khronos)
# doctest forward-declares std::ostream by default, which breaks string_view checks on recent
# MSVC standard libraries; include the real headers instead.
target_compile_definitions(slash_tests PRIVATE DOCTEST_CONFIG_USE_STD_HEADERS
    SLASH_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data" SLASH_TEST_CMAKE="${CMAKE_COMMAND}")
slash_target_warnings(slash_tests)
slash_gameplay_host(slash_tests)

# The plugins example's plugin, written in C against slash_plugin.h alone, for test_plugin.cpp:
# loaded as a library where programs load plugins, and linked in as iOS and web exports link one.
set(orbit_plugin ${PROJECT_SOURCE_DIR}/examples/plugins/addons/orbit/orbit.c)
add_library(orbit-plugin-linked STATIC ${orbit_plugin})
target_include_directories(orbit-plugin-linked PRIVATE ${PROJECT_SOURCE_DIR}/engine/plugin/include)
set_target_properties(orbit-plugin-linked PROPERTIES C_STANDARD 11)
if(NOT WIN32)
    target_link_libraries(orbit-plugin-linked PRIVATE m)
endif()
target_link_libraries(slash_tests PRIVATE orbit-plugin-linked)
if(NOT EMSCRIPTEN AND NOT ANDROID AND NOT IOS)
    add_library(orbit-plugin MODULE ${orbit_plugin})
    target_include_directories(orbit-plugin PRIVATE ${PROJECT_SOURCE_DIR}/engine/plugin/include)
    set_target_properties(orbit-plugin PROPERTIES PREFIX "" C_STANDARD 11 C_VISIBILITY_PRESET hidden
        LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/plugins)
    if(NOT WIN32)
        target_link_libraries(orbit-plugin PRIVATE m)
    endif()
    add_dependencies(slash_tests orbit-plugin)
    target_compile_definitions(slash_tests PRIVATE SLASH_TEST_PLUGIN="$<TARGET_FILE:orbit-plugin>")
endif()

# A stand-in for AssetRipper's web interface, so the Unity build tests and the unpack-unity
# example run without downloading it.
add_executable(fake-assetripper fake_assetripper.cpp)
target_link_libraries(fake-assetripper PRIVATE slash_httplib)
slash_target_warnings(fake-assetripper)
add_dependencies(slash_tests fake-assetripper)
target_compile_definitions(slash_tests PRIVATE
    SLASH_FAKE_ASSETRIPPER="$<TARGET_FILE:fake-assetripper>")

# A stand-in for itch.io's butler, so the publish tests upload nowhere.
add_executable(fake-butler fake_butler.cpp)
slash_target_warnings(fake-butler)
add_dependencies(slash_tests fake-butler)
target_compile_definitions(slash_tests PRIVATE SLASH_FAKE_BUTLER="$<TARGET_FILE:fake-butler>")

# A stand-in for slash-cli edit, so editor.open opens no window.
add_executable(fake-editor fake_editor.cpp)
slash_target_warnings(fake-editor)
add_dependencies(slash_tests fake-editor)
target_compile_definitions(slash_tests PRIVATE SLASH_FAKE_EDITOR="$<TARGET_FILE:fake-editor>")

# The steamworks package's glue code, compiled against a stand-in for Valve's SDK.
target_sources(slash_tests PRIVATE ${PROJECT_SOURCE_DIR}/export/sdks/steamworks/src/steamworks.cpp)
target_include_directories(slash_tests PRIVATE fake_steamworks/public)

# The eos package's glue code, compiled against a stand-in for Epic's SDK.
target_sources(slash_tests PRIVATE ${PROJECT_SOURCE_DIR}/export/sdks/eos/src/eos.cpp)
target_include_directories(slash_tests PRIVATE fake_eos/Include)
if(WIN32)
    target_link_libraries(slash_tests PRIVATE shell32) # the eos glue reads the command line
endif()

# The galaxy package's glue code, compiled against a stand-in for GOG's SDK.
target_sources(slash_tests PRIVATE ${PROJECT_SOURCE_DIR}/export/sdks/galaxy/src/galaxy.cpp)
target_include_directories(slash_tests PRIVATE fake_galaxy/Include)

# A stand-in for Valve's steamcmd, so the Steam publish tests upload nowhere.
add_executable(fake-steamcmd fake_steamcmd.cpp)
slash_target_warnings(fake-steamcmd)
add_dependencies(slash_tests fake-steamcmd)
target_compile_definitions(slash_tests PRIVATE SLASH_FAKE_STEAMCMD="$<TARGET_FILE:fake-steamcmd>")

# A stand-in for Epic's BuildPatchTool, so the Epic Games Store publish tests upload nowhere.
add_executable(fake-build-patch-tool fake_build_patch_tool.cpp)
slash_target_warnings(fake-build-patch-tool)
add_dependencies(slash_tests fake-build-patch-tool)
target_compile_definitions(slash_tests
    PRIVATE SLASH_FAKE_BUILD_PATCH_TOOL="$<TARGET_FILE:fake-build-patch-tool>")

# A stand-in for GOG's Pipeline Builder, so the GOG publish tests upload nowhere.
add_executable(fake-pipeline-builder fake_pipeline_builder.cpp)
slash_target_warnings(fake-pipeline-builder)
add_dependencies(slash_tests fake-pipeline-builder)
target_compile_definitions(slash_tests
    PRIVATE SLASH_FAKE_PIPELINE_BUILDER="$<TARGET_FILE:fake-pipeline-builder>")

# A stand-in for Blender, so the .blend tests and the blend-models example run without it.
add_executable(fake-blender fake_blender.cpp)
slash_target_warnings(fake-blender)
add_dependencies(slash_tests fake-blender)
target_compile_definitions(slash_tests PRIVATE SLASH_FAKE_BLENDER="$<TARGET_FILE:fake-blender>")

# A stand-in for Unreal Editor's command-line program, so the Unreal import tests and the
# import-unreal example run without it.
add_executable(fake-unreal fake_unreal.cpp)
slash_target_warnings(fake-unreal)
add_dependencies(slash_tests fake-unreal)
target_compile_definitions(slash_tests PRIVATE SLASH_FAKE_UNREAL="$<TARGET_FILE:fake-unreal>")

# A stand-in OpenXR runtime, so the OpenXR tests and the openxr-runtime example run without a
# headset: the loader finds it through the manifest xr::set_openxr_runtime hands it.
if(TARGET slash_openxr)
    add_library(fake-openxr MODULE fake_openxr_runtime.cpp)
    target_include_directories(fake-openxr SYSTEM PRIVATE
        $<TARGET_PROPERTY:slash_openxr,INTERFACE_INCLUDE_DIRECTORIES>
        ${SDL3_SOURCE_DIR}/src/video/khronos)
    target_compile_definitions(fake-openxr PRIVATE
        $<TARGET_PROPERTY:slash_openxr,INTERFACE_COMPILE_DEFINITIONS>)
    set_target_properties(fake-openxr PROPERTIES CXX_VISIBILITY_PRESET hidden)
    if(APPLE)
        # Metal sessions' textures, made with Objective-C.
        target_sources(fake-openxr PRIVATE fake_openxr_metal.mm)
        set_source_files_properties(fake_openxr_metal.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
        target_link_libraries(fake-openxr PRIVATE "-framework Metal" "-framework Foundation")
    endif()
    slash_target_warnings(fake-openxr)
    file(GENERATE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/fake_openxr.json CONTENT
        "{\"file_format_version\": \"1.0.0\", \"runtime\": {\"name\": \"SlashEngine stand-in\", \"library_path\": \"$<TARGET_FILE:fake-openxr>\"}}\n")
    add_dependencies(slash_tests fake-openxr)
    target_compile_definitions(slash_tests PRIVATE
        SLASH_FAKE_OPENXR="${CMAKE_CURRENT_BINARY_DIR}/fake_openxr.json")
endif()

# Gameplay libraries for test_gameplay.cpp, built as cmake/gameplay builds a game's code: with the
# engine's headers, and its functions left for the program that loads them.
if(SLASH_GAMEPLAY_HOSTS)
    foreach(variant IN ITEMS v1 v2 v3 duplicate engine_component engine_system no_entry bad_abi
            other_compiler)
        string(TOUPPER ${variant} upper)
        add_library(gameplay_${variant} MODULE gameplay_module.cpp)
        slash_gameplay_module(gameplay_${variant})
        set_target_properties(gameplay_${variant} PROPERTIES
            LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/gameplay_modules)
        target_compile_definitions(gameplay_${variant} PRIVATE SLASH_TEST_MODULE_${upper})
        add_dependencies(slash_tests gameplay_${variant})
    endforeach()
    target_compile_definitions(slash_tests PRIVATE
        SLASH_TEST_GAMEPLAY_DIR="${CMAKE_CURRENT_BINARY_DIR}/gameplay_modules"
        SLASH_TEST_GAMEPLAY_SDK_DATA="${CMAKE_BINARY_DIR}/gameplay-sdk-data.cmake"
        SLASH_TEST_ENGINE_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
        SLASH_TEST_CXX_COMPILER="${CMAKE_CXX_COMPILER}")
endif()

# The unit tests run as eight ctest tests, by the first letters of the file after "test_", so each
# has its own time limit: on Windows runners, which have no GPU, and on macOS runners, where the
# Metal tests are slow, they take many times longer than on Linux. test_spatial_shader.cpp
# alone takes eleven minutes on a macOS runner, so "spa" has a shard to itself. The last takes
# every file the others don't (the s names no other shard lists: "sp" names other than spa, spl
# and spr, then "ss" on, then t to z), so a new test file always runs.
# retry_stuck.cmake runs a shard once more when test_main.cpp's watchdog stops a stuck test case,
# so a shard's time limit holds a run up to the stuck case, the watchdog's eight minutes and a
# whole second run: 40 minutes covers shards of up to 16 (the longest, on macOS, take 13).
set(unit_shards "a b c d e f g" "h i j k l m n o" "p q r" "sa sb sc sd se sf sg sh"
    "si sj sk sl sm sn so" "spa" "spl spr sq sr")
set(unit_args "")
set(unit_others "")
foreach(letters IN LISTS unit_shards)
    string(REPLACE " " "*,*tests?test_" letters "${letters}")
    set(filters "*tests?test_${letters}*")
    list(APPEND unit_args "--source-file=${filters}")
    list(APPEND unit_others "${filters}")
endforeach()
string(REPLACE ";" "," unit_others "${unit_others}")
list(APPEND unit_args "--source-file-exclude=${unit_others}")
set(unit_index 0)
foreach(args IN LISTS unit_args)
    math(EXPR unit_index "${unit_index} + 1")
    add_test(NAME unit_${unit_index}
        COMMAND ${CMAKE_COMMAND} -DPROGRAM=$<TARGET_FILE:slash_tests> -DARGS=${args}
            -DNAME=unit_${unit_index} -P ${CMAKE_CURRENT_SOURCE_DIR}/retry_stuck.cmake
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(unit_${unit_index} PROPERTIES TIMEOUT 2400)
endforeach()

# The compiled shaders committed in engine/render/src match their HLSL; see
# cmake/compile_shaders.cmake.
foreach(shader IN ITEMS sprite material mesh mesh_clustered mesh_normal mesh_motion mesh_plain
        shadow shadow_plain post
        forward_post ssao ssr ssr_trace sky radiance taa particles_process particles_emit
        particles_draw particles_process_3d particles_sort_3d particles_mesh_3d particles_stages_3d fsr2_luma fsr2_dilate fsr2_reconstruct fsr2_depth_clip fsr2_lock
        fsr2_accumulate fsr2_rcas fsr3_prepare fsr3_reconstruct fsr3_pyramid fsr3_reduce
        fsr3_shading_change fsr3_reactivity fsr3_lock fsr3_instability fsr3_accumulate
        frame_generation frame_generation_draw sdfgi sdfgi_voxelize sdfgi_gather skin mesh_cull
        mesh_instanced mesh_motion_instanced)
    add_test(NAME shaders_up_to_date_${shader}
        COMMAND ${CMAKE_COMMAND} -DSOURCE=${PROJECT_SOURCE_DIR}/engine/render/shaders/${shader}.hlsl
            -DOUTPUT=${PROJECT_SOURCE_DIR}/engine/render/src/${shader}_shaders.hpp -DCHECK=ON
            -P ${PROJECT_SOURCE_DIR}/cmake/compile_shaders.cmake)
endforeach()
foreach(shader IN ITEMS ray_shadows ray_light lightmap_light)
    add_test(NAME shaders_up_to_date_${shader}
        COMMAND ${CMAKE_COMMAND} -DSOURCE=${PROJECT_SOURCE_DIR}/engine/render/shaders/${shader}.comp
            -DOUTPUT=${PROJECT_SOURCE_DIR}/engine/render/src/${shader}_shaders.hpp -DCHECK=ON
            -P ${PROJECT_SOURCE_DIR}/cmake/compile_ray_shaders.cmake)
endforeach()

# Every dependency this build fetched is pinned in cmake/dependencies.json with an allowed license
# and the license text that was reviewed; see cmake/check_licenses.cmake.
set(license_args "")
foreach(dependency IN LISTS SLASH_DEPENDENCIES)
    list(APPEND license_args "-DSOURCE_${dependency}=${${dependency}_SOURCE_DIR}")
endforeach()
list(JOIN SLASH_DEPENDENCIES "|" fetched_dependencies)
# Exports can copy every fetched dependency's license file into a game's data.
get_property(notice_sources GLOBAL PROPERTY SLASH_DEPENDENCY_SOURCES)
list(JOIN notice_sources "|" notice_sources)
add_test(NAME export_notices
    COMMAND ${CMAKE_COMMAND} -DROOT=${PROJECT_SOURCE_DIR}
        -DOUT=${CMAKE_CURRENT_BINARY_DIR}/notices/licenses/slashengine "-DSOURCES=${notice_sources}"
        -P ${PROJECT_SOURCE_DIR}/cmake/stage_notices.cmake)
add_test(NAME licenses
    COMMAND ${CMAKE_COMMAND} -DROOT=${PROJECT_SOURCE_DIR} -DDEPENDENCIES=${fetched_dependencies}
        ${license_args} -P ${PROJECT_SOURCE_DIR}/cmake/check_licenses.cmake)
# AccessKit's Rust crates, for every platform games link it on, have allowed licenses, and those
# that ship are in THIRD_PARTY.md. cargo fetches their manifests from crates.io.
if(TARGET slash_accesskit)
    set(crate_targets x86_64-unknown-linux-gnu aarch64-unknown-linux-gnu x86_64-pc-windows-msvc
        aarch64-pc-windows-msvc x86_64-pc-windows-gnullvm aarch64-pc-windows-gnullvm
        x86_64-apple-darwin aarch64-apple-darwin)
    list(JOIN crate_targets "|" crate_targets)
    add_test(NAME crate_licenses
        COMMAND ${CMAKE_COMMAND} -DROOT=${PROJECT_SOURCE_DIR} -DCARGO=${SLASH_CARGO}
            -DCRATE_MANIFEST=${accesskit-c_SOURCE_DIR}/Cargo.toml "-DCRATE_TARGETS=${crate_targets}"
            -P ${PROJECT_SOURCE_DIR}/cmake/check_licenses.cmake)
endif()
# Orca's view of a game, through AT-SPI's bus under a D-Bus session of its own
# (tests/test_accesskit.cpp). Linux only, where dbus-run-session and AT-SPI (at-spi2-core) are
# installed.
if(TARGET slash_accesskit AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_program(SLASH_DBUS_RUN_SESSION dbus-run-session)
    find_program(SLASH_GDBUS gdbus)
    find_file(SLASH_ATSPI_LAUNCHER at-spi-bus-launcher PATHS /usr/libexec /usr/lib/at-spi2-core
        /usr/lib/x86_64-linux-gnu/at-spi2-core /usr/lib/aarch64-linux-gnu/at-spi2-core)
    if(SLASH_DBUS_RUN_SESSION AND SLASH_GDBUS AND SLASH_ATSPI_LAUNCHER)
        add_test(NAME atspi_screen_reader
            COMMAND ${SLASH_DBUS_RUN_SESSION} -- $<TARGET_FILE:slash_tests>
                "-tc=Screen readers read and press a game's controls through AT-SPI")
        set_tests_properties(atspi_screen_reader PROPERTIES TIMEOUT 120
            ENVIRONMENT "SLASH_ATSPI_TEST=1;SDL_VIDEO_DRIVER=offscreen")
    endif()
endif()
# A fixture that breaks every rule, to show the check catches each one.
set(license_fixture ${CMAKE_CURRENT_SOURCE_DIR}/data/licenses)
add_test(NAME licenses_fixture
    COMMAND ${CMAKE_COMMAND} -DROOT=${license_fixture}
        "-DDEPENDENCIES=good|changed|copyleft|branch|extra"
        -DSOURCE_good=${license_fixture}/sources/good
        -DSOURCE_changed=${license_fixture}/sources/changed
        -DSOURCE_copyleft=${license_fixture}/sources/none
        -DSOURCE_branch=${license_fixture}/sources/good
        -P ${PROJECT_SOURCE_DIR}/cmake/check_licenses.cmake)
set_tests_properties(licenses_fixture PROPERTIES PASS_REGULAR_EXPRESSION
    "branch is pinned to the branch .main.*license of changed v2[.]0 is not the reviewed text.*copyleft is under .GPL-3[.]0-only OR LGPL-2[.]1-only., which is not allowed.*no row linking https://example[.]com/copyleft.*copyleft v1[.]0 has no COPYING.*extra is fetched but not in.*cmake/gone[.]cmake is listed as vendored but does not exist.*engine/copied[.]c carries a copyleft notice.*tools/CMakeLists[.]txt fetches code without")

if(SLASH_BUILD_TOOLS)
    set(scenes ${CMAKE_CURRENT_SOURCE_DIR}/data)

    add_test(NAME cli_version COMMAND slash-cli version)
    set_tests_properties(cli_version PROPERTIES
        PASS_REGULAR_EXPRESSION "\"version\":\"${PROJECT_VERSION}\"")

    add_test(NAME cli_run_headless COMMAND slash-cli run --headless --ticks 120)
    set_tests_properties(cli_run_headless PROPERTIES
        PASS_REGULAR_EXPRESSION "\"ticks\":120")

    add_test(NAME cli_headless_needs_ticks COMMAND slash-cli run --headless)
    set_tests_properties(cli_headless_needs_ticks PROPERTIES WILL_FAIL TRUE)
    add_test(NAME cli_run_frame_settings
        COMMAND slash-cli run --headless --ticks 5 --vsync mailbox --max-fps 30)
    set_tests_properties(cli_run_frame_settings PROPERTIES PASS_REGULAR_EXPRESSION "\"ticks\":5")
    add_test(NAME cli_run_bad_vsync COMMAND slash-cli run --headless --ticks 5 --vsync on)
    set_tests_properties(cli_run_bad_vsync PROPERTIES WILL_FAIL TRUE)
    add_test(NAME cli_run_bad_max_fps COMMAND slash-cli run --headless --ticks 5 --max-fps 1001)
    set_tests_properties(cli_run_bad_max_fps PROPERTIES WILL_FAIL TRUE)
    # --save makes the folder it saves into, and call warns when its scene file doesn't exist.
    add_test(NAME cli_run_save_makes_folder
        COMMAND slash-cli run --headless --ticks 1 --scene ${scenes}/basic.scene.json
            --save ${CMAKE_CURRENT_BINARY_DIR}/cli_save/$<CONFIG>/new/out.scene.json)
    set_tests_properties(cli_run_save_makes_folder PROPERTIES PASS_REGULAR_EXPRESSION "\"ticks\":1")
    # The editor (slash-cli edit) with no window: its first argument is the scene, it starts in
    # edit mode, and run's summary adds editor.state.
    add_test(NAME cli_edit_headless
        COMMAND slash-cli edit ${scenes}/basic.scene.json --headless --ticks 3)
    set_tests_properties(cli_edit_headless PROPERTIES PASS_REGULAR_EXPRESSION
        "\"editor\":{\"entities\":[0-9]+,\"mode\":\"edit\",\"playing\":false,\"selection\":\\[\\],\"tool\":\"select\",\"viewport\":{\"position\":\\[240.0,40.0\\],\"size\":\\[680.0,500.0\\]}}")
    add_test(NAME cli_edit_no_autopilot COMMAND slash-cli edit --headless --ticks 3 --autopilot)
    set_tests_properties(cli_edit_no_autopilot PROPERTIES WILL_FAIL TRUE)
    # In a window drawn by the GPU where there is one: the game in the viewport's render target.
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_test(NAME cli_edit_windowed COMMAND slash-cli edit ${scenes}/basic.scene.json --ticks 30)
        set_tests_properties(cli_edit_windowed PROPERTIES
            ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen"
            PASS_REGULAR_EXPRESSION "\"mode\":\"edit\".*\"ticks\":30")
    endif()
    add_test(NAME cli_call_missing_scene_warns
        COMMAND slash-cli call world.query "{}" --scene no-such.scene.json
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(cli_call_missing_scene_warns PROPERTIES
        PASS_REGULAR_EXPRESSION "the scene file doesn't exist")

    # Exercises the real-time windowed loop on machines with no display. SDL's "dummy" video
    # driver works on every platform; "offscreen" needs EGL, which macOS lacks.
    add_test(NAME cli_run_windowed_dummy_video COMMAND slash-cli run --ticks 30)
    set_tests_properties(cli_run_windowed_dummy_video PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy"
        PASS_REGULAR_EXPRESSION "\"headless\":false,\"quit_requested\":false,\"renderer\":\"null\",\"ticks\":30")

    # A window drawn on the GPU, where SDL's offscreen video driver can make a Vulkan surface. CI
    # sets SLASH_EXPECT_GPU on Linux, where software Vulkan is installed; elsewhere the run may
    # fall back to the null device.
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        if(NOT "$ENV{SLASH_EXPECT_GPU}" STREQUAL "")
            set(windowed_renderer "vulkan")
        else()
            set(windowed_renderer "[a-z0-9]+")
        endif()
        add_test(NAME cli_run_windowed_gpu COMMAND slash-cli run --ticks 30)
        set_tests_properties(cli_run_windowed_gpu PROPERTIES
            ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen"
            PASS_REGULAR_EXPRESSION "\"headless\":false,\"quit_requested\":false,\"renderer\":\"${windowed_renderer}\",\"ticks\":30")
    endif()

    add_test(NAME cli_schema_scene COMMAND slash-cli schema scene)
    set_tests_properties(cli_schema_scene PROPERTIES
        PASS_REGULAR_EXPRESSION "\"title\": \"SlashEngine scene\"")

    add_test(NAME cli_scene_validate COMMAND slash-cli scene validate ${scenes}/basic.scene.json)
    set_tests_properties(cli_scene_validate PROPERTIES
        PASS_REGULAR_EXPRESSION "{\"entities\":3,\"valid\":true}")

    # Prefabs are read from the project the file is in: the nearest folder with a project.json.
    add_test(NAME cli_scene_validate_prefab
        COMMAND slash-cli scene validate ${scenes}/game/prefabs/marker.prefab.json)
    set_tests_properties(cli_scene_validate_prefab PROPERTIES
        PASS_REGULAR_EXPRESSION "{\"components\":1,\"valid\":true}")
    add_test(NAME cli_scene_validate_extends
        COMMAND slash-cli scene format --check ${scenes}/game/scenes/main.scene.json)
    set_tests_properties(cli_scene_validate_extends PROPERTIES
        PASS_REGULAR_EXPRESSION "{\"canonical\":true}")
    add_test(NAME cli_schema_prefab COMMAND slash-cli schema prefab)
    set_tests_properties(cli_schema_prefab PROPERTIES
        PASS_REGULAR_EXPRESSION "\"title\": \"SlashEngine prefab\"")

    add_test(NAME cli_schema_frames COMMAND slash-cli schema frames)
    set_tests_properties(cli_schema_frames PROPERTIES
        PASS_REGULAR_EXPRESSION "\"title\": \"SlashEngine sprite frames\"")
    # The sprites example's .frames.json file, which must stay valid and canonical.
    add_test(NAME cli_scene_validate_frames
        COMMAND slash-cli scene validate ${PROJECT_SOURCE_DIR}/examples/sprites/hero.frames.json)
    set_tests_properties(cli_scene_validate_frames PROPERTIES
        PASS_REGULAR_EXPRESSION "{\"animations\":2,\"valid\":true}")
    add_test(NAME cli_scene_format_frames COMMAND slash-cli scene format --check
        ${PROJECT_SOURCE_DIR}/examples/sprites/hero.frames.json)
    set_tests_properties(cli_scene_format_frames PROPERTIES
        PASS_REGULAR_EXPRESSION "{\"canonical\":true}")
    add_test(NAME cli_scene_validate_invalid_frames
        COMMAND slash-cli scene validate ${scenes}/invalid.frames.json)
    set_tests_properties(cli_scene_validate_invalid_frames PROPERTIES
        PASS_REGULAR_EXPRESSION "\"message\":\"the sheet has 4 frames, numbered from 0\",\"path\":\"/animations/walk/frames/1\"")

    # The models-3d example's glTF model, checked as Model3D loads it.
    add_test(NAME cli_scene_validate_model COMMAND slash-cli scene validate
        ${PROJECT_SOURCE_DIR}/examples/models-3d/models/house.gltf)
    set_tests_properties(cli_scene_validate_model PROPERTIES
        PASS_REGULAR_EXPRESSION "\"images\":0,\"materials\":3,\"meshes\":3,\"valid\":true}")

    add_test(NAME cli_schema_material COMMAND slash-cli schema material)
    set_tests_properties(cli_schema_material PROPERTIES
        PASS_REGULAR_EXPRESSION "\"title\": \"SlashEngine material\"")
    # The materials example's files, which must stay valid and canonical.
    foreach(material IN ITEMS hit_flash water glow)
        set(material_file ${PROJECT_SOURCE_DIR}/examples/materials/${material}.material.json)
        add_test(NAME cli_scene_validate_material_${material}
            COMMAND slash-cli scene validate ${material_file})
        set_tests_properties(cli_scene_validate_material_${material} PROPERTIES
            PASS_REGULAR_EXPRESSION "{\"instructions\":[0-9]+,\"valid\":true}")
        add_test(NAME cli_scene_format_material_${material}
            COMMAND slash-cli scene format --check ${material_file})
        set_tests_properties(cli_scene_format_material_${material} PROPERTIES
            PASS_REGULAR_EXPRESSION "{\"canonical\":true}")
    endforeach()
    add_test(NAME cli_scene_validate_invalid_material
        COMMAND slash-cli scene validate ${scenes}/invalid.material.json)
    set_tests_properties(cli_scene_validate_invalid_material PROPERTIES
        PASS_REGULAR_EXPRESSION "\"message\":\"no op \\\\\"mull\\\\\"; did you mean \\\\\"mul\\\\\"[?]\",\"path\":\"/color/op\"")

    add_test(NAME cli_schema_animation COMMAND slash-cli schema animation)
    set_tests_properties(cli_schema_animation PROPERTIES
        PASS_REGULAR_EXPRESSION "\"title\": \"SlashEngine animation library\"")
    # The keyframe animation example's library, which must stay valid and canonical.
    set(animation_file ${PROJECT_SOURCE_DIR}/examples/keyframe-animation/hero.anim.json)
    add_test(NAME cli_scene_validate_animation COMMAND slash-cli scene validate ${animation_file})
    set_tests_properties(cli_scene_validate_animation PROPERTIES
        PASS_REGULAR_EXPRESSION "{\"animations\":2,\"valid\":true}")
    add_test(NAME cli_scene_format_animation
        COMMAND slash-cli scene format --check ${animation_file})
    set_tests_properties(cli_scene_format_animation PROPERTIES
        PASS_REGULAR_EXPRESSION "{\"canonical\":true}")
    add_test(NAME cli_scene_validate_invalid_animation
        COMMAND slash-cli scene validate ${scenes}/invalid.anim.json)
    set_tests_properties(cli_scene_validate_invalid_animation PROPERTIES
        PASS_REGULAR_EXPRESSION "\"message\":\"Transform2D has no field \\\\\"positon\\\\\"; did you mean \\\\\"position\\\\\"[?]\",\"path\":\"/animations/bob/tracks/0/path\"")

    add_test(NAME cli_schema_tileset COMMAND slash-cli schema tileset)
    set_tests_properties(cli_schema_tileset PROPERTIES
        PASS_REGULAR_EXPRESSION "\"title\": \"SlashEngine tile set\"")
    # The tile maps example's tile set and scene, which must stay valid and canonical.
    set(tilemaps ${PROJECT_SOURCE_DIR}/examples/tilemaps)
    add_test(NAME cli_scene_validate_tileset
        COMMAND slash-cli scene validate ${tilemaps}/ground.tileset.json)
    set_tests_properties(cli_scene_validate_tileset PROPERTIES
        PASS_REGULAR_EXPRESSION "{\"tiles\":16,\"valid\":true}")
    add_test(NAME cli_scene_format_tileset
        COMMAND slash-cli scene format --check ${tilemaps}/ground.tileset.json)
    set_tests_properties(cli_scene_format_tileset PROPERTIES
        PASS_REGULAR_EXPRESSION "{\"canonical\":true}")
    add_test(NAME cli_scene_validate_invalid_tileset
        COMMAND slash-cli scene validate ${scenes}/invalid.tileset.json)
    set_tests_properties(cli_scene_validate_invalid_tileset PROPERTIES
        PASS_REGULAR_EXPRESSION "\"message\":\"no terrain set has a terrain named \\\\\"gras\\\\\"; did you mean \\\\\"grass\\\\\"[?]\",\"path\":\"/sources/ground/tiles/0,0/terrain\"")
    # Scenes: each layer's legend and rows are checked against its tile set, read from the
    # project folder (here, the working directory).
    add_test(NAME cli_scene_validate_tile_layers
        COMMAND slash-cli scene validate ${tilemaps}/main.scene.json
        WORKING_DIRECTORY ${tilemaps})
    set_tests_properties(cli_scene_validate_tile_layers PROPERTIES
        PASS_REGULAR_EXPRESSION "{\"entities\":1,\"valid\":true}")
    add_test(NAME cli_scene_validate_invalid_tile_layer
        COMMAND slash-cli scene validate ${scenes}/invalid_tiles.scene.json
        WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(cli_scene_validate_invalid_tile_layer PROPERTIES
        PASS_REGULAR_EXPRESSION "\"path\":\"/entities/map/components/TileLayer2D/legend/w\"")

    add_test(NAME cli_schema_font COMMAND slash-cli schema font)
    set_tests_properties(cli_schema_font PROPERTIES
        PASS_REGULAR_EXPRESSION "\"title\": \"SlashEngine font\"")
    # The UI example's font settings and scene, which must stay valid and canonical. Its scene
    # names a font file the example writes when it runs, so only its form is checked here.
    set(ui_example ${PROJECT_SOURCE_DIR}/examples/ui-and-text)
    add_test(NAME cli_scene_validate_font
        COMMAND slash-cli scene validate ${ui_example}/fonts/title.font.json)
    set_tests_properties(cli_scene_validate_font PROPERTIES
        PASS_REGULAR_EXPRESSION "{\"valid\":true}")
    add_test(NAME cli_scene_format_font
        COMMAND slash-cli scene format --check ${ui_example}/fonts/title.font.json)
    set_tests_properties(cli_scene_format_font PROPERTIES
        PASS_REGULAR_EXPRESSION "{\"canonical\":true}")
    add_test(NAME cli_scene_format_ui
        COMMAND slash-cli scene format --check ${ui_example}/main.scene.json)
    set_tests_properties(cli_scene_format_ui PROPERTIES
        PASS_REGULAR_EXPRESSION "{\"canonical\":true}")
    add_test(NAME cli_scene_validate_invalid_font
        COMMAND slash-cli scene validate ${scenes}/invalid.font.json)
    set_tests_properties(cli_scene_validate_invalid_font PROPERTIES
        PASS_REGULAR_EXPRESSION "\"message\":\"expected a .ttf or .otf file\",\"path\":\"/font\"")
    # Scenes: controls must lay out as written.
    add_test(NAME cli_scene_validate_invalid_ui
        COMMAND slash-cli scene validate ${scenes}/invalid_ui.scene.json
        WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(cli_scene_validate_invalid_ui PROPERTIES
        PASS_REGULAR_EXPRESSION "\"message\":\"a control can't be its own child\",\"path\":\"/entities/panel/components/Widget/children/1\"}.*\"path\":\"/entities/hint/components/Widget/theme_colors/font_colour\"")

    add_test(NAME cli_schema_theme COMMAND slash-cli schema theme)
    set_tests_properties(cli_schema_theme PROPERTIES
        PASS_REGULAR_EXPRESSION "\"title\": \"SlashEngine theme\"")
    # The containers example's theme and scene, which must stay valid and canonical. Its scene
    # names textures the example writes when it runs, so only its form is checked here.
    set(containers_example ${PROJECT_SOURCE_DIR}/examples/ui-containers)
    add_test(NAME cli_scene_validate_theme
        COMMAND slash-cli scene validate ${containers_example}/ui/game.theme.json)
    set_tests_properties(cli_scene_validate_theme PROPERTIES
        PASS_REGULAR_EXPRESSION "{\"types\":8,\"valid\":true}")
    add_test(NAME cli_scene_format_theme
        COMMAND slash-cli scene format --check ${containers_example}/ui/game.theme.json)
    set_tests_properties(cli_scene_format_theme PROPERTIES
        PASS_REGULAR_EXPRESSION "{\"canonical\":true}")
    add_test(NAME cli_scene_format_ui_containers
        COMMAND slash-cli scene format --check ${containers_example}/main.scene.json)
    set_tests_properties(cli_scene_format_ui_containers PROPERTIES
        PASS_REGULAR_EXPRESSION "{\"canonical\":true}")
    add_test(NAME cli_scene_validate_invalid_theme
        COMMAND slash-cli scene validate ${scenes}/invalid.theme.json)
    set_tests_properties(cli_scene_validate_invalid_theme PROPERTIES
        PASS_REGULAR_EXPRESSION "\"message\":\"Label has no colors item \\\\\"font_colour\\\\\"; did you mean \\\\\"font_color\\\\\"[?]\",\"path\":\"/types/Label/colors/font_colour\"")

    add_test(NAME cli_schema_audio COMMAND slash-cli schema audio)
    set_tests_properties(cli_schema_audio PROPERTIES
        PASS_REGULAR_EXPRESSION "\"title\": \"SlashEngine audio stream\"")
    add_test(NAME cli_schema_bus_layout COMMAND slash-cli schema bus_layout)
    set_tests_properties(cli_schema_bus_layout PROPERTIES
        PASS_REGULAR_EXPRESSION "\"title\": \"SlashEngine bus layout\"")
    # The audio example's bus layout and randomizer, which must stay valid and canonical.
    set(audio_example ${PROJECT_SOURCE_DIR}/examples/audio)
    add_test(NAME cli_scene_validate_bus_layout
        COMMAND slash-cli scene validate ${audio_example}/audio/default.bus_layout.json)
    set_tests_properties(cli_scene_validate_bus_layout PROPERTIES
        PASS_REGULAR_EXPRESSION "{\"buses\":3,\"valid\":true}")
    add_test(NAME cli_scene_format_bus_layout
        COMMAND slash-cli scene format --check ${audio_example}/audio/default.bus_layout.json)
    set_tests_properties(cli_scene_format_bus_layout PROPERTIES
        PASS_REGULAR_EXPRESSION "{\"canonical\":true}")
    add_test(NAME cli_scene_validate_audio_stream
        COMMAND slash-cli scene validate ${audio_example}/audio/steps.audio.json)
    set_tests_properties(cli_scene_validate_audio_stream PROPERTIES
        PASS_REGULAR_EXPRESSION "{\"valid\":true}")
    add_test(NAME cli_scene_format_audio_stream
        COMMAND slash-cli scene format --check ${audio_example}/audio/steps.audio.json)
    set_tests_properties(cli_scene_format_audio_stream PROPERTIES
        PASS_REGULAR_EXPRESSION "{\"canonical\":true}")
    add_test(NAME cli_scene_format_audio_scene
        COMMAND slash-cli scene format --check ${audio_example}/main.scene.json)
    set_tests_properties(cli_scene_format_audio_scene PROPERTIES
        PASS_REGULAR_EXPRESSION "{\"canonical\":true}")
    add_test(NAME cli_scene_validate_invalid_bus_layout
        COMMAND slash-cli scene validate ${scenes}/invalid.bus_layout.json)
    set_tests_properties(cli_scene_validate_invalid_bus_layout PROPERTIES
        PASS_REGULAR_EXPRESSION "got \\\\\"revreb\\\\\"; did you mean \\\\\"reverb\\\\\"[?]\",\"path\":\"/buses/1/effects/0/type\"")

    add_test(NAME cli_schema_storyboard COMMAND slash-cli schema storyboard)
    set_tests_properties(cli_schema_storyboard PROPERTIES
        PASS_REGULAR_EXPRESSION "\"title\": \"SlashEngine storyboard file\"")

    # On a copy: a call records the project's history, which must not land in the source tree.
    set(storyboard_game ${CMAKE_CURRENT_BINARY_DIR}/storyboard_game)
    add_test(NAME cli_storyboard_copy
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${scenes}/game ${storyboard_game})
    set_tests_properties(cli_storyboard_copy PROPERTIES FIXTURES_SETUP storyboard_game)
    add_test(NAME cli_storyboard_query COMMAND slash-cli call storyboard.query
        "{\"linked\": \"prefabs/marker.prefab.json\"}" --project ${storyboard_game})
    set_tests_properties(cli_storyboard_query PROPERTIES
        FIXTURES_REQUIRED storyboard_game
        PASS_REGULAR_EXPRESSION "\"id\":\"place/landing_pad\",\"version\":\"[0-9a-f]+\"")

    add_test(NAME cli_scene_validate_invalid
        COMMAND slash-cli scene validate ${scenes}/invalid.scene.json)
    set_tests_properties(cli_scene_validate_invalid PROPERTIES
        PASS_REGULAR_EXPRESSION "did you mean \\\\\"Transform3D\\\\\"")

    add_test(NAME cli_scene_format_check
        COMMAND slash-cli scene format --check ${scenes}/basic.scene.json)
    set_tests_properties(cli_scene_format_check PROPERTIES
        PASS_REGULAR_EXPRESSION "{\"canonical\":true}")

    # Load a scene, tick it headless, save it, and check the saved file matches the original.
    add_test(NAME cli_run_scene_save
        COMMAND slash-cli run --headless --ticks 10 --scene ${scenes}/basic.scene.json
            --save ${CMAKE_CURRENT_BINARY_DIR}/roundtrip.scene.json)
    set_tests_properties(cli_run_scene_save PROPERTIES
        PASS_REGULAR_EXPRESSION "\"entities\":3"
        FIXTURES_SETUP roundtrip_scene)
    add_test(NAME cli_run_scene_roundtrip
        COMMAND ${CMAKE_COMMAND} -E compare_files
            ${scenes}/basic.scene.json ${CMAKE_CURRENT_BINARY_DIR}/roundtrip.scene.json)
    set_tests_properties(cli_run_scene_roundtrip PROPERTIES FIXTURES_REQUIRED roundtrip_scene)

    # Record a headless run into a project, check the file, then play it back to the same end.
    set(replay_project ${CMAKE_CURRENT_BINARY_DIR}/cli_replay_project)
    add_test(NAME cli_run_record
        COMMAND slash-cli run --headless --ticks 90 --scene ${scenes}/basic.scene.json
            --project ${replay_project} --record ${replay_project}/runs/basic.replay.json)
    set_tests_properties(cli_run_record PROPERTIES
        PASS_REGULAR_EXPRESSION "\"replay\":{\"commands\":0,\"inputs\":0,\"path\":\"runs/basic.replay.json\",\"ticks\":90}"
        FIXTURES_SETUP recorded_run)
    add_test(NAME cli_scene_validate_replay
        COMMAND slash-cli scene validate ${replay_project}/runs/basic.replay.json)
    set_tests_properties(cli_scene_validate_replay PROPERTIES
        PASS_REGULAR_EXPRESSION "{\"ticks\":90,\"valid\":true}"
        FIXTURES_REQUIRED recorded_run)
    add_test(NAME cli_scene_format_replay
        COMMAND slash-cli scene format --check ${replay_project}/runs/basic.replay.json)
    set_tests_properties(cli_scene_format_replay PROPERTIES
        PASS_REGULAR_EXPRESSION "{\"canonical\":true}"
        FIXTURES_REQUIRED recorded_run)
    add_test(NAME cli_call_replay_run
        COMMAND slash-cli call replay.run "{\"path\":\"runs/basic.replay.json\"}"
            --project ${replay_project})
    set_tests_properties(cli_call_replay_run PROPERTIES
        PASS_REGULAR_EXPRESSION "{\"end\":90,\"matched\":true,\"start\":0,\"tick\":90}"
        FIXTURES_REQUIRED recorded_run)
    # A path relative to the current folder, whose folder doesn't exist yet.
    add_test(NAME cli_run_record_relative
        COMMAND slash-cli run --headless --ticks 3 --record runs/relative.replay.json
        WORKING_DIRECTORY ${replay_project})
    set_tests_properties(cli_run_record_relative PROPERTIES
        PASS_REGULAR_EXPRESSION "\"path\":\"runs/relative.replay.json\""
        FIXTURES_REQUIRED recorded_run)
    add_test(NAME cli_run_record_outside_project
        COMMAND slash-cli run --headless --ticks 1 --record ../outside.replay.json)
    set_tests_properties(cli_run_record_outside_project PROPERTIES WILL_FAIL TRUE)
    add_test(NAME cli_schema_replay COMMAND slash-cli schema replay)
    set_tests_properties(cli_schema_replay PROPERTIES
        PASS_REGULAR_EXPRESSION "\"title\": \"SlashEngine replay\"")
    add_test(NAME cli_schema_test COMMAND slash-cli schema test)
    set_tests_properties(cli_schema_test PROPERTIES
        PASS_REGULAR_EXPRESSION "\"title\": \"SlashEngine tests\"")

    # slash-cli test prints only the checks that failed, and exits 1 when one did.
    add_test(NAME cli_test_failed
        COMMAND slash-cli test failing.test.json --project ${scenes})
    set_tests_properties(cli_test_failed PROPERTIES
        PASS_REGULAR_EXPRESSION "\"message\":\"expected 2, got 1\",\"path\":\"/tests/one_tick/steps/0/expect/tick\"")
    add_test(NAME cli_test_failed_exit COMMAND slash-cli test failing.test.json --project ${scenes})
    set_tests_properties(cli_test_failed_exit PROPERTIES WILL_FAIL TRUE)
    add_test(NAME cli_test_validate COMMAND slash-cli scene validate ${scenes}/failing.test.json)
    set_tests_properties(cli_test_validate PROPERTIES
        PASS_REGULAR_EXPRESSION "{\"tests\":1,\"valid\":true}")

    # One-shot engine commands.
    add_test(NAME cli_call_describe COMMAND slash-cli call engine.describe)
    set_tests_properties(cli_call_describe PROPERTIES
        PASS_REGULAR_EXPRESSION "\"name\":\"SlashEngine\"")

    add_test(NAME cli_call_unknown_command COMMAND slash-cli call world.qurey)
    set_tests_properties(cli_call_unknown_command PROPERTIES WILL_FAIL TRUE)

    # Create a scene with one batch call, save it, then check the file.
    set(call_project ${CMAKE_CURRENT_BINARY_DIR}/call_project)
    add_test(NAME cli_call_clean COMMAND ${CMAKE_COMMAND} -E rm -rf ${call_project})
    set_tests_properties(cli_call_clean PROPERTIES FIXTURES_SETUP call_clean)
    add_test(NAME cli_call_batch_save
        COMMAND slash-cli call batch
            "{\"commands\":[{\"command\":\"entity.create\",\"params\":{\"id\":\"player\",\"components\":{\"Transform2D\":{\"position\":[64,32]}}}},{\"command\":\"entity.create\",\"params\":{\"id\":\"enemy\"}}]}"
            --project ${call_project} --scene levels/one.scene.json --save)
    set_tests_properties(cli_call_batch_save PROPERTIES
        FIXTURES_REQUIRED call_clean
        FIXTURES_SETUP call_saved
        PASS_REGULAR_EXPRESSION "{\"id\":\"enemy\"}")
    add_test(NAME cli_call_saved_scene_valid
        COMMAND slash-cli scene validate ${call_project}/levels/one.scene.json)
    set_tests_properties(cli_call_saved_scene_valid PROPERTIES
        FIXTURES_REQUIRED call_saved
        PASS_REGULAR_EXPRESSION "{\"entities\":2,\"valid\":true}")

    # JSON-RPC and MCP over stdio.
    set(run_stdio ${CMAKE_CURRENT_SOURCE_DIR}/run_stdio.cmake)
    add_test(NAME cli_rpc_stdio
        COMMAND ${CMAKE_COMMAND} -DPROGRAM=$<TARGET_FILE:slash-cli> -DARGS=rpc
            -DINPUT=${scenes}/rpc_session.jsonl -DEXPECT=${scenes}/rpc_session.expected
            -DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}/rpc_project -P ${run_stdio})
    add_test(NAME mcp_stdio
        COMMAND ${CMAKE_COMMAND} -DPROGRAM=$<TARGET_FILE:slash-mcp>
            "-DARGS=--project|.|--scene|main.scene.json"
            -DINPUT=${scenes}/mcp_session.jsonl -DEXPECT=${scenes}/mcp_session.expected
            -DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}/mcp_project -P ${run_stdio})
    set_tests_properties(mcp_stdio PROPERTIES FIXTURES_SETUP mcp_saved)
    add_test(NAME mcp_saved_scene_valid
        COMMAND slash-cli scene validate ${CMAKE_CURRENT_BINARY_DIR}/mcp_project/main.scene.json)
    set_tests_properties(mcp_saved_scene_valid PROPERTIES
        FIXTURES_REQUIRED mcp_saved
        PASS_REGULAR_EXPRESSION "{\"entities\":1,\"valid\":true}")

    # slash-mcp --live with no game running answers with the reason instead of hanging.
    add_test(NAME mcp_live_offline
        COMMAND ${CMAKE_COMMAND} -DPROGRAM=$<TARGET_FILE:slash-mcp> "-DARGS=--live|--project|."
            -DINPUT=${scenes}/mcp_live_offline.jsonl -DEXPECT=${scenes}/mcp_live_offline.expected
            -DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}/live_project -P ${run_stdio})

    # An agent's session through slash-cli rpc, then work restore and work video.
    add_test(NAME cli_work
        COMMAND ${CMAKE_COMMAND} -DCLI=$<TARGET_FILE:slash-cli>
            -DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}/cli_work_project
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cli_work.cmake)

    # The wayland-scanner Linux exports run through slash-cli and slash-mcp is Wayland 1.18's.
    if(TARGET slash_wayland_scanner)
        add_test(NAME cli_wayland_scanner_version COMMAND slash-cli wayland-scanner --version)
        set_tests_properties(cli_wayland_scanner_version PROPERTIES
            PASS_REGULAR_EXPRESSION "wayland-scanner 1[.]18[.]0")
        foreach(program slash-cli slash-mcp)
            add_test(NAME ${program}_wayland_scanner_code
                COMMAND ${CMAKE_COMMAND} -DPROGRAM=$<TARGET_FILE:${program}>
                    -DDATA=${scenes}/wayland
                    -DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}/wayland_${program}
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/check_wayland_scanner.cmake)
        endforeach()
    endif()

    # A headless run can serve its world over HTTP while it ticks.
    add_test(NAME cli_run_serve
        COMMAND slash-cli run --headless --ticks 30 --serve
            --project ${CMAKE_CURRENT_BINARY_DIR}/serve_project)
    set_tests_properties(cli_run_serve PROPERTIES
        PASS_REGULAR_EXPRESSION "\"url\":\"http://127\\.0\\.0\\.1:[0-9]+\"")
    add_test(NAME cli_run_port_needs_serve COMMAND slash-cli run --headless --ticks 1 --port 0)
    set_tests_properties(cli_run_port_needs_serve PROPERTIES WILL_FAIL TRUE)

    # Game projects and the game runtime.
    add_test(NAME cli_schema_project COMMAND slash-cli schema project)
    set_tests_properties(cli_schema_project PROPERTIES
        PASS_REGULAR_EXPRESSION "\"title\": \"SlashEngine project\"")
    add_test(NAME cli_project_validate COMMAND slash-cli project validate ${scenes}/game)
    set_tests_properties(cli_project_validate PROPERTIES PASS_REGULAR_EXPRESSION "{\"valid\":true}")
    add_test(NAME cli_schema_presets COMMAND slash-cli schema presets)
    set_tests_properties(cli_schema_presets PROPERTIES
        PASS_REGULAR_EXPRESSION "\"title\": \"SlashEngine export presets\"")
    # project validate checks export_presets.json too, and says where secrets go.
    add_test(NAME cli_project_validate_presets
        COMMAND slash-cli project validate ${scenes}/broken_presets)
    set_tests_properties(cli_project_validate_presets PROPERTIES
        PASS_REGULAR_EXPRESSION "\"file\":\"export_presets\\.json\",\"message\":\"unknown platform.*did you mean \\\\\"web\\\\\".*\"message\":\"secrets are read from environment variables")
    add_test(NAME game_headless
        COMMAND slash-game --headless --ticks 30 --data ${scenes}/game)
    set_tests_properties(game_headless PROPERTIES
        PASS_REGULAR_EXPRESSION "\"entities\":3,\"headless\":true,.*\"ticks\":30}")
    add_test(NAME game_headless_needs_ticks COMMAND slash-game --headless --data ${scenes}/game)
    set_tests_properties(game_headless_needs_ticks PROPERTIES WILL_FAIL TRUE)

    # export checks its arguments and the project before building anything.
    add_test(NAME cli_export_unknown_platform COMMAND slash-cli export macso)
    set_tests_properties(cli_export_unknown_platform PROPERTIES
        PASS_REGULAR_EXPRESSION "did you mean \\\\\"macos\\\\\"")
    add_test(NAME cli_export_unknown_preset
        COMMAND slash-cli export web-relase --project ${scenes}/game)
    set_tests_properties(cli_export_unknown_preset PROPERTIES
        PASS_REGULAR_EXPRESSION "did you mean \\\\\"web-release\\\\\"")
    if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
        set(host_platform macos)
    elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Windows")
        set(host_platform windows)
    else()
        set(host_platform linux)
    endif()
    set(broken_game ${CMAKE_CURRENT_BINARY_DIR}/broken_game)
    add_test(NAME cli_export_copy_broken
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${scenes}/broken_game ${broken_game})
    set_tests_properties(cli_export_copy_broken PROPERTIES FIXTURES_SETUP broken_game)
    add_test(NAME cli_export_invalid_scene
        COMMAND slash-cli export ${host_platform} --project ${broken_game})
    set_tests_properties(cli_export_invalid_scene PROPERTIES
        FIXTURES_REQUIRED broken_game
        PASS_REGULAR_EXPRESSION "\"file\":\"scenes/main\\.scene\\.json\".*\"step\":\"validate\"")
    add_test(NAME cli_export_invalid_prefab
        COMMAND slash-cli export ${host_platform} --project ${broken_game})
    set_tests_properties(cli_export_invalid_prefab PROPERTIES
        FIXTURES_REQUIRED broken_game
        PASS_REGULAR_EXPRESSION "\"file\":\"prefabs/bad\\.prefab\\.json\",\"message\":\"expected array, got string\",\"path\":\"/components/Transform2D/scale\"")
    # A folder export didn't make is never replaced.
    add_test(NAME cli_export_keeps_other_folders
        COMMAND slash-cli export ${host_platform} --project ${broken_game} --out ${broken_game}/scenes)
    set_tests_properties(cli_export_keeps_other_folders PROPERTIES
        FIXTURES_REQUIRED broken_game
        PASS_REGULAR_EXPRESSION "was not made by slash-cli export")

    # init writes the agent configs and a valid empty scene, and keeps existing files.
    set(init_project ${CMAKE_CURRENT_BINARY_DIR}/init_project)
    add_test(NAME cli_init COMMAND slash-cli init ${init_project} --force)
    set_tests_properties(cli_init PROPERTIES
        FIXTURES_SETUP init_project
        PASS_REGULAR_EXPRESSION "\"\\.codex/config\\.toml\"")
    add_test(NAME cli_init_keeps_files COMMAND slash-cli init ${init_project})
    set_tests_properties(cli_init_keeps_files PROPERTIES
        FIXTURES_REQUIRED init_project
        PASS_REGULAR_EXPRESSION "\"created\":\\[\\],\"skipped\":\\[\"project\\.json\",\"AGENTS\\.md\".*\"\\.gitignore\"\\]")
    # An existing .gitignore gains the lines it lacks instead of being replaced.
    add_test(NAME cli_init_gitignore_copy
        COMMAND ${CMAKE_COMMAND} -E copy ${scenes}/existing.gitignore ${init_project}/.gitignore)
    set_tests_properties(cli_init_gitignore_copy PROPERTIES
        DEPENDS cli_init_keeps_files
        FIXTURES_REQUIRED init_project
        FIXTURES_SETUP init_gitignore)
    add_test(NAME cli_init_gitignore_updated COMMAND slash-cli init ${init_project})
    set_tests_properties(cli_init_gitignore_updated PROPERTIES
        FIXTURES_REQUIRED init_gitignore
        PASS_REGULAR_EXPRESSION "\"updated\":\\[\"\\.gitignore\"\\]")
    add_test(NAME cli_init_gitignore_lines COMMAND ${CMAKE_COMMAND} -E cat ${init_project}/.gitignore)
    set_tests_properties(cli_init_gitignore_lines PROPERTIES
        DEPENDS cli_init_gitignore_updated
        FIXTURES_REQUIRED init_gitignore
        PASS_REGULAR_EXPRESSION "^build/\n\\.slash/\n\\.agents/mcp_config\\.json\n$")
    add_test(NAME cli_init_workflow
        COMMAND ${CMAKE_COMMAND} -E cat ${init_project}/.github/workflows/export.yml)
    set_tests_properties(cli_init_workflow PROPERTIES
        FIXTURES_REQUIRED init_project
        PASS_REGULAR_EXPRESSION "SLASHENGINE_REF: ([0-9a-f]+|v[0-9.]+)\n")
    # opencode's project config, and the entries Hermes Agent and OpenClaw take in their user
    # configs, which name the project in full since those agents start servers anywhere.
    add_test(NAME cli_init_opencode COMMAND ${CMAKE_COMMAND} -E cat ${init_project}/opencode.json)
    set_tests_properties(cli_init_opencode PROPERTIES
        FIXTURES_REQUIRED init_project
        PASS_REGULAR_EXPRESSION "\"mcp\": {\n    \"slashengine\": {\n      \"command\": \\[\"slash-mcp\", \"--project\", \"\\.\", \"--scene\", \"scenes/main\\.scene\\.json\"\\],\n      \"type\": \"local\"")
    add_test(NAME cli_init_openclaw
        COMMAND ${CMAKE_COMMAND} -E cat ${init_project}/.slash/agents/openclaw.json)
    set_tests_properties(cli_init_openclaw PROPERTIES
        FIXTURES_REQUIRED init_project
        PASS_REGULAR_EXPRESSION "^{\"args\":\\[\"--project\",\"[^\"]*init_project\",\"--scene\",\"scenes/main\\.scene\\.json\"\\],\"command\":\"slash-mcp\"}")
    # Antigravity's workspace config names the project in full, so .gitignore leaves it out, and
    # its skills folder gets the same skill as Claude Code's.
    add_test(NAME cli_init_antigravity
        COMMAND ${CMAKE_COMMAND} -E cat ${init_project}/.agents/mcp_config.json)
    set_tests_properties(cli_init_antigravity PROPERTIES
        FIXTURES_REQUIRED init_project
        PASS_REGULAR_EXPRESSION "\"mcpServers\": {\n    \"slashengine\": {\n      \"args\": \\[\"--project\", \"[^\"]*init_project\", \"--scene\", \"scenes/main\\.scene\\.json\"\\],\n      \"command\": \"slash-mcp\"")
    add_test(NAME cli_init_antigravity_skill
        COMMAND ${CMAKE_COMMAND} -E cat ${init_project}/.agents/skills/slashengine/SKILL.md)
    set_tests_properties(cli_init_antigravity_skill PROPERTIES
        FIXTURES_REQUIRED init_project
        PASS_REGULAR_EXPRESSION "^---\nname: slashengine\n")
    add_test(NAME cli_init_hermes
        COMMAND ${CMAKE_COMMAND} -E cat ${init_project}/.slash/agents/hermes.yaml)
    set_tests_properties(cli_init_hermes PROPERTIES
        FIXTURES_REQUIRED init_project
        PASS_REGULAR_EXPRESSION "mcp_servers:\n  slashengine:\n    command: \"slash-mcp\"\n    args: \\[\"--project\", \"[^\"]*init_project\", \"--scene\", \"scenes/main\\.scene\\.json\"\\]\n")
    add_test(NAME cli_init_scene_valid
        COMMAND slash-cli scene validate ${init_project}/scenes/main.scene.json)
    set_tests_properties(cli_init_scene_valid PROPERTIES
        FIXTURES_REQUIRED init_project
        PASS_REGULAR_EXPRESSION "{\"entities\":0,\"valid\":true}")
    # The starter storyboard passes its own checks.
    add_test(NAME cli_init_project_valid COMMAND slash-cli project validate ${init_project})
    set_tests_properties(cli_init_project_valid PROPERTIES
        FIXTURES_REQUIRED init_project
        PASS_REGULAR_EXPRESSION "^{\"valid\":true}")
    # Its starter test passes.
    add_test(NAME cli_init_tests_pass COMMAND slash-cli test --project ${init_project})
    set_tests_properties(cli_init_tests_pass PROPERTIES
        FIXTURES_REQUIRED init_project
        PASS_REGULAR_EXPRESSION "^{\"failed\":\\[\\],\"passed\":1,\"tests\":1}")
    # The benchmark's tasks still do what they say, and cost no more than bench/baseline.json.
    # After a change that makes them cheaper or dearer on purpose, run
    # slash-cli bench --baseline bench/baseline.json --update and commit the file.
    add_test(NAME cli_bench
        COMMAND slash-cli bench --tasks ${PROJECT_SOURCE_DIR}/bench/tasks
            --work ${CMAKE_CURRENT_BINARY_DIR}/bench
            --baseline ${PROJECT_SOURCE_DIR}/bench/baseline.json)
    add_test(NAME cli_schema_bench COMMAND slash-cli schema bench)
    set_tests_properties(cli_schema_bench PROPERTIES
        PASS_REGULAR_EXPRESSION "\"title\": \"SlashEngine benchmark task\"")
    # Every component, field, command and param the tools register has a description, so the
    # reference slash-cli docs writes has no holes. It prints what lacks one.
    add_test(NAME cli_docs_strict
        COMMAND slash-cli docs --strict --out ${CMAKE_CURRENT_BINARY_DIR}/api-docs)

    # slash-cli history: snapshot, change, restore and read the log in a project of its own.
    add_test(NAME cli_history
        COMMAND ${CMAKE_COMMAND} -DCLI=$<TARGET_FILE:slash-cli>
            -DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}/history_project
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cli_history.cmake)
endif()

# No test writes the person's own ~/.slash (the machine's history ID): SLASH_HOME points into the
# build tree for every test here.
get_property(slash_home_tests DIRECTORY PROPERTY TESTS)
if(slash_home_tests)
    set_property(TEST ${slash_home_tests} APPEND PROPERTY ENVIRONMENT
        "SLASH_HOME=${CMAKE_BINARY_DIR}/slash-home")
endif()
