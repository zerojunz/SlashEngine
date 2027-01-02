
#include "init.hpp"

#include "slash/accessibility/accessibility.hpp"
#include "slash/ai/commands.hpp"
#include "slash/ai/config.hpp"
#include "slash/ai/world.hpp"
#include "slash/animation/animation.hpp"
#include "slash/animation/tree.hpp"
#include "slash/audio/audio.hpp"
#include "slash/autopilot/agent.hpp"
#include "slash/autopilot/bridge.hpp"
#include "slash/bench/bench.hpp"
#include "slash/bench/runtime.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/canvas/gpu_particles.hpp"
#include "slash/canvas/material.hpp"
#include "slash/canvas/sprite_frames.hpp"
#include "slash/canvas/tilemap.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/history.hpp"
#include "slash/command/reference.hpp"
#include "slash/command/replay.hpp"
#include "slash/command/rpc.hpp"
#include "slash/command/session.hpp"
#include "slash/command/test.hpp"
#include "slash/command/work.hpp"
#include "slash/core/json.hpp"
#include "slash/core/log.hpp"
#include "slash/core/version.hpp"
#include "slash/debug/overlay.hpp"
#include "slash/debug/watch_view.hpp"
#include "slash/editor/editor.hpp"
#include "slash/exporter/commands.hpp"
#include "slash/exporter/data.hpp"
#include "slash/exporter/export.hpp"
#include "slash/exporter/gameplay.hpp"
#include "slash/exporter/icons.hpp"
#include "slash/exporter/presets.hpp"
#include "slash/exporter/publish.hpp"
#include "slash/exporter/sdk.hpp"
#include "slash/exporter/toolchains.hpp"
#include "slash/gameplay/host.hpp"
#include "slash/history/recorder.hpp"
#include "slash/history/server.hpp"
#include "slash/importer/commands.hpp"
#include "slash/importer/import.hpp"
#include "slash/input/sdl.hpp"
#include "slash/l10n/translation.hpp"
#include "slash/library/commands.hpp"
#include "slash/library/team.hpp"
#include "slash/navigation/navigation.hpp"
#include "slash/npc/abilities.hpp"
#include "slash/npc/npc.hpp"
#include "slash/npc/story.hpp"
#include "slash/physics2d/ragdoll.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/platform.hpp"
#include "slash/platform/process.hpp"
#include "slash/platform/run.hpp"
#include "slash/procedural/pcg.hpp"
#include "slash/procedural/scatter.hpp"
#include "slash/procedural/texture.hpp"
#include "slash/render/device.hpp"
#include "slash/runtime/gameplay.hpp"
#include "slash/runtime/icon.hpp"
#include "slash/runtime/plugins.hpp"
#include "slash/runtime/project.hpp"
#include "slash/scene3d/blend.hpp"
#include "slash/scene3d/character.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/gridmap.hpp"
#include "slash/scene3d/lightmap.hpp"
#include "slash/scene3d/material.hpp"
#include "slash/scene3d/pipeline.hpp"
#include "slash/scene3d/recipe.hpp"
#include "slash/scene3d/scene3d.hpp"
#include "slash/scene3d/standard_head.hpp"
#include "slash/scene3d/voxel_gi.hpp"
#include "slash/server/attach.hpp"
#include "slash/server/server.hpp"
#include "slash/server/watch.hpp"
#include "slash/shader_compiler/shader_compiler.hpp"
#include "slash/soundtrack/commands.hpp"
#include "slash/soundtrack/score.hpp"
#include "slash/storyboard/storyboard.hpp"
#include "slash/text/text.hpp"
#include "slash/ui/ui.hpp"
#include "slash/video/commands.hpp"
#include "slash/world/aliases.hpp"
#include "slash/world/character.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/creature.hpp"
#include "slash/world/damage.hpp"
#include "slash/world/face.hpp"
#include "slash/world/fluid.hpp"
#include "slash/world/foliage.hpp"
#include "slash/world/grains.hpp"
#include "slash/world/hair.hpp"
#include "slash/world/physics_material.hpp"
#include "slash/world/ragdoll.hpp"
#include "slash/world/scene.hpp"
#include "slash/world/shapes.hpp"
#include "slash/world/vehicle.hpp"
#include "slash/world/vfx.hpp"
#include "slash/world/water.hpp"
#include "slash/world/world.hpp"
#include "slash/xr/openxr.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

namespace json = slash::json;
namespace world = slash::world;
namespace command = slash::command;

constexpr int kExitOk = 0;
constexpr int kExitFailure = 1;
constexpr int kExitUsage = 2;
constexpr std::uint64_t kAssetPollTicks = 15;
constexpr slash::Vec2 kEditorHeadlessWindow{1280.0F, 720.0F};

constexpr std::array<std::string_view, 2> kUsageParts = {
    R"(slash-cli: the SlashEngine command-line tool

Usage:
  slash-cli version                  Print the engine version
  slash-cli run [options]            Start the engine and tick it
      --headless                     Run with no window or GPU
      --ticks <n>                    Stop after n fixed ticks (required with --headless)
      --hz <rate>                    Fixed tick rate in Hz (default 60)
      --vsync <mode>                 disabled, enabled (default), adaptive or mailbox
      --max-fps <n>                  Frames per second at most; 0 (default) means no cap
      --driver <name>                auto (default), vulkan, metal, d3d12, opengl, opengl_es
                                     or null
      --scene <file>                 Load a .scene.json file before the first tick
      --save <file>                  Save the scene to this file after the last tick
      --record <file>                Record the run to a .replay.json file in the project,
                                     for replay.run
      --record-warmup <file>         Add the GPU pipelines the run made to a .warmup.json
                                     file in the project, for rendering.warm_up
      --debug-overlay                Show the debug panel (F3 shows and hides it)
      --debug-collisions             Draw collision shapes over the world
      --serve                        Serve the running game over HTTP (see serve)
      --port <n>                     Port for --serve (default: any free port)
      --token <token>                Bearer token for --serve (default: random)
      --project <dir>                Project folder for --serve and --record (default ".")
      --autopilot                    Connect to Autopilot's agent service, which plays the
                                     game (ticks keep to real time, so --ticks may be left out)
      --autopilot-run <kind>         Ask it for a run, then exit with the run's code (0 passed,
                                     2 bugs or denied, 3 inconclusive, 1 error): verify, goal,
                                     explore or auto
      --autopilot-prompt <text>      The claim to verify, goal to reach, brief to explore by
                                     or prompt for auto
      --autopilot-minutes <n>        How long an explore run plays, or a run's time limit
      --autopilot-url <url>          Its address (default: AUTOPILOT_PLAYTEST_URL, the one
                                     `autopilot serve` announces, else
                                     ws://127.0.0.1:8765/v1/bridge)
      --autopilot-token <token>      Bearer token (default: AUTOPILOT_PLAYTEST_TOKEN)
      --autopilot-report-dir <dir>   Where result.json and the report go (default
                                     .slash/autopilot/<time> in the project)
      --autopilot-connect-timeout <s>  Seconds to wait for it to take the run (default 120)
      --autopilot-stay-open          Keep running after the run's result
      --autopilot-share              Share the run's data with Autopilot's developers
      --autopilot-no-media           Send it no pictures of the game
      --autopilot-agent <role>       Play the run with SlashEngine's own agent instead, on a
                                     role or provider from providers.json (no Autopilot
                                     install or account needed)
      --autopilot-turns <n>          The agent's turns at most (default 60)
  slash-cli edit [<scene>] [options] Open the editor: the game in a viewport, the scene's
                                     entities, an inspector for every field, a console and
                                     command bar, and Play, Stop, Step, Undo, Redo and Save.
                                     Takes run's options; --headless --ticks <n> runs it with
                                     no window and prints editor.state
      --attach [<session>]           Open it on a session already running in the project
                                     (an agent's slash-mcp, serve or run --serve), the newest
                                     when none is named: you and the agent edit one world
  slash-cli scene validate <file>    Check a scene, prefab, model or any file `schema` names
                                     by its suffix (.frames.json, .tileset.json, .npc.json,
                                     .pcg.json, .vfx.json and the rest); lists every error
  slash-cli scene format <file>      Rewrite one of those files in canonical form (not a
                                     .gltf, .glb, .obj, .fbx or .blend model)
      --check                        Only report whether it is canonical; change nothing
  slash-cli schema <name>            Print a JSON Schema: scene, prefab, frames, material,
                                     particles, animation (.anim.json), animtree, tileset,
                                     font, theme, audio, bus_layout, navmesh, navmesh2d, npc,
                                     quest, dialogue, blocks, lightmap, voxel_light
                                     (.voxellight.json), model, standard_material, texture,
                                     scatter, pcg, physics_material, ragdoll, foliage, groom,
                                     damage, character, face, creature, vehicle, vfx, fluid,
                                     grains, water, pipeline, abilities, replay, test, score (each its
                                     .<name>.json file),
                                     storyboard, project (project.json), presets
                                     (export_presets.json), sdk (sdk.json), plugin
                                     (.plugin.json), providers (providers.json) or bench (a
                                     benchmark task's task.json)
  slash-cli project validate [dir]   Check project.json, export_presets.json, providers.json,
                                     plugin files, the project's theme, bus layout,
                                     translations, storyboard and SDK packages; lists
                                     every error
  slash-cli test [path...]           Run the project's .test.json tests headless, or those in
                                     the files and folders given, and print only the checks
                                     that failed; exits 1 if any did
      --project <dir>                Project folder (default ".")
      --test <name>                  Run only the test with this name (repeatable)
  slash-cli bench                    Play the benchmark's standard agent tasks through MCP
                                     and print the calls and estimated tokens each costs;
                                     exits 1 if a task fails or costs more than the baseline
                                     (`slash-cli bench runtime` runs the runtime scenes)
      --tasks <dir>                  Folder of tasks (default "bench/tasks")
      --task <name>                  Run only this task (repeatable)
      --work <dir>                   Where tasks' projects are copied (default "build/bench")
      --baseline <file>              Compare with this baseline file
      --tolerance <fraction>         Tokens allowed above the baseline (default 0.05)
      --update                       Write the numbers to the baseline file instead
      --live <providers.json>        Have a model do each task from its prompt instead, and
                                     report the calls and tokens it took
      --role <name>                  The role or provider in that file (default: its
                                     "default" role, or its only provider)
      --max-turns <n>                Replies the model may take per task (default 20)
)"
    R"(  slash-cli call <command> [params]  Run one engine command and print its result
                                     params is a JSON object, or - to read it from stdin
      --scene <file>                 Open this scene first (or start a new one saved there)
      --save                         Save the scene after the command succeeds
  slash-cli docs                     Write the engine's reference as Markdown from
                                     engine.describe: components, commands and systems,
                                     with a game's own when run on it (--project)
      --out <dir>                    Folder for the pages (default "api-docs")
      --strict                       Exit 1 if a component, field, command or param has no
                                     description
  slash-cli rpc                      Serve engine commands as JSON-RPC 2.0, one message per
                                     line on stdin and stdout
      --scene <file>                 Open this scene first
  slash-cli serve                    Serve engine commands over HTTP on this machine until
                                     stopped: REST at /v1/commands, OpenAPI at
                                     /v1/openapi.json, JSON-RPC at /rpc and MCP at /mcp
      --scene <file>                 Open this scene first
      --port <n>                     Port (default: any free port)
      --token <token>                Bearer token clients must send (default: random)
  slash-cli watch                    Open a window on an agent's session: its world as it
                                     edits it, with what each command touched outlined
      --project <dir>                Project folder (default ".")
      --session <id>                 Which session (default: the newest live one, else the
                                     newest journal)
      --text                         Follow its work journal line by line instead
      --json                         The journal's lines as JSON instead
      --browser                      Open its watch page in the browser instead: frames,
                                     diffs, tests and the summary (a running session only)
      --url                          Print the watch page's link only, to open elsewhere
      --last <n>                     With --text or --json, lines to show first (default 20)
      --once                         Print the last lines and stop
      --driver <name>                The window's graphics driver, as run's
      --headless                     No window: follow, then print a summary (tests)
      --ticks <n>                    Stop after n ticks, 60 a second
  slash-cli work digest              What the project's sessions did, in a dozen lines
      --since <time>                 A duration ("45m", "3h", "2d") or a UTC time (default 3h)
      --session <id>                 One session only
      --json                         The whole digest as JSON
  slash-cli work list                Every session's journal, with its size and whether it runs
  slash-cli work checkpoints         A session's checkpoints: number, time, why, files
      --session <id>                 Which session (default: the newest live one, else newest)
      --json                         As JSON
  slash-cli work compare [<a>] <b>   What changed from checkpoint a (default: the one before b)
                                     to b (default: the last): files and entities, as JSON
  slash-cli work restore <n>         Put the files the session wrote back as they were at
                                     checkpoint n, keeping the project as it is now as a new
                                     checkpoint; refuses while any other session runs
  slash-cli work video --out <file>  The checkpoints' frames as an .ivf video
      --fps <n>                      Checkpoints a second (default 1)
  slash-cli work timeline --out <file.png>  The last 12 checkpoints' frames as one image
  slash-cli work report              One HTML page of a session's work, to share: its plan,
                                     summary, checkpoints and feed, in .slash/work/reports/
      --since <time>                 Only since then (default the whole session)
  slash-cli work pause "<why>"       Pause a running agent's edits: they fail with why, reads
                                     still work (--session <id>: which; default the newest)
  slash-cli work resume              Let it edit again
  slash-cli work note "<text>"       Leave it a note, which its next reply carries
  slash-cli work plan                Print its plan (--json: as JSON)
)",
    R"(  slash-cli history log              The project's history, newest change first, as JSON
      --client <c> --path <p> --entity <id> --since <time> --limit <n> --before <id>   Narrow it
      --snapshots                    List snapshots instead of changes
  slash-cli history show <id>        One change or entry: its commands, world changes and file
                                     diffs (--paths: leave out the values)
  slash-cli history snapshot "<label>"  Keep every tracked file as a snapshot; running sessions'
                                     unsaved edits aren't in it, and each is warned about
  slash-cli history restore <snapshot>  Put its files back, keeping the project as it is now as
                                     "before restoring <label>"; refuses while a session runs
      --path <p>                     Only this path (repeat for more)
      --dry-run                      Say what would change and change nothing
  slash-cli history resolve <file>   Rebuild one file cleanly from history (no conflict markers);
                                     refuses if history still has an open conflict on it or a
                                     live session holds that scene
      --dry-run                      Check what would be written and write nothing
  slash-cli history compact --before <date>
                                     Delete old intermediate objects before <date> (YYYY-MM-DD,
                                     UTC time, or duration), keeping snapshots, recent entries,
                                     open conflicts, and each file's latest version; refuses while
                                     a session runs
      --dry-run                      Report what would be deleted and delete nothing
  slash-cli history serve --dir <folder>
                                     Serve a history store folder over HTTP until stopped
      --host <address>               Where to listen (default 127.0.0.1)
      --port <n>                     Port (default: any free port)
      --token-env <var>              Environment variable holding the bearer token
                                     (default SLASH_HISTORY_TOKEN)
      --token <token>                Bearer token teammates send (default: --token-env,
                                     else random)
  slash-cli init [dir]               Set a project up for Claude Code, Codex, Cursor, opencode,
                                     Antigravity, Hermes Agent and OpenClaw
      --force                        Replace files that already exist
      --mcp-command <cmd>            How agents launch slash-mcp (default "slash-mcp")
  slash-cli import <folder|file>     Convert a Godot 4 project (the folder with project.godot)
                                     or a Unity project (the folder with Assets/) into the
                                     project: scenes, prefabs, sprites, input and settings;
                                     each script becomes a storyboard task. A folder outside
                                     the project is copied in. A game exported with Godot 4
                                     (its .pck file or executable) is unpacked first, and so
                                     is a game built with Unity (its folder, .apk or .ipa),
                                     with AssetRipper (SLASH_ASSETRIPPER, else installed on
                                     first use). An Unreal Engine 5 project (its .uproject
                                     file or folder) is exported by its own Unreal Editor,
                                     run in the background
      --project <dir>                Project folder to import into (default ".")
      --unpack-to <dir>              Also write the Godot or Unity project unpacked from a
                                     game to this folder of the project, and use its assets
                                     there
      --unreal-editor <path>         The Unreal Editor to export with: its UnrealEditor-Cmd
                                     or its engine folder (default SLASH_UNREAL_EDITOR, else
                                     one the Epic Games Launcher installed)
      --dry-run                      Print the report and the files it would write; write
                                     nothing
  slash-cli build                    Compile the project's gameplay C++ (project.json
                                     "gameplay") into the library the tools load; running
                                     tools swap it in, keeping the world
      --check                        Only compile the files changed since the last check
                                     or build and print their errors and warnings with
                                     the compiler's fixes; exit 1 if there are errors
      --project <dir>                Game folder with project.json (default ".")
      --engine <dir>                 Engine sources (default: SLASH_ENGINE_DIR or built in)
  slash-cli export <preset>          Build and sign the game with a preset from
                                     export_presets.json, or with a platform's defaults:
                                     macos, windows, linux, web, android or ios
      --project <dir>                Game folder with project.json (default ".")
      --out <dir>                    Output folder (default: the preset's, else
                                     <project>/build/export/<preset>)
      --debug                        Debug build instead of Release
      --test                         Run the exported game headless afterwards, if possible
      --engine <dir>                 Engine sources (default: SLASH_ENGINE_DIR or built in)
  slash-cli publish <store>          Publish exports to a store: itch (through butler,
                                     with its key in BUTLER_API_KEY), steam (through
                                     steamcmd, signed in as STEAM_USERNAME), epic
                                     (through BuildPatchTool, as the client in
                                     EPIC_CLIENT_ID and EPIC_CLIENT_SECRET) or gog
                                     (through Pipeline Builder, signed in as
                                     GOG_USERNAME with GOG_PASSWORD). Prints the
                                     plan (each build's preset, channel, depot or
                                     artifact, and the upload command) unless --upload
                                     is given
      --preset <name>                A preset or platform to publish; repeat for more
                                     (default: export_presets.json's stores.<store>
                                     channels, depots, artifacts or presets, else
                                     every preset the store takes)
      --upload                       Export each build and upload it; players can see it
      --no-build                     Upload what earlier exports left instead of exporting
      --version <version>            The version the store shows (default: project.json's)
      --project <dir>                Game folder with project.json (default ".")
      --engine <dir>                 Engine sources (default: SLASH_ENGINE_DIR or built in)
  slash-cli sdk add <source>         Add an SDK package (a folder with sdk.json) to
                                     project.json's "sdks", so exports link it: a folder in
                                     the project where it is; any other folder, a built-in
                                     store's package (storekit, play-billing,
                                     steamworks, eos, galaxy), a git
                                     repository or an https:// .zip or .tar archive is copied
                                     into sdks/<name>
      --project <dir>                Game folder with project.json (default ".")
      --name <folder>                Folder under sdks/ (default: the package's name)
      --ref <branch|tag>             Git branch or tag to clone
      --sha256 <hash>                The archive's expected SHA-256
      --dry-run                      Check the package and print what would be added
  slash-cli sdk check                Check the project's SDK packages: their sdk.json files,
                                     the presets' "sdks", keys in the environment and every
                                     file a platform links; exits 1 on a problem
      --project <dir>                Game folder with project.json (default ".")
      --platform <name>              Check only this platform's builds
      --fetch                        Download files not fetched yet, so they are checked too
  slash-cli sdk lock                 Resolve the packages' Maven dependencies (android
                                     "maven" in sdk.json) and pin every file by SHA-256 in
                                     each package's sdk.lock.json, which Android exports need
      --project <dir>                Game folder with project.json (default ".")
      --sdk <name>                   Lock only this package
      --dry-run                      Resolve and print what would be written
  slash-cli toolchain list           List the cross toolchains and tools this machine can
                                     install
  slash-cli data list                List the pinned optional data packages and whether each is
                                     installed (folder: SLASH_DATA_DIR, else ~/.slash/data)
  slash-cli data install [name...]   Download, verify, and install pinned optional data packages
                                     (default: all; "face" installs both face packages)
      --force                        Re-install packages that are already present
  slash-cli toolchain install [name] Download the toolchains exports use to build other
                                     platforms (default: all); also takes a platform name
                                     (windows, linux, web, android), linux-arm64, jdk or
                                     assetripper (imports Unity builds) or bundletool (Android
                                     App Bundles); folder:
                                     SLASH_TOOLCHAINS_DIR, else ~/.slash/toolchains
      --accept-android-sdk-license   Accept Google's Android SDK License Agreement
                                     (developer.android.com/studio/terms), which installing
                                     the Android SDK needs; read it first
  slash-cli library serve            Serve a folder's asset library to the team over HTTP
                                     until stopped; teammates put its URL in providers.json's
                                     "library": {"team": ...} and its token in
                                     SLASH_LIBRARY_TOKEN, and share what they make through it
      --dir <folder>                 The team's library (made if missing)
      --host <address>               Where to listen (default 127.0.0.1, this machine only;
                                     0.0.0.0 for every network interface)
      --port <n>                     Port (default: any free port)
      --token <token>                Bearer token teammates send (default:
                                     SLASH_LIBRARY_TOKEN, else random)
  slash-cli help                     Show this message

