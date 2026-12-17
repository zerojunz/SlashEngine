#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/command/work.hpp"
#include "slash/core/json.hpp"
#include "slash/core/sha256.hpp"
#include "slash/history/diff.hpp"
#include "slash/history/log.hpp"
#include "slash/history/open_scenes.hpp"
#include "slash/history/recorder.hpp"
#include "slash/history/store.hpp"
#include "slash/platform/file.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/scene.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace json = slash::json;
namespace command = slash::command;
namespace history = slash::history;
namespace platform = slash::platform;
namespace work = slash::command::work;

namespace {

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE_MESSAGE(parsed.ok(), (parsed.ok() ? std::string() : parsed.error().message));
    return std::move(parsed).value();
}

// A session over a temp project, with a history recorder on a fixed clock unless asked not to.
struct HistorySession {
    std::string root;
    slash::world::ComponentRegistry components;
    command::Registry commands;
    std::shared_ptr<std::int64_t> now;
    std::unique_ptr<history::Recorder> recorder;
    std::unique_ptr<work::Journal> journal;
    std::unique_ptr<command::Session> session;
    history::Writer writer{"m1", "s1"};

    explicit HistorySession(std::string name, bool with_history = true, bool with_journal = false)
        : root("history_session_" + std::move(name)) {
        std::filesystem::remove_all(root);
        REQUIRE(platform::create_directories(root).ok());
        slash::world::register_builtin_components(components);
        command::register_builtin_commands(commands);
        if (with_history) {
            now = std::make_shared<std::int64_t>(1795352703120);
            history::RecorderOptions options;
            options.project_root = root;
            options.writer = writer;
            options.clock = [this] { return *now; };
            auto opened = history::Recorder::open(std::move(options));
            REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
            recorder = std::move(opened).value();
        }
        if (with_journal) {
            // As the hosts run: they keep the work journal, which shares the world's diff.
            work::JournalOptions journal_options;
            journal_options.project_root = root;
            journal_options.host = "test";
            journal_options.id = "20261216-100000-test";
            journal_options.checkpoints = false;
            auto opened = work::Journal::open(std::move(journal_options));
            REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
            journal = std::move(opened).value();
        }
        command::SessionOptions options;
        options.project_root = root;
        options.capture_logs = false;
        options.journal = journal.get();
        if (recorder != nullptr) {
            options.history = recorder.get();
        }
        session = std::make_unique<command::Session>(components, commands, options);
    }

    ~HistorySession() { std::filesystem::remove_all(root); }
    HistorySession(const HistorySession&) = delete;
    HistorySession& operator=(const HistorySession&) = delete;
    HistorySession(HistorySession&&) = delete;
    HistorySession& operator=(HistorySession&&) = delete;

    command::Reply call(std::string_view name, std::string_view params = "{}") {
        return session->call(name, parse(params));
    }

    std::vector<json::Value> lines() {
        auto read = recorder->store().read_log(writer);
        REQUIRE(read.ok());
        return read.value();
    }

    std::vector<json::Value> entries() {
        std::vector<json::Value> out;
        for (json::Value& line : lines()) {
            if (line.find("command") != nullptr) {
                out.push_back(std::move(line));
            }
        }
        return out;
    }
};

// The strings an entry's field holds as an array, or an empty list when the field is absent.
std::vector<std::string> listed(const json::Value& entry, std::string_view key) {
    const json::Value* value = entry.find(key);
    if (value == nullptr) {
        return {};
    }
    REQUIRE(value->is_array());
    std::vector<std::string> out;
    for (const json::Value& item : value->as_array()) {
        REQUIRE(item.is_string());
        out.push_back(item.as_string());
    }
    return out;
}

} // namespace

TEST_CASE("a session publishes the scene it has open") {
    HistorySession run("open_scene");
    // A new session with a recorder publishes its unsaved world.
    std::vector<history::OpenScene> scenes = history::open_scenes(run.root);
    REQUIRE(scenes.size() == 1);
    CHECK(scenes[0].session == run.writer.session);
    CHECK(scenes[0].scene.empty());
    CHECK(scenes[0].client == "agent");

    REQUIRE(run.call("scene.new").ok);
    scenes = history::open_scenes(run.root);
    REQUIRE(scenes.size() == 1);
    CHECK(scenes[0].scene.empty());

    REQUIRE(run.call("scene.save", R"({"path": "main.scene.json"})").ok);
    scenes = history::open_scenes(run.root);
    REQUIRE(scenes.size() == 1);
    CHECK(scenes[0].session == run.writer.session);
    CHECK(scenes[0].scene == "main.scene.json");

    // A failed scene.open leaves the published scene as it was.
    CHECK_FALSE(run.call("scene.open", R"({"path": "missing.scene.json"})").ok);
    scenes = history::open_scenes(run.root);
    REQUIRE(scenes.size() == 1);
    CHECK(scenes[0].scene == "main.scene.json");

    // A failed batch that changed the path restores and republishes the old one.
    CHECK_FALSE(run.call("batch", R"({"commands": [
            {"command": "scene.new", "params": {"path": "other.scene.json"}},
            {"command": "entity.create", "params": {"id": "crate"}},
            {"command": "entity.get", "params": {"id": "missing"}}]})")
                    .ok);
    scenes = history::open_scenes(run.root);
    REQUIRE(scenes.size() == 1);
    CHECK(scenes[0].scene == "main.scene.json");

    // An MCP client naming itself after the session started is published too, and an editor
    // borrowing the session leaves it named.
    run.session->set_client("claude-code");
    scenes = history::open_scenes(run.root);
    REQUIRE(scenes.size() == 1);
    CHECK(scenes[0].client == "claude-code");
    run.session->set_client(std::string(command::kEditorClient));
    REQUIRE(run.call("scene.new", R"({"path": "drawn.scene.json"})").ok);
    scenes = history::open_scenes(run.root);
    REQUIRE(scenes.size() == 1);
    CHECK(scenes[0].scene == "drawn.scene.json");
    CHECK(scenes[0].client == "claude-code");
    run.session->set_client("claude-code");
}

TEST_CASE("a command that opens another scene publishes it only once it has settled") {
    HistorySession run("open_scene_settled");
    REQUIRE(run.call("scene.save", R"({"path": "main.scene.json"})").ok);
    std::string seen;
    run.commands.add({
        .name = "test.peek",
        .description = "Makes other.scene.json, notes the published scene, and fails when asked.",
        .capabilities = {command::Capability::Edit},
        .effect = command::Effect::Edit,
        .params = parse(R"({"type": "object", "additionalProperties": false, "properties": {
            "fail": {"type": "boolean"}}})"),
        .handler =
            [&seen, root = run.root](command::Session& session, const json::Value& params) {
                command::Reply made =
                    session.call("scene.new", json::Object{{"path", "other.scene.json"}});
                if (!made.ok) {
                    return made;
                }
                const std::vector<history::OpenScene> now = history::open_scenes(root);
                seen = now.size() == 1 ? now[0].scene : std::string("?");
                const json::Value* fail = params.find("fail");
                if (fail != nullptr && fail->as_bool()) {
                    return command::Reply::failure(
                        slash::make_error(slash::ErrorCode::InvalidArgument, "asked to fail"));
                }
                return command::Reply::success(json::Object{});
            },
    });
    const auto published = [&] {
        const std::vector<history::OpenScene> now = history::open_scenes(run.root);
        return now.size() == 1 ? now[0].scene : std::string("?");
    };

    CHECK_FALSE(run.call("test.peek", R"({"fail": true})").ok);
    CHECK(seen == "main.scene.json");
    CHECK(published() == "main.scene.json");

    REQUIRE(run.call("test.peek", R"({"dry_run": true})").ok);
    CHECK(seen == "main.scene.json");
    CHECK(published() == "main.scene.json");

    REQUIRE(run.call("test.peek").ok);
    CHECK(seen == "main.scene.json");
    CHECK(published() == "other.scene.json");
}

TEST_CASE("component.set records one entry with each field's before and after") {
    HistorySession run("component_set");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})")
                .ok);
    REQUIRE(
        run.call(
               "component.set",
               R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40], "rotation": 0.5}}})")
            .ok);

    const std::vector<json::Value> entries = run.entries();
    REQUIRE(entries.size() == 2);
    const json::Value& line = entries[1];
    CHECK(line.find("command")->as_string() == "component.set");
    CHECK(line.find("client")->as_string() == "agent");
    CHECK(line.find("params")->find("id")->as_string() == "crate");

    const json::Value* world = line.find("world");
    REQUIRE(world != nullptr);
    const json::Value* changed = world->find("changed");
    REQUIRE(changed != nullptr);
    const json::Value* entity = changed->find("crate");
    REQUIRE(entity != nullptr);
    const json::Value* type = entity->find("Transform2D");
    REQUIRE(type != nullptr);
    const json::Value* position = type->find("/position");
    REQUIRE(position != nullptr);
    CHECK(*position == parse(R"({"before": [10, 20], "after": [30, 40]})"));
    const json::Value* rotation = type->find("/rotation");
    REQUIRE(rotation != nullptr);
    CHECK(*rotation == parse(R"({"after": 0.5})"));
}

TEST_CASE("entity.create and entity.destroy record added and removed entities") {
    HistorySession run("entities");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [4, 5]}}})")
                .ok);
    REQUIRE(run.call("entity.destroy", R"({"id": "crate"})").ok);

    const std::vector<json::Value> entries = run.entries();
    REQUIRE(entries.size() == 2);
    const json::Value expected = parse(R"({"components": {"Transform2D": {"position": [4, 5]}}})");
    CHECK(entries[0].find("command")->as_string() == "entity.create");
    const json::Value* added = entries[0].find("world")->find("added");
    REQUIRE(added != nullptr);
    REQUIRE(added->find("crate") != nullptr);
    CHECK(*added->find("crate") == expected);

    CHECK(entries[1].find("command")->as_string() == "entity.destroy");
    const json::Value* removed = entries[1].find("world")->find("removed");
    REQUIRE(removed != nullptr);
    REQUIRE(removed->find("crate") != nullptr);
    CHECK(*removed->find("crate") == expected);
}

TEST_CASE("failed commands, dry runs and reads record nothing") {
    HistorySession run("nothing");
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    const std::size_t before = run.entries().size();
    REQUIRE(before == 1);

    CHECK(run.call("entity.get", R"({"id": "crate"})").ok);
    CHECK(run.call("world.query").ok);
    CHECK_FALSE(
        run.call("component.set",
                 R"({"id": "missing", "components": {"Transform2D": {"position": [1, 1]}}})")
            .ok);
    CHECK_FALSE(run.call("entity.create", R"({"id": "crate"})").ok);
    const command::Reply dry = run.call(
        "component.set",
        R"({"id": "crate", "components": {"Transform2D": {"position": [9, 9]}}, "dry_run": true})");
    REQUIRE(dry.ok);
    CHECK(dry.value.find("dry_run")->as_bool());
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [1, 2]}}})")
                .ok);
    const std::size_t after_edit = run.entries().size();
    REQUIRE(after_edit == before + 1);
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [1, 2]}}})")
                .ok);
    CHECK(run.entries().size() == after_edit);
}

TEST_CASE("short_params cuts long values and leaves secrets out") {
    const json::Value params = parse(
        R"({"api_key": "sk-123", "text": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "items": [1, 2, 3, 4, 5, 6, 7, 8, 9]})");
    const json::Value short_form = command::work::short_params(params);
    CHECK(short_form.find("api_key")->as_string() == "[left out]");
    CHECK(short_form.find("text")->as_string().size() == 120);
    CHECK(short_form.find("items")->as_array().size() == 9);
    CHECK(short_form.find("items")->as_array().back().as_string() == "+1 more");
}

