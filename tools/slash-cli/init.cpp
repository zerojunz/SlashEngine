#include "init.hpp"

#include "slash/core/log.hpp"
#include "slash/core/version.hpp"
#include "slash/exporter/export.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/process.hpp"
#include "slash/runtime/project.hpp"
#include "slash/storyboard/storyboard.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/scene.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace slash::cli {
namespace {

constexpr std::string_view kMainScene = "scenes/main.scene.json";

constexpr std::string_view kAgents = R"md(# AGENTS.md

## Rule

Only comments that contain a full URL link (`http://<host>...` or `https://<host>...`) are allowed
in this codebase.

Do not add comments without a URL link. Legal/license notices, shebangs (`#!`), inline `/*param*/`
parameter-name comments, and tool directives (`NOLINT*`, `clang-format`, `noqa`, `// profile:`,
`// passes:`) are exempt.
)md";

constexpr std::string_view kGameCode =
    R"(#include "slash/world/components.hpp"
#include "slash/world/game_module.hpp"

namespace {

struct Spin {
    float speed = 1.0F;
};
SLASH_COMPONENT(Spin, speed)

void spin(slash::world::World& world, double tick_seconds) {
    const auto seconds = static_cast<float>(tick_seconds);
    world.ecs().view<slash::world::Transform2D, const Spin>().each(
        [seconds](slash::world::Transform2D& transform, const Spin& turn) {
            transform.rotation += turn.speed * seconds;
        });
}

}

SLASH_GAME_MODULE(game) {
    game.add_component<Spin>()
        .set_doc("Turns an entity at a steady speed.")
        .describe("speed", {.doc = "Radians a second, clockwise."});
    game.add_system("spin", spin, {.doc = "Turns entities that have Spin."});
}
)";

constexpr std::string_view kSkill = R"(---
name: slashengine
description: Build or change scenes in this SlashEngine game through the slashengine MCP tools. Use when creating scenes, or adding, finding or editing entities and their components.
---

# Editing SlashEngine scenes

Use `engine_describe`, `scene_open`, `scene_new`, `batch`, `world_query`, `entity_get`,
`frame_summary`, `frame_capture`, `undo`, `scene_save`, `test_run`, `replay_record`, `replay_stop`,
`replay_run`, and `replay_seek`.
)";

constexpr std::string_view kWorkflow =
    R"(name: Export

on:
  push:
    branches: [main]
  pull_request:
  workflow_dispatch:

permissions:
  contents: read

env:
  SLASHENGINE_REF: @ENGINE_REF@
  GAME_DIR: .

jobs:
  export:
    name: Export (${{ matrix.platform }})
    runs-on: ${{ matrix.os }}
    strategy:
      fail-fast: false
      matrix:
        include:
          - platform: macos
            os: macos-15
          - platform: windows
            os: windows-2022
          - platform: linux
            os: ubuntu-24.04
          - platform: web
            os: ubuntu-24.04
          - platform: android
            os: ubuntu-24.04
          - platform: ios
            os: macos-15
    steps:
      - uses: actions/checkout@v4
        with:
          path: game

      - uses: actions/checkout@v4
        with:
          repository: zerojunz/SlashEngine
          ref: ${{ env.SLASHENGINE_REF }}
          path: slashengine

      - name: Cache the engine's dependencies
        uses: actions/cache@v4
        with:
          path: slashengine/.cpm-cache
          key: slashengine-${{ matrix.os }}-${{ env.SLASHENGINE_REF }}

      - name: Cache the toolchains Linux and web exports download
        if: matrix.platform == 'linux' || matrix.platform == 'web'
        uses: actions/cache@v4
        with:
          path: ~/.slash/toolchains
          key: slash-toolchains-${{ matrix.os }}-${{ env.SLASHENGINE_REF }}

      - name: Install tools (macOS)
        if: runner.os == 'macOS'
        run: brew install ninja

      - name: Install tools (Linux)
        if: runner.os == 'Linux'
        run: >-
          sudo apt-get update && sudo apt-get install -y ninja-build libx11-dev libxext-dev
          libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev libxss-dev libxtst-dev
          libxkbcommon-dev libwayland-dev libegl-dev libgl-dev libdrm-dev libgbm-dev
          libasound2-dev libpulse-dev libudev-dev libdbus-1-dev

      - name: Install tools (Windows)
        if: runner.os == 'Windows'
        run: choco install ninja -y

      - name: Set up MSVC (Windows)
        if: runner.os == 'Windows'
        uses: ilammy/msvc-dev-cmd@v1

      - name: Build slash-cli
        run: |
          cmake -S slashengine -B slashengine/build -G Ninja -DCMAKE_BUILD_TYPE=Release
          cmake --build slashengine/build --target slash-cli

      - name: Check the project and its storyboard
        shell: bash
        run: slashengine/build/tools/slash-cli/slash-cli project validate "game/$GAME_DIR"

      - name: Run the tests
        shell: bash
        run: slashengine/build/tools/slash-cli/slash-cli test --project "game/$GAME_DIR"

      - name: Export and run headless
        shell: bash
        run: >-
          slashengine/build/tools/slash-cli/slash-cli export ${{ matrix.platform }}
          --project "game/$GAME_DIR" --engine slashengine --test

      - name: Upload the game
        uses: actions/upload-artifact@v4
        with:
          name: ${{ matrix.platform }}
          path: game/${{ env.GAME_DIR }}/build/export/${{ matrix.platform }}

      - name: Upload the export log
        if: failure()
        uses: actions/upload-artifact@v4
        with:
          name: export-log-${{ matrix.platform }}
          path: game/${{ env.GAME_DIR }}/.slash/export/${{ matrix.platform }}/export.log
          if-no-files-found: ignore
)";

