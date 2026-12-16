// Work checkpoints: a journaled session keeps checkpoints of its work after each scene.save, each
// passing test.run and each work.checkpoint, as snapshots in the project history (every file, its
// world and a frame), so a person can see how the agent got where it is, compare two points and go
// back to one.
//
// An agent's session builds a scene and saves it, moves the crate and marks a checkpoint, then
// adds a lamp in a scene of its own and saves both. A reviewer's session lists the checkpoints and
// compares the first with the last. A restore is refused while the reviewer's session runs; once
// none does, the files the agent wrote go back to the first checkpoint, as `slash-cli work
// restore 1` does. The journal and history run on a fixed clock so the output repeats.

#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/command/work.hpp"
#include "slash/core/json.hpp"
#include "slash/history/recorder.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/process.hpp"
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
namespace work = slash::command::work;

constexpr std::string_view kSession = "20261122-140000-e5f6";
// The project the sessions work in, made afresh each run.
constexpr std::string_view kRoot = "work_checkpoints_example";

// 2026-11-22T14:00:00Z, then a second on each time it is read.
work::Clock clock_from(std::int64_t start) {
    auto time = std::make_shared<std::int64_t>(start);
    return [time] {
        const std::int64_t now = *time;
        *time += 1000;
        return now;
    };
}

// A session with a work journal and a history writer of the journal's ID, as the hosts open them.
struct Agent {
    slash::world::ComponentRegistry components;
    command::Registry commands;
    std::unique_ptr<work::Journal> journal;
    std::unique_ptr<history::Recorder> recorder;
    std::unique_ptr<command::Session> session;

    Agent(std::string id, std::int64_t start) {
        slash::world::register_builtin_components(components);
        command::register_builtin_commands(commands);
        // One clock for both, so each reads a later time than the other's last.
        const work::Clock clock = clock_from(start);
        work::JournalOptions options;
        options.project_root = std::string(kRoot);
        options.host = "slash-mcp";
        options.id = std::move(id);
        options.clock = clock;
        journal = work::Journal::open(std::move(options)).value();
        history::RecorderOptions history_options;
        history_options.project_root = std::string(kRoot);
        history_options.writer = {"m1", journal->id()};
        history_options.clock = clock;
        recorder = history::Recorder::open(std::move(history_options)).value();
        command::SessionOptions session_options;
        session_options.project_root = std::string(kRoot);
        session_options.capture_logs = false;
        session_options.journal = journal.get();
        session_options.history = recorder.get();
        session = std::make_unique<command::Session>(components, commands, session_options);
    }
};

// Calls a command in a session, prints it and, when it failed, why.
command::Reply call(command::Session& session, std::string_view name,
                    std::string_view params = "{}") {
    const command::Reply reply = session.call(name, json::parse(params).value());
    std::printf("%.*s %.*s\n", static_cast<int>(name.size()), name.data(),
                static_cast<int>(params.size()), params.data());
    if (!reply.ok) {
        std::printf("  failed: %s\n", reply.message.c_str());
    }
    return reply;
}

void print(const json::Value& value) {
    std::printf("  %s\n", json::write(value, json::Style::Compact).c_str());
}

// Where the crate stands across in a scene file.
std::string crate_x(const std::string& path) {
    auto text = slash::platform::read_file(std::string(kRoot) + "/" + path);
    if (!text) {
        return "no file";
    }
    const json::Value scene = json::parse(text.value()).value();
    const json::Value* position = scene.find("entities")
                                      ->find("crate")
                                      ->find("components")
                                      ->find("Transform2D")
                                      ->find("position");
    return json::write(position->as_array()[0], json::Style::Compact);
}

bool exists(const std::string& path) {
    return slash::platform::exists(std::string(kRoot) + "/" + path);
}

} // namespace

int main() {
    constexpr std::int64_t kStart = 1795356000000; // 2026-11-22T14:00:00Z
    std::filesystem::remove_all(kRoot);
    (void)slash::platform::create_directories(std::string(kRoot));
    {
        std::printf("-- the agent's session\n");
        Agent agent(std::string(kSession), kStart);
        agent.session->set_client("claude-code");
        call(*agent.session, "entity.create",
             R"({"id": "crate", "components": {"Transform2D": {"position": [40, 0]}}})");
        call(*agent.session, "scene.save", R"({"path": "main.scene.json"})");
        call(*agent.session, "component.set",
             R"({"id": "crate", "components": {"Transform2D": {"position": [400, 180]}}})");
        print(call(*agent.session, "work.checkpoint", R"({"label": "crate on the shelf"})").value);
        call(*agent.session, "scene.save", R"({"path": "main.scene.json"})");
        call(*agent.session, "entity.create",
             R"({"id": "lamp", "components": {"Transform2D": {"position": [200, 60]}}})");
        call(*agent.session, "scene.save", R"({"path": "lamp.scene.json"})");
    } // the session ends

    // The session `slash-cli work restore` runs in, with a history writer of its own.
    Agent restorer("20261122-142000-c9d0", kStart + 1200000);
    {
        std::printf("-- a reviewer's session\n");
        Agent reviewer("20261122-141000-a7b8", kStart + 600000);
        reviewer.session->set_client("codex");
        const command::Reply list =
            call(*reviewer.session, "work.checkpoints", R"({"session": "20261122-140000-e5f6"})");
        for (const json::Value& checkpoint : list.value.find("checkpoints")->as_array()) {
            json::Value shown = checkpoint;
            // A snapshot's ID is 64 digits; the first eight say which.
            shown["snapshot"] = shown.find("snapshot")->as_string().substr(0, 8);
            print(shown);
        }
        print(call(*reviewer.session, "work.compare",
                   R"({"session": "20261122-140000-e5f6", "from": 1, "to": 4})")
                  .value);
        // A host (slash-mcp, slash-cli rpc) lists its session in sessions.json while it runs.
        work::SessionEntry entry;
        entry.id = "20261122-141000-a7b8";
        entry.host = "slash-cli rpc";
        entry.pid = slash::platform::process_id();
        (void)work::add_session(std::string(kRoot), entry);
        std::printf("-- restore while the reviewer's session runs\n");
        auto refused = work::restore_checkpoint(*restorer.session, kSession, 1);
        std::printf("  %s\n", refused ? "restored" : refused.error().message.c_str());
        (void)work::remove_session(std::string(kRoot), entry.id);
    }

    std::printf("-- restore once no session runs, as slash-cli work restore 1\n");
    std::printf("  before: crate at x %s, lamp.scene.json %s\n", crate_x("main.scene.json").c_str(),
                exists("lamp.scene.json") ? "there" : "gone");
    print(work::restore_checkpoint(*restorer.session, kSession, 1).value());
    std::printf("  after: crate at x %s, lamp.scene.json %s\n", crate_x("main.scene.json").c_str(),
                exists("lamp.scene.json") ? "there" : "gone");
    // The project as it was before the restore is a checkpoint of its own, so it can be undone.
    for (const work::Checkpoint& checkpoint :
         work::list_checkpoints(std::string(kRoot), kSession)) {
        if (checkpoint.reason == "restore") {
            std::printf("  checkpoint %lld: %s\n", static_cast<long long>(checkpoint.n),
                        checkpoint.label.c_str());
        }
    }
    print(work::restore_checkpoint(*restorer.session, kSession, 5).value());
    std::printf("  after: crate at x %s, lamp.scene.json %s\n", crate_x("main.scene.json").c_str(),
                exists("lamp.scene.json") ? "there" : "gone");
    return 0;
}