TEST_CASE("a batch is one entry") {
    HistorySession run("batch");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [1, 0]}}})")
                .ok);
    const command::Reply reply = run.call("batch", R"({"commands": [
            {"command": "component.set", "params": {"id": "crate", "components": {"Transform2D": {"position": [2, 0]}}}},
            {"command": "component.set", "params": {"id": "crate", "components": {"Transform2D": {"position": [3, 0]}}}},
            {"command": "component.set", "params": {"id": "crate", "components": {"Transform2D": {"position": [4, 0]}}}}]})");
    REQUIRE_MESSAGE(reply.ok, reply.message);

    const std::vector<json::Value> entries = run.entries();
    REQUIRE(entries.size() == 2);
    const json::Value& line = entries[1];
    CHECK(line.find("command")->as_string() == "batch");
    const json::Value* params = line.find("params");
    REQUIRE(params != nullptr);
    CHECK(params->find("commands")->as_array().size() == 3);
    const json::Value* position =
        line.find("world")->find("changed")->find("crate")->find("Transform2D")->find("/position");
    REQUIRE(position != nullptr);
    CHECK(*position == parse(R"({"before": [1, 0], "after": [4, 0]})"));
}

TEST_CASE("a command that writes a file records the file") {
    HistorySession run("file");
    const command::Reply reply = run.call("storyboard.edit",
                                          R"({"why": "first cast", "edits": [
                     {"id": "faction/couriers", "version": null, "set": {"name": "The Couriers"}},
                     {"id": "character/mira", "version": null, "set": {"name": "Mira"}}]})");
    REQUIRE_MESSAGE(reply.ok, reply.message);

    const std::vector<json::Value> entries = run.entries();
    REQUIRE(entries.size() == 1);
    const json::Value& line = entries[0];
    CHECK(line.find("command")->as_string() == "storyboard.edit");
    const json::Value* files = line.find("files");
    REQUIRE(files != nullptr);
    const json::Value* written = files->find("storyboard/world.json");
    REQUIRE(written != nullptr);
    REQUIRE(written->is_array());
    REQUIRE(written->as_array().size() == 2);
    CHECK(written->as_array()[0].is_null());
    REQUIRE(written->as_array()[1].is_string());
    const std::string hash = written->as_array()[1].as_string();
    CHECK(hash.size() == 64);
    auto stored = run.recorder->store().get(hash);
    REQUIRE(stored.ok());
    CHECK(stored.value().find("character/mira") != std::string::npos);
    const json::Value* journal = files->find("storyboard/journal.jsonl");
    REQUIRE(journal != nullptr);
    CHECK(journal->as_array()[0].is_null());
    CHECK(journal->as_array()[1].is_string());
}

TEST_CASE("a batch that opens a scene records the files it writes") {
    HistorySession run("replace_files");
    const command::Reply reply = run.call("batch", R"({"commands": [
            {"command": "scene.new", "params": {"path": "levels/cave.scene.json"}},
            {"command": "entity.create", "params": {"id": "torch"}},
            {"command": "scene.save", "params": {}},
            {"command": "storyboard.edit", "params": {"why": "a cave", "edits": [
                {"id": "place/cave", "version": null, "set": {"name": "The Cave"}}]}}]})");
    REQUIRE_MESSAGE(reply.ok, reply.message);

    std::vector<json::Value> entries = run.entries();
    REQUIRE(entries.size() == 1);
    CHECK(entries[0].find("command")->as_string() == "batch");
    CHECK(entries[0].find("client")->as_string() == "agent");
    const json::Value* files = entries[0].find("files");
    REQUIRE(files != nullptr);
    CHECK(files->find("levels/cave.scene.json") != nullptr);
    CHECK(files->find("storyboard/world.json") != nullptr);

    // The next command's look for outside edits finds them recorded already.
    *run.now += 2000;
    REQUIRE(run.call("entity.create", R"({"id": "rock"})").ok);
    entries = run.entries();
    REQUIRE(entries.size() == 2);
    CHECK(entries[1].find("command")->as_string() == "entity.create");
}

TEST_CASE("undo and redo are entries that name the step") {
    HistorySession run("undo");
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    std::vector<json::Value> entries = run.entries();
    REQUIRE(entries.size() == 1);
    const std::string step = entries[0].find("id")->as_string();

    const command::Reply undone = run.call("undo");
    REQUIRE_MESSAGE(undone.ok, undone.message);
    entries = run.entries();
    REQUIRE(entries.size() == 2);
    CHECK(entries[1].find("command")->as_string() == "undo");
    CHECK(listed(entries[1], "reverts") == std::vector<std::string>{step});
    CHECK(entries[1].find("client")->as_string() == "agent");
    CHECK(entries[1].find("world")->find("removed")->find("crate") != nullptr);

    const command::Reply redone = run.call("redo");
    REQUIRE_MESSAGE(redone.ok, redone.message);
    entries = run.entries();
    REQUIRE(entries.size() == 3);
    CHECK(entries[2].find("command")->as_string() == "redo");
    CHECK(listed(entries[2], "reapplies") == std::vector<std::string>{step});
    CHECK(entries[2].find("world")->find("added")->find("crate") != nullptr);
}

TEST_CASE("undoing merged steps names their first entry") {
    HistorySession run("merged");
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [5, 5]}}})")
                .ok);
    std::vector<json::Value> entries = run.entries();
    REQUIRE(entries.size() == 2);
    const std::string first = entries[0].find("id")->as_string();

    run.session->merge_undo(2, "place a crate");
    REQUIRE(run.call("undo").ok);
    entries = run.entries();
    REQUIRE(entries.size() == 3);
    REQUIRE(entries[2].find("reverts") != nullptr);
    CHECK(listed(entries[2], "reverts") == std::vector<std::string>{first});
    CHECK(entries[2].find("world")->find("removed")->find("crate") != nullptr);

    REQUIRE(run.call("redo").ok);
    entries = run.entries();
    REQUIRE(entries.size() == 4);
    REQUIRE(entries[3].find("reapplies") != nullptr);
    CHECK(listed(entries[3], "reapplies") == std::vector<std::string>{first});
}

TEST_CASE("undos in a row name their own steps and a new edit leaves nothing to redo") {
    HistorySession run("undos");
    REQUIRE(run.call("entity.create", R"({"id": "a"})").ok);
    REQUIRE(run.call("entity.create", R"({"id": "b"})").ok);
    std::vector<json::Value> entries = run.entries();
    REQUIRE(entries.size() == 2);
    const std::string made_a = entries[0].find("id")->as_string();
    const std::string made_b = entries[1].find("id")->as_string();

    REQUIRE(run.call("undo").ok);
    REQUIRE(run.call("undo").ok);
    entries = run.entries();
    REQUIRE(entries.size() == 4);
    CHECK(listed(entries[2], "reverts") == std::vector<std::string>{made_b});
    CHECK(listed(entries[3], "reverts") == std::vector<std::string>{made_a});
    CHECK(entries[3].find("world")->find("removed")->find("a") != nullptr);

    REQUIRE(run.call("entity.create", R"({"id": "c"})").ok);
    CHECK_FALSE(run.call("redo").ok);
    CHECK(run.entries().size() == 5);
}

TEST_CASE("undoing a file edit reverses its file pair") {
    HistorySession run("undo_files");
    REQUIRE(run.call("storyboard.edit",
                     R"({"why": "first cast", "edits": [
                          {"id": "character/mira", "version": null, "set": {"name": "Mira"}}]})")
                .ok);
    std::vector<json::Value> entries = run.entries();
    REQUIRE(entries.size() == 1);
    const std::string step = entries[0].find("id")->as_string();
    const json::Value* first = entries[0].find("files")->find("storyboard/world.json");
    REQUIRE(first != nullptr);
    const json::Value first_after = first->as_array()[1];

    REQUIRE(run.call("undo").ok);
    entries = run.entries();
    REQUIRE(entries.size() == 2);
    CHECK(entries[1].find("command")->as_string() == "undo");
    CHECK(listed(entries[1], "reverts") == std::vector<std::string>{step});
    const json::Value* undone = entries[1].find("files")->find("storyboard/world.json");
    REQUIRE(undone != nullptr);
    CHECK(undone->as_array()[0] == first_after);
    CHECK(undone->as_array()[1] != first_after);
    const json::Value undone_after = undone->as_array()[1];

    REQUIRE(run.call("redo").ok);
    entries = run.entries();
    REQUIRE(entries.size() == 3);
    CHECK(entries[2].find("command")->as_string() == "redo");
    CHECK(listed(entries[2], "reapplies") == std::vector<std::string>{step});
    const json::Value* redone = entries[2].find("files")->find("storyboard/world.json");
    REQUIRE(redone != nullptr);
    CHECK(redone->as_array()[0] == undone_after);
    CHECK(redone->as_array()[1] == first_after);
}

namespace {

// Adds test.remove, which removes notes.txt (holding "hi") with undo.
void add_remove_notes(command::Registry& commands) {
    commands.add({
        .name = "test.remove",
        .description = "Removes notes.txt and records how to undo it.",
        .capabilities = {command::Capability::Edit, command::Capability::Filesystem},
        .effect = command::Effect::Edit,
        .params = parse(R"({"type": "object", "additionalProperties": false})"),
        .handler =
            [](command::Session& session, const json::Value& /*params*/) {
                if (auto removed = session.stage_remove("notes.txt"); !removed) {
                    return command::Reply::failure(removed.error());
                }
                session.add_undo_file("notes.txt", "hi", std::nullopt);
                return command::Reply::success(json::Object{});
            },
    });
}

} // namespace

TEST_CASE("a command's history extra rides on its entry") {
    HistorySession run("history_extra");
    run.commands.add({
        .name = "test.extra",
        .description = "Creates a crate and adds fields to its history entry.",
        .capabilities = {command::Capability::Edit},
        .effect = command::Effect::Edit,
        .params = parse(
            R"({"type": "object", "additionalProperties": false, "properties": {"id": {"type": "string"}}})"),
        .handler =
            [](command::Session& session, const json::Value& params) {
                const json::Value* id = params.find("id");
                const std::string name = id != nullptr ? id->as_string() : "crate";
                command::Reply reply = session.call("entity.create", json::Object{{"id", name}});
                if (reply.ok) {
                    session.set_history_extra(json::Object{{"reverts", json::Array{"abc"}}});
                }
                return reply;
            },
    });

    REQUIRE(run.call("test.extra").ok);
    std::vector<json::Value> entries = run.entries();
    REQUIRE(entries.size() == 1);
    CHECK(entries[0].find("reverts") != nullptr);
    CHECK(listed(entries[0], "reverts") == std::vector<std::string>{"abc"});
    CHECK(entries[0].find("world")->find("added")->find("crate") != nullptr);

    // A nested call through batch adds to the same outer entry.
    REQUIRE(
        run.call("batch", R"({"commands": [{"command": "test.extra", "params": {"id": "box"}}]})")
            .ok);
    entries = run.entries();
    REQUIRE(entries.size() == 2);
    CHECK(entries[1].find("command")->as_string() == "batch");
    CHECK(listed(entries[1], "reverts") == std::vector<std::string>{"abc"});

    // The next outermost command starts with nothing extra.
    REQUIRE(run.call("entity.create", R"({"id": "lid"})").ok);
    entries = run.entries();
    REQUIRE(entries.size() == 3);
    CHECK(entries[2].find("reverts") == nullptr);
}

TEST_CASE("a removed file's undo puts it back and redo removes it") {
    HistorySession run("remove_file");
    REQUIRE(platform::write_file(run.root + "/notes.txt", "hi").ok());
    add_remove_notes(run.commands);

    REQUIRE(run.call("test.remove").ok);
    CHECK_FALSE(platform::exists(run.root + "/notes.txt"));
    std::vector<json::Value> entries = run.entries();
    REQUIRE(entries.size() == 1);
    const std::string first = entries[0].find("id")->as_string();
    const json::Value* removed = entries[0].find("files")->find("notes.txt");
    REQUIRE(removed != nullptr);
    CHECK(*removed == json::Array{slash::sha256_hex("hi"), nullptr});

    REQUIRE(run.call("undo").ok);
    CHECK(platform::read_file(run.root + "/notes.txt").value() == "hi");
    entries = run.entries();
    REQUIRE(entries.size() == 2);
    CHECK(entries[1].find("command")->as_string() == "undo");
    CHECK(listed(entries[1], "reverts") == std::vector<std::string>{first});
    const json::Value* restored = entries[1].find("files")->find("notes.txt");
    REQUIRE(restored != nullptr);
    CHECK(*restored == json::Array{nullptr, slash::sha256_hex("hi")});

    REQUIRE(run.call("redo").ok);
    CHECK_FALSE(platform::exists(run.root + "/notes.txt"));
    entries = run.entries();
    REQUIRE(entries.size() == 3);
    CHECK(entries[2].find("command")->as_string() == "redo");
    CHECK(listed(entries[2], "reapplies") == std::vector<std::string>{first});
    const json::Value* redo_removed = entries[2].find("files")->find("notes.txt");
    REQUIRE(redo_removed != nullptr);
    CHECK(*redo_removed == json::Array{slash::sha256_hex("hi"), nullptr});
}