call, rpc and serve also take:
      --project <dir>                Folder that scene paths are relative to (default ".")
      --allow <list>                 Capabilities: read, edit, run, filesystem, build,
                                     network or all (default all)
      --openxr-runtime <manifest>    An OpenXR runtime's .json manifest to use in place of
                                     the active runtime, as XR_RUNTIME_JSON (which the
                                     loader ignores in elevated processes on Windows)

slash-cli call engine.describe lists every command. Agents with MCP should use slash-mcp.
A server writes its URL and token to .slash/server.json in the project for other tools.

Results are JSON on stdout. Exit codes: 0 success, 1 failure, 2 usage error.
)",
};

void write_usage(std::FILE* stream) {
    for (const std::string_view part : kUsageParts) {
        std::fwrite(part.data(), 1, part.size(), stream);
    }
}

void print(const json::Value& result) {
    const std::string text = json::write(result, json::Style::Compact) + "\n";
    std::fwrite(text.data(), 1, text.size(), stdout);
}

int usage_error(std::string_view message) {
    slash::log::error("usage error", {{"detail", message}});
    write_usage(stderr);
    return kExitUsage;
}

int failure(std::string_view message, const slash::Error& error) {
    slash::log::error(message, {{"code", slash::to_string(error.code)}, {"detail", error.message}});
    return kExitFailure;
}

bool parse_u64(std::string_view text, std::uint64_t& out) {
    const char* end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, out);
    return ec == std::errc() && ptr == end;
}

bool parse_port(std::string_view text, int& out) {
    std::uint64_t port = 0;
    constexpr std::uint64_t kMaxPort = 65535;
    if (!parse_u64(text, port) || port > kMaxPort) {
        return false;
    }
    out = static_cast<int>(port);
    return true;
}

std::string inside_project(const std::string& file, const std::string& root) {
    std::error_code error;
    const std::filesystem::path full = std::filesystem::absolute(file, error).lexically_normal();
    const std::filesystem::path base = std::filesystem::absolute(root, error).lexically_normal();
    std::string relative = full.lexically_relative(base).generic_string();
    if (error || relative.starts_with("..")) {
        return {};
    }
    return relative;
}

bool parse_double(const std::string& text, double& out) {
    char* end = nullptr;
    out = std::strtod(text.c_str(), &end);
    return !text.empty() && end == text.c_str() + text.size();
}

world::ComponentRegistry make_registry() {
    world::ComponentRegistry registry;
    world::register_builtin_components(registry);
    return registry;
}

json::Value errors_to_json(const std::vector<json::ValidationError>& errors) {
    json::Array items;
    for (const json::ValidationError& error : errors) {
        json::Value item;
        item["path"] = error.path;
        item["message"] = error.message;
        items.push_back(std::move(item));
    }
    return items;
}

int cmd_version() {
    json::Value result;
    result["name"] = "SlashEngine";
    result["version"] = slash::version();
    print(result);
    return kExitOk;
}

struct SessionArgs {
    command::SessionOptions options;
    std::string scene;
    bool save = false;
};

bool parse_session_arg(const std::vector<std::string>& args, std::size_t& i, SessionArgs& out,
                       std::string& error) {
    const std::string& arg = args[i];
    const bool has_value = i + 1 < args.size();
    if (arg == "--openxr-runtime") {
        if (!has_value) {
            error = arg + " needs a value";
            return true;
        }
        slash::xr::set_openxr_runtime(args[++i]);
        return true;
    }
    if (arg == "--project" || arg == "--scene" || arg == "--allow") {
        if (!has_value) {
            error = arg + " needs a value";
            return true;
        }
        const std::string& value = args[++i];
        if (arg == "--project") {
            out.options.project_root = value;
        } else if (arg == "--scene") {
            out.scene = value;
        } else if (auto capabilities = command::parse_capabilities(value); capabilities) {
            out.options.capabilities = std::move(capabilities).value();
        } else {
            error = capabilities.error().message;
        }
        return true;
    }
    return false;
}

command::Reply open_scene_arg(command::Session& session, const std::string& path) {
    const auto file = session.resolve_path(path);
    if (file && !slash::platform::exists(file.value())) {
        slash::log::warn("the scene file doesn't exist, so a new scene starts there",
                         {{"path", path}});
    }
    return command::open_or_new_scene(session, path);
}

json::Value error_json(const command::Reply& reply) {
    json::Value error;
    error["code"] = reply.code;
    error["message"] = reply.message;
    if (!reply.data.is_null()) {
        error["data"] = reply.data;
    }
    json::Value out;
    out["error"] = std::move(error);
    return out;
}

struct Engine {
    world::ComponentRegistry components = make_registry();
    command::Registry commands;
    slash::gameplay::Host gameplay;
    slash::plugin::Plugins plugins{components};
    std::unique_ptr<command::Session> session;

    explicit Engine(const command::SessionOptions& options, bool running = false)
        : gameplay(components, slash::gameplay::library_path(options.project_root)) {
        command::register_builtin_commands(commands);
        slash::importer::register_import_commands(commands, {.unpack_builds = !running});
        slash::ai::register_commands(commands);
        slash::library::register_commands(commands);
        slash::soundtrack::register_commands(commands);
        slash::video::register_commands(commands);
        slash::exporter::register_api_commands(commands);
        if (running) {
            command::register_run_commands(commands);
        } else {
            slash::exporter::register_export_commands(commands);
            slash::scene3d::set_face_base_source(slash::exporter::installed_face_base_source());
            slash::scene3d::set_painted_skin_cache(slash::exporter::installed_painted_skin_cache());
        }
        command::SessionOptions session_options = options;
        session_options.capture_logs = false;
        session_options.gameplay = &gameplay;
        (void)slash::runtime::load_plugins(plugins, options.project_root);
        session_options.plugins = &plugins;
        session = std::make_unique<command::Session>(components, commands, session_options);
        slash::runtime::add_stand_ins(gameplay, options.project_root);
    }
};

volatile std::sig_atomic_t g_stop_requested = 0;

void request_stop(int /*signal*/) {
    g_stop_requested = 1;
}

class EndpointFile {
public:
    EndpointFile(const std::string& project, const slash::server::Endpoint& endpoint)
        : path_((std::filesystem::path(project) /
                 std::filesystem::path(std::string(slash::server::kEndpointFile)))
                    .lexically_normal()) {
        namespace fs = std::filesystem;
        std::error_code error;
        fs::create_directories(path_.parent_path(), error);
        std::ofstream(path_, std::ios::trunc).close();
        fs::permissions(path_, fs::perms::owner_read | fs::perms::owner_write,
                        fs::perm_options::replace, error);
        std::ofstream file(path_, std::ios::trunc);
        file << json::write(endpoint.to_json(), json::Style::Compact) << '\n';
        if (!file) {
            slash::log::warn("could not write the server file", {{"path", path()}});
        }
    }
    ~EndpointFile() {
        std::error_code error;
        std::filesystem::remove(path_, error);
    }
    EndpointFile(const EndpointFile&) = delete;
    EndpointFile& operator=(const EndpointFile&) = delete;
    EndpointFile(EndpointFile&&) = delete;
    EndpointFile& operator=(EndpointFile&&) = delete;

    [[nodiscard]] std::string path() const { return path_.generic_string(); }

private:
    std::filesystem::path path_;
};

bool parse_server_arg(const std::vector<std::string>& args, std::size_t& i,
                      slash::server::ServerOptions& out, std::string& error) {
    const std::string& arg = args[i];
    if (arg != "--port" && arg != "--token") {
        return false;
    }
    if (i + 1 >= args.size()) {
        error = arg + " needs a value";
        return true;
    }
    const std::string& value = args[++i];
    if (arg == "--token") {
        out.token = value;
        return true;
    }
    if (!parse_port(value, out.port)) {
        error = "--port needs a number from 0 to 65535";
    }
    return true;
}