constexpr std::array<std::string_view, 3> kIgnoredPaths{".slash/", "build/",
                                                        ".agents/mcp_config.json"};
constexpr std::string_view kGitignore =
    "# SlashEngine caches, the running server's token, and exported builds\n.slash/\nbuild/\n"
    "# Antigravity's MCP config names this folder in full; slash-cli init writes it\n"
    ".agents/mcp_config.json\n";

bool has_line(std::string_view text, std::string_view line) {
    std::size_t start = 0;
    while (start < text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        std::string_view current = text.substr(start, end - start);
        if (!current.empty() && current.back() == '\r') {
            current.remove_suffix(1);
        }
        if (current == line) {
            return true;
        }
        start = end + 1;
    }
    return false;
}

std::string project_name(const std::string& directory) {
    std::error_code error;
    std::filesystem::path path = std::filesystem::absolute(directory, error).lexically_normal();
    if (path.filename().empty()) {
        path = path.parent_path();
    }
    std::string name = path.filename().string();
    constexpr std::size_t kMaxName = 100;
    if (name.size() > kMaxName) {
        name.resize(kMaxName);
    }
    return name.empty() ? std::string("Game") : name;
}

json::Value server_entry(const InitOptions& options, std::string_view project) {
    json::Value entry;
    entry["command"] = options.mcp_command;
    entry["args"] = json::Array{"--project", project, "--scene", kMainScene};
    return entry;
}

std::string json_config(const InitOptions& options, std::string_view project) {
    json::Value config;
    config["mcpServers"]["slashengine"] = server_entry(options, project);
    return json::write(config) + "\n";
}

std::string opencode_config(const InitOptions& options) {
    json::Value server;
    server["type"] = "local";
    server["command"] = json::Array{options.mcp_command, "--project", ".", "--scene", kMainScene};
    json::Value config;
    config["$schema"] = "https://opencode.ai/config.json";
    config["mcp"]["slashengine"] = std::move(server);
    return json::write(config) + "\n";
}

std::string absolute_project(const std::string& directory) {
    std::error_code error;
    std::string path =
        std::filesystem::absolute(directory, error).lexically_normal().generic_string();
    while (path.size() > 1 && path.back() == '/') {
        path.pop_back();
    }
    return path;
}

std::string openclaw_config(const InitOptions& options) {
    return json::write(server_entry(options, absolute_project(options.directory)),
                       json::Style::Compact) +
           "\n";
}

std::string antigravity_config(const InitOptions& options) {
    json::Value config;
    config["mcpServers"]["slashengine"] =
        server_entry(options, absolute_project(options.directory));
    return json::write(config) + "\n";
}

std::string hermes_config(const InitOptions& options) {
    const auto quoted = [](std::string_view text) { return "\"" + log::escape_json(text) + "\""; };
    return "# Add this to ~/.hermes/config.yaml (merge it into mcp_servers if you have one).\n"
           "mcp_servers:\n  slashengine:\n    command: " +
           quoted(options.mcp_command) + "\n    args: [\"--project\", " +
           quoted(absolute_project(options.directory)) + ", \"--scene\", " + quoted(kMainScene) +
           "]\n";
}

std::string toml_string(std::string_view text) {
    return "\"" + log::escape_json(text) + "\"";
}

std::string codex_config(const InitOptions& options) {
    return "[mcp_servers.slashengine]\ncommand = " + toml_string(options.mcp_command) +
           "\nargs = [\"--project\", \".\", \"--scene\", " + toml_string(kMainScene) + "]\n";
}

std::string engine_ref() {
    if (const auto engine = exporter::find_engine(); engine) {
        auto head = platform::run_process({"git", "-C", *engine, "rev-parse", "HEAD"});
        if (head && head.value().exit_code == 0) {
            const std::string commit = head.value().tail.substr(0, head.value().tail.find('\n'));
            constexpr std::size_t kShaLength = 40;
            if (commit.size() == kShaLength &&
                commit.find_first_not_of("0123456789abcdef") == std::string::npos) {
                return commit;
            }
        }
    }
    return "v" + std::string(slash::version());
}

std::string with_engine_ref(std::string_view text) {
    std::string out(text);
    constexpr std::string_view kRef = "@ENGINE_REF@";
    const std::string ref = engine_ref();
    for (std::size_t at = out.find(kRef); at != std::string::npos;
         at = out.find(kRef, at + ref.size())) {
        out.replace(at, kRef.size(), ref);
    }
    return out;
}