TEST_CASE("a removed file's undo and redo refuse when the file changed since") {
    HistorySession run("remove_file_changed");
    REQUIRE(platform::write_file(run.root + "/notes.txt", "hi").ok());
    add_remove_notes(run.commands);
    REQUIRE(run.call("test.remove").ok);

    REQUIRE(platform::write_file(run.root + "/notes.txt", "mine").ok());
    CHECK_FALSE(run.call("undo").ok);
    CHECK(platform::read_file(run.root + "/notes.txt").value() == "mine");

    REQUIRE(platform::remove_file(run.root + "/notes.txt").ok());
    REQUIRE(run.call("undo").ok);
    CHECK(platform::read_file(run.root + "/notes.txt").value() == "hi");

    REQUIRE(platform::write_file(run.root + "/notes.txt", "edited").ok());
    CHECK_FALSE(run.call("redo").ok);
    CHECK(platform::read_file(run.root + "/notes.txt").value() == "edited");
}

TEST_CASE("a history extra rides on a files-only entry, joins a batch's, and leaves failed calls "
          "behind") {
    HistorySession run("history_extra_files");
    run.commands.add({
        .name = "test.note",
        .description = "Writes notes.txt and names an entry it reverts; fails when asked.",
        .capabilities = {command::Capability::Edit, command::Capability::Filesystem},
        .effect = command::Effect::Edit,
        .params = parse(R"({"type": "object", "additionalProperties": false, "properties": {
            "text": {"type": "string"}, "id": {"type": "string"}, "fail": {"type": "boolean"}}})"),
        .handler =
            [](command::Session& session, const json::Value& params) {
                if (auto staged = session.stage_file("notes.txt", json::string_at(params, "text"));
                    !staged) {
                    return command::Reply::failure(staged.error());
                }
                session.set_history_extra(
                    json::Object{{"reverts", json::Array{json::string_at(params, "id")}}});
                const json::Value* fail = params.find("fail");
                if (fail != nullptr && fail->as_bool()) {
                    return command::Reply::failure(
                        slash::make_error(slash::ErrorCode::InvalidArgument, "asked to fail"));
                }
                return command::Reply::success(json::Object{});
            },
    });

    REQUIRE(run.call("test.note", R"({"text": "a", "id": "e1"})").ok);
    std::vector<json::Value> entries = run.entries();
    REQUIRE(entries.size() == 1);
    CHECK(entries[0].find("world") == nullptr);
    CHECK(entries[0].find("files")->find("notes.txt") != nullptr);
    CHECK(listed(entries[0], "reverts") == std::vector<std::string>{"e1"});

    CHECK_FALSE(run.call("test.note", R"({"text": "b", "id": "e2", "fail": true})").ok);
    REQUIRE(run.call("test.note", R"({"text": "c", "id": "e3", "dry_run": true})").ok);
    REQUIRE(run.call("entity.create", R"({"id": "lid"})").ok);
    entries = run.entries();
    REQUIRE(entries.size() == 2);
    CHECK(entries[1].find("reverts") == nullptr);

    // Two calls in a batch name both entries, each once.
    REQUIRE(run.call("batch", R"({"commands": [
        {"command": "test.note", "params": {"text": "d", "id": "e4"}},
        {"command": "test.note", "params": {"text": "e", "id": "e5"}},
        {"command": "test.note", "params": {"text": "f", "id": "e4"}}]})")
                .ok);
    entries = run.entries();
    REQUIRE(entries.size() == 3);
    CHECK(listed(entries[2], "reverts") == std::vector<std::string>{"e4", "e5"});
}

TEST_CASE("commands while the editor plays record nothing") {
    HistorySession run("aside");
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    const std::size_t before = run.entries().size();
    REQUIRE(before == 1);

    run.session->set_aside_history();
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [5, 5]}}})")
                .ok);
    CHECK(run.entries().size() == before);
    run.session->bring_back_history();
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [6, 6]}}})")
                .ok);
    CHECK(run.entries().size() == before + 1);
}

TEST_CASE("nothing is written while the editor plays, not even a dropped world") {
    HistorySession run("aside_dropped");
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    REQUIRE(run.call("scene.save", R"({"path": "levels/yard.scene.json"})").ok);
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [9, 9]}}})")
                .ok);
    const std::size_t lines_before = run.lines().size();

    run.session->set_aside_history();
    REQUIRE(run.call("scene.open", R"({"path": "levels/yard.scene.json"})").ok);
    run.session->merge_undo(1, "while playing");
    CHECK(run.lines().size() == lines_before);
    run.session->bring_back_history();
}

TEST_CASE("a batch's edits after it saves or opens a scene stay unsaved") {
    HistorySession run("saved_in_batch");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [5, 5]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    REQUIRE_FALSE(run.session->unsaved());

    // Edit, then save: nothing is left unsaved.
    REQUIRE(run.call("batch", R"({"commands": [
        {"command": "component.set", "params": {"id": "crate",
            "components": {"Transform2D": {"position": [6, 6]}}}},
        {"command": "scene.save", "params": {"path": "yard.scene.json"}}]})")
                .ok);
    CHECK_FALSE(run.session->unsaved());

    // Save, then edit: the edit is unsaved, and its entry is a draft.
    REQUIRE(run.call("batch", R"({"commands": [
        {"command": "scene.save", "params": {"path": "yard.scene.json"}},
        {"command": "component.set", "params": {"id": "crate",
            "components": {"Transform2D": {"position": [7, 7]}}}}]})")
                .ok);
    CHECK(run.session->unsaved());
    const std::vector<json::Value> entries = run.entries();
    const json::Value* draft = entries.back().find("draft");
    REQUIRE(draft != nullptr);
    CHECK(draft->as_bool());

    // Open, then edit: the edit is unsaved, so opening another scene keeps it as a dropped line.
    REQUIRE(run.call("batch", R"({"commands": [
        {"command": "scene.open", "params": {"path": "yard.scene.json"}},
        {"command": "component.set", "params": {"id": "crate",
            "components": {"Transform2D": {"position": [8, 8]}}}}]})")
                .ok);
    CHECK(run.session->unsaved());
    const auto dropped_lines = [&run] {
        std::size_t count = 0;
        for (const json::Value& line : run.lines()) {
            if (line.find("dropped") != nullptr) {
                ++count;
            }
        }
        return count;
    };
    const std::size_t dropped_before = dropped_lines();
    REQUIRE(run.call("scene.new", "{}").ok);
    CHECK(dropped_lines() == dropped_before + 1);

    // Open alone leaves nothing unsaved.
    REQUIRE(run.call("scene.open", R"({"path": "yard.scene.json"})").ok);
    CHECK_FALSE(run.session->unsaved());
}

TEST_CASE("opening a scene over unsaved edits keeps a dropped line") {
    HistorySession run("dropped");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [5, 5]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "levels/yard.scene.json"})").ok);
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [9, 9]}}})")
                .ok);
    const std::size_t entries_before = run.entries().size();
    REQUIRE(run.call("scene.open", R"({"path": "levels/yard.scene.json"})").ok);
    CHECK(run.entries().size() == entries_before);

    const std::vector<json::Value> lines = run.lines();
    const json::Value* dropped = nullptr;
    for (const json::Value& line : lines) {
        if (line.find("dropped") != nullptr) {
            dropped = &line;
        }
    }
    REQUIRE(dropped != nullptr);
    const json::Value* info = dropped->find("dropped");
    REQUIRE(info != nullptr);
    CHECK(info->find("scene")->as_string() == "levels/yard.scene.json");
    CHECK(dropped->find("client")->as_string() == "agent");
    const json::Value* reference = info->find("world")->find("$object");
    REQUIRE(reference != nullptr);
    const std::string hash = reference->as_string();
    CHECK(hash.size() == 64);
    auto stored = run.recorder->store().get(hash);
    REQUIRE(stored.ok());
    const json::Value world = parse(stored.value());
    const json::Value* position = world.find("entities")
                                      ->find("crate")
                                      ->find("components")
                                      ->find("Transform2D")
                                      ->find("position");
    REQUIRE(position != nullptr);
    CHECK(*position == parse("[9, 9]"));
}

TEST_CASE("scene.save closes the change") {
    HistorySession run("save_close");
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    REQUIRE(run.call("scene.save", R"({"path": "levels/one.scene.json"})").ok);
    CHECK_FALSE(run.recorder->open_change().has_value());
    REQUIRE(run.call("entity.create", R"({"id": "lid"})").ok);

    // The save's own entry holds its file and ends the change it joined.
    const std::vector<json::Value> entries = run.entries();
    REQUIRE(entries.size() == 3);
    CHECK(json::string_at(entries[1], "command") == "scene.save");
    CHECK(entries[0].find("change")->as_int() == 1);
    CHECK(entries[1].find("change")->as_int() == 1);
    CHECK(entries[2].find("change")->as_int() == 2);
}

TEST_CASE("recording costs under a millisecond a command on a 1,000-entity scene") {
    // What a session adds for history after each command: the field diff of the entities the
    // command touched, and the entry. The world's save and diff_scenes before it are the session's
    // own, shared with the work journal every host keeps, so they aren't counted here.
    HistorySession recorded("speed");
    json::Object entities;
    for (int i = 0; i < 1000; ++i) {
        json::Object transform{{"position", json::Array{i, 0}}};
        json::Object components{{"Transform2D", json::Value(std::move(transform))}};
        entities["entity_" + std::to_string(i)] =
            json::Object{{"components", json::Value(std::move(components))}};
    }
    const json::Value before(
        json::Object{{"entities", json::Value(std::move(entities))}, {"format", 1}});
    json::Value after = before;

    constexpr int kCommands = 200;
    std::chrono::steady_clock::duration spent{};
    for (int i = 0; i < kCommands; ++i) {
        const std::string id = "entity_" + std::to_string(i);
        json::Value& position = after["entities"][id]["components"]["Transform2D"]["position"];
        position = json::Array{i, 1};
        const json::Value touched(json::Object{{"changed", json::Object{{id, json::Object{}}}}});
        *recorded.now += 10;

        const auto start = std::chrono::steady_clock::now();
        history::EntryInput input;
        input.client = "agent";
        input.command = "component.set";
        input.params = json::Object{{"id", id}};
        input.world = history::diff_worlds(before, after, touched);
        input.world.scene = "levels/yard.scene.json";
        input.draft = true;
        auto recorded_id = recorded.recorder->record(std::move(input));
        spent += std::chrono::steady_clock::now() - start;
        REQUIRE(recorded_id.ok());

        position = json::Array{i, 0};
    }
    const double per_command =
        std::chrono::duration<double, std::milli>(spent).count() / static_cast<double>(kCommands);
    CHECK_MESSAGE(per_command < 1.0, per_command, " ms per command");
}

TEST_CASE("a held prompt over two rounds is one labelled change, apart from an outside edit") {
    HistorySession h("prompt_hold");
    h.recorder->hold(h.session->history_client());
    const std::uint64_t before = h.session->recorded_steps();
    REQUIRE(h.call("entity.create", R"({"id": "lamp"})").ok);
    // The model takes its time; meanwhile a file changes outside, found before the next call.
    *h.now += 4000;
    REQUIRE(platform::write_file(h.root + "/notes.txt", "outside\n").ok());
    REQUIRE(h.call("entity.create", R"({"id": "crate"})").ok);
    h.recorder->release();
    h.session->merge_undo(static_cast<std::size_t>(h.session->recorded_steps() - before),
                          "prompt: add things");

    auto changes = history::read_changes(h.recorder->store());
    REQUIRE(changes.ok());
    REQUIRE(changes.value().size() == 2);
    const history::Change& prompt = changes.value()[0];
    CHECK(prompt.entries.size() == 2);
    CHECK(prompt.label == "prompt: add things");
    const history::Change& outside = changes.value()[1];
    REQUIRE(outside.entries.size() == 1);
    CHECK(json::string_at(outside.entries[0].line, "client") == "outside");
    CHECK(outside.label == "outside");
}