int cmd_run(const std::vector<std::string>& args) {
    slash::platform::Config config;
    config.title = "SlashEngine";
    slash::platform::RunOptions options;
    slash::render::VsyncMode vsync = slash::render::VsyncMode::Enabled;
    std::string driver = "auto";
    std::string scene_path;
    std::string save_path;
    std::string record_path;
    std::string warmup_path;
    bool serve = false;
    bool server_args = false;
    bool debug_overlay = false;
    bool debug_collisions = false;
    bool editor_mode = false;
    bool attach = false;
    std::string attach_id;
    command::SessionOptions session_options;
    slash::server::ServerOptions server_options;
    bool autopilot = false;
    std::string autopilot_url;
    std::string autopilot_token;
    std::string autopilot_kind;
    std::string autopilot_prompt;
    double autopilot_minutes = 0.0;
    slash::autopilot::Options autopilot_options;
    std::optional<bool> autopilot_share;
    std::optional<std::string> autopilot_agent;
    int autopilot_turns = 0;

    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        const bool has_value = i + 1 < args.size();
        if (arg == "--autopilot") {
            autopilot = true;
        } else if (arg.starts_with("--autopilot-")) {
            autopilot = true;
            if (arg == "--autopilot-stay-open") {
                autopilot_options.stay_open = true;
            } else if (arg == "--autopilot-share") {
                autopilot_share = true;
            } else if (arg == "--autopilot-no-media") {
                autopilot_options.media = false;
            } else if (!has_value) {
                return usage_error(arg + " needs a value");
            } else if (arg == "--autopilot-url") {
                autopilot_url = args[++i];
            } else if (arg == "--autopilot-token") {
                autopilot_token = args[++i];
            } else if (arg == "--autopilot-run") {
                autopilot_kind = args[++i];
                if (autopilot_kind != "verify" && autopilot_kind != "goal" &&
                    autopilot_kind != "explore" && autopilot_kind != "auto") {
                    return usage_error("--autopilot-run needs verify, goal, explore or auto");
                }
            } else if (arg == "--autopilot-prompt") {
                autopilot_prompt = args[++i];
            } else if (arg == "--autopilot-minutes") {
                if (!parse_double(args[++i], autopilot_minutes) || !(autopilot_minutes > 0.0)) {
                    return usage_error("--autopilot-minutes needs a number above 0");
                }
            } else if (arg == "--autopilot-report-dir") {
                autopilot_options.report_dir = args[++i];
            } else if (arg == "--autopilot-agent") {
                autopilot_agent = args[++i];
            } else if (arg == "--autopilot-turns") {
                std::uint64_t turns = 0;
                if (!parse_u64(args[++i], turns) || turns < 1 || turns > 10000) {
                    return usage_error("--autopilot-turns needs a whole number from 1 to 10000");
                }
                autopilot_turns = static_cast<int>(turns);
            } else if (arg == "--autopilot-connect-timeout") {
                if (!parse_double(args[++i], autopilot_options.connect_timeout) ||
                    !(autopilot_options.connect_timeout > 0.0)) {
                    return usage_error("--autopilot-connect-timeout needs a number of seconds");
                }
            } else {
                return usage_error("unknown option for run: " + arg);
            }
        } else if (arg == "--headless") {
            config.headless = true;
        } else if (arg == "--ticks") {
            if (!has_value || !parse_u64(args[++i], options.max_ticks)) {
                return usage_error("--ticks needs a whole number");
            }
        } else if (arg == "--hz") {
            if (!has_value || !parse_double(args[++i], options.tick_hz)) {
                return usage_error("--hz needs a number");
            }
        } else if (arg == "--vsync") {
            const auto mode = has_value ? slash::render::parse_vsync_mode(args[++i])
                                        : std::optional<slash::render::VsyncMode>();
            if (!mode) {
                return usage_error("--vsync needs disabled, enabled, adaptive or mailbox");
            }
            vsync = *mode;
        } else if (arg == "--max-fps") {
            std::uint64_t max_fps = 0;
            if (!has_value || !parse_u64(args[++i], max_fps) ||
                max_fps > static_cast<std::uint64_t>(slash::platform::kMaxFps)) {
                return usage_error("--max-fps needs a number from 0 to " +
                                   std::to_string(slash::platform::kMaxFps));
            }
            options.max_fps = static_cast<int>(max_fps);
        } else if (arg == "--driver") {
            constexpr std::array<std::string_view, 7> kDrivers{
                "auto", "vulkan", "metal", "d3d12", "opengl", "opengl_es", "null"};
            if (!has_value || std::ranges::find(kDrivers, args[i + 1]) == kDrivers.end()) {
                return usage_error(
                    "--driver needs auto, vulkan, metal, d3d12, opengl, opengl_es or null");
            }
            driver = args[++i];
        } else if (arg == "--scene" || arg == "--save" || arg == "--record") {
            if (!has_value) {
                return usage_error(arg + " needs a file path");
            }
            std::string& path = arg == "--scene" ? scene_path : save_path;
            (arg == "--record" ? record_path : path) = args[++i];
        } else if (arg == "--record-warmup") {
            if (!has_value) {
                return usage_error(arg + " needs a file path");
            }
            warmup_path = args[++i];
        } else if (arg == "--serve") {
            serve = true;
        } else if (arg == "--editor") {
            editor_mode = true;
        } else if (arg == "--attach") {
            attach = true;
            if (has_value && !args[i + 1].starts_with("-")) {
                attach_id = args[++i];
            }
        } else if (arg == "--debug-overlay") {
            debug_overlay = true;
        } else if (arg == "--debug-collisions") {
            debug_collisions = true;
        } else if (arg == "--project") {
            if (!has_value) {
                return usage_error("--project needs a folder");
            }
            session_options.project_root = args[++i];
        } else if (std::string error; parse_server_arg(args, i, server_options, error)) {
            if (!error.empty()) {
                return usage_error(error);
            }
            server_args = true;
        } else {
            return usage_error("unknown option for run: " + arg);
        }
    }
    if (server_args && !serve) {
        return usage_error("--port and --token need --serve");
    }
    if (editor_mode && autopilot) {
        return usage_error("the editor doesn't run Autopilot; use run --autopilot");
    }
    if (attach && !editor_mode) {
        return usage_error("--attach opens the editor on another session: use edit --attach");
    }
    if (attach && (!scene_path.empty() || !record_path.empty())) {
        return usage_error("--attach shows the session's own world; it takes no --scene or "
                           "--record");
    }
    if (editor_mode && (debug_overlay || debug_collisions)) {
        return usage_error("the editor takes the input the debug overlay would; use run "
                           "--debug-overlay");
    }
    if (editor_mode) {
        config.title = "SlashEngine Editor";
    }
    if (autopilot_turns > 0 && !autopilot_agent) {
        return usage_error("--autopilot-turns needs --autopilot-agent");
    }
    if (autopilot_agent && autopilot_kind.empty()) {
        return usage_error("--autopilot-agent needs --autopilot-run");
    }
    if (autopilot) {
        options.real_time = !autopilot_agent.has_value();
        if (autopilot_agent && options.max_ticks == 0) {
            options.max_ticks = std::numeric_limits<std::uint64_t>::max();
        }
        if (!autopilot_kind.empty()) {
            json::Value run;
            run["kind"] = autopilot_kind;
            if (autopilot_kind == "verify") {
                if (autopilot_prompt.empty()) {
                    return usage_error(
                        "--autopilot-run verify needs --autopilot-prompt, the claim");
                }
                run["claim"] = autopilot_prompt;
            } else if (autopilot_kind == "goal") {
                if (autopilot_prompt.empty()) {
                    return usage_error("--autopilot-run goal needs --autopilot-prompt, the goal");
                }
                run["goal"] = autopilot_prompt;
            } else if (autopilot_kind == "explore") {
                if (!autopilot_prompt.empty()) {
                    run["brief"] = autopilot_prompt;
                }
            } else {
                run["prompt"] = autopilot_prompt;
            }
            if (autopilot_minutes > 0.0) {
                run[autopilot_kind == "explore" ? "minutes" : "time_limit_minutes"] =
                    autopilot_minutes;
            }
            autopilot_options.run = std::move(run);
        } else if (!autopilot_prompt.empty() || autopilot_minutes > 0.0) {
            return usage_error("--autopilot-prompt and --autopilot-minutes need --autopilot-run");
        }
        autopilot_options.share = autopilot_share.value_or(slash::autopilot::default_share());
    }
    if (!record_path.empty()) {
        record_path = inside_project(record_path, session_options.project_root);
        if (record_path.empty()) {
            return usage_error("--record needs a .replay.json file inside the project folder");
        }
    }

    if (!warmup_path.empty()) {
        if (config.headless) {
            return usage_error("--record-warmup needs a GPU, so it doesn't run with --headless");
        }
        warmup_path = inside_project(warmup_path, session_options.project_root);
        if (warmup_path.empty() || !warmup_path.ends_with(".warmup.json")) {
            return usage_error(
                "--record-warmup needs a .warmup.json file inside the project folder");
        }
    }

    slash::server::Work work(session_options.project_root, "slash-cli run");
    session_options.journal = work.journal();
    session_options.history = work.history();
    Engine engine(session_options, true);
    if (serve) {
        work.watch(*engine.session);
        if (!editor_mode) {
            work.add_editor_command(engine.commands);
        }
    }
    world::World& game = engine.session->world();
    if (!scene_path.empty()) {
        auto text = slash::platform::read_file(scene_path);
        if (!text) {
            return failure("could not load the scene", text.error());
        }
        auto parsed = json::parse(text.value());
        if (!parsed) {
            return failure("could not parse the scene", parsed.error());
        }
        if (auto loaded = world::load_scene(game, parsed.value()); !loaded) {
            return failure("could not load the scene", loaded.error());
        }
        std::error_code error;
        const std::string relative =
            std::filesystem::relative(scene_path, session_options.project_root, error)
                .generic_string();
        if (!error && !relative.empty() && engine.session->resolve_path(relative)) {
            engine.session->set_scene_path(relative);
        }
    }

    const auto project = slash::runtime::load_project(session_options.project_root);
    config.opengl = slash::render::uses_opengl(driver);
    config.opengl_es = driver == "opengl_es";
    config.choose_opengl = [&driver, fallback = !project || project.value().fallback_to_opengl] {
        driver = slash::render::choose_driver(driver, fallback);
        return slash::render::uses_opengl(driver);
    };
    const bool serve_screen_reader =
        !config.headless && slash::ui::settings(game).accessibility_support != "disabled";
    config.hidden = serve_screen_reader && slash::accessibility::available();
    auto platform = slash::platform::Platform::create(config);
    if (!platform) {
        return failure("could not start the platform", platform.error());
    }
    std::unique_ptr<slash::accessibility::Backend> screen_reader;
    if (serve_screen_reader) {
        screen_reader = slash::accessibility::Backend::attach(
            platform.value().window(), project ? project.value().name : std::string("SlashEngine"));
    }
    platform.value().show_window();
    slash::debug::Overlay overlay(engine.session->assets());
    overlay.set_visible(debug_overlay);
    overlay.set_collisions(debug_collisions);
    slash::debug::register_commands(engine.commands, overlay);
    std::unique_ptr<slash::editor::Editor> editor;
    if (editor_mode) {
        editor = std::make_unique<slash::editor::Editor>(*engine.session);
        slash::editor::register_commands(engine.commands, *editor);
    }
    std::unique_ptr<slash::server::Attached> attached;
    if (attach) {
        auto found = slash::server::Attached::find(session_options.project_root, attach_id);
        if (!found) {
            return failure("could not attach the editor", found.error());
        }
        attached = std::move(found).value();
        attached->install(*engine.session);
        editor->set_attached(attached->entry().id);
    }
    slash::input::SdlReader input_reader;
    input_reader.set_filter([&](const slash::input::Event& event) {
        return editor ? editor->handle(event) : overlay.handle(event);
    });
    platform.value().set_event_handler([&](const SDL_Event& event) {
        input_reader.read(event, game);
        if (screen_reader != nullptr) {
            screen_reader->handle_event(event);
        }
    });
    if (!config.headless) {
        slash::ai::set_wait(game, false);
        slash::ui::set_clipboard_backend(
            game,
            {.get = [&] { return platform.value().clipboard_text(); },
             .set = [&](const std::string& text) { platform.value().set_clipboard_text(text); }});
        if (editor) {
            slash::ui::set_clipboard_backend(
                editor->ui(),
                {.get = [&] { return platform.value().clipboard_text(); },
                 .set =
                     [&](const std::string& text) { platform.value().set_clipboard_text(text); }});
        }
        const slash::render::Image icon = slash::runtime::window_icon(
            project ? project.value().icon : std::string(), [&](std::string_view path) {
                return slash::platform::read_file(
                    slash::runtime::join_path(session_options.project_root, path));
            });
        platform.value().set_icon(icon.width, icon.height, icon.pixels);
    }
    std::unique_ptr<slash::audio::SdlOutput> audio_output;
    std::unique_ptr<slash::audio::SdlInput> audio_input;
    if (!config.headless) {
        const slash::audio::Settings sound = slash::audio::settings(game);
        if (sound.enable_input) {
            audio_input = std::make_unique<slash::audio::SdlInput>();
            slash::audio::set_input_device(game, audio_input.get());
        }
        auto opened = slash::audio::SdlOutput::open(sound.mix_rate, sound.output_latency);
        if (opened) {
            audio_output = std::move(opened).value();
            slash::audio::set_sink(game, audio_output->sink(), audio_output->speaker_mode());
        } else {
            slash::log::warn("no sound", {{"error", opened.error().message}});
        }
    }
    const std::unique_ptr<slash::render::RenderDevice> renderer =
        config.headless
            ? slash::render::create_null_device()
            : slash::render::create_device_or_null(
                  {.window = platform.value().window(), .driver = driver, .debug = false});
    renderer->set_vsync(vsync);
    if (project) {
        if (auto warmed = slash::runtime::warm_up_pipelines(*renderer, project.value(),
                                                            session_options.project_root);
            !warmed) {
            slash::log::warn("no pipeline warm-up", {{"error", warmed.error().message}});
        }
    }
    bool draw_failed = false;
    auto loop = slash::platform::Loop::create(platform.value(), options);
    if (!loop) {
        return failure("run failed", loop.error());
    }
    slash::canvas::CanvasRenderer canvas(*renderer, engine.session->assets());
    std::optional<slash::render::PathTrace3D> path_trace;
    command::register_live_commands(engine.commands, {.platform = &platform.value(),
                                                      .loop = &loop.value(),
                                                      .renderer = renderer.get(),
                                                      .canvas = &canvas,
                                                      .path_trace = &path_trace});

    engine.session->set_playing(!editor);
    std::unique_ptr<slash::server::Server> server;
    std::optional<EndpointFile> endpoint_file;
    if (serve) {
        auto started = slash::server::Server::start(*engine.session, server_options);
        if (!started) {
            return failure("could not start the server", started.error());
        }
        server = std::move(started).value();
        endpoint_file.emplace(session_options.project_root, server->endpoint());
    }

    slash::platform::FrameFn draw_frame;
    std::unique_ptr<slash::editor::Frame> editor_frame;
    if (editor && renderer->backend() != slash::render::Backend::Null) {
        editor_frame = std::make_unique<slash::editor::Frame>(*renderer, engine.session->assets());
        draw_frame = [&] {
            const slash::platform::WindowSize window = platform.value().window_size();
            slash::canvas::CanvasOptions game_options;
            game_options.interpolation = loop.value().interpolation();
            game_options.time = slash::canvas::material_time(
                game.tick(), 1.0 / loop.value().tick_hz(), game_options.interpolation);
            game_options.collisions = overlay.collisions();
            game_options.path_trace = path_trace;
            slash::canvas::CanvasOptions window_options;
            window_options.width = static_cast<float>(window.width);
            window_options.height = static_cast<float>(window.height);
            window_options.pixel_width = static_cast<std::uint32_t>(window.pixel_width);
            window_options.pixel_height = static_cast<std::uint32_t>(window.pixel_height);
            auto drawn =
                editor_frame->draw(*editor, game, canvas, std::move(game_options), window_options);
            if (!drawn && !draw_failed) {
                draw_failed = true;
                slash::log::warn("drawing a frame failed", {{"error", drawn.error().message}});
            }
        };
    } else if (renderer->backend() != slash::render::Backend::Null) {
        draw_frame = [&] {
            const slash::platform::WindowSize window = platform.value().window_size();
            slash::canvas::CanvasOptions canvas_options;
            canvas_options.width = static_cast<float>(window.width);
            canvas_options.height = static_cast<float>(window.height);
            canvas_options.pixel_width = static_cast<std::uint32_t>(window.pixel_width);
            canvas_options.pixel_height = static_cast<std::uint32_t>(window.pixel_height);
            canvas_options.interpolation = loop.value().interpolation();
            canvas_options.time = slash::canvas::material_time(
                game.tick(), 1.0 / loop.value().tick_hz(), canvas_options.interpolation);
            canvas_options.collisions = overlay.collisions();
            canvas_options.overlay = overlay.world();
            canvas_options.path_trace = path_trace;
            canvas_options.generate = true;
            canvas_options.between_frames = [&](std::uint32_t frames) {
                const slash::render::VsyncMode mode = renderer->vsync();
                if (mode == slash::render::VsyncMode::Disabled ||
                    mode == slash::render::VsyncMode::Mailbox) {
                    loop.value().wait_frame_part(frames);
                }
            };
            auto drawn = canvas.draw(game, canvas_options);
            if (!drawn && !draw_failed) {
                draw_failed = true;
                slash::log::warn("drawing a frame failed", {{"error", drawn.error().message}});
            }
        };
    }
    if (!record_path.empty()) {
        if (auto started = command::start_recording(*engine.session, record_path); !started) {
            return failure("could not record", started.error());
        }
    }
    std::unique_ptr<slash::autopilot::Bridge> autopilot_bridge;
    if (autopilot) {
        slash::autopilot::Connector connector =
            slash::autopilot::websocket_connector(autopilot_url, autopilot_token);
        if (autopilot_agent) {
            auto providers = slash::ai::load_config(session_options.project_root);
            if (!providers) {
                return failure("could not read providers.json", providers.error());
            }
            auto opened = slash::ai::open(providers.value(), *autopilot_agent,
                                          {.project_root = session_options.project_root});
            if (!opened) {
                return failure("could not open the agent's model", opened.error());
            }
            slash::autopilot::AgentOptions agent;
            agent.provider = opened.value().provider;
            agent.model = opened.value().model;
            agent.project_root = session_options.project_root;
            agent.pictures = autopilot_options.media;
            agent.wait = config.headless;
            if (autopilot_turns > 0) {
                agent.max_turns = autopilot_turns;
            }
            connector = slash::autopilot::agent_connector(std::move(agent));
            autopilot_options.clock =
                slash::autopilot::game_clock(game, 1.0 / loop.value().tick_hz());
        }
        autopilot_bridge = std::make_unique<slash::autopilot::Bridge>(
            *engine.session, std::move(connector), std::move(autopilot_options));
    }
    const slash::platform::RunStats stats = slash::platform::run(
        loop.value(),
        [&](std::uint64_t tick, double tick_seconds) {
            if (tick % kAssetPollTicks == 0) {
                engine.session->poll_assets();
            }
            if (server) {
                server->poll();
            }
            work.poll();
            if (attached) {
                const slash::server::Attached::Update update = attached->poll(
                    *engine.session, attached->playing() ? std::chrono::milliseconds(100)
                                                         : std::chrono::milliseconds(500));
                for (const slash::json::Value& line : update.lines) {
                    const slash::json::Value* client = line.find("client");
                    if (line.find("command") != nullptr &&
                        (client == nullptr || client->as_string() != "editor")) {
                        editor->note("agent: " + slash::command::work::describe(line),
                                     line.find("error") != nullptr);
                    }
                }
                if (!update.error.empty()) {
                    editor->note("could not show the session's world: " + update.error, true);
                }
                if (update.ended) {
                    editor->set_attached({});
                    attached.reset();
                    editor->note("the session ended; the editor keeps its last world", false);
                }
                engine.session->set_playing(attached && attached->playing());
            }
            if (autopilot_bridge) {
                autopilot_bridge->poll(tick_seconds);
                if (autopilot_bridge->finished()) {
                    loop.value().request_quit();
                }
            }
            canvas.before_tick(game);
            if (editor) {
                const slash::platform::WindowSize window = platform.value().window_size();
                editor->update(window.width > 0 ? slash::Vec2{static_cast<float>(window.width),
                                                              static_cast<float>(window.height)}
                                                : kEditorHeadlessWindow,
                               tick_seconds);
            } else if (const slash::platform::WindowSize window = platform.value().window_size();
                       window.width > 0) {
                const slash::Vec2 viewport{static_cast<float>(window.width),
                                           static_cast<float>(window.height)};
                slash::ui::set_viewport(game, viewport);
                const slash::platform::FrameStats frames = loop.value().frame_stats();
                overlay.update(*engine.session,
                               {.fps = frames.fps,
                                .frame_ms = frames.frame_ms_avg,
                                .tick_seconds = tick_seconds},
                               canvas, viewport);
            }
            if (engine.session->playing() && !attach) {
                game.step(tick_seconds);
            }
            input_reader.update(game);
            if (!config.headless) {
                const bool editing = editor && slash::ui::text_input(editor->ui()).active;
                input_reader.set_text_input(platform.value().window(),
                                            slash::ui::text_input(editing ? editor->ui() : game));
                const bool overlay_or_editor_active = editor != nullptr || overlay.visible();
                input_reader.set_mouse_mode(platform.value().window(),
                                            overlay_or_editor_active
                                                ? slash::input::MouseMode::Normal
                                                : slash::input::mouse_mode(game));
            }
            if (screen_reader != nullptr) {
                screen_reader->update(game);
            }
        },
        draw_frame);
    if (server) {
        server->stop();
    }
    slash::ui::set_clipboard_backend(game, {});
    if (editor) {
        slash::ui::set_clipboard_backend(editor->ui(), {});
    }
    editor_frame.reset();
    screen_reader.reset();
    slash::audio::set_sink(game, nullptr);
    slash::audio::set_input_device(game, nullptr);

    json::Value recorded;
    if (command::recording(*engine.session)) {
        auto stopped = command::stop_recording(*engine.session);
        if (!stopped) {
            return failure("could not write the replay", stopped.error());
        }
        recorded = std::move(stopped).value();
    }

    if (!save_path.empty()) {
        const std::string text = json::write(world::save_scene(game)) + "\n";
        if (const std::string folder = std::filesystem::path(save_path).parent_path().string();
            !folder.empty()) {
            if (auto made = slash::platform::create_directories(folder); !made) {
                return failure("could not save the scene", made.error());
            }
        }
        if (auto written = slash::platform::write_file(save_path, text); !written) {
            return failure("could not save the scene", written.error());
        }
    }

    json::Value pipelines;
    if (!warmup_path.empty()) {
        auto saved =
            slash::runtime::save_pipelines(*renderer, session_options.project_root, warmup_path);
        if (!saved) {
            return failure("could not write the pipelines", saved.error());
        }
        const slash::render::Stats drawn = renderer->stats();
        pipelines["file"] = warmup_path;
        pipelines["listed"] = saved.value();
        pipelines["made"] = drawn.pipelines;
        pipelines["on_demand"] = drawn.pipelines_on_demand;
    }

    json::Value result;
    result["ticks"] = stats.ticks;
    result["quit_requested"] = stats.quit_requested;
    result["headless"] = config.headless;
    result["renderer"] = slash::render::backend_name(renderer->backend());
    result["entities"] = game.size();
    if (server) {
        result["url"] = server->endpoint().url();
    }
    if (editor) {
        result["editor"] = editor->state();
    }
    if (!recorded.is_null()) {
        result["replay"] = std::move(recorded);
    }
    if (!pipelines.is_null()) {
        result["pipelines"] = std::move(pipelines);
    }
    int exit_code = kExitOk;
    if (autopilot_bridge && autopilot_bridge->finished()) {
        json::Value run;
        run["exit_code"] = autopilot_bridge->exit_code();
        run["report_dir"] = autopilot_bridge->report_dir();
        run["result"] = autopilot_bridge->result();
        result["autopilot"] = std::move(run);
        exit_code = autopilot_bridge->exit_code();
    }
    autopilot_bridge.reset();
    print(result);
    return exit_code;
}

std::string project_folder(const std::string& file) {
    namespace fs = std::filesystem;
    std::error_code error;
    fs::path folder = fs::absolute(file, error).parent_path();
    while (!error && !folder.empty()) {
        if (fs::exists(folder / slash::runtime::kProjectFile, error)) {
            return folder.string();
        }
        if (folder == folder.parent_path()) {
            break;
        }
        folder = folder.parent_path();
    }
    return ".";
}

slash::scene3d::BlendOptions blend_options(const std::string& file) {
    return {.project_root = project_folder(file),
            .run_blender = true,
            .why_not = {},
            .blender = {},
            .timeout_seconds = 600};
}

world::FileReader prefab_reader(const std::string& file) {
    return slash::scene3d::with_blender(slash::runtime::folder_reader(project_folder(file)),
                                        blend_options(file));
}

slash::runtime::GameplayTypes add_project_types(world::ComponentRegistry& registry,
                                                slash::plugin::Plugins& plugins,
                                                const std::string& file) {
    const std::string folder = project_folder(file);
    auto project = slash::runtime::load_project(folder);
    if (!project) {
        return slash::runtime::GameplayTypes::None;
    }
    (void)slash::runtime::load_plugins(plugins, folder);
    return slash::runtime::add_gameplay_types(registry, folder, project.value(), true);
}

void check_story_refs(const std::string& file, const json::Value& document,
                      std::vector<json::ValidationError>& errors) {
    const std::string folder = project_folder(file);
    auto loaded = slash::storyboard::load(
        [&](std::string_view path) -> slash::Result<std::optional<std::string>> {
            const std::string full = slash::runtime::join_path(folder, path);
            if (!slash::platform::exists(full)) {
                return std::optional<std::string>();
            }
            auto text = slash::platform::read_file(full);
            if (!text) {
                return text.error();
            }
            return std::optional<std::string>(std::move(text).value());
        });
    if (!loaded) {
        return;
    }
    std::vector<slash::storyboard::FileError> found;
    slash::storyboard::check_story_refs(loaded.value().entries, file, document, found);
    for (slash::storyboard::FileError& error : found) {
        errors.push_back({std::move(error.path), std::move(error.message)});
    }
}

std::string project_path(const std::string& file) {
    namespace fs = std::filesystem;
    std::error_code error;
    const fs::path folder = fs::absolute(project_folder(file), error);
    const fs::path relative = fs::absolute(file, error).lexically_relative(folder);
    return relative.empty() ? file : relative.generic_string();
}

int validate_model(const std::string& path, std::string_view file) {
    const std::string in_project = project_path(path);
    const auto read = prefab_reader(path);
    std::string bytes(file);
    json::Value result;
    if (slash::scene3d::converts_with_blender(path)) {
        auto converted = slash::scene3d::convert_blend(in_project, file, blend_options(path));
        if (!converted) {
            result["valid"] = false;
            result["errors"] = errors_to_json({{"", converted.error().message}});
            print(result);
            return kExitFailure;
        }
        bytes = std::move(converted).value();
    }
    const auto errors = slash::scene3d::check_model(bytes, in_project, read);
    result["valid"] = errors.empty();
    if (!errors.empty()) {
        result["errors"] = errors_to_json(errors);
        print(result);
        return kExitFailure;
    }
    const auto model = slash::scene3d::load_model(bytes, in_project, read);
    result["meshes"] = model.value().meshes.size();
    result["materials"] = model.value().materials.size();
    result["images"] = model.value().images.size();
    const auto box = slash::scene3d::bounds(model.value());
    const auto corner = [](slash::Vec3 at) { return json::Array{at.x, at.y, at.z}; };
    result["bounds"] = json::Object{{"min", corner(box.min)}, {"max", corner(box.max)}};
    print(result);
    return kExitOk;
}

