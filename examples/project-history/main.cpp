
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/history.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/history/recorder.hpp"
#include "slash/platform/file.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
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

std::string read_text(const std::string& root, std::string_view path) {
    auto text = platform::read_file(root + "/" + std::string(path));
    return text ? text.value() : std::string("?\n");
}

void print(const json::Value& value) {
    std::printf("%s\n", json::write(value, json::Style::Compact).c_str());
}

command::Reply invoke(command::Session& session, std::string_view name, std::string_view params) {
    auto parsed = json::parse(params);
    return session.call(name, parsed.value());
}

command::Reply report(command::Session& session, std::string_view name,
                      std::string_view params = "{}") {
    const command::Reply reply = invoke(session, name, params);
    std::printf("%.*s %.*s\n", static_cast<int>(name.size()), name.data(),
                static_cast<int>(params.size()), params.data());
    if (reply.ok) {
        print(reply.value);
    } else {
        std::printf("%s\n", reply.message.c_str());
        if (reply.data.is_object() && reply.data.find("conflicts") != nullptr) {
            print(reply.data);
        }
    }
    return reply;
}

}

int main() {
    constexpr std::int64_t kStart = 1795352700000;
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
    auto session_owner = std::make_unique<command::Session>(components, commands, session_options);
    command::Session& session = *session_owner;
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

    const auto newest_change = [&]() -> std::string {
        const command::Reply latest = invoke(session, "history.log", R"({"limit": 1})");
        if (!latest.ok) {
            return {};
        }
        const json::Value* changes = latest.value.find("changes");
        if (changes == nullptr || changes->as_array().empty()) {
            return {};
        }
        return changes->as_array().front().find("id")->as_string();
    };

    now = kStart + 7000;
    (void)invoke(session, "component.set",
                 R"({"id": "crate", "components": {"Transform2D": {"position": [96, 180]}}})");
    const std::string middle = newest_change();
    now = kStart + 11000;
    (void)invoke(session, "component.set",
                 R"({"id": "crate", "components": {"Transform2D": {"position": [128, 180]}}})");
    (void)newest_change();

    const auto revert_params = [](const std::string& id, bool include_later) {
        json::Object params{{"id", id}};
        if (include_later) {
            params["include_later"] = true;
        }
        return json::write(json::Value(std::move(params)), json::Style::Compact);
    };
    now = kStart + 15000;
    (void)report(session, "history.revert", revert_params(middle, false));
    now = kStart + 19000;
    (void)report(session, "history.revert", revert_params(middle, true));
    now = kStart + 23000;
    const std::string revert_change = newest_change();
    const command::Reply back =
        report(session, "history.revert", revert_params(revert_change, false));

    now = kStart + 27000;
    const command::Reply taken =
        invoke(session, "history.snapshot", R"({"label": "before cleanup"})");
    bool snapshots_ok = taken.ok;
    std::printf("history.snapshot {\"label\": \"before cleanup\"}\n");
    if (taken.ok) {
        const json::Value* frame = taken.value.find("frame");
        print(json::Value(json::Object{{"id", *taken.value.find("id")},
                                       {"files", *taken.value.find("files")},
                                       {"stored", *taken.value.find("stored")},
                                       {"scene", *taken.value.find("scene")},
                                       {"unsaved", *taken.value.find("unsaved")},
                                       {"frame", frame != nullptr ? *frame : json::Value()}}));
    } else {
        std::printf("%s\n", taken.message.c_str());
    }
    const command::Reply listed = invoke(session, "history.log", R"({"snapshots": true})");
    snapshots_ok = snapshots_ok && listed.ok;
    if (listed.ok) {
        json::Array labels;
        for (const json::Value& item : listed.value.find("snapshots")->as_array()) {
            labels.emplace_back(json::string_at(item, "label"));
        }
        std::printf("history.log {\"snapshots\": true}\n");
        print(json::Value(std::move(labels)));
    }

    now = kStart + 31000;
    (void)invoke(session, "component.set",
                 R"({"id": "crate", "components": {"Transform2D": {"position": [0, 0]}}})");
    write(root, "notes.txt", "oops\n");
    now = kStart + 36000;
    const auto crate_position = [&]() {
        const command::Reply got = invoke(session, "entity.get", R"({"id": "crate"})");
        const json::Value* found = got.ok ? got.value.find("components") : nullptr;
        const json::Value* transform = found != nullptr ? found->find("Transform2D") : nullptr;
        const json::Value* position = transform != nullptr ? transform->find("position") : nullptr;
        return position != nullptr ? json::write(*position, json::Style::Compact) : std::string();
    };
    const command::Reply diff = report(session, "history.diff", R"({"from": "before cleanup"})");
    const command::Reply restored =
        report(session, "history.restore", R"({"snapshot": "before cleanup"})");
    std::printf("crate at %s, notes.txt %s", crate_position().c_str(),
                read_text(root, "notes.txt").c_str());
    const command::Reply undone = report(session, "undo");
    std::printf("crate at %s, notes.txt %s", crate_position().c_str(),
                read_text(root, "notes.txt").c_str());

    session_owner.reset();
    recorder.reset();
    now = kStart + 40000;
    history::RecorderOptions terminal_options;
    terminal_options.project_root = root;
    terminal_options.writer = {"m1", "s2"};
    terminal_options.clock = [&now] { return now; };
    auto terminal_recorder = history::Recorder::open(std::move(terminal_options)).value();
    command::SessionOptions terminal_session_options;
    terminal_session_options.project_root = root;
    terminal_session_options.capture_logs = false;
    terminal_session_options.history = terminal_recorder.get();
    command::Session terminal(components, commands, terminal_session_options);
    terminal.set_client("slash-cli");

    const slash::Result<json::Value> terminal_snapshot =
        command::snapshot_files(*terminal_recorder, "from a terminal");
    std::printf("snapshot_files \"from a terminal\"\n");
    if (terminal_snapshot.ok()) {
        print(terminal_snapshot.value());
    } else {
        std::printf("%s\n", terminal_snapshot.error().message.c_str());
    }
    now = kStart + 41000;
    write(root, "notes.txt", "scribble\n");
    now = kStart + 42000;
    const command::Reply terminal_restore =
        command::restore_project(terminal, "from a terminal", {}, false);
    std::printf("restore_project \"from a terminal\"\n");
    if (terminal_restore.ok) {
        print(terminal_restore.value);
    } else {
        std::printf("%s\n", terminal_restore.message.c_str());
    }
    std::printf("notes.txt %s", read_text(root, "notes.txt").c_str());
    const command::Reply terminal_log =
        invoke(terminal, "history.log", R"({"snapshots": true, "limit": 2})");
    if (terminal_log.ok) {
        json::Array labels;
        for (const json::Value& item : terminal_log.value.find("snapshots")->as_array()) {
            labels.emplace_back(json::string_at(item, "label"));
        }
        std::printf("history.log {\"snapshots\": true, \"limit\": 2}\n");
        print(json::Value(std::move(labels)));
    }

    std::filesystem::remove_all(root);
    return back.ok && snapshots_ok && diff.ok && restored.ok && undone.ok &&
                   terminal_snapshot.ok() && terminal_restore.ok && terminal_log.ok
               ? 0
               : 1;
}