TEST_CASE("a held prompt while the editor plays writes nothing") {
    HistorySession h("prompt_hold_paused");
    h.recorder->pause();
    h.recorder->hold(h.session->history_client());
    const std::uint64_t before = h.session->recorded_steps();
    REQUIRE(h.call("entity.create", R"({"id": "lamp"})").ok);
    h.recorder->release();
    h.session->merge_undo(static_cast<std::size_t>(h.session->recorded_steps() - before),
                          "prompt: add a lamp");
    CHECK(h.lines().empty());
}

TEST_CASE("sessions a command runs on its own record nothing in the project's history") {
    HistorySession run("private_sessions");
    const auto put = [&](const std::string& path, std::string_view text) {
        std::filesystem::create_directories(
            std::filesystem::path(run.root + "/" + path).parent_path());
        std::ofstream(run.root + "/" + path, std::ios::binary) << text;
    };
    put("project.json",
        R"({"name": "Private", "version": "1.0.0", "main_scene": "main.scene.json"})");
    put("main.scene.json", R"({"entities": {}, "format": 1})");
    put("tests/main.test.json", R"({"scene": "main.scene.json", "tests": {"makes_a_probe": {
        "steps": [{"command": "entity.create", "params": {"id": "probe"}}]}}})");

    // test.run plays each test in a session of its own over the host's options.
    const command::Reply ran = run.call("test.run", R"({"paths": ["tests/main.test.json"]})");
    REQUIRE_MESSAGE(ran.ok, ran.message);
    CHECK(ran.value.find("passed")->as_int() == 1);
    for (const json::Value& line : run.entries()) {
        CHECK(line.find("command")->as_string() != "entity.create");
    }
    // The host's own edits are still recorded.
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    const std::vector<json::Value> entries = run.entries();
    REQUIRE_FALSE(entries.empty());
    CHECK(entries.back().find("command")->as_string() == "entity.create");
}

namespace {

std::vector<double> crate_position(HistorySession& run) {
    const command::Reply reply = run.call("entity.get", R"({"id": "crate"})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    const json::Value* position =
        reply.value.find("components")->find("Transform2D")->find("position");
    REQUIRE(position != nullptr);
    REQUIRE(position->is_array());
    std::vector<double> out;
    for (const json::Value& value : position->as_array()) {
        out.push_back(value.as_double());
    }
    return out;
}

std::vector<double> file_crate_position(const std::string& path) {
    auto text = platform::read_file(path);
    REQUIRE(text.ok());
    const json::Value parsed = parse(text.value());
    const json::Value* position = parsed.find("entities")
                                      ->find("crate")
                                      ->find("components")
                                      ->find("Transform2D")
                                      ->find("position");
    REQUIRE(position != nullptr);
    REQUIRE(position->is_array());
    std::vector<double> out;
    for (const json::Value& value : position->as_array()) {
        out.push_back(value.as_double());
    }
    return out;
}

void add_write_notes(command::Registry& commands) {
    commands.add({
        .name = "test.write_notes",
        .description = "Writes notes.txt with the given text.",
        .capabilities = {command::Capability::Edit, command::Capability::Filesystem},
        .effect = command::Effect::Edit,
        .params = parse(R"({"type": "object", "additionalProperties": false,
            "properties": {"text": {"type": "string"}}, "required": ["text"]})"),
        .handler =
            [](command::Session& session, const json::Value& params) {
                if (auto staged = session.stage_file("notes.txt", json::string_at(params, "text"));
                    !staged) {
                    return command::Reply::failure(staged.error());
                }
                return command::Reply::success(json::Object{});
            },
    });
}

// A second session on the same project, with its own recorder writer.
struct OtherSession {
    std::unique_ptr<history::Recorder> recorder;
    std::unique_ptr<command::Session> session;

    OtherSession(HistorySession& run, history::Writer writer) {
        history::RecorderOptions options;
        options.project_root = run.root;
        options.writer = std::move(writer);
        options.clock = [&run] { return *run.now; };
        auto opened = history::Recorder::open(std::move(options));
        REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
        recorder = std::move(opened).value();
        command::SessionOptions session_options;
        session_options.project_root = run.root;
        session_options.capture_logs = false;
        session_options.history = recorder.get();
        session = std::make_unique<command::Session>(run.components, run.commands, session_options);
    }
};

} // namespace

TEST_CASE("history.revert reverses a change on the open world as one undo step") {
    HistorySession run("revert_open");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})")
                .ok);
    *run.now += 4000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [64, 180]}}})")
                .ok);
    std::vector<json::Value> entries = run.entries();
    const std::string first_move = entries.back().find("id")->as_string();
    *run.now += 4000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [96, 200]}}})")
                .ok);
    entries = run.entries();
    REQUIRE(entries.size() == 3);
    const std::string second_move = entries.back().find("id")->as_string();
    REQUIRE(crate_position(run) == std::vector<double>{96, 200});

    const command::Reply reverted = run.session->call(
        "history.revert", json::Object{{"id", first_move}, {"include_later", true}});
    REQUIRE_MESSAGE(reverted.ok, reverted.message);
    CHECK(crate_position(run) == std::vector<double>{10, 20});
    const json::Value* reverted_ids = reverted.value.find("reverted");
    REQUIRE(reverted_ids != nullptr);
    REQUIRE(reverted_ids->is_array());
    REQUIRE(reverted_ids->as_array().size() == 2);
    CHECK(reverted_ids->as_array()[0].as_string() == second_move.substr(0, 8));
    CHECK(reverted_ids->as_array()[1].as_string() == first_move.substr(0, 8));
    const json::Value* scenes = reverted.value.find("scenes");
    REQUIRE(scenes != nullptr);
    REQUIRE(scenes->as_array().size() == 1);
    CHECK(scenes->as_array()[0].as_string().empty());
    CHECK(reverted.value.find("files")->as_array().empty());

    // One new entry whose reverts lists both IDs, newest first.
    entries = run.entries();
    REQUIRE(entries.size() == 4);
    CHECK(entries.back().find("command")->as_string() == "history.revert");
    CHECK(listed(entries.back(), "reverts") == std::vector<std::string>{second_move, first_move});

    // Undo puts the crate back where it was before the revert, and redo redoes it.
    const std::size_t undo_before = run.session->undo_labels().size();
    const command::Reply undone = run.call("undo");
    REQUIRE_MESSAGE(undone.ok, undone.message);
    CHECK(crate_position(run) == std::vector<double>{96, 200});
    CHECK(run.session->undo_labels().size() == undo_before - 1);
    const command::Reply redone = run.call("redo");
    REQUIRE_MESSAGE(redone.ok, redone.message);
    CHECK(crate_position(run) == std::vector<double>{10, 20});
    CHECK(run.session->undo_labels().size() == undo_before);
}

TEST_CASE("history.revert refuses with conflicts and changes nothing") {
    HistorySession run("revert_conflict");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})")
                .ok);
    *run.now += 4000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [64, 180]}}})")
                .ok);
    const std::string first_move = run.entries().back().find("id")->as_string();
    *run.now += 4000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [96, 200]}}})")
                .ok);
    const std::string second_move = run.entries().back().find("id")->as_string();
    const std::size_t before = run.entries().size();
    const std::size_t undo_before = run.session->undo_labels().size();
    const bool unsaved_before = run.session->unsaved();
    REQUIRE(before == 3);

    const command::Reply reply =
        run.session->call("history.revert", json::Object{{"id", first_move}});
    CHECK_FALSE(reply.ok);
    CHECK(reply.code == command::code::kConflict);
    CHECK(reply.message.find(", or pass include_later to revert the later entries first") !=
          std::string::npos);
    CHECK(run.session->unsaved() == unsaved_before);
    const json::Value* conflicts = reply.data.find("conflicts");
    REQUIRE(conflicts != nullptr);
    REQUIRE(conflicts->as_array().size() == 1);
    const json::Value& conflict = conflicts->as_array()[0];
    CHECK(conflict.find("kind")->as_string() == "field");
    CHECK(conflict.find("entry")->as_string() == first_move.substr(0, 8));
    REQUIRE(conflict.find("expected") != nullptr);
    CHECK(*conflict.find("expected") == parse("[64, 180]"));
    REQUIRE(conflict.find("now") != nullptr);
    CHECK(*conflict.find("now") == parse("[96, 200]"));
    const json::Value* later = conflict.find("later");
    REQUIRE(later != nullptr);
    REQUIRE(later->as_array().size() == 1);
    CHECK(later->as_array()[0].find("id")->as_string() == second_move.substr(0, 8));
    CHECK(later->as_array()[0].find("client")->as_string() == "agent");
    CHECK(later->as_array()[0].find("label")->as_string() == "component.set");
    CHECK(crate_position(run) == std::vector<double>{96, 200});
    CHECK(run.entries().size() == before);
    CHECK(run.session->undo_labels().size() == undo_before);
}

TEST_CASE("a dry run of history.revert says what it would do") {
    HistorySession run("revert_dry_run");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})")
                .ok);
    *run.now += 4000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [64, 180]}}})")
                .ok);
    const std::string first_move = run.entries().back().find("id")->as_string();
    *run.now += 4000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [96, 200]}}})")
                .ok);
    REQUIRE(run.entries().size() == 3);
    const bool unsaved_before = run.session->unsaved();

    const command::Reply clean = run.session->call(
        "history.revert",
        json::Object{{"id", first_move}, {"include_later", true}, {"dry_run", true}});
    REQUIRE_MESSAGE(clean.ok, clean.message);
    CHECK(clean.value.find("dry_run")->as_bool());
    const json::Value* result = clean.value.find("result");
    REQUIRE(result != nullptr);
    REQUIRE(result->find("reverted") != nullptr);
    CHECK(result->find("reverted")->as_array().size() == 2);
    CHECK(result->find("conflicts") == nullptr);
    CHECK(crate_position(run) == std::vector<double>{96, 200});
    CHECK(run.entries().size() == 3);

    const command::Reply conflicted =
        run.session->call("history.revert", json::Object{{"id", first_move}, {"dry_run", true}});
    REQUIRE_MESSAGE(conflicted.ok, conflicted.message);
    const json::Value* conflicted_result = conflicted.value.find("result");
    REQUIRE(conflicted_result != nullptr);
    REQUIRE(conflicted_result->find("conflicts") != nullptr);
    CHECK(conflicted_result->find("conflicts")->as_array()[0].find("kind")->as_string() == "field");
    CHECK(crate_position(run) == std::vector<double>{96, 200});
    CHECK(run.entries().size() == 3);
    CHECK(run.session->unsaved() == unsaved_before);
}

TEST_CASE("history.revert acts on a scene file no session has open") {
    HistorySession run("revert_closed_scene");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    *run.now += 4000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    const std::string edit_id = run.entries().back().find("id")->as_string();
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    *run.now += 4000;
    REQUIRE(run.call("scene.new", R"({"path": "lobby.scene.json"})").ok);

    const command::Reply reply = run.session->call("history.revert", json::Object{{"id", edit_id}});
    REQUIRE_MESSAGE(reply.ok, reply.message);
    const json::Value* scenes = reply.value.find("scenes");
    REQUIRE(scenes != nullptr);
    REQUIRE(scenes->as_array().size() == 1);
    CHECK(scenes->as_array()[0].as_string() == "yard.scene.json");
    CHECK(reply.value.find("files")->as_array().empty());

    auto contents = platform::read_file(run.root + "/yard.scene.json");
    REQUIRE(contents.ok());
    const std::string& text = contents.value();
    auto formatted = slash::world::format_scene(run.components, text);
    REQUIRE(formatted.ok());
    CHECK(formatted.value() == text);
    const json::Value parsed = parse(text);
    const json::Value* position = parsed.find("entities")
                                      ->find("crate")
                                      ->find("components")
                                      ->find("Transform2D")
                                      ->find("position");
    REQUIRE(position != nullptr);
    CHECK(*position == parse("[10, 20]"));
}