int cmd_scene_validate(const std::string& path) {
    auto text = slash::platform::read_file(path);
    if (!text) {
        return failure("could not read the file", text.error());
    }
    if (slash::scene3d::is_model_path(path)) {
        return validate_model(path, text.value());
    }
    world::ComponentRegistry registry = make_registry();
    slash::plugin::Plugins plugins(registry);
    (void)add_project_types(registry, plugins, path);
    const bool prefab = path.ends_with(world::kPrefabSuffix);
    const bool frames = path.ends_with(slash::canvas::kSpriteFramesSuffix);
    const bool material = path.ends_with(slash::canvas::kMaterialSuffix);
    const bool process = slash::world::has_suffix(path, slash::canvas::kProcessMaterialSuffix);
    const bool animation = path.ends_with(slash::animation::kAnimationSuffix);
    const bool tree = path.ends_with(slash::animation::kTreeSuffix);
    const bool tileset = path.ends_with(slash::canvas::kTileSetSuffix);
    const bool font = path.ends_with(slash::text::kFontSuffix);
    const bool theme = path.ends_with(slash::ui::kThemeSuffix);
    const bool stream = path.ends_with(slash::audio::kStreamSuffix);
    const bool buses = path.ends_with(slash::audio::kBusLayoutSuffix);
    const bool navmesh = path.ends_with(slash::navigation::kMeshSuffix);
    const bool navpoly = slash::world::has_suffix(path, slash::navigation::kPolygonSuffix);
    const bool brain = path.ends_with(slash::npc::kBrainSuffix);
    const bool quest = path.ends_with(slash::npc::kQuestSuffix);
    const bool dialogue = path.ends_with(slash::npc::kDialogueSuffix);
    const bool meshlib = slash::world::has_suffix(path, slash::scene3d::kMeshLibrarySuffix);
    const bool standard = path.ends_with(slash::scene3d::kStandardMaterialSuffix);
    const bool lightmap = path.ends_with(slash::scene3d::kLightmapSuffix);
    const bool voxel_gi = slash::world::has_suffix(path, slash::scene3d::kVoxelGISuffix);
    const bool replay = path.ends_with(command::kReplaySuffix);
    const bool test = path.ends_with(command::kTestSuffix);
    const bool score = path.ends_with(slash::soundtrack::kScoreSuffix);
    const bool texture = path.ends_with(slash::procedural::kTextureSuffix);
    const bool scatter = path.ends_with(slash::procedural::kScatterSuffix);
    const bool pcg = path.ends_with(slash::procedural::kPcgSuffix);
    const bool physics_material = world::is_physics_material_path(path);
    const bool ragdoll = world::is_ragdoll_path(path);
    const bool foliage = world::is_foliage_path(path);
    const bool groom = world::is_groom_path(path);
    const bool damage = world::is_damage_path(path);
    const bool face = world::is_face_path(path);
    const bool shapes = world::is_shapes_path(path);
    const bool vfx = world::is_vfx_path(path);
    const bool fluid = world::is_fluid_path(path);
    const bool grains = world::is_grains_path(path);
    const bool water = world::is_water_path(path);
    const bool pipeline = slash::scene3d::is_pipeline_path(path);
    const bool abilities = path.ends_with(slash::npc::kAbilitiesSuffix);
    json::Value result;
    auto parsed = json::parse(text.value());
    std::vector<json::ValidationError> errors;
    if (!parsed) {
        errors.push_back({"", parsed.error().message});
    } else if (frames) {
        errors = slash::canvas::validate_sprite_frames(parsed.value());
    } else if (material) {
        errors = slash::canvas::validate_material(parsed.value());
        if (errors.empty()) {
            errors = slash::canvas::check_material_shader(parsed.value(), prefab_reader(path));
        }
    } else if (process) {
        errors = slash::canvas::validate_process_material(parsed.value());
    } else if (animation) {
        errors = slash::animation::validate_animation_library(parsed.value(), &registry);
    } else if (tree) {
        errors = slash::animation::validate_tree(parsed.value());
    } else if (tileset) {
        errors = slash::canvas::validate_tileset(parsed.value());
    } else if (font) {
        errors = slash::text::validate_font(parsed.value());
    } else if (theme) {
        errors = slash::ui::validate_theme(parsed.value());
    } else if (stream) {
        errors = slash::audio::validate_stream_file(parsed.value());
    } else if (buses) {
        errors = slash::audio::validate_bus_layout(parsed.value());
    } else if (navmesh) {
        errors = slash::navigation::validate_mesh(parsed.value());
    } else if (navpoly) {
        errors = slash::navigation::validate_polygon(parsed.value());
    } else if (brain) {
        errors = slash::npc::validate_brain(parsed.value(), prefab_reader(path));
    } else if (quest) {
        errors = slash::npc::validate_quest(parsed.value());
    } else if (dialogue) {
        errors = slash::npc::validate_dialogue(parsed.value());
    } else if (meshlib) {
        errors = slash::scene3d::validate_mesh_library(parsed.value());
    } else if (standard) {
        errors = slash::scene3d::check_standard_material(text.value(), prefab_reader(path));
    } else if (lightmap) {
        errors = slash::scene3d::validate_lightmap(parsed.value());
    } else if (voxel_gi) {
        errors = slash::scene3d::validate_voxel_gi(parsed.value());
    } else if (replay) {
        errors = command::validate_replay(parsed.value());
    } else if (test) {
        errors = command::validate_test(parsed.value());
    } else if (score) {
        errors = slash::soundtrack::validate_score(parsed.value());
    } else if (texture) {
        errors = slash::procedural::validate_texture(parsed.value());
    } else if (scatter) {
        errors = slash::procedural::validate_scatter(parsed.value());
    } else if (pcg) {
        errors = slash::procedural::validate_pcg(parsed.value());
    } else if (physics_material) {
        errors = json::validate(parsed.value(), world::physics_material_schema());
    } else if (foliage) {
        errors = world::validate_foliage(parsed.value());
    } else if (groom) {
        errors = world::validate_groom(parsed.value());
    } else if (vfx) {
        errors = world::validate_vfx(parsed.value());
    } else if (pipeline) {
        errors = slash::scene3d::validate_pipeline(parsed.value());
    } else if (fluid) {
        errors = world::validate_fluid(parsed.value());
    } else if (grains) {
        errors = world::validate_grains(parsed.value());
    } else if (water) {
        errors = world::validate_water(parsed.value());
    } else if (abilities) {
        errors = slash::npc::validate_abilities(parsed.value());
    } else if (damage) {
        errors = world::validate_damage(parsed.value());
        if (errors.empty()) {
            auto resolved = world::resolve_damage(parsed.value(), prefab_reader(path));
            if (!resolved) {
                errors.push_back({"", resolved.error().message});
            } else if (auto profile = world::parse_damage(resolved.value()); !profile) {
                errors.push_back({"", profile.error().message});
            }
        }
    } else if (face) {
        errors = world::validate_face(parsed.value());
        if (auto made = world::parse_face(parsed.value(), prefab_reader(path));
            errors.empty() && !made) {
            errors.push_back({"", made.error().message});
        }
    } else if (shapes) {
        errors = world::validate_shapes(parsed.value());
    } else if (ragdoll) {
        errors = json::validate(parsed.value(), world::ragdoll_schema());
        if (errors.empty()) {
            if (auto profile = world::parse_ragdoll(parsed.value()); !profile) {
                errors.push_back({"", profile.error().message});
            }
        }
    } else {
        errors = prefab ? world::validate_prefab(registry, parsed.value(), prefab_reader(path))
                        : world::validate_scene(registry, parsed.value(), prefab_reader(path));
        if (errors.empty()) {
            errors = slash::canvas::check_tile_layers(parsed.value(), prefab_reader(path));
        }
        if (errors.empty()) {
            errors = slash::animation::check_players(parsed.value(), prefab_reader(path));
        }
        if (errors.empty()) {
            errors = slash::animation::check_trees(parsed.value(), prefab_reader(path));
        }
        if (errors.empty() && !prefab) {
            errors = slash::ui::check_scene(registry, parsed.value(), prefab_reader(path));
        }
        if (errors.empty() && !prefab) {
            errors =
                slash::canvas::check_sub_emitters(registry, parsed.value(), prefab_reader(path));
        }
        if (errors.empty() && !prefab) {
            errors = slash::scene3d::check_meshes(registry, parsed.value(), prefab_reader(path));
        }
        if (errors.empty() && !prefab) {
            errors =
                slash::physics2d::check_ragdolls(registry, parsed.value(), prefab_reader(path));
        }
        if (errors.empty()) {
            errors = slash::navigation::check_scene(parsed.value(), prefab_reader(path));
        }
        if (errors.empty()) {
            errors = slash::npc::check_scene(parsed.value(), prefab_reader(path));
        }
    }
    if (parsed && !frames && !material && !process && !animation && !tree && !tileset && !font &&
        !theme && !stream && !buses && !navmesh && !navpoly && !brain && !quest && !dialogue &&
        !meshlib && !standard && !lightmap && !replay && !test && !score && !texture &&
        !physics_material && !ragdoll && !foliage && !groom && !damage && !face && !vfx && !fluid &&
        !grains && !water && !pipeline && !abilities) {
        check_story_refs(path, parsed.value(), errors);
    }
    result["valid"] = errors.empty();
    if (!errors.empty()) {
        result["errors"] = errors_to_json(errors);
    } else if (font || stream || process || standard || physics_material || ragdoll || foliage ||
               groom || damage || face || vfx || fluid || grains || water || pipeline ||
               abilities) {
        print(result);
        return kExitOk;
    } else if (brain) {
        const auto parsed_brain = slash::npc::parse_brain(parsed.value(), prefab_reader(path));
        result["goals"] = parsed_brain.value().goals.size();
        result["actions"] = parsed_brain.value().actions.size();
        if (const auto warnings = slash::npc::check_brain(parsed_brain.value());
            !warnings.empty()) {
            result["warnings"] = errors_to_json(warnings);
        }
    } else if (quest) {
        result["stages"] = static_cast<std::int64_t>(
            slash::npc::parse_quest(parsed.value()).value().stages.size());
    } else if (dialogue) {
        result["lines"] = static_cast<std::int64_t>(
            slash::npc::parse_dialogue(parsed.value()).value().lines.size());
    } else if (scatter) {
        result["layers"] = static_cast<std::int64_t>(
            slash::procedural::parse_scatter(parsed.value()).value().layers.size());
    } else if (pcg) {
        result["nodes"] = static_cast<std::int64_t>(
            slash::procedural::parse_pcg(parsed.value()).value().nodes.size());
    } else if (texture) {
        const auto image =
            slash::procedural::make_image(slash::procedural::parse_texture(parsed.value()).value());
        result["width"] = image.width;
        result["height"] = image.height;
    } else if (score) {
        const auto parsed_score = slash::soundtrack::parse_score(parsed.value());
        std::size_t notes = 0;
        for (const auto& track : parsed_score.value().tracks) {
            notes += track.notes.size();
        }
        result["bars"] = parsed_score.value().bars;
        result["tracks"] = parsed_score.value().tracks.size();
        result["notes"] = notes;
    } else if (replay) {
        const auto tick = [&](std::string_view part) {
            return parsed.value().find(part)->find("tick")->as_int();
        };
        result["ticks"] = tick("end") - tick("start");
    } else if (material) {
        const auto parsed_material = slash::canvas::parse_material(parsed.value());
        if (parsed_material.value().shader.empty()) {
            result["instructions"] = parsed_material.value().program.code.size();
        }
    } else {
        const char* counted = "entities";
        if (theme) {
            const json::Value* types = parsed.value().find("types");
            result["types"] = types != nullptr ? types->size() : 0;
            print(result);
            return kExitOk;
        }
        if (tileset) {
            std::size_t tiles = 0;
            const auto set = slash::canvas::parse_tileset(parsed.value());
            for (const auto& [name, source] : set.value().sources) {
                tiles += source.tiles.size();
            }
            result["tiles"] = tiles;
            print(result);
            return kExitOk;
        }
        if (tree) {
            result["nodes"] = slash::animation::parse_tree(parsed.value()).value().nodes.size();
            print(result);
            return kExitOk;
        }
        if (buses) {
            counted = "buses";
        } else if (navmesh || navpoly) {
            counted = "polygons";
        } else if (meshlib) {
            counted = "items";
        } else if (lightmap) {
            counted = "users";
        } else if (test) {
            counted = "tests";
        } else if (frames || animation) {
            counted = "animations";

        } else if (prefab) {
            counted = "components";
        }
        const json::Value* items = parsed.value().find(counted);
        result[counted] = items != nullptr ? items->size() : 0;
    }
    print(result);
    return errors.empty() ? kExitOk : kExitFailure;
}

template <typename Parse>
slash::Result<std::string> format_checked(std::string_view text, Parse parse) {
    auto parsed = json::parse(text);
    if (!parsed) {
        return parsed.error();
    }
    if (auto checked = parse(parsed.value()); !checked) {
        return checked.error();
    }
    return json::write(parsed.value()) + "\n";
}

int cmd_scene_format(const std::string& path, bool check) {
    auto text = slash::platform::read_file(path);
    if (!text) {
        return failure("could not read the file", text.error());
    }
    world::ComponentRegistry registry = make_registry();
    std::optional<slash::plugin::Plugins> plugins(std::in_place, registry);
    const bool unbuilt =
        add_project_types(registry, *plugins, path) == slash::runtime::GameplayTypes::Declared;
    if (unbuilt) {
        plugins.reset();
        registry = make_registry();
        plugins.emplace(registry);
        (void)slash::runtime::load_plugins(*plugins, project_folder(path));
    }
    auto formatted = [&]() -> slash::Result<std::string> {
        if (path.ends_with(slash::canvas::kSpriteFramesSuffix)) {
            return format_checked(text.value(), slash::canvas::parse_sprite_frames);
        }
        if (path.ends_with(slash::canvas::kMaterialSuffix)) {
            return format_checked(text.value(), slash::canvas::parse_material);
        }
        if (slash::world::has_suffix(path, slash::canvas::kProcessMaterialSuffix)) {
            return format_checked(text.value(), slash::canvas::parse_process_material);
        }
        if (path.ends_with(slash::animation::kAnimationSuffix)) {
            return format_checked(text.value(), slash::animation::parse_animation_library);
        }
        if (path.ends_with(slash::animation::kTreeSuffix)) {
            return format_checked(text.value(), [](const json::Value& doc) {
                return slash::animation::parse_tree(doc);
            });
        }
        if (path.ends_with(slash::canvas::kTileSetSuffix)) {
            return format_checked(text.value(), slash::canvas::parse_tileset);
        }
        if (path.ends_with(slash::text::kFontSuffix)) {
            return format_checked(text.value(), slash::text::parse_font);
        }
        if (path.ends_with(slash::ui::kThemeSuffix)) {
            return format_checked(text.value(), slash::ui::parse_theme);
        }
        if (path.ends_with(slash::audio::kStreamSuffix)) {
            return format_checked(text.value(), slash::audio::parse_stream_file);
        }
        if (path.ends_with(slash::audio::kBusLayoutSuffix)) {
            return format_checked(text.value(), slash::audio::parse_bus_layout);
        }
        if (path.ends_with(slash::navigation::kMeshSuffix)) {
            return format_checked(text.value(), slash::navigation::parse_mesh);
        }
        if (slash::world::has_suffix(path, slash::navigation::kPolygonSuffix)) {
            return format_checked(text.value(), slash::navigation::parse_polygon);
        }
        if (path.ends_with(slash::npc::kBrainSuffix)) {
            return format_checked(text.value(), [&path](const json::Value& brain) {
                return slash::npc::parse_brain(brain, prefab_reader(path));
            });
        }
        if (path.ends_with(slash::npc::kQuestSuffix)) {
            return format_checked(text.value(), [](const json::Value& quest) {
                return slash::npc::parse_quest(quest);
            });
        }
        if (path.ends_with(slash::npc::kDialogueSuffix)) {
            return format_checked(text.value(), [](const json::Value& dialogue) {
                return slash::npc::parse_dialogue(dialogue);
            });
        }
        if (slash::world::has_suffix(path, slash::scene3d::kMeshLibrarySuffix)) {
            return format_checked(text.value(), slash::scene3d::parse_mesh_library);
        }
        if (path.ends_with(slash::scene3d::kStandardMaterialSuffix)) {
            return format_checked(text.value(), slash::scene3d::parse_standard_material);
        }
        if (path.ends_with(slash::scene3d::kLightmapSuffix)) {
            return format_checked(text.value(), slash::scene3d::parse_lightmap);
        }
        if (slash::world::has_suffix(path, slash::scene3d::kVoxelGISuffix)) {
            return format_checked(text.value(), slash::scene3d::parse_voxel_gi);
        }
        if (path.ends_with(slash::procedural::kTextureSuffix)) {
            return format_checked(text.value(), slash::procedural::parse_texture);
        }
        const auto checked_by = [](auto validate) {
            return [validate](const json::Value& doc) -> slash::Result<void> {
                const auto errors = validate(doc);
                if (!errors.empty()) {
                    return slash::make_error(slash::ErrorCode::InvalidArgument,
                                             errors.front().path + ": " + errors.front().message);
                }
                return {};
            };
        };
        const auto format_validated = [&](auto validate) {
            return format_checked(text.value(), checked_by(validate));
        };
        if (world::is_character_path(path)) {
            return format_validated(world::validate_character);
        }
        if (world::is_creature_path(path)) {
            return format_validated(world::validate_creature);
        }
        if (world::is_vehicle_path(path)) {
            return format_validated(world::validate_vehicle);
        }
        if (path.ends_with(slash::scene3d::kModelRecipeSuffix)) {
            return format_validated(
                [](const json::Value& doc) { return slash::scene3d::validate_model_recipe(doc); });
        }
        if (path.ends_with(command::kReplaySuffix)) {
            return format_validated(command::validate_replay);
        }
        if (path.ends_with(command::kTestSuffix)) {
            return format_validated(command::validate_test);
        }
        if (path.ends_with(slash::soundtrack::kScoreSuffix)) {
            return format_checked(text.value(), slash::soundtrack::parse_score);
        }
        if (path.ends_with(slash::procedural::kScatterSuffix)) {
            return format_checked(text.value(), slash::procedural::parse_scatter);
        }
        if (path.ends_with(slash::procedural::kPcgSuffix)) {
            return format_checked(text.value(), slash::procedural::parse_pcg);
        }
        if (world::is_physics_material_path(path)) {
            return format_checked(text.value(), world::parse_physics_material);
        }
        if (world::is_foliage_path(path)) {
            return format_checked(
                text.value(), [](const json::Value& file) { return world::parse_foliage(file); });
        }
        if (world::is_groom_path(path)) {
            return format_checked(text.value(),
                                  [](const json::Value& file) { return world::parse_groom(file); });
        }
        if (world::is_damage_path(path)) {
            return format_validated(world::validate_damage);
        }
        if (world::is_face_path(path)) {
            return format_validated(world::validate_face);
        }
        if (world::is_shapes_path(path)) {
            return format_validated(world::validate_shapes);
        }
        if (world::is_vfx_path(path)) {
            return format_validated(world::validate_vfx);
        }
        if (slash::scene3d::is_pipeline_path(path)) {
            return format_validated(slash::scene3d::validate_pipeline);
        }
        if (world::is_fluid_path(path)) {
            return format_validated(world::validate_fluid);
        }
        if (world::is_grains_path(path)) {
            return format_validated(world::validate_grains);
        }
        if (world::is_water_path(path)) {
            return format_validated(world::validate_water);
        }
        if (path.ends_with(slash::npc::kAbilitiesSuffix)) {
            return format_validated(slash::npc::validate_abilities);
        }
        if (world::is_ragdoll_path(path)) {
            return format_checked(
                text.value(), [](const json::Value& file) { return world::parse_ragdoll(file); });
        }
        if (path.ends_with(world::kPrefabSuffix)) {
            return world::format_prefab(registry, text.value(), prefab_reader(path));
        }
        return world::format_scene(registry, text.value(), prefab_reader(path));
    }();
    if (!formatted) {
        if (unbuilt) {
            return failure("could not format the file; the game's code is not built, so its "
                           "components are unknown (build it with \"slash-cli build\")",
                           formatted.error());
        }
        return failure("could not format the file", formatted.error());
    }
    const bool canonical = formatted.value() == text.value();
    json::Value result;
    if (check) {
        result["canonical"] = canonical;
        print(result);
        return canonical ? kExitOk : kExitFailure;
    }
    if (!canonical) {
        if (auto written = slash::platform::write_file(path, formatted.value()); !written) {
            return failure("could not write the file", written.error());
        }
    }
    result["changed"] = !canonical;
    print(result);
    return kExitOk;
}

int cmd_scene(const std::vector<std::string>& args) {
    if (args.empty()) {
        return usage_error("scene needs a subcommand: validate or format");
    }
    const std::string& action = args[0];
    std::string path;
    bool check = false;
    for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--check" && action == "format") {
            check = true;
        } else if (path.empty() && !args[i].starts_with("--")) {
            path = args[i];
        } else {
            return usage_error("unexpected argument for scene " + action + ": " + args[i]);
        }
    }
    if (action != "validate" && action != "format") {
        return usage_error("unknown scene subcommand: " + action);
    }
    if (path.empty()) {
        return usage_error("scene " + action + " needs a file path");
    }
    if (action == "format" && slash::scene3d::is_model_path(path) &&
        !path.ends_with(slash::scene3d::kModelRecipeSuffix) && !world::is_character_path(path) &&
        !world::is_creature_path(path) && !world::is_vehicle_path(path)) {
        return usage_error("scene format leaves models as the tools that made them wrote them");
    }
    return action == "validate" ? cmd_scene_validate(path) : cmd_scene_format(path, check);
}

int cmd_schema(std::vector<std::string> args) {
    if (args.size() == 1) {
        args[0] = std::string(world::current_param_value("schema.get", "kind", args[0]));
    }
    using SchemaFunction = std::function<json::Value()>;
    const std::pair<std::string_view, SchemaFunction> kSchemas[] = {
        {"scene", [] { return world::scene_schema(make_registry()); }},
        {"prefab", [] { return world::prefab_schema(make_registry()); }},
        {"frames", slash::canvas::sprite_frames_schema},
        {"material", slash::canvas::material_schema},
        {"particles", slash::canvas::process_material_schema},
        {"animation", slash::animation::animation_schema},
        {"animtree", slash::animation::tree_schema},
        {"tileset", slash::canvas::tileset_schema},
        {"font", slash::text::font_schema},
        {"theme", slash::ui::theme_schema},
        {"audio", slash::audio::stream_file_schema},
        {"bus_layout", slash::audio::bus_layout_schema},
        {"navmesh", slash::navigation::mesh_schema},
        {"navmesh2d", slash::navigation::polygon_schema},
        {"npc", slash::npc::brain_schema},
        {"quest", slash::npc::quest_schema},
        {"dialogue", slash::npc::dialogue_schema},
        {"blocks", slash::scene3d::mesh_library_schema},
        {"lightmap", slash::scene3d::lightmap_schema},
        {"voxel_light", slash::scene3d::voxel_gi_schema},
        {"model", slash::scene3d::model_recipe_schema},
        {"standard_material", slash::scene3d::standard_material_schema},
        {"texture", slash::procedural::texture_schema},
        {"scatter", slash::procedural::scatter_schema},
        {"pcg", slash::procedural::pcg_schema},
        {"physics_material", world::physics_material_schema},
        {"ragdoll", world::ragdoll_schema},
        {"foliage", world::foliage_schema},
        {"groom", world::groom_schema},
        {"damage", world::damage_schema},
        {"character", world::character_schema},
        {"face", world::face_schema},
        {"shapes", []() { return world::shapes_schema(); }},
        {"creature", world::creature_schema},
        {"vehicle", world::vehicle_schema},
        {"vfx", world::vfx_schema},
        {"pipeline", slash::scene3d::pipeline_schema},
        {"fluid", world::fluid_schema},
        {"grains", world::grains_schema},
        {"water", world::water_schema},
        {"abilities", slash::npc::abilities_schema},
        {"replay", command::replay_schema},
        {"test", command::test_schema},
        {"score", slash::soundtrack::score_schema},
        {"storyboard", slash::storyboard::file_schema},
        {"project", slash::runtime::project_schema},
        {"sdk", slash::exporter::sdk_schema},
        {"plugin", slash::plugin::plugin_file_schema},
        {"providers", slash::ai::config_schema},
        {"bench", slash::bench::task_schema},
        {"presets", slash::exporter::presets_schema}};
    const std::pair<std::string_view, SchemaFunction>* schema_entry = nullptr;
    if (args.size() == 1) {
        for (const auto& entry : kSchemas) {
            if (entry.first == args[0]) {
                schema_entry = &entry;
            }
        }
    }
    if (args.size() != 1 || schema_entry == nullptr) {
        return usage_error(
            "schema takes one argument: scene, prefab, frames, material, "
            "particles, animation, animtree, tileset, font, theme, audio, "
            "bus_layout, navmesh, navmesh2d, npc, quest, dialogue, blocks, lightmap, "
            "voxel_light, model, "
            "standard_material, "
            "texture, scatter, pcg, physics_material, ragdoll, foliage, groom, damage, "
            "character, face, creature, "
            "vehicle, vfx, fluid, grains, water, pipeline, abilities, "
            "replay, test, score, "
            "storyboard, "
            "project, presets, sdk, plugin, providers or bench");
    }
    const json::Value schema = schema_entry->second();
    const std::string text = json::write(schema) + "\n";
    std::fwrite(text.data(), 1, text.size(), stdout);
    return kExitOk;
}