std::string entry_name(std::string_view name) {
    std::string out;
    for (const char c : name) {
        const bool letter = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (letter || (c >= 'A' && c <= 'Z')) {
            out += letter ? c : static_cast<char>(c - 'A' + 'a');
        } else if (!out.empty() && out.back() != '-') {
            out += '-';
        }
    }
    while (!out.empty() && out.back() == '-') {
        out.pop_back();
    }
    if (out.size() > storyboard::kMaxNameLength) {
        out.resize(storyboard::kMaxNameLength);
    }
    return out.empty() ? std::string("game") : out;
}

std::string starter_glossary(const std::string& name) {
    json::Value term;
    term["name"] = name;
    term["summary"] = "The game's title.";
    json::Object entries;
    entries.emplace("term/" + entry_name(name), std::move(term));
    return storyboard::format_file(entries);
}

std::string starter_work() {
    json::Value task;
    task["name"] = "Fill in the storyboard";
    task["summary"] = "Record the game's tone, characters, places and rules, so every agent "
                      "works from the same facts.";
    task["status"] = "open";
    json::Object entries;
    entries.emplace("task/fill-in-the-storyboard", std::move(task));
    return storyboard::format_file(entries);
}

std::string starter_test() {
    json::Value step;
    step["command"] = "step";
    step["params"]["ticks"] = 60;
    json::Value test;
    test["steps"] = json::Array{std::move(step)};
    json::Value file;
    file["scene"] = kMainScene;
    file["tests"]["main_scene_runs"] = std::move(test);
    return json::write(file) + "\n";
}

std::string empty_scene() {
    const world::ComponentRegistry components;
    const world::World scene(components);
    return json::write(world::save_scene(scene)) + "\n";
}

}

Result<json::Value> init_project(const InitOptions& options) {
    const std::string name = project_name(options.directory);
    const std::string glossary = storyboard::file_path("glossary");
    const std::string work = storyboard::file_path("work");
    json::Value project = runtime::new_project(name, kMainScene);
    project["gameplay"]["sources"] = json::Array{"src"};
    const std::vector<std::pair<std::string_view, std::string>> files{
        {runtime::kProjectFile, json::write(project) + "\n"},
        {"AGENTS.md", with_engine_ref(kAgents)},
        {"CLAUDE.md", "@AGENTS.md\n"},
        {".mcp.json", json_config(options, ".")},
        {".cursor/mcp.json", json_config(options, "${workspaceFolder}")},
        {".codex/config.toml", codex_config(options)},
        {"opencode.json", opencode_config(options)},
        {".agents/mcp_config.json", antigravity_config(options)},
        {".slash/agents/hermes.yaml", hermes_config(options)},
        {".slash/agents/openclaw.json", openclaw_config(options)},
        {".claude/skills/slashengine/SKILL.md", std::string(kSkill)},
        {".agents/skills/slashengine/SKILL.md", std::string(kSkill)},
        {".github/workflows/export.yml", with_engine_ref(kWorkflow)},
        {kMainScene, empty_scene()},
        {"src/game.cpp", std::string(kGameCode)},
        {"tests/main.test.json", starter_test()},
        {glossary, starter_glossary(name)},
        {work, starter_work()},
    };

    std::string root = options.directory;
    if (!root.empty() && root.back() != '/' && root.back() != '\\') {
        root += '/';
    }
    json::Array created;
    json::Array skipped;
    for (const auto& [relative, contents] : files) {
        const std::string path = root + std::string(relative);
        if (!options.force && platform::exists(path)) {
            skipped.emplace_back(relative);
            continue;
        }
        if (const std::size_t slash = path.find_last_of('/'); slash != std::string::npos) {
            if (auto made = platform::create_directories(path.substr(0, slash)); !made) {
                return made.error();
            }
        }
        if (auto written = platform::write_file(path, contents); !written) {
            return written.error();
        }
        created.emplace_back(relative);
    }
    const std::string gitignore = root + ".gitignore";
    json::Array updated;
    if (!platform::exists(gitignore)) {
        if (auto written = platform::write_file(gitignore, kGitignore); !written) {
            return written.error();
        }
        created.emplace_back(".gitignore");
    } else if (auto text = platform::read_file(gitignore); !text) {
        return text.error();
    } else {
        std::string contents = text.value();
        bool changed = false;
        for (const std::string_view line : kIgnoredPaths) {
            if (has_line(contents, line)) {
                continue;
            }
            if (!contents.empty() && contents.back() != '\n') {
                contents += '\n';
            }
            contents += std::string(line) + "\n";
            changed = true;
        }
        if (!changed) {
            skipped.emplace_back(".gitignore");
        } else if (auto written = platform::write_file(gitignore, contents); !written) {
            return written.error();
        } else {
            updated.emplace_back(".gitignore");
        }
    }

    json::Object result;
    result.emplace("created", std::move(created));
    result.emplace("skipped", std::move(skipped));
    if (!updated.empty()) {
        result.emplace("updated", std::move(updated));
    }
    return json::Value(std::move(result));
}

}
