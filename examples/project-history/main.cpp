// Project history: every command that changes a scene or a project file is recorded in
// .slash/history, field by field and file by file, and a session's edits are grouped into
// changes. A session opens a two-entity project, adds a crate, moves and turns it, and then a
// text file is edited outside the engine. history.log lists the changes newest first,
// history.show opens the first of them with its file's sizes and line diff (full: true would add
// the text), and history.status says what the store holds. The clock and writer are fixed so the
// output repeats.

#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/history/recorder.hpp"
#include "slash/platform/file.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>

namespace {

namespace command = slash::command;
namespace history = slash::history;
namespace json = slash::json;
namespace platform = slash::platform;

void write(const std::string& root, std::string_view path, std::string_view text) {
    const std::string full = root + "/" + std::string(path);
    const std::size_t separator = full.find_last_of('/');
    (void)platform::create_directories(full.substr(0, separator));
    (void)platform::write_file(full, text);
}

void print(const json::Value& value) {
    std::printf("%s\n", json::write(value, json::Style::Compact).c_str());
}

command::Reply invoke(command::Session& session, std::string_view name, std::string_view params) {
    auto parsed = json::parse(params);
    return session.call(name, parsed.value());
}

// Prints a history command's call and result as compact JSON.
command::Reply report(command::Session& session, std::string_view name,
                      std::string_view params = "{}") {
    const command::Reply reply = invoke(session, name, params);
    std::printf("%.*s %.*s\n", static_cast<int>(name.size()), name.data(),
                static_cast<int>(params.size()), params.data());
    if (reply.ok) {
        print(reply.value);
    } else {
        std::printf("%s\n", reply.message.c_str());
    }
    return reply;
}

} // namespace

int main() {
    constexpr std::int64_t kStart = 1795352700000; // 2026-11-22T13:05:00.000Z
    const std::string root = "project_history_example";
    std::filesystem::remove_all(root);
    write(
        root, "project.json",
        R"({"format": 1, "main_scene": "main.scene.json", "name": "Project history example", "tick_hz": 50, "version": "0.1.0"})");
    write(
        root, "main.scene.json",
        R"({"entities": {"door": {"components": {"Transform2D": {"position": [100, 40]}}}, "floor": {"components": {"Transform2D": {"position": [0, 200]}}}}, "format": 1})");
    write(root, "notes.txt", "first line\nsecond line\n");

    std::int64_t now = kStart;
    history::RecorderOptions options;
    options.project_root = root;
    options.writer = {"m1", "s1"};
    options.clock = [&now] { return now; };
    auto recorder = history::Recorder::open(std::move(options)).value();
    slash::world::ComponentRegistry components;
    slash::world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::SessionOptions session_options;
    session_options.project_root = root;
    session_options.capture_logs = false;
    session_options.history = recorder.get();
    command::Session session(components, commands, session_options);
    session.set_client("claude-code");

    (void)invoke(session, "scene.open", R"({"path": "main.scene.json"})");
    now = kStart + 1000;
    (void)invoke(session, "entity.create",
                 R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})");
    now = kStart + 2000;
    (void)invoke(session, "component.set",
                 R"({"id": "crate", "components": {"Transform2D": {"position": [64, 180]}}})");
    now = kStart + 2500;
    (void)invoke(session, "component.set",
                 R"({"id": "crate", "components": {"Transform2D": {"rotation": 0.5}}})");
    // An edit made outside the engine, such as in a text editor.
    write(root, "notes.txt", "first line\nsecond line edited\n");
    now = kStart + 6000;

    const command::Reply log = report(session, "history.log");
    if (!log.ok) {
        std::filesystem::remove_all(root);
        return 1;
    }
    const std::string first = log.value.find("changes")->as_array().front().find("id")->as_string();
    const std::string show_params =
        json::write(json::Value(json::Object{{"id", first}}), json::Style::Compact);
    (void)report(session, "history.show", show_params);
    (void)report(session, "history.status");

    std::filesystem::remove_all(root);
    return 0;
}