json::Value problem_item(std::string file, std::string path, json::Value message) {
    json::Value item;
    item["file"] = std::move(file);
    item["path"] = std::move(path);
    item["message"] = std::move(message);
    return item;
}

template <typename Validate>
void validate_file(const std::string& folder, std::string_view file, Validate validate,
                   json::Array& errors) {
    const std::string path = slash::runtime::join_path(folder, file);
    auto text = slash::platform::read_file(path);
    if (!text) {
        return;
    }
    auto parsed = json::parse(text.value());
    std::vector<json::ValidationError> problems;
    if (!parsed) {
        problems.push_back({"", parsed.error().message});
    } else {
        problems = validate(parsed.value());
    }
    for (const json::ValidationError& problem : problems) {
        errors.push_back(problem_item(std::string(file), problem.path, problem.message));
    }
}

int cmd_project(const std::vector<std::string>& args) {
    if (args.empty() || args[0] != "validate" || args.size() > 2) {
        return usage_error("project takes one subcommand: validate [dir]");
    }
    const std::string folder = args.size() == 2 ? args[1] : ".";
    const std::string path = slash::runtime::join_path(folder, slash::runtime::kProjectFile);
    if (!slash::platform::exists(path)) {
        return failure(
            "could not read the project",
            slash::make_error(slash::ErrorCode::NotFound, "no project.json in " + folder));
    }
    json::Array errors;
    validate_file(folder, slash::runtime::kProjectFile, slash::runtime::validate_project, errors);
    validate_file(folder, slash::exporter::kPresetsFile, slash::exporter::validate_presets, errors);
    validate_file(folder, slash::ai::kConfigFile, slash::ai::check_config, errors);
    if (auto project = slash::runtime::load_project(folder); project) {
        const auto check = [&](const std::string& file, std::string_view at, auto validate) {
            if (file.empty()) {
                return;
            }
            if (slash::platform::exists(slash::runtime::join_path(folder, file))) {
                validate_file(folder, file, validate, errors);
            } else {
                errors.push_back(problem_item(std::string(slash::runtime::kProjectFile),
                                              std::string(at), "no file \"" + file + "\""));
            }
        };
        check(project.value().gui_theme, "/ui/theme", slash::ui::validate_theme);
        for (std::size_t i = 0; i < project.value().plugins.size(); ++i) {
            check(project.value().plugins[i], "/plugins/" + std::to_string(i),
                  slash::plugin::validate_plugin_file);
        }
        check(project.value().audio.bus_layout, "/audio/bus_layout",
              slash::audio::validate_bus_layout);
        const std::vector<std::string>& translations =
            project.value().internationalization.translations;
        for (std::size_t i = 0; i < translations.size(); ++i) {
            const std::string& file = translations[i];
            const std::string at = "/localization/translations/" + std::to_string(i);
            auto text = slash::platform::read_file(slash::runtime::join_path(folder, file));
            if (!text) {
                errors.push_back(problem_item(std::string(slash::runtime::kProjectFile),
                                              std::string(at), "no file \"" + file + "\""));
                continue;
            }
            auto read = slash::l10n::read_translation_file(file, text.value());
            std::vector<std::string> messages;
            if (!read) {
                messages.push_back(read.error().message);
            } else {
                for (const auto& problem : read.value().problems) {
                    messages.push_back(problem.line > 0 ? "line " + std::to_string(problem.line) +
                                                              ": " + problem.message
                                                        : problem.message);
                }
            }
            for (std::string& message : messages) {
                errors.push_back(problem_item(file, "", std::move(message)));
            }
        }
        const auto presets = slash::exporter::load_presets(folder);
        std::vector<const slash::exporter::Preset*> preset_list;
        if (presets) {
            for (const auto& [name, preset] : presets.value()) {
                preset_list.push_back(&preset);
            }
        }
        for (const slash::exporter::IconProblem& problem :
             slash::exporter::check_icons(folder, project.value(), preset_list)) {
            errors.push_back(problem_item(problem.file, problem.path, problem.message));
        }
        const json::Value sdks = slash::exporter::check_sdks(folder, "", false, false);
        for (const json::Value& problem : sdks.find("problems")->as_array()) {
            const std::string& sdk = problem.find("sdk")->as_string();
            const json::Value* at = problem.find("path");
            errors.push_back(problem_item(
                sdk == slash::exporter::kPresetsFile || sdk == slash::runtime::kProjectFile
                    ? sdk
                    : sdk + "/" + std::string(slash::exporter::kSdkFile),
                at != nullptr ? at->as_string() : std::string(), *problem.find("message")));
        }
    }
    command::SessionOptions options;
    options.project_root = folder;
    Engine engine(options);
    command::Reply checked = engine.session->call("storyboard.check", json::Object{});
    json::Value result;
    if (!checked.ok) {
        errors.push_back(problem_item("storyboard", "", checked.message));
    } else {
        if (json::Value* found = checked.value.find("errors"); found != nullptr) {
            for (json::Value& error : found->as_array()) {
                errors.push_back(std::move(error));
            }
        }
        if (json::Value* warnings = checked.value.find("warnings"); warnings != nullptr) {
            result["warnings"] = std::move(*warnings);
        }
    }
    command::Reply textures = engine.session->call("texture.check", json::Object{});
    if (!textures.ok) {
        errors.push_back(problem_item("textures", "", textures.message));
    } else if (json::Value* found = textures.value.find("errors"); found != nullptr) {
        for (json::Value& error : found->as_array()) {
            errors.push_back(std::move(error));
        }
    }
    if (auto listed = slash::platform::list_files(folder,
                                                  [](std::string_view dir) {
                                                      return dir != "build/" && dir != ".slash/" &&
                                                             dir != "storyboard/";
                                                  });
        listed) {
        const slash::world::FileReader reader = slash::runtime::folder_reader(folder);
        const slash::scene3d::ModelReader model_reader = [&reader](std::string_view p) {
            return reader(p);
        };
        std::shared_ptr<const slash::scene3d::FaceBase> validate_base;
        const auto get_validate_base = [&]() -> std::shared_ptr<const slash::scene3d::FaceBase> {
            if (!validate_base) {
                auto loaded = slash::scene3d::face_base(false);
                validate_base =
                    loaded ? std::move(loaded).value() : slash::scene3d::stand_in_base();
            }
            return validate_base;
        };
        for (const std::string& file : listed.value()) {
            if (!slash::world::is_face_path(file) && !slash::world::is_character_path(file) &&
                !slash::world::is_shapes_path(file)) {
                continue;
            }
            auto text = reader(file);
            if (!text) {
                errors.push_back(problem_item(file, "", text.error().message));
                continue;
            }
            auto parsed = json::parse(text.value());
            if (!parsed) {
                errors.push_back(problem_item(file, "", parsed.error().message));
                continue;
            }
            if (slash::world::is_shapes_path(file)) {
                const auto problems = slash::world::validate_shapes(parsed.value());
                for (const json::ValidationError& problem : problems) {
                    errors.push_back(problem_item(file, problem.path, problem.message));
                }
                continue;
            }
            if (slash::world::is_face_path(file)) {
                const auto problems = slash::world::validate_face(parsed.value());
                for (const json::ValidationError& problem : problems) {
                    errors.push_back(problem_item(file, problem.path, problem.message));
                }
                if (problems.empty()) {
                    auto face = slash::world::parse_face(parsed.value(), reader);
                    if (!face) {
                        errors.push_back(problem_item(file, "", face.error().message));
                    } else if (face.value().head == "standard") {
                        auto built =
                            face.value().baked.empty()
                                ? slash::scene3d::build_standard_head(*get_validate_base(),
                                                                      face.value(), model_reader)
                                : slash::scene3d::resolve_standard_head(face.value(), model_reader);
                        if (!built) {
                            errors.push_back(problem_item(file, "", built.error().message));
                        }
                    }
                }
            } else {
                const auto problems =
                    slash::scene3d::check_character_model(text.value(), model_reader);
                for (const json::ValidationError& problem : problems) {
                    errors.push_back(problem_item(file, problem.path, problem.message));
                }
                if (problems.empty()) {
                    auto recipe = slash::world::parse_character(parsed.value(), reader);
                    if (recipe && recipe.value().face.head == "standard") {
                        auto built =
                            recipe.value().face.baked.empty()
                                ? slash::scene3d::build_standard_head(
                                      *get_validate_base(), recipe.value().face, model_reader)
                                : slash::scene3d::resolve_standard_head(recipe.value().face,
                                                                        model_reader);
                        if (!built) {
                            errors.push_back(problem_item(file, "/face", built.error().message));
                        }
                    }
                }
            }
        }
    }
    result["valid"] = errors.empty();
    if (!errors.empty()) {
        result["errors"] = std::move(errors);
    }
    print(result);
    return result.find("errors") == nullptr ? kExitOk : kExitFailure;
}

int cmd_test(const std::vector<std::string>& args) {
    command::SessionOptions options;
    json::Array paths;
    json::Array tests;
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--project" || args[i] == "--test") {
            if (i + 1 >= args.size()) {
                return usage_error(args[i] + " needs a value");
            }
            if (args[i] == "--project") {
                options.project_root = args[++i];
            } else {
                tests.emplace_back(args[++i]);
            }
        } else if (!args[i].starts_with("--")) {
            paths.emplace_back(args[i]);
        } else {
            return usage_error("unexpected argument for test: " + args[i]);
        }
    }
    json::Value params = json::Object{};
    if (!paths.empty()) {
        params["paths"] = std::move(paths);
    }
    if (!tests.empty()) {
        params["tests"] = std::move(tests);
    }
    Engine engine(options);
    const command::Reply reply = engine.session->call("test.run", params);
    if (!reply.ok) {
        print(error_json(reply));
        return kExitFailure;
    }
    print(reply.value);
    return reply.value.find("failed")->size() == 0 ? kExitOk : kExitFailure;
}

int run_bench_live(const slash::bench::Options& options, const std::string& providers,
                   const std::string& role, int max_turns) {
    auto text = slash::platform::read_file(providers);
    if (!text) {
        return failure("could not read the providers file", text.error());
    }
    auto document = json::parse(text.value());
    if (!document) {
        return failure("could not read the providers file", document.error());
    }
    auto config = slash::ai::parse_config(document.value());
    if (!config) {
        return failure("could not read the providers file", config.error());
    }
    slash::ai::OpenOptions open_options;
    open_options.project_root = std::filesystem::path(providers).parent_path().generic_string();
    if (open_options.project_root.empty()) {
        open_options.project_root = ".";
    }
    auto opened = slash::ai::open(config.value(), role, open_options);
    if (!opened) {
        return failure("could not open the provider", opened.error());
    }
    slash::bench::Live live;
    live.provider = opened.value().provider;
    live.max_turns = max_turns;
    auto report = slash::bench::run_live(options, live);
    if (!report) {
        return failure("could not run the benchmark", report.error());
    }
    print(report.value());
    return report.value().find("failed")->size() == 0 ? kExitOk : kExitFailure;
}

constexpr std::string_view kBenchRuntimeUsage =
    R"(Usage: slash-cli bench runtime [options]

Run the procedural runtime performance benchmark scenes and print JSON metrics.

Options:
  --list                   List available runtime benchmark scenes as JSON
  --scene <name>           Run only this scene (repeatable)
  --driver <name>          software (default), null, auto, vulkan, metal, d3d12,
                           opengl or opengl_es
  --width <px>             Render target width (default 1280)
  --height <px>            Render target height (default 720)
  --warmup <n>             Warmup frames before timing (default 2)
  --frames <n>             Timed frames per scene (default 10)
  --scale <float>          Scene size multiplier in (0, 1] (default 1.0)
  --out <file>             Write the JSON report to this file
  --baseline <file>        Compare against this baseline report; exit 1 on regression
  --tolerance <fraction>   Regression fraction allowed above baseline (default 0.05)
  --help, -h               Show this help text
)";

int cmd_bench_runtime(const std::vector<std::string>& args) {
    bool list = false;
    slash::bench::RuntimeOptions options;
    std::string out_path;
    std::string baseline_path;
    double tolerance = 0.05;
    constexpr std::uint64_t kMaxU32 = std::numeric_limits<std::uint32_t>::max();
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        const bool has_value = i + 1 < args.size();
        if (arg == "--help" || arg == "-h") {
            std::fwrite(kBenchRuntimeUsage.data(), 1, kBenchRuntimeUsage.size(), stdout);
            return kExitOk;
        }
        if (arg == "--list") {
            list = true;
        } else if (arg == "--scene" && has_value) {
            options.scenes.push_back(args[++i]);
        } else if (arg == "--driver" && has_value) {
            options.driver = args[++i];
        } else if (arg == "--width" && has_value) {
            std::uint64_t value = 0;
            if (!parse_u64(args[++i], value) || value == 0 || value > kMaxU32) {
                return usage_error("--width takes a positive integer");
            }
            options.width = static_cast<std::uint32_t>(value);
        } else if (arg == "--height" && has_value) {
            std::uint64_t value = 0;
            if (!parse_u64(args[++i], value) || value == 0 || value > kMaxU32) {
                return usage_error("--height takes a positive integer");
            }
            options.height = static_cast<std::uint32_t>(value);
        } else if (arg == "--warmup" && has_value) {
            std::uint64_t value = 0;
            if (!parse_u64(args[++i], value) || value > kMaxU32) {
                return usage_error("--warmup takes a non-negative integer");
            }
            options.warmup_frames = static_cast<std::uint32_t>(value);
        } else if (arg == "--frames" && has_value) {
            std::uint64_t value = 0;
            if (!parse_u64(args[++i], value) || value == 0 || value > kMaxU32) {
                return usage_error("--frames takes a positive integer");
            }
            options.frames = static_cast<std::uint32_t>(value);
        } else if (arg == "--scale" && has_value) {
            if (!parse_double(args[++i], options.scale) || !std::isfinite(options.scale) ||
                options.scale <= 0.0 || options.scale > 1.0) {
                return usage_error("--scale takes a number in (0, 1]");
            }
        } else if (arg == "--out" && has_value) {
            out_path = args[++i];
        } else if (arg == "--baseline" && has_value) {
            baseline_path = args[++i];
        } else if (arg == "--tolerance" && has_value) {
            if (!parse_double(args[++i], tolerance) || !std::isfinite(tolerance) ||
                tolerance < 0.0) {
                return usage_error("--tolerance takes a non-negative fraction, such as 0.05");
            }
        } else {
            return usage_error("unexpected argument for bench runtime: " + arg);
        }
    }
    if (list) {
        json::Array scenes;
        for (const slash::bench::RuntimeSceneInfo& info : slash::bench::runtime_scenes()) {
            json::Value item;
            item["name"] = std::string(info.name);
            item["description"] = std::string(info.description);
            scenes.push_back(std::move(item));
        }
        json::Value out;
        out["scenes"] = std::move(scenes);
        print(out);
        return kExitOk;
    }
    auto report = slash::bench::run_runtime(options);
    if (!report) {
        return failure("could not run the runtime benchmark", report.error());
    }
    json::Value result = std::move(report.value());
    bool regressed = false;
    if (!baseline_path.empty()) {
        auto text = slash::platform::read_file(baseline_path);
        if (!text) {
            return failure("could not read the baseline", text.error());
        }
        auto baseline = json::parse(text.value());
        if (!baseline) {
            return failure("could not read the baseline", baseline.error());
        }
        json::Array found = slash::bench::runtime_regressions(result, baseline.value(), tolerance);
        regressed = !found.empty();
        result["regressions"] = std::move(found);
    }
    if (!out_path.empty()) {
        if (auto written = slash::platform::write_file(out_path, json::write(result) + "\n");
            !written) {
            return failure("could not write the runtime benchmark report", written.error());
        }
    }
    print(result);
    return regressed ? kExitFailure : kExitOk;
}

int cmd_bench(const std::vector<std::string>& args) {
    if (!args.empty() && args[0] == "runtime") {
        return cmd_bench_runtime(std::vector<std::string>(args.begin() + 1, args.end()));
    }
    std::string folder = "bench/tasks";
    std::string work = "build/bench";
    std::string baseline_path;
    std::vector<std::string> names;
    bool update = false;
    double tolerance = 0.05;
    std::string providers;
    std::string role;
    std::uint64_t max_turns = 20;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        const bool has_value = i + 1 < args.size();
        if (arg == "--tasks" && has_value) {
            folder = args[++i];
        } else if (arg == "--task" && has_value) {
            names.push_back(args[++i]);
        } else if (arg == "--work" && has_value) {
            work = args[++i];
        } else if (arg == "--baseline" && has_value) {
            baseline_path = args[++i];
        } else if (arg == "--tolerance" && has_value) {
            if (!parse_double(args[++i], tolerance) || tolerance < 0.0) {
                return usage_error("--tolerance takes a fraction, such as 0.05");
            }
        } else if (arg == "--update") {
            update = true;
        } else if (arg == "--live" && has_value) {
            providers = args[++i];
        } else if (arg == "--role" && has_value) {
            role = args[++i];
        } else if (arg == "--max-turns" && has_value) {
            if (!parse_u64(args[++i], max_turns) || max_turns == 0 || max_turns > 1000) {
                return usage_error("--max-turns takes a number from 1 to 1000");
            }
        } else {
            return usage_error("unexpected argument for bench: " + arg);
        }
    }
    if (update && baseline_path.empty()) {
        return usage_error("--update needs --baseline, the file to write");
    }
    if (!providers.empty() && !baseline_path.empty()) {
        return usage_error("live runs are not compared with a baseline; leave out --baseline");
    }
    if (providers.empty() && !role.empty()) {
        return usage_error("--role picks a model for --live");
    }
    auto tasks = slash::bench::load_tasks(folder, names);
    if (!tasks) {
        return failure("could not load the benchmark's tasks", tasks.error());
    }
    slash::bench::Options options;
    options.tasks = std::move(tasks.value());
    options.work = work;
    options.with_session = [](const std::string& root,
                              const std::function<void(command::Session&)>& use) {
        command::SessionOptions session_options;
        session_options.project_root = root;
        Engine engine(session_options);
        use(*engine.session);
    };
    if (!providers.empty()) {
        return run_bench_live(options, providers, role, static_cast<int>(max_turns));
    }
    auto report = slash::bench::run(options);
    if (!report) {
        return failure("could not run the benchmark", report.error());
    }
    json::Value result = std::move(report.value());
    const bool passed = result.find("failed")->size() == 0;
    if (update) {
        if (!passed) {
            print(result);
            slash::log::error("a task failed, so the baseline was not written",
                              {{"path", baseline_path}});
            return kExitFailure;
        }
        json::Value baseline = slash::bench::baseline_of(result);
        if (!names.empty() && slash::platform::exists(baseline_path)) {
            auto text = slash::platform::read_file(baseline_path);
            auto old = text ? json::parse(text.value()) : slash::Result<json::Value>(text.error());
            if (!old) {
                return failure("could not read the baseline", old.error());
            }
            json::Value merged = std::move(old.value());
            for (const auto& [name, measured] : baseline["tasks"].as_object()) {
                merged["tasks"][name] = measured;
            }
            merged["setup"] = baseline["setup"];
            std::int64_t calls = 0;
            std::int64_t tokens = 0;
            for (const auto& [name, measured] : merged["tasks"].as_object()) {
                calls += measured.find("calls")->as_int();
                tokens += measured.find("tokens")->as_int();
            }
            merged["total"]["calls"] = calls;
            merged["total"]["tokens"] = tokens;
            baseline = std::move(merged);
        }
        if (auto written = slash::platform::write_file(baseline_path, json::write(baseline) + "\n");
            !written) {
            return failure("could not write the baseline", written.error());
        }
        print(result);
        return kExitOk;
    }
    bool regressed = false;
    if (!baseline_path.empty()) {
        auto text = slash::platform::read_file(baseline_path);
        if (!text) {
            return failure("could not read the baseline", text.error());
        }
        auto baseline = json::parse(text.value());
        if (!baseline) {
            return failure("could not read the baseline", baseline.error());
        }
        json::Array found = slash::bench::regressions(result, baseline.value(), tolerance);
        regressed = !found.empty();
        result["regressions"] = std::move(found);
    }
    print(result);
    return passed && !regressed ? kExitOk : kExitFailure;
}