TEST_CASE("history.revert rewrites a CRLF scene file canonically") {
    HistorySession run("revert_crlf");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    *run.now += 4000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    const std::string edit_id = run.entries().back().find("id")->as_string();
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    *run.now += 4000;
    REQUIRE(run.call("scene.new", R"({"path": "lobby.scene.json"})").ok);

    // The same scene rewritten on disk with CRLF line endings and pretty spacing.
    auto original = platform::read_file(run.root + "/yard.scene.json");
    REQUIRE(original.ok());
    const std::string pretty = json::write(parse(original.value()), json::Style::Pretty);
    std::string crlf;
    for (char c : pretty) {
        if (c == '\n') {
            crlf += '\r';
        }
        crlf += c;
    }
    REQUIRE(platform::write_file(run.root + "/yard.scene.json", crlf).ok());
    *run.now += 2000;

    const command::Reply reply = run.session->call("history.revert", json::Object{{"id", edit_id}});
    REQUIRE_MESSAGE(reply.ok, reply.message);
    auto contents = platform::read_file(run.root + "/yard.scene.json");
    REQUIRE(contents.ok());
    CHECK(contents.value().find('\r') == std::string::npos);
    auto formatted = slash::world::format_scene(run.components, contents.value());
    REQUIRE(formatted.ok());
    CHECK(formatted.value() == contents.value());
    const json::Value parsed = parse(contents.value());
    const json::Value* position = parsed.find("entities")
                                      ->find("crate")
                                      ->find("components")
                                      ->find("Transform2D")
                                      ->find("position");
    REQUIRE(position != nullptr);
    CHECK(*position == parse("[10, 20]"));
}

TEST_CASE("history.revert refuses a scene another session has open") {
    HistorySession run("revert_open_elsewhere");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    *run.now += 4000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    const std::string edit_id = run.entries().back().find("id")->as_string();
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    *run.now += 4000;
    REQUIRE(run.call("scene.new", R"({"path": "lobby.scene.json"})").ok);

    OtherSession other(run, {"m1", "s2"});
    other.session->set_client("other-client");
    const command::Reply opened =
        other.session->call("scene.open", json::Object{{"path", "yard.scene.json"}});
    REQUIRE_MESSAGE(opened.ok, opened.message);
    const std::size_t before = run.entries().size();
    const command::Reply reply = run.session->call("history.revert", json::Object{{"id", edit_id}});
    CHECK_FALSE(reply.ok);
    CHECK(reply.code == command::code::kConflict);
    CHECK(reply.data.find("scene")->as_string() == "yard.scene.json");
    CHECK(reply.data.find("session")->as_string() == "s2");
    CHECK(reply.data.find("client")->as_string() == "other-client");
    CHECK(reply.message.find("s2") != std::string::npos);
    CHECK(reply.message.find("other-client") != std::string::npos);
    CHECK(run.entries().size() == before);
    const json::Value parsed = parse(platform::read_file(run.root + "/yard.scene.json").value());
    CHECK(*parsed.find("entities")
               ->find("crate")
               ->find("components")
               ->find("Transform2D")
               ->find("position") == parse("[30, 40]"));
}

TEST_CASE("reverting a revert puts the change back") {
    HistorySession run("revert_revert");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})")
                .ok);
    *run.now += 4000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    const std::string move = run.entries().back().find("id")->as_string();
    *run.now += 4000;
    const command::Reply first = run.session->call("history.revert", json::Object{{"id", move}});
    REQUIRE_MESSAGE(first.ok, first.message);
    CHECK(crate_position(run) == std::vector<double>{10, 20});
    const std::string revert_entry = run.entries().back().find("id")->as_string();
    *run.now += 4000;
    const command::Reply second =
        run.session->call("history.revert", json::Object{{"id", revert_entry}});
    REQUIRE_MESSAGE(second.ok, second.message);
    CHECK(crate_position(run) == std::vector<double>{30, 40});
    CHECK(listed(run.entries().back(), "reverts") == std::vector<std::string>{revert_entry});
}

TEST_CASE("history.revert reverts a file edit, merging later edits to other lines") {
    HistorySession run("revert_file_merge");
    add_write_notes(run.commands);
    REQUIRE(run.call("test.write_notes", R"({"text": "alpha\nbeta\ngamma\n"})").ok);
    *run.now += 4000;
    REQUIRE(run.call("test.write_notes", R"({"text": "alpha\nBETA\ngamma\n"})").ok);
    const std::string edit_id = run.entries().back().find("id")->as_string();
    *run.now += 4000;
    REQUIRE(platform::write_file(run.root + "/notes.txt", "alpha\nBETA\ngamma\ndelta\n").ok());
    *run.now += 2000;

    const command::Reply reply = run.session->call("history.revert", json::Object{{"id", edit_id}});
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(platform::read_file(run.root + "/notes.txt").value() == "alpha\nbeta\ngamma\ndelta\n");
    const json::Value* files = reply.value.find("files");
    REQUIRE(files != nullptr);
    REQUIRE(files->as_array().size() == 1);
    CHECK(files->as_array()[0].as_string() == "notes.txt");
    CHECK(reply.value.find("scenes")->as_array().empty());
}

TEST_CASE("another session's unsaved world neither blocks this one's edits nor reverts") {
    HistorySession run("revert_other_unsaved");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})")
                .ok);
    *run.now += 4000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    const std::string first = run.entries().back().find("id")->as_string();
    *run.now += 4000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [50, 60]}}})")
                .ok);
    const std::string later = run.entries().back().find("id")->as_string();
    *run.now += 4000;

    OtherSession other(run, {"m1", "s2"});
    const command::Reply created = other.session->call(
        "entity.create",
        json::Object{{"id", "crate"},
                     {"components", parse(R"({"Transform2D": {"position": [70, 80]}})")}});
    REQUIRE_MESSAGE(created.ok, created.message);
    auto changes = history::read_changes(run.recorder->store());
    REQUIRE(changes.ok());
    std::string other_entry;
    for (const history::Change& change : changes.value()) {
        for (const history::Entry& entry : change.entries) {
            if (entry.writer == history::Writer{"m1", "s2"}) {
                other_entry = entry.id;
            }
        }
    }
    REQUIRE(other_entry.size() == 64);

    const command::Reply conflicted =
        run.session->call("history.revert", json::Object{{"id", first}});
    CHECK_FALSE(conflicted.ok);
    REQUIRE(conflicted.code == command::code::kConflict);
    const json::Value& conflict = conflicted.data.find("conflicts")->as_array()[0];
    REQUIRE(conflict.find("kind")->as_string() == "field");
    const json::Value* later_list = conflict.find("later");
    REQUIRE(later_list != nullptr);
    REQUIRE(later_list->as_array().size() == 1);
    CHECK(later_list->as_array()[0].find("id")->as_string() == later.substr(0, 8));

    const command::Reply targeted =
        run.session->call("history.revert", json::Object{{"id", other_entry}});
    CHECK_FALSE(targeted.ok);
    REQUIRE(targeted.code == command::code::kConflict);
    const json::Value* conflicts = targeted.data.find("conflicts");
    REQUIRE(conflicts != nullptr);
    REQUIRE_FALSE(conflicts->as_array().empty());
    CHECK(conflicts->as_array()[0].find("kind")->as_string() == "scene");
}

TEST_CASE("history.revert refuses to rewrite the open scene's own saved file") {
    HistorySession run("revert_open_file");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "main.scene.json"})").ok);
    const std::vector<json::Value> entries = run.entries();
    REQUIRE(entries.size() == 2);
    const std::string save_id = entries.back().find("id")->as_string();
    const command::Reply reply = run.session->call("history.revert", json::Object{{"id", save_id}});
    CHECK_FALSE(reply.ok);
    CHECK(reply.code == command::code::kConflict);
    CHECK(reply.message.find("the scene this session has open reverts through its world edits") !=
          std::string::npos);
    CHECK(platform::exists(run.root + "/main.scene.json"));
    CHECK(run.entries().size() == entries.size());
}

TEST_CASE("history.revert refuses paths under .slash") {
    HistorySession run("revert_dot_slash");
    auto hash = run.recorder->store().put("secret");
    REQUIRE(hash.ok());
    json::Object line;
    line["id"] = "deadbeef";
    line["n"] = 1;
    line["time"] = "2026-11-22T13:05:00.000Z";
    line["client"] = "agent";
    line["change"] = 1;
    line["command"] = "test.slash";
    line["params"] = json::Object{};
    line["files"] = json::Object{{".slash/notes.txt", json::Array{hash.value(), nullptr}}};
    REQUIRE(run.recorder->store().append(run.writer, json::Value(std::move(line))).ok());

    const command::Reply reply =
        run.session->call("history.revert", json::Object{{"id", "deadbeef"}});
    CHECK_FALSE(reply.ok);
    CHECK(reply.code == command::code::kInvalidArgument);
    CHECK_FALSE(platform::exists(run.root + "/.slash/notes.txt"));
    CHECK(run.entries().size() == 1);

    // A scene under .slash/ is refused too.
    const json::Value scene = parse(
        R"({"entities": {"crate": {"components": {"Transform2D": {"position": [2, 2]}}}}, "format": 1})");
    const std::string scene_path = run.root + "/.slash/x.scene.json";
    REQUIRE(platform::create_directories(run.root + "/.slash").ok());
    REQUIRE(platform::write_file(scene_path, json::write(scene) + "\n").ok());
    json::Object scene_line;
    scene_line["id"] = "cafebabe";
    scene_line["n"] = 2;
    scene_line["time"] = "2026-11-22T13:05:01.000Z";
    scene_line["client"] = "agent";
    scene_line["change"] = 2;
    scene_line["command"] = "test.slash_scene";
    scene_line["params"] = json::Object{};
    scene_line["world"] = json::Object{
        {"scene", ".slash/x.scene.json"},
        {"changed",
         json::Object{
             {"crate",
              json::Object{
                  {"Transform2D",
                   json::Object{{"/position", json::Object{{"before", json::Array{1, 1}},
                                                           {"after", json::Array{2, 2}}}}}}}}}}};
    REQUIRE(run.recorder->store().append(run.writer, json::Value(std::move(scene_line))).ok());
    const command::Reply scene_reply =
        run.session->call("history.revert", json::Object{{"id", "cafebabe"}});
    CHECK_FALSE(scene_reply.ok);
    CHECK(scene_reply.code == command::code::kInvalidArgument);
    CHECK(scene_reply.message.find(".slash/") != std::string::npos);
    CHECK(file_crate_position(scene_path) == std::vector<double>{2, 2});
    CHECK(run.entries().size() == 2);
}

TEST_CASE("a revert whose world would not load fails and changes nothing") {
    HistorySession run("revert_unloadable");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [1, 2]}}})")
                .ok);
    REQUIRE(run.call("prefab.save", R"({"id": "crate", "path": "box.prefab.json"})").ok);
    REQUIRE(run.call("entity.create", R"({"id": "b", "extends": "box.prefab.json"})").ok);
    REQUIRE(run.call("entity.destroy", R"({"id": "b"})").ok);
    const std::string destroy_id = run.entries().back().find("id")->as_string();
    REQUIRE(platform::remove_file(run.root + "/box.prefab.json").ok());
    const command::Reply world_reply = run.call("scene.get");
    REQUIRE(world_reply.ok);
    const json::Value world_before = *world_reply.value.find("scene");
    const std::size_t entries_before = run.entries().size();
    const std::size_t undo_before = run.session->undo_labels().size();
    const bool unsaved_before = run.session->unsaved();

    const command::Reply reply =
        run.session->call("history.revert", json::Object{{"id", destroy_id}});
    CHECK_FALSE(reply.ok);
    CHECK(reply.code == command::code::kConflict);
    CHECK(reply.message.find("would not load") != std::string::npos);
    CHECK(run.session->unsaved() == unsaved_before);
    CHECK(reply.data.find("scene")->as_string().empty());
    const command::Reply after = run.call("scene.get");
    REQUIRE(after.ok);
    CHECK(*after.value.find("scene") == world_before);
    CHECK(run.session->undo_labels().size() == undo_before);
    CHECK(run.entries().size() == entries_before);

    const command::Reply dry =
        run.session->call("history.revert", json::Object{{"id", destroy_id}, {"dry_run", true}});
    CHECK_FALSE(dry.ok);
    CHECK(dry.code == command::code::kConflict);
    CHECK(dry.message.find("would not load") != std::string::npos);
    const command::Reply after_dry = run.call("scene.get");
    REQUIRE(after_dry.ok);
    CHECK(*after_dry.value.find("scene") == world_before);
    CHECK(run.session->undo_labels().size() == undo_before);
    CHECK(run.entries().size() == entries_before);
    CHECK(run.session->unsaved() == unsaved_before);
}