int cmd_call(const std::vector<std::string>& args) {
    SessionArgs session_args;
    std::string name;
    std::string params_text;
    bool have_params = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        std::string error;
        if (parse_session_arg(args, i, session_args, error)) {
            if (!error.empty()) {
                return usage_error(error);
            }
        } else if (args[i] == "--save") {
            session_args.save = true;
        } else if (name.empty() && !args[i].starts_with("--")) {
            name = args[i];
        } else if (!have_params && (args[i] == "-" || !args[i].starts_with("--"))) {
            params_text = args[i];
            have_params = true;
        } else {
            return usage_error("unexpected argument for call: " + args[i]);
        }
    }
    if (name.empty()) {
        return usage_error("call needs a command name, e.g. slash-cli call engine.describe");
    }
    if (params_text == "-") {
        params_text.assign(std::istreambuf_iterator<char>(std::cin), {});
    }
    json::Value params = json::Object{};
    if (have_params) {
        auto parsed = json::parse(params_text);
        if (!parsed) {
            return usage_error("params are not valid JSON: " + parsed.error().message);
        }
        params = std::move(parsed).value();
    }

    std::unique_ptr<slash::history::Recorder> history;
    if (auto opened = slash::server::open_history_recorder(session_args.options.project_root, {},
                                                           slash::server::HistoryWriter::Call);
        !opened) {
        slash::log::warn("no project history for this call", {{"detail", opened.error().message}});
    } else {
        history = std::move(opened).value();
    }
    session_args.options.history = history.get();
    Engine engine(session_args.options);
    command::Session& session = *engine.session;
    if (!session_args.scene.empty()) {
        if (const auto opened = open_scene_arg(session, session_args.scene); !opened.ok) {
            print(error_json(opened));
            return kExitFailure;
        }
    }
    const command::Reply reply = session.call(name, params);
    if (!reply.ok) {
        print(error_json(reply));
        return kExitFailure;
    }
    if (session_args.save) {
        if (const auto saved = session.call("scene.save", json::Object{}); !saved.ok) {
            print(error_json(saved));
            return kExitFailure;
        }
    }
    print(reply.value);
    return kExitOk;
}

int cmd_docs(const std::vector<std::string>& args) {
    SessionArgs session_args;
    std::string out = "api-docs";
    bool strict = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        std::string error;
        if (parse_session_arg(args, i, session_args, error)) {
            if (!error.empty()) {
                return usage_error(error);
            }
        } else if (args[i] == "--out") {
            if (i + 1 >= args.size()) {
                return usage_error("--out needs a folder");
            }
            out = args[++i];
        } else if (args[i] == "--strict") {
            strict = true;
        } else {
            return usage_error("unexpected argument for docs: " + args[i]);
        }
    }
    Engine engine(session_args.options);
    const command::Reply reply =
        engine.session->call("engine.describe", json::parse(R"({"full": true})").value());
    if (!reply.ok) {
        print(error_json(reply));
        return kExitFailure;
    }
    if (auto made = slash::platform::create_directories(out); !made) {
        return failure("could not make the folder for the docs", made.error());
    }
    json::Array pages;
    for (const command::ReferencePage& page : command::reference_pages(reply.value)) {
        const std::string path = out + "/" + page.path;
        if (auto written = slash::platform::write_file(path, page.text); !written) {
            return failure("could not write a docs page", written.error());
        }
        pages.emplace_back(path);
    }
    json::Array missing;
    for (std::string& name : command::undocumented(reply.value)) {
        missing.emplace_back(std::move(name));
    }
    json::Value result;
    result["pages"] = std::move(pages);
    result["undocumented"] = missing;
    print(result);
    return strict && !missing.empty() ? kExitFailure : kExitOk;
}

int cmd_rpc(const std::vector<std::string>& args) {
    SessionArgs session_args;
    for (std::size_t i = 0; i < args.size(); ++i) {
        std::string error;
        if (!parse_session_arg(args, i, session_args, error)) {
            return usage_error("unexpected argument for rpc: " + args[i]);
        }
        if (!error.empty()) {
            return usage_error(error);
        }
    }
    slash::server::Work work(session_args.options.project_root, "slash-cli rpc");
    session_args.options.journal = work.journal();
    session_args.options.history = work.history();
    Engine engine(session_args.options);
    command::Session& session = *engine.session;
    work.watch(session);
    work.add_editor_command(engine.commands);
    if (!session_args.scene.empty()) {
        if (const auto opened = open_scene_arg(session, session_args.scene); !opened.ok) {
            print(error_json(opened));
            return kExitFailure;
        }
    }
    slash::server::StdinLines input;
    constexpr std::chrono::milliseconds kWatchPoll{50};
    while (!input.ended()) {
        work.poll();
        const std::optional<std::string> line = input.next(kWatchPoll);
        if (!line || line->find_first_not_of(" \t") == std::string::npos) {
            continue;
        }
        if (const std::string response = command::rpc::handle(session, *line); !response.empty()) {
            const std::string out = response + "\n";
            std::fwrite(out.data(), 1, out.size(), stdout);
            std::fflush(stdout);
        }
    }
    return kExitOk;
}

int cmd_serve(const std::vector<std::string>& args) {
    SessionArgs session_args;
    slash::server::ServerOptions server_options;
    for (std::size_t i = 0; i < args.size(); ++i) {
        std::string error;
        if (!parse_session_arg(args, i, session_args, error) &&
            !parse_server_arg(args, i, server_options, error)) {
            return usage_error("unexpected argument for serve: " + args[i]);
        }
        if (!error.empty()) {
            return usage_error(error);
        }
    }
    slash::server::Work work(session_args.options.project_root, "slash-cli serve");
    session_args.options.journal = work.journal();
    session_args.options.history = work.history();
    Engine engine(session_args.options);
    command::Session& session = *engine.session;
    work.watch(session);
    work.add_editor_command(engine.commands);
    if (!session_args.scene.empty()) {
        if (const auto opened = open_scene_arg(session, session_args.scene); !opened.ok) {
            print(error_json(opened));
            return kExitFailure;
        }
    }
    auto server = slash::server::Server::start(session, server_options);
    if (!server) {
        return failure("could not start the server", server.error());
    }
    const EndpointFile endpoint_file(session_args.options.project_root, server.value()->endpoint());
    json::Value started = server.value()->endpoint().to_json();
    started["endpoint_file"] = endpoint_file.path();
    print(started);
    std::fflush(stdout);

    std::signal(SIGINT, request_stop);
    std::signal(SIGTERM, request_stop);
    while (g_stop_requested == 0) {
        server.value()->poll(std::chrono::milliseconds(100));
        session.poll_assets();
        work.poll();
    }
    server.value()->stop();
    slash::log::info("server stopped");
    return kExitOk;
}

void print_journal_line(const json::Value& line, bool as_json) {
    if (as_json) {
        print(line);
        return;
    }
    const std::string text = command::work::describe(line);
    std::fwrite(text.data(), 1, text.size(), stdout);
    std::fputc('\n', stdout);
}

std::string watch_status(std::string_view id, const json::Value* start, std::string_view client,
                         std::string_view last, bool ended) {
    std::string text = "Watching " + std::string(id);
    if (start != nullptr) {
        if (const json::Value* host = start->find("host"); host != nullptr && host->is_string()) {
            text += "  " + host->as_string();
        }
    }
    if (!client.empty()) {
        text += " (" + std::string(client) + ")";
    }
    if (!last.empty()) {
        text += "  |  " + std::string(last);
    }
    if (ended) {
        text += "  |  ended";
    }
    return text;
}

int watch_window(const std::string& project, const std::string& id, bool headless,
                 std::uint64_t ticks, std::string driver) {
    command::SessionOptions session_options;
    session_options.project_root = project;
    Engine engine(session_options);
    world::World& shown = engine.session->world();

    slash::platform::Config config;
    config.title = "SlashEngine: watching " + id;
    config.headless = headless;
    config.opengl = slash::render::uses_opengl(driver);
    config.opengl_es = driver == "opengl_es";
    config.choose_opengl = [&driver] {
        driver = slash::render::choose_driver(driver, true);
        return slash::render::uses_opengl(driver);
    };
    auto platform = slash::platform::Platform::create(config);
    if (!platform) {
        return failure("could not start the platform", platform.error());
    }
    platform.value().show_window();
    const std::unique_ptr<slash::render::RenderDevice> renderer =
        headless ? slash::render::create_null_device()
                 : slash::render::create_device_or_null(
                       {.window = platform.value().window(), .driver = driver, .debug = false});
    slash::platform::RunOptions options;
    options.max_ticks = ticks;
    options.real_time = true;
    auto loop = slash::platform::Loop::create(platform.value(), options);
    if (!loop) {
        return failure("watch failed", loop.error());
    }
    slash::canvas::CanvasRenderer canvas(*renderer, engine.session->assets());
    slash::debug::WatchView view(engine.session->assets());
    slash::server::Follower follower(project, id);

    const auto began = std::chrono::steady_clock::now();
    const auto seconds = [&] {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
    };
    json::Value start;
    std::string client;
    std::string last;
    std::size_t lines_read = 0;
    std::size_t scenes = 0;
    bool ended = false;
    bool changed = true;
    slash::Vec2 viewport{static_cast<float>(config.width), static_cast<float>(config.height)};
    slash::canvas::FrameContents contents;
    constexpr std::uint64_t kPollTicks = 6;

    slash::platform::FrameFn draw_frame;
    if (renderer->backend() != slash::render::Backend::Null) {
        draw_frame = [&] {
            const slash::platform::WindowSize window = platform.value().window_size();
            slash::canvas::CanvasOptions canvas_options;
            canvas_options.width = static_cast<float>(window.width);
            canvas_options.height = static_cast<float>(window.height);
            canvas_options.pixel_width = static_cast<std::uint32_t>(window.pixel_width);
            canvas_options.pixel_height = static_cast<std::uint32_t>(window.pixel_height);
            canvas_options.overlay = view.world();
            contents = {};
            canvas_options.contents = &contents;
            (void)canvas.draw(shown, canvas_options);
        };
    }
    const slash::platform::RunStats stats = slash::platform::run(
        loop.value(),
        [&](std::uint64_t tick, double /*tick_seconds*/) {
            if (tick % kAssetPollTicks == 0) {
                engine.session->poll_assets();
            }
            if (tick % kPollTicks == 0 && !ended) {
                slash::server::Follower::Update update = follower.poll();
                for (const json::Value& line : update.lines) {
                    if (const json::Value* begun = line.find("start"); begun != nullptr) {
                        start = *begun;
                    }
                    if (const json::Value* who = line.find("client");
                        who != nullptr && who->is_string()) {
                        client = who->as_string();
                    }
                    view.touch(line, seconds());
                    last = command::work::describe(line);
                }
                lines_read += update.lines.size();
                ended = update.ended;
                view.set_status(
                    watch_status(id, start.is_null() ? nullptr : &start, client, last, ended));
                if (update.scene) {
                    shown.clear();
                    auto loaded = world::load_scene(shown, *update.scene);
                    if (!loaded) {
                        loaded = world::restore_scene(shown, *update.scene, {});
                    }
                    if (!loaded) {
                        slash::log::warn("could not show the session's world",
                                         {{"error", loaded.error().message}});
                    }
                    changed = true;
                    ++scenes;
                }
            }
            if (const slash::platform::WindowSize window = platform.value().window_size();
                window.width > 0) {
                viewport = {static_cast<float>(window.width), static_cast<float>(window.height)};
            }
            slash::ui::set_viewport(shown, viewport);
            canvas.before_tick(shown);
            view.update(shown, engine.session->assets(), contents, viewport, seconds(), changed);
            changed = false;
        },
        draw_frame);

    json::Value result;
    result["session"] = id;
    result["ticks"] = stats.ticks;
    result["lines"] = static_cast<std::int64_t>(lines_read);
    result["worlds"] = static_cast<std::int64_t>(scenes);
    result["entities"] = shown.size();
    result["ended"] = ended;
    json::Array outlined;
    for (const slash::debug::Outline& outline : view.outlines()) {
        outlined.emplace_back(outline.id);
    }
    result["outlined"] = std::move(outlined);
    print(result);
    return kExitOk;
}

int watch_link(const std::string& project, const std::string& id, bool open) {
    const auto live = command::work::live_sessions(project);
    const auto entry = std::ranges::find_if(
        live, [&](const command::work::SessionEntry& one) { return one.id == id; });
    if (entry == live.end()) {
        return failure("no watch page",
                       slash::Error{slash::ErrorCode::NotFound,
                                    "session " + id +
                                        " is not running, and only a running session serves "
                                        "its page; read its journal with watch --text"});
    }
    json::Value result;
    result["session"] = id;
    result["url"] = entry->url + "/watch#token=" + entry->token;
    if (open) {
        if (auto opened = slash::platform::open_url(result["url"].as_string()); !opened) {
            result["opened"] = false;
            result["error"] = opened.error().message;
        } else {
            result["opened"] = true;
        }
    }
    print(result);
    return kExitOk;
}

int cmd_watch(const std::vector<std::string>& args) {
    std::string project = ".";
    std::string session;
    std::size_t last = 20;
    bool once = false;
    bool as_json = false;
    bool text = false;
    bool headless = false;
    bool browser = false;
    bool link_only = false;
    std::uint64_t ticks = 0;
    std::string driver = "auto";
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        const bool has_value = i + 1 < args.size();
        if (arg == "--project" && has_value) {
            project = args[++i];
        } else if (arg == "--session" && has_value) {
            session = args[++i];
        } else if (arg == "--last" && has_value) {
            std::uint64_t count = 0;
            if (!parse_u64(args[++i], count)) {
                return usage_error("--last needs a whole number");
            }
            last = static_cast<std::size_t>(count);
        } else if (arg == "--once") {
            once = true;
        } else if (arg == "--json") {
            as_json = true;
        } else if (arg == "--text") {
            text = true;
        } else if (arg == "--headless") {
            headless = true;
        } else if (arg == "--browser") {
            browser = true;
        } else if (arg == "--url") {
            link_only = true;
        } else if (arg == "--ticks") {
            if (!has_value || !parse_u64(args[++i], ticks)) {
                return usage_error("--ticks needs a whole number");
            }
        } else if (arg == "--driver" && has_value) {
            driver = args[++i];
        } else {
            return usage_error("unexpected argument for watch: " + arg);
        }
    }
    const bool page = browser || link_only;
    if (page && (text || as_json || once || headless || ticks > 0)) {
        return usage_error("--browser and --url take only --project and --session");
    }
    const bool window = !page && !text && !as_json && !once;
    if (!window && (headless || ticks > 0)) {
        return usage_error(
            "--headless and --ticks are for the window, not --text, --json or --once");
    }
    const std::string id = command::work::pick_session(project, session);
    if (id.empty()) {
        return failure(
            "no session to watch",
            slash::Error{slash::ErrorCode::NotFound, "no live session and no journal in " +
                                                         std::string(command::work::kFolder)});
    }
    if (page) {
        return watch_link(project, id, browser);
    }
    if (window) {
        return watch_window(project, id, headless, ticks, driver);
    }

    slash::server::Follower follower(project, id, false);
    slash::server::Follower::Update update = follower.poll();
    const std::size_t skip = update.lines.size() > last ? update.lines.size() - last : 0;
    for (std::size_t i = skip; i < update.lines.size(); ++i) {
        print_journal_line(update.lines[i], as_json);
    }
    std::fflush(stdout);
    if (once || update.ended) {
        return kExitOk;
    }
    std::signal(SIGINT, request_stop);
    std::signal(SIGTERM, request_stop);
    constexpr std::chrono::milliseconds kFollowPoll{250};
    while (g_stop_requested == 0) {
        std::this_thread::sleep_for(kFollowPoll);
        update = follower.poll();
        for (const json::Value& line : update.lines) {
            print_journal_line(line, as_json);
        }
        std::fflush(stdout);
        if (update.ended) {
            break;
        }
    }
    return kExitOk;
}

std::pair<std::uint32_t, std::uint32_t> png_size(std::string_view png) {
    constexpr std::size_t kHeader = 24;
    if (png.size() < kHeader) {
        return {0, 0};
    }
    const auto word = [&](std::size_t at) {
        std::uint32_t value = 0;
        for (std::size_t i = 0; i < 4; ++i) {
            value = (value << 8U) | static_cast<std::uint8_t>(png[at + i]);
        }
        return value;
    };
    return {word(16), word(20)};
}

int cmd_work_checkpoints(const std::vector<std::string>& args) {
    const std::string& what = args[0];
    std::string project = ".";
    std::string session;
    std::string out;
    std::uint64_t fps = 1;
    std::string since;
    bool as_json = false;
    std::vector<std::int64_t> numbers;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string& arg = args[i];
        const bool has_value = i + 1 < args.size();
        std::uint64_t number = 0;
        if (arg == "--project" && has_value) {
            project = args[++i];
        } else if (arg == "--session" && has_value) {
            session = args[++i];
        } else if (arg == "--json") {
            as_json = true;
        } else if ((what == "video" || what == "timeline") && arg == "--out" && has_value) {
            out = args[++i];
        } else if (what == "report" && arg == "--since" && has_value) {
            since = args[++i];
        } else if (what == "video" && arg == "--fps") {
            if (!has_value || !parse_u64(args[++i], fps) || fps == 0 || fps > 240) {
                return usage_error("--fps needs a whole number from 1 to 240");
            }
        } else if ((what == "compare" || what == "restore") && !arg.starts_with("--") &&
                   parse_u64(arg, number) && number > 0) {
            numbers.push_back(static_cast<std::int64_t>(number));
        } else {
            std::string message = "unexpected argument for work ";
            message += what;
            message += ": ";
            message += arg;
            return usage_error(message);
        }
    }
    if (what == "restore" && numbers.size() != 1) {
        return usage_error("work restore needs one checkpoint number");
    }
    const std::string id = command::work::pick_session(project, session);
    if (id.empty()) {
        return failure("no session",
                       slash::Error{slash::ErrorCode::NotFound,
                                    "no session has written a work journal in this project"});
    }
    command::work::CheckpointSet kept;
    if (what == "checkpoints" || what == "restore" || what == "video") {
        auto read = command::work::read_checkpoints(project, id);
        if (!read) {
            return failure("could not read the checkpoints", read.error());
        }
        kept = std::move(read).value();
        if (kept.off) {
            return failure("no checkpoints",
                           slash::Error{slash::ErrorCode::InvalidArgument,
                                        std::string(command::work::kHistoryOffMessage)});
        }
    }
    const std::vector<command::work::Checkpoint>& list = kept.list;
    if (what == "restore") {
        const auto wanted = std::ranges::find(list, numbers[0], &command::work::Checkpoint::n);
        if (wanted == list.end()) {
            return failure("restore failed", slash::Error{slash::ErrorCode::NotFound,
                                                          "session " + id + " has no checkpoint " +
                                                              std::to_string(numbers[0])});
        }
    }
    std::unique_ptr<slash::history::Recorder> history;
    if (what == "restore") {
        auto opened =
            slash::server::open_history_recorder(project, {}, slash::server::HistoryWriter::Call);
        if (!opened) {
            return failure("restore failed", opened.error());
        }
        history = std::move(opened).value();
        if (history == nullptr) {
            return failure("restore failed",
                           slash::Error{slash::ErrorCode::InvalidArgument,
                                        std::string(command::work::kHistoryOffMessage)});
        }
    }
    if (what == "checkpoints") {
        if (as_json) {
            json::Array entries;
            for (const auto& checkpoint : list) {
                entries.push_back(checkpoint.to_json());
            }
            json::Value result;
            result["session"] = id;
            result["checkpoints"] = std::move(entries);
            print(result);
            return kExitOk;
        }
        for (const auto& checkpoint : list) {
            std::string line =
                std::to_string(checkpoint.n) + "  " +
                checkpoint.time.substr(std::min<std::size_t>(11, checkpoint.time.size()), 8) +
                "  " + (checkpoint.label.empty() ? checkpoint.reason : checkpoint.label);
            const std::size_t files = checkpoint.files.size() + checkpoint.removed.size();
            if (files > 0) {
                line += "  (" + std::to_string(files) + (files == 1 ? " file)" : " files)");
            }
            std::puts(line.c_str());
        }
        return kExitOk;
    }
    if (what == "restore") {
        command::SessionOptions restore_options;
        restore_options.project_root = project;
        restore_options.history = history.get();
        Engine restoring(restore_options);
        auto restored = command::work::restore_checkpoint(*restoring.session, id, numbers[0]);
        if (!restored) {
            return failure("restore failed", restored.error());
        }
        json::Value result = std::move(restored).value();
        result["session"] = id;
        print(result);
        return kExitOk;
    }
    command::SessionOptions options;
    options.project_root = project;
    Engine engine(options);
    if (what == "report" || what == "timeline") {
        if (what == "timeline" && out.empty()) {
            return usage_error("work timeline needs --out <file.png>");
        }
        json::Value params;
        params["session"] = id;
        if (!since.empty()) {
            params["since"] = since;
        }
        command::Reply reply = engine.session->call("work." + what, params);
        if (!reply.ok) {
            print(error_json(reply));
            return kExitFailure;
        }
        if (what == "timeline") {
            const std::optional<std::string> png =
                slash::base64_decode(reply.value.find("png")->as_string());
            reply.value.as_object().erase("png");
            if (!png) {
                return failure("no image", slash::Error{slash::ErrorCode::PlatformFailure,
                                                        "the timeline's image didn't decode"});
            }
            if (auto written = slash::platform::write_file(out, *png); !written) {
                return failure("could not write the image", written.error());
            }
            reply.value["out"] = out;
        }
        print(reply.value);
        return kExitOk;
    }
    if (what == "compare") {
        if (numbers.size() > 2) {
            return usage_error("work compare takes at most two checkpoint numbers");
        }
        json::Value params;
        params["session"] = id;
        if (numbers.size() == 2) {
            params["from"] = numbers[0];
            params["to"] = numbers[1];
        } else if (numbers.size() == 1) {
            params["to"] = numbers[0];
        }
        const command::Reply reply = engine.session->call("work.compare", params);
        if (!reply.ok) {
            print(error_json(reply));
            return kExitFailure;
        }
        print(reply.value);
        return kExitOk;
    }
    if (out.empty()) {
        return usage_error("work video needs --out <file.ivf>");
    }
    json::Array frames;
    std::pair<std::uint32_t, std::uint32_t> size{0, 0};
    const std::string frames_folder = ".slash/work/video/" + id;
    const std::string frames_dir = project + "/" + frames_folder;
    class FrameCleanup {
    public:
        FrameCleanup(const std::string& root, const json::Array& written, const std::string& folder)
            : root_(root), written_(written), folder_(folder) {}
        FrameCleanup(const FrameCleanup&) = delete;
        FrameCleanup& operator=(const FrameCleanup&) = delete;
        FrameCleanup(FrameCleanup&&) = delete;
        FrameCleanup& operator=(FrameCleanup&&) = delete;
        ~FrameCleanup() {
            for (const json::Value& frame : written_) {
                (void)slash::platform::remove_file(root_ + "/" + frame.as_string());
            }
            (void)slash::platform::remove_file(root_ + "/" + folder_);
            (void)slash::platform::remove_file(root_ + "/.slash/work/video");
        }

    private:
        const std::string& root_;
        const json::Array& written_;
        const std::string& folder_;
    };
    const FrameCleanup cleanup(project, frames, frames_folder);
    for (const auto& checkpoint : list) {
        if (!checkpoint.frame) {
            continue;
        }
        auto png = command::work::checkpoint_frame(kept, checkpoint.n);
        if (!png) {
            continue;
        }
        const auto here = png_size(png.value());
        if (size.first == 0) {
            size = here;
        }
        if (here != size) {
            continue;
        }
        if (frames.empty()) {
            if (auto made = slash::platform::create_directories(frames_dir); !made) {
                return failure("could not write the frames", made.error());
            }
        }
        std::string path = frames_folder;
        path += '/';
        path += std::to_string(checkpoint.n);
        path += ".png";
        std::string file = project;
        file += '/';
        file += path;
        if (auto written = slash::platform::write_file(file, png.value()); !written) {
            return failure("could not write the frames", written.error());
        }
        frames.emplace_back(path);
    }
    if (frames.empty()) {
        return failure("no video", slash::Error{slash::ErrorCode::NotFound,
                                                "session " + id + " has no checkpoint frames"});
    }
    json::Value params;
    params["frames"] = frames;
    params["out"] = out;
    params["fps"] = static_cast<std::int64_t>(fps);
    params["kf_interval"] = 0;
    const command::Reply reply = engine.session->call("video.encode", params);
    if (!reply.ok) {
        print(error_json(reply));
        return kExitFailure;
    }
    json::Value result = reply.value;
    result["session"] = id;
    print(result);
    return kExitOk;
}

int cmd_work_steer(const std::vector<std::string>& args) {
    const std::string& what = args[0];
    std::string project = ".";
    std::string session;
    std::string text;
    bool as_json = false;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string& arg = args[i];
        const bool has_value = i + 1 < args.size();
        if (arg == "--project" && has_value) {
            project = args[++i];
        } else if (arg == "--session" && has_value) {
            session = args[++i];
        } else if (what == "plan" && arg == "--json") {
            as_json = true;
        } else if ((what == "pause" || what == "note") && text.empty() && !arg.starts_with("--")) {
            text = arg;
        } else {
            std::string message = "unexpected argument for work ";
            message += what;
            message += ": ";
            message += arg;
            return usage_error(message);
        }
    }
    if ((what == "pause" || what == "note") && text.empty()) {
        return usage_error(what == "pause" ? R"(work pause needs why, as "<why>")"
                                           : R"(work note needs its text, as "<text>")");
    }
    const auto live = command::work::live_sessions(project);
    const command::work::SessionEntry* entry = nullptr;
    for (const command::work::SessionEntry& one : live) {
        if (session.empty() || one.id == session) {
            entry = &one;
        }
    }
    if (entry == nullptr) {
        return failure("no session",
                       slash::Error{slash::ErrorCode::NotFound,
                                    session.empty() ? "no session is running in this project"
                                                    : "session " + session + " isn't running"});
    }
    json::Value params = json::Object{};
    if (what == "pause") {
        params["why"] = text;
    } else if (what == "note") {
        params["text"] = text;
    }
    auto reply = slash::server::call_watched(*entry, "work." + what, params);
    if (!reply) {
        return failure(what + " failed", reply.error());
    }
    if (!reply.value().ok) {
        print(error_json(reply.value()));
        return kExitFailure;
    }
    json::Value result = std::move(reply.value().value);
    if (what == "plan" && !as_json) {
        std::puts(command::work::plan_gist(result).c_str());
        if (const json::Value* steps = result.find("steps"); steps != nullptr) {
            std::size_t n = 0;
            for (const json::Value& step : steps->as_array()) {
                const json::Value* done = step.find("done");
                const json::Value* words = step.find("text");
                std::printf("%zu. [%c] %s\n", ++n,
                            done != nullptr && done->is_bool() && done->as_bool() ? 'x' : ' ',
                            words != nullptr && words->is_string() ? words->as_string().c_str()
                                                                   : "");
            }
        }
        return kExitOk;
    }
    result["session"] = entry->id;
    print(result);
    return kExitOk;
}

int cmd_work(const std::vector<std::string>& args) {
    if (!args.empty() &&
        (args[0] == "checkpoints" || args[0] == "compare" || args[0] == "restore" ||
         args[0] == "video" || args[0] == "timeline" || args[0] == "report")) {
        return cmd_work_checkpoints(args);
    }
    if (!args.empty() &&
        (args[0] == "pause" || args[0] == "resume" || args[0] == "note" || args[0] == "plan")) {
        return cmd_work_steer(args);
    }
    if (args.empty() || (args[0] != "digest" && args[0] != "list")) {
        return usage_error(R"(work needs "digest", "list", "checkpoints", "compare", "restore", )"
                           R"("video", "timeline", "report", "pause", "resume", "note" or "plan")");
    }
    std::string project = ".";
    std::string session;
    std::string since = "3h";
    bool as_json = false;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string& arg = args[i];
        const bool has_value = i + 1 < args.size();
        if (arg == "--project" && has_value) {
            project = args[++i];
        } else if (arg == "--session" && has_value) {
            session = args[++i];
        } else if (arg == "--since" && has_value) {
            since = args[++i];
        } else if (arg == "--json") {
            as_json = true;
        } else {
            return usage_error("unexpected argument for work " + args[0] + ": " + arg);
        }
    }
    if (args[0] == "list") {
        const auto live = command::work::live_sessions(project);
        json::Array sessions;
        for (const command::work::JournalFile& file : command::work::list_journals(project)) {
            json::Value entry;
            entry["id"] = file.id;
            entry["bytes"] = static_cast<std::int64_t>(file.bytes);
            entry["live"] = std::ranges::any_of(
                live, [&](const command::work::SessionEntry& one) { return one.id == file.id; });
            sessions.push_back(std::move(entry));
        }
        json::Value result;
        result["sessions"] = std::move(sessions);
        print(result);
        return kExitOk;
    }
    const auto start = command::work::parse_since(since);
    if (!start) {
        return usage_error(start.error().message);
    }
    const json::Value result = command::work::digest(project, start.value(), session);
    if (as_json) {
        print(result);
        return kExitOk;
    }
    if (const json::Value* text = result.find("lines"); text != nullptr && text->is_array()) {
        for (const json::Value& line : text->as_array()) {
            if (line.is_string()) {
                std::fwrite(line.as_string().data(), 1, line.as_string().size(), stdout);
                std::fputc('\n', stdout);
            }
        }
    }
    return kExitOk;
}

int print_history_error(const slash::Error& error) {
    print(error_json(command::Reply::failure(error)));
    return kExitFailure;
}

int cmd_history_serve(const std::vector<std::string>& args) {
    std::string token_env = "SLASH_HISTORY_TOKEN";
    slash::history::HistoryServerOptions options;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (arg != "--dir" && arg != "--host" && arg != "--port" && arg != "--token-env" &&
            arg != "--token") {
            return usage_error("unexpected argument for history serve: " + arg);
        }
        if (i + 1 >= args.size()) {
            return usage_error(arg + " needs a value");
        }
        const std::string& value = args[++i];
        if (arg == "--dir") {
            options.dir = value;
        } else if (arg == "--host") {
            options.host = value;
        } else if (arg == "--token-env") {
            token_env = value;
        } else if (arg == "--token") {
            options.token = value;
        } else {
            if (!parse_port(value, options.port)) {
                return usage_error("--port needs a number from 0 to 65535");
            }
        }
    }
    if (options.dir.empty()) {
        return usage_error(
            "history serve needs --dir: the folder that holds the team's history store");
    }
    if (token_env.empty()) {
        return usage_error("--token-env needs a variable name that is not empty");
    }
    if (options.token.empty()) {
        options.token = slash::platform::environment_variable(token_env);
    }
    auto server = slash::history::HistoryServer::start(options);
    if (!server) {
        return failure("could not start the history server", server.error());
    }
    json::Value started;
    started["url"] = server.value()->url();
    started["token"] = server.value()->token();
    started["dir"] = server.value()->dir();
    started["token_env"] = token_env;
    print(started);
    std::fflush(stdout);

    g_stop_requested = 0;
    std::signal(SIGINT, request_stop);
    std::signal(SIGTERM, request_stop);
    while (g_stop_requested == 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    server.value()->stop();
    slash::log::info("history server stopped");
    return kExitOk;
}

int cmd_history(const std::vector<std::string>& args) {
    if (args.empty() ||
        (args[0] != "log" && args[0] != "show" && args[0] != "snapshot" && args[0] != "restore" &&
         args[0] != "resolve" && args[0] != "compact" && args[0] != "serve")) {
        return usage_error(
            R"(history needs "log", "show", "snapshot", "restore", "resolve", "compact" or "serve")");
    }
    if (args[0] == "serve") {
        return cmd_history_serve(args);
    }
    const std::string& what = args[0];
    std::string project = ".";
    json::Object params;
    std::vector<std::string> paths;
    std::string name;
    std::string before_text;
    bool have_name = false;
    bool have_before = false;
    bool dry_run = false;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string& arg = args[i];
        const bool has_value = i + 1 < args.size();
        if (arg == "--project" && has_value) {
            project = args[++i];
        } else if (what == "log" && has_value &&
                   (arg == "--client" || arg == "--path" || arg == "--entity" || arg == "--since" ||
                    arg == "--before")) {
            params[arg.substr(2)] = args[++i];
        } else if (what == "log" && arg == "--limit") {
            std::uint64_t limit = 0;
            if (!has_value || !parse_u64(args[++i], limit) || limit == 0 || limit > 200) {
                return usage_error("--limit needs a whole number from 1 to 200");
            }
            params["limit"] = static_cast<std::int64_t>(limit);
        } else if (what == "log" && arg == "--snapshots") {
            params["snapshots"] = true;
        } else if (what == "show" && arg == "--paths") {
            params["values"] = false;
        } else if (what == "restore" && arg == "--path" && has_value) {
            paths.emplace_back(args[++i]);
        } else if ((what == "restore" || what == "resolve" || what == "compact") &&
                   arg == "--dry-run") {
            dry_run = true;
        } else if (what == "compact" && arg == "--before" && has_value) {
            before_text = args[++i];
            have_before = true;
        } else if ((what == "show" || what == "snapshot" || what == "restore" ||
                    what == "resolve") &&
                   !have_name && !arg.starts_with("--")) {
            name = arg;
            have_name = true;
        } else {
            std::string message = "unexpected argument for history ";
            message += what;
            message += ": ";
            message += arg;
            return usage_error(message);
        }
    }
    if (have_name && name.empty() && what == "snapshot") {
        return usage_error("history snapshot needs a label that is not empty");
    }
    if (have_name && command::label_length(name) > command::kMaxSnapshotLabel &&
        what == "snapshot") {
        return usage_error("history snapshot's label is at most 200 characters");
    }
    if (!have_name && what != "log" && what != "compact") {
        if (what == "show") {
            return usage_error("history show needs a change or entry ID");
        }
        if (what == "snapshot") {
            return usage_error(R"(history snapshot needs a label, as "<label>")");
        }
        if (what == "resolve") {
            return usage_error("history resolve needs a file path");
        }
        return usage_error("history restore needs a snapshot");
    }
    if (what == "resolve") {
        const command::Reply resolved = command::resolve_project_file(project, name, dry_run);
        if (!resolved.ok) {
            print(error_json(resolved));
            return kExitFailure;
        }
        print(resolved.value);
        return kExitOk;
    }
    if (what == "compact") {
        if (!have_before || before_text.empty()) {
            return usage_error("history compact needs --before <date>");
        }
        std::string normalized = before_text;
        if (normalized.size() == 10 && normalized[4] == '-' && normalized[7] == '-') {
            normalized += "T00:00:00.000Z";
        }
        const auto parsed_before = command::work::parse_since(normalized);
        if (!parsed_before) {
            return usage_error("--before: " + parsed_before.error().message);
        }
        const command::Reply compacted =
            command::compact_project_history(project, parsed_before.value(), dry_run);
        if (!compacted.ok) {
            print(error_json(compacted));
            return kExitFailure;
        }
        print(compacted.value);
        return kExitOk;
    }
    auto opened =
        slash::server::open_history_recorder(project, {}, slash::server::HistoryWriter::Call);
    if (!opened) {
        return failure("history failed", opened.error());
    }
    const std::unique_ptr<slash::history::Recorder> history = std::move(opened).value();
    if (history == nullptr) {
        return print_history_error(
            slash::Error{slash::ErrorCode::InvalidArgument, "project history is off"});
    }
    if (what == "snapshot") {
        const auto taken = command::snapshot_files(*history, name);
        if (!taken) {
            return print_history_error(taken.error());
        }
        if (const json::Value* elsewhere = taken.value().find("unsaved_elsewhere");
            elsewhere != nullptr && elsewhere->is_array()) {
            for (const json::Value& item : elsewhere->as_array()) {
                slash::log::warn(
                    "a running session has edits no file holds; the snapshot can't keep them",
                    {{"session", json::string_at(item, "session")},
                     {"client", json::string_at(item, "client")},
                     {"scene", json::string_at(item, "scene")}});
            }
        }
        print(taken.value());
        return kExitOk;
    }
    command::SessionOptions options;
    options.project_root = project;
    options.history = history.get();
    Engine engine(options);
    engine.session->set_client("slash-cli");
    if (what == "restore") {
        const command::Reply restored =
            command::restore_project(*engine.session, name, paths, dry_run);
        if (!restored.ok) {
            print(error_json(restored));
            return kExitFailure;
        }
        const json::Value* result = dry_run ? restored.value.find("result") : &restored.value;
        const json::Value* world = result != nullptr ? result->find("world") : nullptr;
        if (world != nullptr) {
            const json::Value* unsaved = world->find("unsaved");
            if (unsaved != nullptr && unsaved->is_bool() && unsaved->as_bool()) {
                slash::log::warn(
                    dry_run ? "the snapshot holds a world with edits no file has; slash-cli "
                              "would only put its files back, and the entry records a world "
                              "nothing keeps"
                            : "the snapshot held a world with edits no file had; slash-cli can "
                              "only put its files back, and the entry records a world nothing "
                              "keeps",
                    {{"snapshot", json::string_at(*result, "snapshot")}});
            }
        }
        print(restored.value);
        return kExitOk;
    }
    if (what == "show") {
        params["id"] = name;
    }
    const command::Reply reply =
        engine.session->call(what == "log" ? "history.log" : "history.show", json::Value(params));
    if (!reply.ok) {
        print(error_json(reply));
        return kExitFailure;
    }
    print(reply.value);
    return kExitOk;
}

int cmd_import(const std::vector<std::string>& args) {
    slash::importer::ImportOptions options;
    options.destination = ".";
    bool dry_run = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (arg == "--dry-run") {
            dry_run = true;
        } else if (arg == "--project" && i + 1 < args.size()) {
            options.destination = args[++i];
        } else if (arg == "--unpack-to" && i + 1 < args.size()) {
            options.unpack_to = args[++i];
        } else if (arg == "--unreal-editor" && i + 1 < args.size()) {
            options.unreal_editor = args[++i];
        } else if (options.source.empty() && !arg.starts_with("--")) {
            options.source = arg;
        } else {
            return usage_error("unexpected argument for import: " + arg);
        }
    }
    if (options.source.empty()) {
        return usage_error("import needs the folder of a Godot 4, Unity or Unreal project, a "
                           "game exported with Godot 4 or a game built with Unity");
    }
    if (dry_run) {
        auto plan = slash::importer::plan_import(options);
        if (!plan) {
            return failure("could not import the project", plan.error());
        }
        json::Value result = std::move(plan.value().report);
        json::Array paths;
        for (const auto& [path, contents] : plan.value().files) {
            paths.emplace_back(path);
        }
        result["dry_run"] = true;
        result["files"] = std::move(paths);
        print(result);
        return kExitOk;
    }
    auto result = slash::importer::import_project(options);
    if (!result) {
        return failure("could not import the project", result.error());
    }
    print(result.value().report);
    return kExitOk;
}