TEST_CASE("a revert whose world loads puts the entity back with its prefab") {
    HistorySession run("revert_loadable");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [1, 2]}}})")
                .ok);
    REQUIRE(run.call("prefab.save", R"({"id": "crate", "path": "box.prefab.json"})").ok);
    REQUIRE(run.call("entity.create", R"({"id": "b", "extends": "box.prefab.json"})").ok);
    REQUIRE(run.call("entity.destroy", R"({"id": "b"})").ok);
    const std::string destroy_id = run.entries().back().find("id")->as_string();
    const std::size_t entries_before = run.entries().size();
    const std::size_t undo_before = run.session->undo_labels().size();

    const command::Reply reply =
        run.session->call("history.revert", json::Object{{"id", destroy_id}});
    REQUIRE_MESSAGE(reply.ok, reply.message);
    const command::Reply b = run.call("entity.get", R"({"id": "b"})");
    REQUIRE_MESSAGE(b.ok, b.message);
    CHECK(b.value.find("extends")->as_string() == "box.prefab.json");
    CHECK(run.entries().size() == entries_before + 1);
    CHECK(run.session->undo_labels().size() == undo_before + 1);
}

TEST_CASE("edits from a replaced unsaved world don't revert onto the new one") {
    HistorySession run("revert_replaced_unsaved");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [1, 1]}}})")
                .ok);
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [5, 5]}}})")
                .ok);
    const std::string move = run.entries().back().find("id")->as_string();
    REQUIRE(run.call("scene.new").ok);
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [5, 5]}}})")
                .ok);
    const command::Reply world_reply = run.call("scene.get");
    REQUIRE(world_reply.ok);
    const json::Value world_before = *world_reply.value.find("scene");
    const std::size_t entries_before = run.entries().size();

    const command::Reply reply = run.session->call("history.revert", json::Object{{"id", move}});
    CHECK_FALSE(reply.ok);
    CHECK(reply.code == command::code::kConflict);
    const json::Value* conflicts = reply.data.find("conflicts");
    REQUIRE(conflicts != nullptr);
    REQUIRE(conflicts->as_array().size() == 1);
    CHECK(conflicts->as_array()[0].find("kind")->as_string() == "scene");
    CHECK(reply.message.find("include_later") == std::string::npos);
    CHECK(reply.message.find("see conflicts") != std::string::npos);
    CHECK(crate_position(run) == std::vector<double>{5, 5});
    const command::Reply after = run.call("scene.get");
    REQUIRE(after.ok);
    CHECK(*after.value.find("scene") == world_before);
    CHECK(run.entries().size() == entries_before);

    // A move made after scene.new reverts fine.
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [7, 7]}}})")
                .ok);
    const std::string later_move = run.entries().back().find("id")->as_string();
    const command::Reply reverted =
        run.session->call("history.revert", json::Object{{"id", later_move}});
    REQUIRE_MESSAGE(reverted.ok, reverted.message);
    CHECK(crate_position(run) == std::vector<double>{5, 5});
}

TEST_CASE("a revert that changes nothing pushes no undo step") {
    HistorySession run("revert_noop");
    add_write_notes(run.commands);
    REQUIRE(run.call("test.write_notes", R"({"text": "alpha\n"})").ok);
    REQUIRE(run.call("scene.save", R"({"path": "main.scene.json"})").ok);
    REQUIRE_FALSE(run.session->unsaved());
    REQUIRE(platform::write_file(run.root + "/notes.txt", "beta, longer\n").ok());
    *run.now += 2000;
    REQUIRE(run.call("history.log").ok);
    REQUIRE(platform::write_file(run.root + "/notes.txt", "alpha\n").ok());
    *run.now += 4000;
    REQUIRE(run.call("history.log").ok);
    std::string first_outside;
    for (const json::Value& entry : run.entries()) {
        if (json::string_at(entry, "command") == "outside" && first_outside.empty()) {
            first_outside = entry.find("id")->as_string();
        }
    }
    REQUIRE(first_outside.size() == 64);
    const std::size_t entries_before = run.entries().size();
    const std::size_t undo_before = run.session->undo_labels().size();

    const command::Reply reply =
        run.session->call("history.revert", json::Object{{"id", first_outside}});
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(reply.value.find("reverted")->as_array().size() == 1);
    CHECK(reply.value.find("scenes")->as_array().empty());
    CHECK(reply.value.find("files")->as_array().empty());
    CHECK(platform::read_file(run.root + "/notes.txt").value() == "alpha\n");
    CHECK(run.session->undo_labels().size() == undo_before);
    CHECK_FALSE(run.session->unsaved());
    CHECK(run.entries().size() == entries_before);
}

TEST_CASE("a closed-scene revert can be reverted once that scene is open") {
    HistorySession run("revert_revert_open");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    *run.now += 4000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    const std::string move = run.entries().back().find("id")->as_string();
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    *run.now += 4000;
    REQUIRE(run.call("scene.new", R"({"path": "lobby.scene.json"})").ok);
    const command::Reply first = run.session->call("history.revert", json::Object{{"id", move}});
    REQUIRE_MESSAGE(first.ok, first.message);
    const std::string revert_entry = run.entries().back().find("id")->as_string();
    REQUIRE(file_crate_position(run.root + "/yard.scene.json") == std::vector<double>{10, 20});

    REQUIRE(run.call("scene.open", R"({"path": "yard.scene.json"})").ok);
    CHECK(crate_position(run) == std::vector<double>{10, 20});
    *run.now += 4000;
    const command::Reply second =
        run.session->call("history.revert", json::Object{{"id", revert_entry}});
    REQUIRE_MESSAGE(second.ok, second.message);
    CHECK(crate_position(run) == std::vector<double>{30, 40});
    CHECK(file_crate_position(run.root + "/yard.scene.json") == std::vector<double>{30, 40});
    CHECK_FALSE(run.session->unsaved());
    const std::size_t undo_after = run.session->undo_labels().size();

    REQUIRE(run.call("undo").ok);
    CHECK(crate_position(run) == std::vector<double>{10, 20});
    CHECK(file_crate_position(run.root + "/yard.scene.json") == std::vector<double>{10, 20});
    CHECK(run.session->undo_labels().size() == undo_after - 1);

    REQUIRE(run.call("redo").ok);
    CHECK(crate_position(run) == std::vector<double>{30, 40});
    CHECK(file_crate_position(run.root + "/yard.scene.json") == std::vector<double>{30, 40});
    CHECK(run.session->undo_labels().size() == undo_after);
}

TEST_CASE("a closed-scene revert refuses while the open scene has unsaved edits") {
    HistorySession run("revert_revert_open_unsaved");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    *run.now += 4000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    const std::string move = run.entries().back().find("id")->as_string();
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    *run.now += 4000;
    REQUIRE(run.call("scene.new", R"({"path": "lobby.scene.json"})").ok);
    const command::Reply first = run.session->call("history.revert", json::Object{{"id", move}});
    REQUIRE_MESSAGE(first.ok, first.message);
    const std::string revert_entry = run.entries().back().find("id")->as_string();
    REQUIRE(run.call("scene.open", R"({"path": "yard.scene.json"})").ok);
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [50, 60]}}})")
                .ok);
    REQUIRE(run.session->unsaved());
    const std::size_t entries_before = run.entries().size();
    const std::size_t undo_before = run.session->undo_labels().size();
    // The revert's change is still open (the edit above joined it), so name its entry alone.
    const command::Reply reply =
        run.session->call("history.revert", json::Object{{"id", revert_entry}, {"entry", true}});
    CHECK_FALSE(reply.ok);
    CHECK(reply.code == command::code::kConflict);
    CHECK(reply.message.find("this session has unsaved edits to yard.scene.json, which this "
                             "revert rewrites; save or reopen it first") != std::string::npos);
    CHECK(crate_position(run) == std::vector<double>{50, 60});
    CHECK(file_crate_position(run.root + "/yard.scene.json") == std::vector<double>{10, 20});
    CHECK(run.entries().size() == entries_before);
    CHECK(run.session->undo_labels().size() == undo_before);
}

TEST_CASE("history.revert resolves short-prefix IDs and entry-versus-change") {
    HistorySession run("revert_resolution");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate_a", "components": {"Transform2D": {"position": [1, 1]}}})")
                .ok);
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate_b", "components": {"Transform2D": {"position": [2, 2]}}})")
                .ok);
    std::vector<json::Value> entries = run.entries();
    REQUIRE(entries.size() == 2);
    const std::string first_id = entries[0].find("id")->as_string();
    const std::string second_id = entries[1].find("id")->as_string();
    REQUIRE(entries[0].find("change")->as_int() == entries[1].find("change")->as_int());
    const std::string prefix = first_id.substr(0, 4);
    REQUIRE(prefix != second_id.substr(0, 4));

    *run.now += 4000;
    const command::Reply entry_revert =
        run.session->call("history.revert", json::Object{{"id", prefix}, {"entry", true}});
    REQUIRE_MESSAGE(entry_revert.ok, entry_revert.message);
    CHECK_FALSE(run.call("entity.get", R"({"id": "crate_a"})").ok);
    CHECK(run.call("entity.get", R"({"id": "crate_b"})").ok);
    entries = run.entries();
    CHECK(listed(entries.back(), "reverts") == std::vector<std::string>{first_id});

    REQUIRE(run.call("undo").ok);
    CHECK(run.call("entity.get", R"({"id": "crate_a"})").ok);
    *run.now += 4000;
    const command::Reply change_revert =
        run.session->call("history.revert", json::Object{{"id", prefix}});
    REQUIRE_MESSAGE(change_revert.ok, change_revert.message);
    CHECK_FALSE(run.call("entity.get", R"({"id": "crate_a"})").ok);
    CHECK_FALSE(run.call("entity.get", R"({"id": "crate_b"})").ok);
    entries = run.entries();
    CHECK(listed(entries.back(), "reverts") == std::vector<std::string>{second_id, first_id});
}