int cmd_build(const std::vector<std::string>& args) {
    std::string project = ".";
    std::string engine;
    bool check = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        const bool has_value = i + 1 < args.size();
        if (arg == "--project" && has_value) {
            project = args[++i];
        } else if (arg == "--engine" && has_value) {
            engine = args[++i];
        } else if (arg == "--check") {
            check = true;
        } else {
            return usage_error("unexpected argument for build: " + arg);
        }
    }
    if (check) {
        const slash::exporter::GameplayCheck checked =
            slash::exporter::check_gameplay(project, engine);
        json::Value result = checked.to_json();
        if (checked.ran) {
            print(result);
            return checked.diagnostics.errors.empty() ? kExitOk : kExitFailure;
        }
        result["message"] = checked.message;
        json::Value out;
        out["error"] = std::move(result);
        print(out);
        return checked.step == "options" ? kExitUsage : kExitFailure;
    }
    const slash::exporter::GameplayBuild built = slash::exporter::build_gameplay(project, engine);
    json::Value result = built.to_json();
    std::string message = built.message;
    if (built.ok) {
        world::ComponentRegistry components = make_registry();
        world::World world(components);
        slash::gameplay::Host host(components, slash::gameplay::library_path(project));
        const slash::gameplay::Load load = host.attach(world);
        if (load.error.empty()) {
            const json::Value status = host.status();
            result["components"] = *status.find("components");
            result["systems"] = *status.find("systems");
            print(result);
            return kExitOk;
        }
        result["step"] = "load";
        message = "the game's code built but did not load: " + load.error;
    }
    result["message"] = message;
    json::Value out;
    out["error"] = std::move(result);
    print(out);
    return built.step == "options" ? kExitUsage : kExitFailure;
}

int cmd_sdk_lock(const std::vector<std::string>& args) {
    slash::exporter::LockSdksOptions options;
    options.project = ".";
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string& arg = args[i];
        const bool has_value = i + 1 < args.size();
        if (arg == "--project" && has_value) {
            options.project = args[++i];
        } else if (arg == "--sdk" && has_value) {
            options.name = args[++i];
        } else if (arg == "--dry-run") {
            options.dry_run = true;
        } else {
            return usage_error("unexpected argument for sdk lock: " + arg);
        }
    }
    auto locked = slash::exporter::lock_sdks(options);
    if (!locked) {
        return failure("could not lock the SDK packages' Maven dependencies", locked.error());
    }
    print(locked.value());
    return kExitOk;
}

int cmd_sdk(const std::vector<std::string>& args) {
    if (!args.empty() && args[0] == "lock") {
        return cmd_sdk_lock(args);
    }
    if (args.empty() || (args[0] != "add" && args[0] != "check")) {
        return usage_error("sdk takes a subcommand: add <source>, check or lock");
    }
    const bool adding = args[0] == "add";
    slash::exporter::AddSdkOptions options;
    options.project = ".";
    std::string platform;
    bool fetch = false;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string& arg = args[i];
        const bool has_value = i + 1 < args.size();
        if (arg == "--project" && has_value) {
            options.project = args[++i];
        } else if (adding && arg == "--name" && has_value) {
            options.name = args[++i];
        } else if (adding && arg == "--ref" && has_value) {
            options.ref = args[++i];
        } else if (adding && arg == "--sha256" && has_value) {
            options.sha256 = args[++i];
        } else if (adding && arg == "--dry-run") {
            options.dry_run = true;
        } else if (!adding && arg == "--platform" && has_value) {
            platform = args[++i];
        } else if (!adding && arg == "--fetch") {
            fetch = true;
        } else if (adding && options.source.empty() && !arg.starts_with("--")) {
            options.source = arg;
        } else {
            return usage_error("unexpected argument for sdk " + args[0] + ": " + arg);
        }
    }
    if (adding) {
        if (options.source.empty()) {
            return usage_error(
                "sdk add needs a package folder, built-in store package, git repository or archive "
                "URL");
        }
        auto added = slash::exporter::add_sdk(options);
        if (!added) {
            return failure("could not add the SDK package", added.error());
        }
        print(added.value());
        return kExitOk;
    }
    if (!platform.empty() && std::ranges::find(slash::exporter::kPlatforms, platform) ==
                                 slash::exporter::kPlatforms.end()) {
        return usage_error("--platform takes macos, windows, linux, web, android or ios");
    }
    json::Value result = slash::exporter::check_sdks(options.project, platform, fetch);
    const bool ok = result.find("problems")->as_array().empty();
    result["ok"] = ok;
    print(result);
    return ok ? kExitOk : kExitFailure;
}

int cmd_export(const std::vector<std::string>& args) {
    slash::exporter::ExportOptions options;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        const bool has_value = i + 1 < args.size();
        if (arg == "--debug") {
            options.debug = true;
        } else if (arg == "--test") {
            options.test = true;
        } else if (arg == "--project" && has_value) {
            options.project = args[++i];
        } else if (arg == "--out" && has_value) {
            options.output = args[++i];
        } else if (arg == "--engine" && has_value) {
            options.engine = args[++i];
        } else if (options.target.empty() && !arg.starts_with("--")) {
            options.target = arg;
        } else {
            return usage_error("unexpected argument for export: " + arg);
        }
    }
    if (options.target.empty()) {
        return usage_error(
            "export needs a preset or a platform: macos, windows, linux, web, android or ios");
    }
    const slash::exporter::ExportResult result = slash::exporter::export_game(options);
    print(result.json);
    if (const json::Value* error = result.json.find("error"); error != nullptr) {
        return error->find("step")->as_string() == "options" ? kExitUsage : kExitFailure;
    }
    return result.ok ? kExitOk : kExitFailure;
}

int cmd_publish(const std::vector<std::string>& args) {
    slash::exporter::PublishOptions options;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        const bool has_value = i + 1 < args.size();
        if (arg == "--upload") {
            options.upload = true;
        } else if (arg == "--no-build") {
            options.build = false;
        } else if (arg == "--preset" && has_value) {
            options.targets.push_back(args[++i]);
        } else if (arg == "--version" && has_value) {
            options.version = args[++i];
        } else if (arg == "--project" && has_value) {
            options.project = args[++i];
        } else if (arg == "--engine" && has_value) {
            options.engine = args[++i];
        } else if (options.store.empty() && !arg.starts_with("--")) {
            options.store = arg;
        } else {
            return usage_error("unexpected argument for publish: " + arg);
        }
    }
    if (options.store.empty()) {
        return usage_error("publish needs a store: itch, steam, epic or gog");
    }
    const slash::exporter::PublishResult result = slash::exporter::publish_game(options);
    print(result.json);
    if (const json::Value* error = result.json.find("error"); error != nullptr) {
        return error->find("step")->as_string() == "options" ? kExitUsage : kExitFailure;
    }
    return kExitOk;
}

json::Value toolchain_json(const slash::exporter::Toolchain& toolchain) {
    json::Value item;
    item["name"] = toolchain.name;
    item["version"] = toolchain.version;
    return item;
}

std::vector<slash::exporter::Toolchain> installable_tools() {
    std::vector<slash::exporter::Toolchain> tools = slash::exporter::host_toolchains();
    if (auto assetripper = slash::exporter::assetripper()) {
        tools.push_back(std::move(*assetripper));
    }
    tools.push_back(slash::exporter::bundletool());
    if (auto android = slash::exporter::android_install()) {
        tools.push_back(std::move(android->jdk));
        tools.push_back(std::move(android->command_line_tools));
    }
    return tools;
}

json::Value android_sdk_json(const slash::exporter::AndroidInstall& install) {
    json::Value item;
    item["name"] = std::string(slash::exporter::kAndroidSdk);
    json::Array packages;
    for (const std::string& package : install.packages) {
        packages.emplace_back(package);
    }
    item["packages"] = std::move(packages);
    return item;
}

int cmd_toolchain_list() {
    namespace exporter = slash::exporter;
    const std::filesystem::path dir = exporter::toolchains_dir();
    json::Array toolchains;
    for (const exporter::Toolchain& toolchain : installable_tools()) {
        json::Value item = toolchain_json(toolchain);
        item["description"] = toolchain.description;
        item["installed"] = exporter::installed_toolchain(toolchain, dir).has_value();
        toolchains.push_back(std::move(item));
    }
    if (const auto android = exporter::android_install()) {
        json::Value item = android_sdk_json(*android);
        item["description"] = "The Android SDK packages Android exports need, installed by "
                              "sdkmanager; needs --accept-android-sdk-license";
        item["license"] = std::string(exporter::kAndroidSdkLicense);
        item["installed"] = !exporter::installed_android(*android, dir).sdk.empty();
        toolchains.push_back(std::move(item));
    }
    json::Value result;
    result["dir"] = dir.generic_string();
    result["toolchains"] = std::move(toolchains);
    print(result);
    return kExitOk;
}

int cmd_toolchain_install(const std::vector<std::string>& names, bool accept_android_license) {
    namespace exporter = slash::exporter;
    const std::vector<exporter::Toolchain> available = installable_tools();
    const std::optional<exporter::AndroidInstall> android = exporter::android_install();
    if (available.empty()) {
        return usage_error("this machine builds every platform it can with its own compilers; "
                           "there are no toolchains to install");
    }
    const std::string android_license_hint =
        "Google's Android command-line tools and SDK are under its Android Software Development "
        "Kit License Agreement (" +
        std::string(exporter::kAndroidSdkLicense) +
        "); once you have read and accepted it, pass --accept-android-sdk-license";
    bool want_android_sdk = false;
    json::Array skipped;
    std::vector<std::string> wanted;
    const auto want = [&wanted](const std::string& name) {
        if (std::find(wanted.begin(), wanted.end(), name) == wanted.end()) {
            wanted.push_back(name);
        }
    };
    for (const std::string& name : names.empty() ? std::vector<std::string>{"all"} : names) {
        const bool is_toolchain =
            std::any_of(available.begin(), available.end(),
                        [&name](const exporter::Toolchain& t) { return t.name == name; });
        std::vector<std::string> expanded;
        if (name == exporter::kAndroidCommandLineTools && !accept_android_license) {
            return usage_error(android_license_hint);
        }
        if (is_toolchain) {
            expanded = {name};
        } else if (name == "android" || name == exporter::kAndroidSdk) {
            if (!android) {
                return usage_error("Google has no Android SDK for this machine; export Android "
                                   "games from macOS, x86_64 Linux or x86_64 Windows");
            }
            if (!accept_android_license) {
                return usage_error(android_license_hint);
            }
            want_android_sdk = true;
        } else if (name == "all") {
            for (const exporter::Toolchain& toolchain : exporter::host_toolchains()) {
                expanded.push_back(toolchain.name);
            }
            if (android && accept_android_license) {
                want_android_sdk = true;
            } else if (android) {
                json::Value item = android_sdk_json(*android);
                item["reason"] = android_license_hint;
                skipped.push_back(std::move(item));
            }
        } else if (name == "linux-arm64") {
            expanded = exporter::toolchains_for("linux", exporter::kLinuxArm64);
        } else if (std::find(exporter::kPlatforms.begin(), exporter::kPlatforms.end(), name) !=
                   exporter::kPlatforms.end()) {
            expanded = exporter::toolchains_for(name);
        } else {
            return usage_error("unknown toolchain or platform: " + name +
                               " (slash-cli toolchain list shows them)");
        }
        std::for_each(expanded.begin(), expanded.end(), want);
    }

    const std::filesystem::path dir = exporter::toolchains_dir();
    json::Array installed;
    json::Array already;
    const auto install_one = [&](const exporter::Toolchain& toolchain) -> std::optional<int> {
        json::Value item = toolchain_json(toolchain);
        if (const auto folder = exporter::installed_toolchain(toolchain, dir)) {
            item["path"] = folder->generic_string();
            already.push_back(std::move(item));
            return std::nullopt;
        }
        slash::log::info("installing toolchain",
                         {{"name", toolchain.name}, {"version", toolchain.version}});
        auto folder = exporter::install_toolchain(toolchain, dir);
        if (!folder) {
            return failure("could not install toolchain", folder.error());
        }
        item["path"] = folder.value().generic_string();
        installed.push_back(std::move(item));
        return std::nullopt;
    };
    for (const exporter::Toolchain& toolchain : available) {
        if (std::find(wanted.begin(), wanted.end(), toolchain.name) == wanted.end()) {
            continue;
        }
        if (const auto code = install_one(toolchain)) {
            return *code;
        }
    }
    if (want_android_sdk) {
        for (const exporter::Toolchain* toolchain : {&android->jdk, &android->command_line_tools}) {
            if (std::find(wanted.begin(), wanted.end(), toolchain->name) != wanted.end()) {
                continue;
            }
            if (const auto code = install_one(*toolchain)) {
                return *code;
            }
        }
        json::Value item = android_sdk_json(*android);
        item["license"] = std::string(exporter::kAndroidSdkLicense);
        const bool had_sdk = !exporter::installed_android(*android, dir).sdk.empty();
        if (!had_sdk) {
            slash::log::info("installing the Android SDK",
                             {{"path", (dir / exporter::kAndroidSdk).generic_string()}});
        }
        auto folders = exporter::install_android(*android, dir, true);
        if (!folders) {
            return failure("could not install the Android SDK", folders.error());
        }
        item["path"] = folders.value().sdk.generic_string();
        (had_sdk ? already : installed).push_back(std::move(item));
    }
    json::Value result;
    result["installed"] = std::move(installed);
    result["already_installed"] = std::move(already);
    if (!skipped.empty()) {
        result["skipped"] = std::move(skipped);
    }
    print(result);
    return kExitOk;
}

int cmd_toolchain(const std::vector<std::string>& args) {
    if (args.empty() || (args[0] != "list" && args[0] != "install")) {
        return usage_error("toolchain needs an action: list or install");
    }
    std::vector<std::string> rest;
    bool accept_android_license = false;
    for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--accept-android-sdk-license" && args[0] == "install") {
            accept_android_license = true;
        } else if (args[i].starts_with("--")) {
            return usage_error("unexpected argument for toolchain: " + args[i]);
        } else {
            rest.push_back(args[i]);
        }
    }
    if (args[0] == "list") {
        if (!rest.empty()) {
            return usage_error("toolchain list takes no arguments");
        }
        return cmd_toolchain_list();
    }
    return cmd_toolchain_install(rest, accept_android_license);
}

int cmd_library(const std::vector<std::string>& args) {
    if (args.empty() || args[0] != "serve") {
        return usage_error("library needs an action: serve");
    }
    std::string dir;
    slash::library::TeamServerOptions options;
    options.token = slash::platform::environment_variable("SLASH_LIBRARY_TOKEN");
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (arg != "--dir" && arg != "--host" && arg != "--port" && arg != "--token") {
            return usage_error("unexpected argument for library serve: " + arg);
        }
        if (i + 1 >= args.size()) {
            return usage_error(arg + " needs a value");
        }
        const std::string& value = args[++i];
        if (arg == "--dir") {
            dir = value;
        } else if (arg == "--host") {
            options.host = value;
        } else if (arg == "--token") {
            options.token = value;
        } else {
            if (!parse_port(value, options.port)) {
                return usage_error("--port needs a number from 0 to 65535");
            }
        }
    }
    if (dir.empty()) {
        return usage_error("library serve needs --dir: the folder that holds the team's library");
    }
    auto server = slash::library::TeamServer::start(dir, options);
    if (!server) {
        return failure("could not start the library server", server.error());
    }
    json::Value started;
    started["url"] = server.value()->url();
    started["token"] = server.value()->token();
    started["dir"] = dir;
    print(started);
    std::fflush(stdout);

    std::signal(SIGINT, request_stop);
    std::signal(SIGTERM, request_stop);
    while (g_stop_requested == 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    server.value()->stop();
    slash::log::info("library server stopped");
    return kExitOk;
}

int cmd_data(const std::vector<std::string>& args) {
    if (args.empty()) {
        return usage_error("data expects a subcommand: list or install");
    }
    const std::string& sub = args[0];
    const slash::world::ComponentRegistry components;
    slash::command::Registry registry;
    slash::exporter::register_export_commands(registry);
    slash::command::SessionOptions options;
    options.write_files = false;
    options.capabilities = {slash::command::Capability::Read, slash::command::Capability::Network,
                            slash::command::Capability::Build};
    slash::command::Session session(components, registry, options);
    const auto emit_reply = [](const slash::command::Reply& reply) {
        if (reply.ok) {
            print(reply.value);
            return kExitOk;
        }
        json::Value err;
        err["code"] = reply.code;
        err["message"] = reply.message;
        if (!reply.data.is_null()) {
            err["data"] = reply.data;
        }
        json::Value body;
        body["error"] = std::move(err);
        print(body);
        return reply.code == slash::command::code::kInvalidArgument ? kExitUsage : kExitFailure;
    };
    if (sub == "list") {
        if (args.size() > 1) {
            return usage_error("unexpected argument for data list: " + args[1]);
        }
        return emit_reply(session.call("data.list", slash::json::Object{}));
    }
    if (sub == "install") {
        slash::json::Value params = slash::json::Object{};
        slash::json::Array packages;
        bool force = false;
        for (std::size_t i = 1; i < args.size(); ++i) {
            if (args[i] == "--force") {
                force = true;
            } else if (args[i].starts_with("--")) {
                return usage_error("unexpected option for data install: " + args[i]);
            } else {
                packages.emplace_back(args[i]);
            }
        }
        if (!packages.empty()) {
            params["packages"] = std::move(packages);
        }
        if (force) {
            params["force"] = true;
        }
        return emit_reply(session.call("data.install", params));
    }
    return usage_error("unknown data subcommand: " + sub);
}

int cmd_init(const std::vector<std::string>& args) {
    slash::cli::InitOptions options;
    bool have_directory = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--force") {
            options.force = true;
        } else if (args[i] == "--mcp-command") {
            if (i + 1 >= args.size()) {
                return usage_error("--mcp-command needs a value");
            }
            options.mcp_command = args[++i];
        } else if (!have_directory && !args[i].starts_with("--")) {
            options.directory = args[i];
            have_directory = true;
        } else {
            return usage_error("unexpected argument for init: " + args[i]);
        }
    }
    auto result = slash::cli::init_project(options);
    if (!result) {
        return failure("could not set up the project", result.error());
    }
    print(result.value());
    return kExitOk;
}

}

int main(int argc, char** argv) {
    slash::server::install_work_forwarder();
    if (argc > 1 && std::string_view(argv[1]) == slash::exporter::kWaylandScanner) {
        return slash::exporter::run_wayland_scanner(argc - 1, argv + 1);
    }
    slash::shader_compiler::install();
    std::vector<std::string> args(argv + 1, argv + argc);
    if (args.empty() || args[0] == "help" || args[0] == "--help" || args[0] == "-h") {
        write_usage(stdout);
        return args.empty() ? kExitUsage : kExitOk;
    }

    const std::string name = args[0];
    args.erase(args.begin());
    if (name == "version" || name == "--version") {
        return cmd_version();
    }
    if (name == "run") {
        return cmd_run(args);
    }
    if (name == "edit") {
        std::vector<std::string> run_args{"--editor"};
        std::size_t first = 0;
        if (!args.empty() && !args[0].starts_with("-")) {
            run_args.insert(run_args.end(), {"--scene", args[0]});
            first = 1;
        }
        run_args.insert(run_args.end(), args.begin() + static_cast<std::ptrdiff_t>(first),
                        args.end());
        return cmd_run(run_args);
    }
    if (name == "scene") {
        return cmd_scene(args);
    }
    if (name == "schema") {
        return cmd_schema(args);
    }
    if (name == "project") {
        return cmd_project(args);
    }
    if (name == "test") {
        return cmd_test(args);
    }
    if (name == "bench") {
        return cmd_bench(args);
    }
    if (name == "call") {
        return cmd_call(args);
    }
    if (name == "rpc") {
        return cmd_rpc(args);
    }
    if (name == "docs") {
        return cmd_docs(args);
    }
    if (name == "serve") {
        return cmd_serve(args);
    }
    if (name == "watch") {
        return cmd_watch(args);
    }
    if (name == "work") {
        return cmd_work(args);
    }
    if (name == "history") {
        return cmd_history(args);
    }
    if (name == "init") {
        return cmd_init(args);
    }
    if (name == "import") {
        return cmd_import(args);
    }
    if (name == "build") {
        return cmd_build(args);
    }
    if (name == "export") {
        return cmd_export(args);
    }
    if (name == "publish") {
        return cmd_publish(args);
    }
    if (name == "sdk") {
        return cmd_sdk(args);
    }
    if (name == "toolchain") {
        return cmd_toolchain(args);
    }
    if (name == "data") {
        return cmd_data(args);
    }
    if (name == "library") {
        return cmd_library(args);
    }
    return usage_error("unknown command: " + name);
}