TEST_CASE("undo and redo of a revert on a closed scene and a plain file") {
    {
        HistorySession run("revert_closed_undo");
        REQUIRE(
            run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})")
                .ok);
        REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
        *run.now += 4000;
        REQUIRE(
            run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
        const std::string edit_id = run.entries().back().find("id")->as_string();
        REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
        *run.now += 4000;
        REQUIRE(run.call("scene.new", R"({"path": "lobby.scene.json"})").ok);
        const command::Reply reverted =
            run.session->call("history.revert", json::Object{{"id", edit_id}});
        REQUIRE_MESSAGE(reverted.ok, reverted.message);
        CHECK(file_crate_position(run.root + "/yard.scene.json") == std::vector<double>{10, 20});
        CHECK(run.session->world().size() == 0);
        const std::size_t undo_after = run.session->undo_labels().size();

        REQUIRE(run.call("undo").ok);
        CHECK(file_crate_position(run.root + "/yard.scene.json") == std::vector<double>{30, 40});
        CHECK(run.session->undo_labels().size() == undo_after - 1);
        CHECK(run.session->world().size() == 0);

        REQUIRE(run.call("redo").ok);
        CHECK(file_crate_position(run.root + "/yard.scene.json") == std::vector<double>{10, 20});
        CHECK(run.session->undo_labels().size() == undo_after);
        CHECK(run.session->world().size() == 0);
    }
    {
        HistorySession run("revert_file_undo");
        add_write_notes(run.commands);
        REQUIRE(run.call("entity.create",
                         R"({"id": "crate", "components": {"Transform2D": {"position": [1, 2]}}})")
                    .ok);
        REQUIRE(run.call("test.write_notes", R"({"text": "alpha\n"})").ok);
        *run.now += 4000;
        REQUIRE(run.call("test.write_notes", R"({"text": "beta\n"})").ok);
        const std::string edit_id = run.entries().back().find("id")->as_string();
        *run.now += 4000;
        const std::size_t undo_before = run.session->undo_labels().size();
        const command::Reply reverted =
            run.session->call("history.revert", json::Object{{"id", edit_id}});
        REQUIRE_MESSAGE(reverted.ok, reverted.message);
        CHECK(platform::read_file(run.root + "/notes.txt").value() == "alpha\n");
        CHECK(crate_position(run) == std::vector<double>{1, 2});
        CHECK(run.session->undo_labels().size() == undo_before + 1);

        REQUIRE(run.call("undo").ok);
        CHECK(platform::read_file(run.root + "/notes.txt").value() == "beta\n");
        CHECK(crate_position(run) == std::vector<double>{1, 2});
        CHECK(run.session->undo_labels().size() == undo_before);

        REQUIRE(run.call("redo").ok);
        CHECK(platform::read_file(run.root + "/notes.txt").value() == "alpha\n");
        CHECK(crate_position(run) == std::vector<double>{1, 2});
        CHECK(run.session->undo_labels().size() == undo_before + 1);
    }
}

TEST_CASE("a dry run of a closed-scene revert and a file revert leaves the disk unchanged") {
    {
        HistorySession run("revert_dry_closed");
        REQUIRE(
            run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})")
                .ok);
        REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
        *run.now += 4000;
        REQUIRE(
            run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
        const std::string edit_id = run.entries().back().find("id")->as_string();
        REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
        *run.now += 4000;
        REQUIRE(run.call("scene.new", R"({"path": "lobby.scene.json"})").ok);
        const std::string before = platform::read_file(run.root + "/yard.scene.json").value();
        const std::size_t entries_before = run.entries().size();
        const std::size_t undo_before = run.session->undo_labels().size();
        const bool unsaved_before = run.session->unsaved();
        const command::Reply dry =
            run.session->call("history.revert", json::Object{{"id", edit_id}, {"dry_run", true}});
        REQUIRE_MESSAGE(dry.ok, dry.message);
        CHECK(run.session->unsaved() == unsaved_before);
        CHECK(dry.value.find("dry_run")->as_bool());
        const json::Value* result = dry.value.find("result");
        REQUIRE(result != nullptr);
        REQUIRE(result->find("scenes")->as_array().size() == 1);
        CHECK(result->find("scenes")->as_array()[0].as_string() == "yard.scene.json");
        CHECK(platform::read_file(run.root + "/yard.scene.json").value() == before);
        CHECK(run.entries().size() == entries_before);
        CHECK(run.session->undo_labels().size() == undo_before);
        CHECK(run.session->world().size() == 0);
    }
    {
        HistorySession run("revert_dry_file");
        add_write_notes(run.commands);
        REQUIRE(run.call("entity.create",
                         R"({"id": "crate", "components": {"Transform2D": {"position": [1, 2]}}})")
                    .ok);
        REQUIRE(run.call("test.write_notes", R"({"text": "alpha\n"})").ok);
        *run.now += 4000;
        REQUIRE(run.call("test.write_notes", R"({"text": "beta\n"})").ok);
        const std::string edit_id = run.entries().back().find("id")->as_string();
        *run.now += 4000;
        const std::size_t entries_before = run.entries().size();
        const std::size_t undo_before = run.session->undo_labels().size();
        const command::Reply dry =
            run.session->call("history.revert", json::Object{{"id", edit_id}, {"dry_run", true}});
        REQUIRE_MESSAGE(dry.ok, dry.message);
        CHECK(dry.value.find("dry_run")->as_bool());
        const json::Value* result = dry.value.find("result");
        REQUIRE(result != nullptr);
        REQUIRE(result->find("files")->as_array().size() == 1);
        CHECK(result->find("files")->as_array()[0].as_string() == "notes.txt");
        CHECK(platform::read_file(run.root + "/notes.txt").value() == "beta\n");
        CHECK(crate_position(run) == std::vector<double>{1, 2});
        CHECK(run.entries().size() == entries_before);
        CHECK(run.session->undo_labels().size() == undo_before);
    }
}

TEST_CASE("a dry run of history.revert refuses a scene another session has open") {
    HistorySession run("revert_dry_open_elsewhere");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    *run.now += 4000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    const std::string edit_id = run.entries().back().find("id")->as_string();
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    *run.now += 4000;
    REQUIRE(run.call("scene.new", R"({"path": "lobby.scene.json"})").ok);
    OtherSession other(run, {"m1", "s2"});
    other.session->set_client("other-client");
    const command::Reply opened =
        other.session->call("scene.open", json::Object{{"path", "yard.scene.json"}});
    REQUIRE_MESSAGE(opened.ok, opened.message);
    const std::string before = platform::read_file(run.root + "/yard.scene.json").value();
    const std::size_t entries_before = run.entries().size();

    const command::Reply reply =
        run.session->call("history.revert", json::Object{{"id", edit_id}, {"dry_run", true}});
    CHECK_FALSE(reply.ok);
    CHECK(reply.code == command::code::kConflict);
    CHECK(reply.data.find("scene")->as_string() == "yard.scene.json");
    CHECK(reply.data.find("session")->as_string() == "s2");
    CHECK(platform::read_file(run.root + "/yard.scene.json").value() == before);
    CHECK(run.entries().size() == entries_before);
}

TEST_CASE("history.revert writes a merged prefab edit canonically") {
    HistorySession run("revert_prefab_canonical");
    const command::Reply created = run.call(
        "entity.create", R"({"id": "crate", "components": {"Transform2D": {"position": [1, 2]}}})");
    REQUIRE_MESSAGE(created.ok, created.message);
    REQUIRE(run.call("prefab.save", R"({"id": "crate", "path": "box.prefab.json"})").ok);
    *run.now += 4000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [3, 4]}}})")
                .ok);
    REQUIRE(run.call("prefab.save", R"({"id": "crate", "path": "box.prefab.json"})").ok);
    const std::string save_id = run.entries().back().find("id")->as_string();

    const std::string path = run.root + "/box.prefab.json";
    json::Value prefab = parse(platform::read_file(path).value());
    prefab["components"]["Transform2D"]["rotation"] = 0.0;
    REQUIRE(platform::write_file(path, json::write(prefab, json::Style::Pretty) + "\n").ok());
    *run.now += 4000;

    const command::Reply reply = run.session->call("history.revert", json::Object{{"id", save_id}});
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(reply.value.find("files")->as_array().size() == 1);
    CHECK(reply.value.find("files")->as_array()[0].as_string() == "box.prefab.json");
    auto text = platform::read_file(path);
    REQUIRE(text.ok());
    auto formatted = slash::world::format_prefab(run.components, text.value());
    REQUIRE(formatted.ok());
    CHECK(formatted.value() == text.value());
    CHECK(text.value().find("rotation") == std::string::npos);
    const json::Value contents = parse(text.value());
    CHECK(*contents.find("components")->find("Transform2D")->find("position") == parse("[1, 2]"));
}

namespace {

// A closed-scene revert of a move in yard.scene.json, then yard.scene.json opened: reverting that
// revert rewrites the open scene's file (the mirror path). Returns the revert's entry ID.
std::string mirror_setup(HistorySession& run) {
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    *run.now += 4000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    const std::string move = run.entries().back().find("id")->as_string();
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    *run.now += 4000;
    REQUIRE(run.call("scene.new", R"({"path": "lobby.scene.json"})").ok);
    const command::Reply first =
        run.session->call("history.revert", json::Object{{"id", move}, {"entry", true}});
    REQUIRE_MESSAGE(first.ok, first.message);
    const std::string revert_entry = run.entries().back().find("id")->as_string();
    REQUIRE(run.call("scene.open", R"({"path": "yard.scene.json"})").ok);
    *run.now += 4000;
    return revert_entry;
}

} // namespace

TEST_CASE("history.revert can't follow a world replacement in the same batch") {
    HistorySession run("revert_batch_replaced");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [1, 1]}}})")
                .ok);
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [5, 5]}}})")
                .ok);
    const std::string move = run.entries().back().find("id")->as_string();
    const command::Reply world_reply = run.call("scene.get");
    REQUIRE(world_reply.ok);
    const json::Value world_before = *world_reply.value.find("scene");
    const std::size_t entries_before = run.entries().size();
    const std::size_t lines_before = run.lines().size();
    const std::size_t undo_before = run.session->undo_labels().size();
    const bool unsaved_before = run.session->unsaved();

    json::Array commands;
    commands.emplace_back(json::Object{{"command", "scene.new"}, {"params", json::Object{}}});
    commands.emplace_back(json::Object{
        {"command", "entity.create"},
        {"params",
         parse(R"({"id": "crate", "components": {"Transform2D": {"position": [1, 1]}}})")}});
    commands.emplace_back(
        json::Object{{"command", "history.revert"}, {"params", json::Object{{"id", move}}}});
    const command::Reply reply =
        run.session->call("batch", json::Object{{"commands", std::move(commands)}});
    CHECK_FALSE(reply.ok);
    CHECK(reply.code == command::code::kConflict);
    CHECK(reply.message.find("history.revert can't follow a command that replaced the world in "
                             "the same batch; run it on its own") != std::string::npos);
    const command::Reply after = run.call("scene.get");
    REQUIRE(after.ok);
    CHECK(*after.value.find("scene") == world_before);
    CHECK(crate_position(run) == std::vector<double>{5, 5});
    CHECK(run.session->undo_labels().size() == undo_before);
    CHECK(run.entries().size() == entries_before);
    CHECK(run.lines().size() == lines_before);
    CHECK(run.session->unsaved() == unsaved_before);
}

TEST_CASE("reverting a revert that removed a prefab puts the prefab and its instance back") {
    HistorySession run("revert_revert_prefab");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [1, 2]}}})")
                .ok);
    *run.now += 4000;
    const command::Reply made = run.call("batch",
                                         R"({"commands": [
            {"command": "prefab.save", "params": {"id": "crate", "path": "box.prefab.json"}},
            {"command": "entity.create", "params": {"id": "b", "extends": "box.prefab.json"}}]})");
    REQUIRE_MESSAGE(made.ok, made.message);
    const std::string batch_entry = run.entries().back().find("id")->as_string();
    REQUIRE(platform::exists(run.root + "/box.prefab.json"));
    const std::string prefab_text = platform::read_file(run.root + "/box.prefab.json").value();
    *run.now += 4000;
    const command::Reply first =
        run.session->call("history.revert", json::Object{{"id", batch_entry}, {"entry", true}});
    REQUIRE_MESSAGE(first.ok, first.message);
    CHECK_FALSE(run.call("entity.get", R"({"id": "b"})").ok);
    CHECK_FALSE(platform::exists(run.root + "/box.prefab.json"));
    const std::string revert_entry = run.entries().back().find("id")->as_string();
    *run.now += 4000;

    const command::Reply world_reply = run.call("scene.get");
    REQUIRE(world_reply.ok);
    const json::Value world_before = *world_reply.value.find("scene");
    const std::size_t undo_before = run.session->undo_labels().size();
    const bool unsaved_before = run.session->unsaved();
    const command::Reply dry = run.session->call(
        "history.revert", json::Object{{"id", revert_entry}, {"entry", true}, {"dry_run", true}});
    REQUIRE_MESSAGE(dry.ok, dry.message);
    CHECK_FALSE(platform::exists(run.root + "/box.prefab.json"));
    const command::Reply after_dry = run.call("scene.get");
    REQUIRE(after_dry.ok);
    CHECK(*after_dry.value.find("scene") == world_before);
    CHECK(run.session->undo_labels().size() == undo_before);
    CHECK(run.session->unsaved() == unsaved_before);

    const command::Reply second =
        run.session->call("history.revert", json::Object{{"id", revert_entry}, {"entry", true}});
    REQUIRE_MESSAGE(second.ok, second.message);
    const command::Reply b = run.call("entity.get", R"({"id": "b"})");
    REQUIRE_MESSAGE(b.ok, b.message);
    CHECK(b.value.find("extends")->as_string() == "box.prefab.json");
    REQUIRE(platform::exists(run.root + "/box.prefab.json"));
    CHECK(platform::read_file(run.root + "/box.prefab.json").value() == prefab_text);
    CHECK(run.session->undo_labels().size() == undo_before + 1);

    REQUIRE(run.call("undo").ok);
    CHECK_FALSE(run.call("entity.get", R"({"id": "b"})").ok);
    CHECK_FALSE(platform::exists(run.root + "/box.prefab.json"));
    CHECK(run.session->undo_labels().size() == undo_before);
}

TEST_CASE("a revert formats a scene file against the prefab the same revert puts back") {
    HistorySession run("revert_scene_with_prefab");
    // An outside tool adds a prefab and a scene that uses it, in one scan.
    REQUIRE(platform::write_file(
                run.root + "/box.prefab.json",
                R"({"components": {"Transform2D": {"position": [1.0, 2.0]}}, "format": 1})")
                .ok());
    REQUIRE(
        platform::write_file(run.root + "/yard.scene.json",
                             R"({"entities": {"b": {"extends": "box.prefab.json"}}, "format": 1})")
            .ok());
    *run.now += 4000;
    REQUIRE(run.call("history.log").ok);
    std::string outside;
    for (const json::Value& entry : run.entries()) {
        if (json::string_at(entry, "command") == "outside") {
            outside = entry.find("id")->as_string();
        }
    }
    REQUIRE(outside.size() == 64);
    *run.now += 4000;
    const command::Reply first = run.session->call("history.revert", json::Object{{"id", outside}});
    REQUIRE_MESSAGE(first.ok, first.message);
    REQUIRE_FALSE(platform::exists(run.root + "/box.prefab.json"));
    REQUIRE_FALSE(platform::exists(run.root + "/yard.scene.json"));
    const std::string revert_entry = run.entries().back().find("id")->as_string();
    *run.now += 4000;

    const command::Reply second =
        run.session->call("history.revert", json::Object{{"id", revert_entry}, {"entry", true}});
    REQUIRE_MESSAGE(second.ok, second.message);
    REQUIRE(platform::exists(run.root + "/box.prefab.json"));
    const auto scene = platform::read_file(run.root + "/yard.scene.json");
    REQUIRE(scene.ok());
    CHECK(json::string_at(*parse(scene.value()).find("entities")->find("b"), "extends") ==
          "box.prefab.json");
    REQUIRE(run.call("undo").ok);
    CHECK_FALSE(platform::exists(run.root + "/box.prefab.json"));
    CHECK_FALSE(platform::exists(run.root + "/yard.scene.json"));
}

TEST_CASE("a mirror revert refuses over the batch's own unsaved edits") {
    HistorySession run("revert_mirror_batch_edit");
    const std::string revert_entry = mirror_setup(run);
    REQUIRE(crate_position(run) == std::vector<double>{10, 20});
    const std::string file_before = platform::read_file(run.root + "/yard.scene.json").value();
    const std::size_t undo_before = run.session->undo_labels().size();
    const std::size_t entries_before = run.entries().size();

    json::Array commands;
    commands.emplace_back(json::Object{
        {"command", "component.set"},
        {"params",
         parse(R"({"id": "crate", "components": {"Transform2D": {"position": [50, 60]}}})")}});
    commands.emplace_back(
        json::Object{{"command", "history.revert"},
                     {"params", json::Object{{"id", revert_entry}, {"entry", true}}}});
    const command::Reply reply =
        run.session->call("batch", json::Object{{"commands", std::move(commands)}});
    CHECK_FALSE(reply.ok);
    CHECK(reply.code == command::code::kConflict);
    CHECK(reply.message.find("must run on its own") != std::string::npos);
    CHECK(crate_position(run) == std::vector<double>{10, 20});
    CHECK(platform::read_file(run.root + "/yard.scene.json").value() == file_before);
    CHECK(run.session->undo_labels().size() == undo_before);
    CHECK(run.entries().size() == entries_before);
    CHECK_FALSE(run.session->unsaved());
}

TEST_CASE("a mirror revert refuses a scene another session has open") {
    HistorySession run("revert_mirror_elsewhere");
    const std::string revert_entry = mirror_setup(run);
    OtherSession other(run, {"m1", "s2"});
    other.session->set_client("other-client");
    const command::Reply opened =
        other.session->call("scene.open", json::Object{{"path", "yard.scene.json"}});
    REQUIRE_MESSAGE(opened.ok, opened.message);
    const std::string file_before = platform::read_file(run.root + "/yard.scene.json").value();
    const std::size_t entries_before = run.entries().size();
    const std::size_t undo_before = run.session->undo_labels().size();

    for (const bool dry_run : {false, true}) {
        json::Object params{{"id", revert_entry}, {"entry", true}};
        if (dry_run) {
            params["dry_run"] = true;
        }
        const command::Reply reply = run.session->call("history.revert", json::Value(params));
        CHECK_FALSE(reply.ok);
        CHECK(reply.code == command::code::kConflict);
        CHECK(reply.data.find("scene")->as_string() == "yard.scene.json");
        CHECK(reply.data.find("session")->as_string() == "s2");
        CHECK(reply.data.find("client")->as_string() == "other-client");
        CHECK(platform::read_file(run.root + "/yard.scene.json").value() == file_before);
        CHECK(crate_position(run) == std::vector<double>{10, 20});
        CHECK(run.entries().size() == entries_before);
        CHECK(run.session->undo_labels().size() == undo_before);
    }
}

TEST_CASE("a dry run of a mirror revert changes nothing") {
    HistorySession run("revert_mirror_dry");
    const std::string revert_entry = mirror_setup(run);
    const command::Reply world_reply = run.call("scene.get");
    REQUIRE(world_reply.ok);
    const json::Value world_before = *world_reply.value.find("scene");
    const std::string file_before = platform::read_file(run.root + "/yard.scene.json").value();
    const std::size_t entries_before = run.entries().size();
    const std::size_t undo_before = run.session->undo_labels().size();
    const bool unsaved_before = run.session->unsaved();

    const command::Reply dry = run.session->call(
        "history.revert", json::Object{{"id", revert_entry}, {"entry", true}, {"dry_run", true}});
    REQUIRE_MESSAGE(dry.ok, dry.message);
    const command::Reply after = run.call("scene.get");
    REQUIRE(after.ok);
    CHECK(*after.value.find("scene") == world_before);
    CHECK(platform::read_file(run.root + "/yard.scene.json").value() == file_before);
    CHECK(run.session->scene_path() == "yard.scene.json");
    CHECK(run.session->unsaved() == unsaved_before);
    CHECK(run.session->undo_labels().size() == undo_before);
    CHECK(run.entries().size() == entries_before);
}

TEST_CASE("a mirror revert whose scene can no longer load fails and changes nothing") {
    HistorySession run("revert_mirror_unloadable");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [1, 2]}}})")
                .ok);
    REQUIRE(run.call("prefab.save", R"({"id": "crate", "path": "box.prefab.json"})").ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    *run.now += 4000;
    REQUIRE(run.call("entity.create", R"({"id": "b", "extends": "box.prefab.json"})").ok);
    const std::string create_entry = run.entries().back().find("id")->as_string();
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    *run.now += 4000;
    REQUIRE(run.call("scene.new", R"({"path": "lobby.scene.json"})").ok);
    const command::Reply first =
        run.session->call("history.revert", json::Object{{"id", create_entry}, {"entry", true}});
    REQUIRE_MESSAGE(first.ok, first.message);
    const std::string revert_entry = run.entries().back().find("id")->as_string();
    REQUIRE(run.call("scene.open", R"({"path": "yard.scene.json"})").ok);
    REQUIRE(platform::remove_file(run.root + "/box.prefab.json").ok());
    *run.now += 4000;
    const command::Reply world_reply = run.call("scene.get");
    REQUIRE(world_reply.ok);
    const json::Value world_before = *world_reply.value.find("scene");
    const std::string file_before = platform::read_file(run.root + "/yard.scene.json").value();
    const std::size_t entries_before = run.entries().size();
    const std::size_t undo_before = run.session->undo_labels().size();
    const bool unsaved_before = run.session->unsaved();

    const command::Reply reply =
        run.session->call("history.revert", json::Object{{"id", revert_entry}, {"entry", true}});
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.code == command::code::kConflict);
    CHECK(reply.message.find("the reverted world would not load") != std::string::npos);
    CHECK(reply.message.find("box.prefab.json") != std::string::npos);
    CHECK(json::string_at(reply.data, "scene") == "yard.scene.json");
    const command::Reply after = run.call("scene.get");
    REQUIRE(after.ok);
    CHECK(*after.value.find("scene") == world_before);
    CHECK(platform::read_file(run.root + "/yard.scene.json").value() == file_before);
    CHECK(run.session->scene_path() == "yard.scene.json");
    CHECK(run.session->unsaved() == unsaved_before);
    CHECK(run.session->undo_labels().size() == undo_before);
    CHECK(run.entries().size() == entries_before);
}

TEST_CASE("scene.open replacing an unsaved world keeps its edits from reverting onto the new one") {
    HistorySession run("revert_open_replaced_unsaved");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [5, 5]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "b.scene.json"})").ok);
    REQUIRE(run.call("scene.new").ok);
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [1, 1]}}})")
                .ok);
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [3, 3]}}})")
                .ok);
    const std::string move = run.entries().back().find("id")->as_string();
    REQUIRE(run.call("scene.open", R"({"path": "b.scene.json"})").ok);
    const command::Reply world_reply = run.call("scene.get");
    REQUIRE(world_reply.ok);
    const json::Value world_before = *world_reply.value.find("scene");
    const std::size_t entries_before = run.entries().size();
    const std::size_t undo_before = run.session->undo_labels().size();
    const bool unsaved_before = run.session->unsaved();

    const command::Reply reply =
        run.session->call("history.revert", json::Object{{"id", move}, {"entry", true}});
    CHECK_FALSE(reply.ok);
    CHECK(reply.code == command::code::kConflict);
    const json::Value* conflicts = reply.data.find("conflicts");
    REQUIRE(conflicts != nullptr);
    REQUIRE(conflicts->as_array().size() == 1);
    CHECK(conflicts->as_array()[0].find("kind")->as_string() == "scene");
    const command::Reply after = run.call("scene.get");
    REQUIRE(after.ok);
    CHECK(*after.value.find("scene") == world_before);
    CHECK(crate_position(run) == std::vector<double>{5, 5});
    CHECK(run.session->undo_labels().size() == undo_before);
    CHECK(run.entries().size() == entries_before);
    CHECK(run.session->unsaved() == unsaved_before);
}

TEST_CASE("a reopened writer's earlier unsaved-world lines count as replaced") {
    HistorySession run("revert_reopened_writer");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [1, 1]}}})")
                .ok);
    *run.now += 4000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [5, 5]}}})")
                .ok);
    const std::string move = run.entries().back().find("id")->as_string();

    // A second session of the same writer, as each `slash-cli call` is.
    OtherSession next(run, run.writer);
    const command::Reply reply =
        next.session->call("history.revert", json::Object{{"id", move}, {"entry", true}});
    CHECK_FALSE(reply.ok);
    CHECK(reply.code == command::code::kConflict);
    const json::Value* conflicts = reply.data.find("conflicts");
    REQUIRE(conflicts != nullptr);
    REQUIRE(conflicts->as_array().size() == 1);
    CHECK(conflicts->as_array()[0].find("kind")->as_string() == "scene");
}
