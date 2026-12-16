#include "history_fixture.hpp"

#include "slash/command/command.hpp"
#include "slash/command/history.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/sha256.hpp"
#include "slash/core/text.hpp"
#include "slash/history/log.hpp"
#include "slash/history/recorder.hpp"
#include "slash/history/snapshot.hpp"
#include "slash/history/store.hpp"
#include "slash/history/text_diff.hpp"
#include "slash/render/image.hpp"
#include "slash/ui/ui.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace history_fixture;
using slash::Result;

namespace {

bool is_hex(const std::string& text) {
    for (const char c : text) {
        if (std::isxdigit(static_cast<unsigned char>(c)) == 0) {
            return false;
        }
    }
    return !text.empty();
}

// The manifest of the snapshot whose ID starts with `short_id`.
json::Value manifest_of(HistorySession& run, const std::string& short_id) {
    auto manifests = run.recorder->store().snapshots();
    REQUIRE(manifests.ok());
    for (const json::Value& manifest : manifests.value()) {
        if (json::string_at(manifest, "id").starts_with(short_id)) {
            return manifest;
        }
    }
    FAIL("no snapshot starts with " << short_id);
    return {};
}

std::size_t change_count(HistorySession& run) {
    auto changes = history::read_changes(run.recorder->store());
    REQUIRE(changes.ok());
    return changes.value().size();
}

} // namespace

TEST_CASE("history.snapshot keeps the files, the unsaved world and a frame") {
    HistorySession run("snapshot_keeps");
    REQUIRE(run.call("scene.new").ok);
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    CHECK(run.session->unsaved());
    *run.now += 1000;
    const std::size_t changes_before = change_count(run);

    const command::Reply snapshot = run.call("history.snapshot", R"({"label": "before the move"})");
    REQUIRE_MESSAGE(snapshot.ok, snapshot.message);
    const std::string id = json::string_at(snapshot.value, "id");
    CHECK(id.size() >= 8);
    CHECK(is_hex(id));
    CHECK(json::string_at(snapshot.value, "label") == "before the move");
    CHECK(json::string_at(snapshot.value, "scene").empty());
    const json::Value* unsaved = snapshot.value.find("unsaved");
    REQUIRE(unsaved != nullptr);
    CHECK(unsaved->as_bool());
    const json::Value* frame = snapshot.value.find("frame");
    REQUIRE(frame != nullptr);
    REQUIRE(frame->is_object());
    // The fixture's viewport is 1280x720: 480 wide, in proportion.
    CHECK(frame->find("width")->as_int() == 480);
    CHECK(frame->find("height")->as_int() == 270);
    CHECK(snapshot.value.find("files")->is_number());
    CHECK(snapshot.value.find("stored")->is_number());

    // The manifest holds the world, unsaved, with the crate.
    const json::Value manifest = manifest_of(run, id);
    const json::Value* world = manifest.find("world");
    REQUIRE(world != nullptr);
    REQUIRE(world->is_object());
    CHECK(world->find("unsaved")->as_bool());
    auto object = run.recorder->store().get(json::string_at(*world, "object"));
    REQUIRE(object.ok());
    const json::Value content = parse(object.value());
    REQUIRE(content.find("entities") != nullptr);
    CHECK(content.find("entities")->find("crate") != nullptr);
    REQUIRE(manifest.find("frame") != nullptr);
    CHECK(manifest.find("frame")->is_object());

    // The snapshot adds no entry of its own, and closes the open change, so the next edit starts
    // a new one.
    CHECK(change_count(run) == changes_before);
    const std::size_t changes = change_count(run);
    *run.now += 1000;
    REQUIRE(run.call("entity.create", R"({"id": "barrel"})").ok);
    CHECK(change_count(run) == changes + 1);
}

TEST_CASE("history.snapshot with frame false keeps no frame") {
    HistorySession run("snapshot_no_frame");
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    *run.now += 1000;
    const command::Reply snapshot =
        run.call("history.snapshot", R"({"label": "no picture", "frame": false})");
    REQUIRE_MESSAGE(snapshot.ok, snapshot.message);
    const json::Value* frame = snapshot.value.find("frame");
    REQUIRE(frame != nullptr);
    CHECK(frame->is_null());
    const json::Value manifest = manifest_of(run, json::string_at(snapshot.value, "id"));
    REQUIRE(manifest.find("frame") != nullptr);
    CHECK(manifest.find("frame")->is_null());
}

TEST_CASE("history.snapshot is refused in a batch and when history is off") {
    HistorySession run("snapshot_refused");
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    auto before = run.recorder->store().snapshots();
    REQUIRE(before.ok());

    const command::Reply batched = run.call("batch", R"({"commands": [
        {"command": "history.snapshot", "params": {"label": "inside"}}]})");
    CHECK_FALSE(batched.ok);
    CHECK(batched.code == command::code::kInvalidArgument);
    CHECK(batched.message.find("can't run inside a batch") != std::string::npos);
    auto after = run.recorder->store().snapshots();
    REQUIRE(after.ok());
    CHECK(after.value().size() == before.value().size());

    CHECK_FALSE(run.call("history.snapshot", R"({"label": ""})").ok);
    CHECK_FALSE(run.call("history.snapshot", "{}").ok);

    HistorySession off("snapshot_off", false);
    const command::Reply refused = off.call("history.snapshot", R"({"label": "x"})");
    CHECK_FALSE(refused.ok);
    CHECK(refused.message.find("history is off for this session") != std::string::npos);
}

TEST_CASE("history.log lists snapshots and dropped worlds") {
    HistorySession run("snapshot_log");
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    *run.now += 1000;
    REQUIRE(run.call("history.snapshot", R"({"label": "one", "frame": false})").ok);
    *run.now += 1000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [9, 9]}}})")
                .ok);
    *run.now += 1000;
    REQUIRE(run.call("scene.new").ok); // keeps the unsaved edits as a dropped world
    *run.now += 1000;
    REQUIRE(run.call("history.snapshot", R"({"label": "two", "frame": false})").ok);

    const command::Reply listed_snapshots = run.call("history.log", R"({"snapshots": true})");
    REQUIRE_MESSAGE(listed_snapshots.ok, listed_snapshots.message);
    const json::Value* items = listed_snapshots.value.find("snapshots");
    REQUIRE(items != nullptr);
    REQUIRE(items->is_array());
    REQUIRE(items->as_array().size() == 4);
    CHECK(listed_snapshots.value.find("changes") == nullptr);
    const json::Array& list = items->as_array();
    CHECK(json::string_at(list[0], "label") == "two");
    CHECK(json::string_at(list[1], "label") == "dropped: unsaved world");
    REQUIRE(list[1].find("dropped") != nullptr);
    CHECK(list[1].find("dropped")->as_bool());
    CHECK(json::string_at(list[2], "label") == "one");
    CHECK(json::string_at(list[3], "label") == "start");
    CHECK(list[0].find("dropped") == nullptr);
    CHECK(json::string_at(list[0], "id").size() >= 8);
    CHECK(list[0].find("frame")->as_bool() == false);
    CHECK(list[0].find("files")->is_number());
    CHECK(list[0].find("client") != nullptr);
    CHECK(list[0].find("time") != nullptr);

    // limit and since still apply.
    const command::Reply limited = run.call("history.log", R"({"snapshots": true, "limit": 2})");
    REQUIRE(limited.ok);
    CHECK(limited.value.find("snapshots")->as_array().size() == 2);
    const json::Value* more = limited.value.find("more");
    REQUIRE(more != nullptr);
    CHECK(more->as_bool());

    // The change filters don't apply to snapshots.
    const command::Reply filtered =
        run.call("history.log", R"({"snapshots": true, "client": "x"})");
    CHECK_FALSE(filtered.ok);
    CHECK(filtered.code == command::code::kInvalidArgument);
    const json::Value* pointer = filtered.data.find("path");
    REQUIRE(pointer != nullptr);
    CHECK(pointer->as_string() == "/client");
    CHECK_FALSE(run.call("history.log", R"({"snapshots": true, "path": "a"})").ok);
    CHECK_FALSE(run.call("history.log", R"({"snapshots": true, "entity": "a"})").ok);
}

TEST_CASE("history.snapshot keeps no world when no scene is open and nothing changed") {
    HistorySession run("snapshot_no_world");
    CHECK(run.session->scene_path().empty());
    CHECK_FALSE(run.session->unsaved());
    *run.now += 1000;
    const command::Reply snapshot =
        run.call("history.snapshot", R"({"label": "files only", "frame": false})");
    REQUIRE_MESSAGE(snapshot.ok, snapshot.message);
    CHECK(snapshot.value.find("scene") == nullptr);
    CHECK(snapshot.value.find("unsaved") == nullptr);
    const json::Value manifest = manifest_of(run, json::string_at(snapshot.value, "id"));
    REQUIRE(manifest.find("world") != nullptr);
    CHECK(manifest.find("world")->is_null());

    // The listing leaves the scene out too.
    const command::Reply listed = run.call("history.log", R"({"snapshots": true, "limit": 1})");
    REQUIRE(listed.ok);
    const json::Value& item = listed.value.find("snapshots")->as_array().front();
    CHECK(json::string_at(item, "label") == "files only");
    CHECK(item.find("scene") == nullptr);
    CHECK(item.find("unsaved") == nullptr);
}

TEST_CASE("history.snapshot keeps an unsaved world even with no scene open") {
    HistorySession run("snapshot_unsaved_world");
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    *run.now += 1000;
    const command::Reply snapshot =
        run.call("history.snapshot", R"({"label": "edited", "frame": false})");
    REQUIRE_MESSAGE(snapshot.ok, snapshot.message);
    const json::Value* scene = snapshot.value.find("scene");
    REQUIRE(scene != nullptr);
    CHECK(scene->as_string().empty());
    const json::Value* unsaved = snapshot.value.find("unsaved");
    REQUIRE(unsaved != nullptr);
    CHECK(unsaved->as_bool());
    const json::Value manifest = manifest_of(run, json::string_at(snapshot.value, "id"));
    REQUIRE(manifest.find("world") != nullptr);
    CHECK(manifest.find("world")->is_object());
}

TEST_CASE("history.log pages snapshots with before and next") {
    HistorySession run("snapshot_paging");
    const std::vector<std::string> labels = {"one", "two", "three", "four", "five"};
    for (const std::string& label : labels) {
        *run.now += 1000;
        REQUIRE(
            run.call("history.snapshot", R"({"label": ")" + label + R"(", "frame": false})").ok);
    }

    // Five snapshots and the start: pages of 2 reach all six, newest first.
    std::vector<std::string> seen;
    std::string before;
    for (int page = 0; page < 10; ++page) {
        json::Value params;
        params["snapshots"] = true;
        params["limit"] = 2;
        if (!before.empty()) {
            params["before"] = before;
        }
        const command::Reply listed = run.session->call("history.log", params);
        REQUIRE_MESSAGE(listed.ok, listed.message);
        const json::Array& items = listed.value.find("snapshots")->as_array();
        CHECK(items.size() <= 2);
        for (const json::Value& item : items) {
            seen.push_back(json::string_at(item, "label"));
        }
        const json::Value* next = listed.value.find("next");
        if (next == nullptr) {
            CHECK(listed.value.find("more") == nullptr);
            break;
        }
        CHECK(listed.value.find("more") != nullptr);
        // next is the last item listed, so the next page starts after it.
        CHECK(next->as_string() == json::string_at(items.back(), "id"));
        before = next->as_string();
    }
    const std::vector<std::string> expected = {"five", "four", "three", "two", "one", "start"};
    CHECK(seen == expected);

    // A unique prefix of the ID works too, and "start" ends the listing.
    const command::Reply all = run.call("history.log", R"({"snapshots": true})");
    REQUIRE(all.ok);
    const std::string third = json::string_at(all.value.find("snapshots")->as_array()[2], "id");
    json::Value params;
    params["snapshots"] = true;
    params["before"] = third.substr(0, 8);
    const command::Reply older = run.session->call("history.log", params);
    REQUIRE_MESSAGE(older.ok, older.message);
    const json::Array& older_items = older.value.find("snapshots")->as_array();
    REQUIRE(older_items.size() == 3);
    CHECK(json::string_at(older_items[0], "label") == "two");
}

TEST_CASE("history.log refuses a before that names no snapshot") {
    HistorySession run("snapshot_bad_before");
    REQUIRE(run.call("history.snapshot", R"({"label": "one", "frame": false})").ok);
    for (const char* bad : {"ffffffff", "zz", "abc"}) {
        json::Value params;
        params["snapshots"] = true;
        params["before"] = bad;
        const command::Reply refused = run.session->call("history.log", params);
        CHECK_FALSE(refused.ok);
        CHECK(refused.code == command::code::kInvalidArgument);
        const json::Value* pointer = refused.data.find("path");
        REQUIRE(pointer != nullptr);
        CHECK(pointer->as_string() == "/before");
    }
}

TEST_CASE("history.log refuses a before that names no change at its pointer") {
    HistorySession run("change_bad_before");
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    for (const char* bad : {"ffffffff", "zzzz", "abc"}) {
        json::Value params;
        params["before"] = bad;
        const command::Reply refused = run.session->call("history.log", params);
        CHECK_FALSE(refused.ok);
        CHECK(refused.code == command::code::kInvalidArgument);
        const json::Value* pointer = refused.data.find("path");
        REQUIRE(pointer != nullptr);
        CHECK(pointer->as_string() == "/before");
        CHECK(refused.message.starts_with("/before: "));
    }
}

TEST_CASE("history.log with snapshots refuses path and entity at their pointers") {
    HistorySession run("snapshot_filter_pointers");
    const command::Reply by_path = run.call("history.log", R"({"snapshots": true, "path": "a"})");
    CHECK_FALSE(by_path.ok);
    REQUIRE(by_path.data.find("path") != nullptr);
    CHECK(by_path.data.find("path")->as_string() == "/path");
    const command::Reply by_entity =
        run.call("history.log", R"({"snapshots": true, "entity": "a"})");
    CHECK_FALSE(by_entity.ok);
    REQUIRE(by_entity.data.find("path") != nullptr);
    CHECK(by_entity.data.find("path")->as_string() == "/entity");
}

TEST_CASE("history.log lists only the snapshots since a time") {
    HistorySession run("snapshot_since");
    REQUIRE(run.call("history.snapshot", R"({"label": "old", "frame": false})").ok);
    *run.now += 10 * 60 * 1000;
    REQUIRE(run.call("history.snapshot", R"({"label": "new", "frame": false})").ok);
    json::Value params;
    params["snapshots"] = true;
    params["since"] = work::format_time(*run.now - 5 * 60 * 1000);
    const command::Reply listed = run.session->call("history.log", params);
    REQUIRE_MESSAGE(listed.ok, listed.message);
    const json::Array& items = listed.value.find("snapshots")->as_array();
    REQUIRE(items.size() == 1);
    CHECK(json::string_at(items[0], "label") == "new");
    CHECK(listed.value.find("more") == nullptr);
}

TEST_CASE("history.snapshot is refused while the game plays and stores nothing") {
    HistorySession run("snapshot_paused");
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    auto before = run.recorder->store().snapshots();
    REQUIRE(before.ok());
    run.recorder->pause();
    const command::Reply refused = run.call("history.snapshot", R"({"label": "playing"})");
    CHECK_FALSE(refused.ok);
    CHECK(refused.code == command::code::kInvalidArgument);
    CHECK(refused.message.find("snapshots wait until the game stops playing") != std::string::npos);
    auto after = run.recorder->store().snapshots();
    REQUIRE(after.ok());
    CHECK(after.value().size() == before.value().size());
}

TEST_CASE("history.snapshot of an unchanged project adds no objects") {
    HistorySession run("snapshot_repeat");
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    *run.now += 1000;
    const command::Reply first = run.call("history.snapshot", R"({"label": "first"})");
    REQUIRE_MESSAGE(first.ok, first.message);
    CHECK(first.value.find("stored")->as_int() > 0);
    *run.now += 1000;
    const command::Reply second = run.call("history.snapshot", R"({"label": "second"})");
    REQUIRE_MESSAGE(second.ok, second.message);
    // The world, the files and the frame are the same bytes, so only the manifest is new.
    CHECK(second.value.find("stored")->as_int() == 0);
    CHECK(second.value.find("frame")->is_object());
}

TEST_CASE("history.snapshot fits the frame in a 480 by 480 box") {
    HistorySession run("snapshot_box");
    slash::ui::set_viewport(run.session->world(), {1080.0F, 1920.0F});
    const command::Reply portrait = run.call("history.snapshot", R"({"label": "tall"})");
    REQUIRE_MESSAGE(portrait.ok, portrait.message);
    const json::Value* frame = portrait.value.find("frame");
    REQUIRE(frame != nullptr);
    REQUIRE(frame->is_object());
    CHECK(frame->find("height")->as_int() == 480);
    CHECK(frame->find("width")->as_int() == 270);

    slash::ui::set_viewport(run.session->world(), {1920.0F, 1080.0F});
    *run.now += 1000;
    const command::Reply landscape = run.call("history.snapshot", R"({"label": "wide"})");
    REQUIRE_MESSAGE(landscape.ok, landscape.message);
    CHECK(landscape.value.find("frame")->find("width")->as_int() == 480);
    CHECK(landscape.value.find("frame")->find("height")->as_int() == 270);

    // A viewport inside the box is not scaled up.
    slash::ui::set_viewport(run.session->world(), {320.0F, 200.0F});
    *run.now += 1000;
    const command::Reply small = run.call("history.snapshot", R"({"label": "small"})");
    REQUIRE_MESSAGE(small.ok, small.message);
    CHECK(small.value.find("frame")->find("width")->as_int() == 320);
    CHECK(small.value.find("frame")->find("height")->as_int() == 200);
}

TEST_CASE("history.snapshot labels are 1 to 200 characters") {
    HistorySession run("snapshot_label_length");
    const command::Reply too_long = run.call(
        "history.snapshot", R"({"label": ")" + std::string(201, 'a') + R"(", "frame": false})");
    CHECK_FALSE(too_long.ok);
    CHECK(too_long.code == command::code::kInvalidParams);
    REQUIRE(too_long.data.find("path") != nullptr);
    CHECK(too_long.data.find("path")->as_string() == "/label");

    // 200 characters of two bytes each: the length counts characters.
    std::string accented;
    for (int i = 0; i < 200; ++i) {
        accented += "\xC3\xA9";
    }
    const command::Reply ok =
        run.call("history.snapshot", R"({"label": ")" + accented + R"(", "frame": false})");
    CHECK_MESSAGE(ok.ok, ok.message);
}

TEST_CASE("history.snapshot needs the edit capability") {
    HistorySession run("snapshot_read_only");
    slash::command::SessionOptions options;
    options.project_root = run.root;
    options.capture_logs = false;
    options.history = run.recorder.get();
    options.capabilities = {command::Capability::Read};
    command::Session read_only(run.components, run.commands, options);
    const command::Reply refused =
        read_only.call("history.snapshot", parse(R"({"label": "x", "frame": false})"));
    CHECK_FALSE(refused.ok);
    CHECK(refused.code == command::code::kPermissionDenied);
}

namespace {

// A command that writes one project file through the session, as an agent's own command would.
void add_write_command(HistorySession& run) {
    run.commands.add({
        .name = "test.write",
        .description = "Writes a project file.",
        .capabilities = {command::Capability::Edit, command::Capability::Filesystem},
        .effect = command::Effect::Edit,
        .params = parse(R"({"type": "object", "additionalProperties": false,
            "properties": {"path": {"type": "string"}, "text": {"type": "string"}}})"),
        .handler =
            [](command::Session& session, const json::Value& params) {
                const std::string path = json::string_at(params, "path");
                auto before = session.read_project_file(path);
                if (!before) {
                    return command::Reply::failure(before.error());
                }
                const std::string text = json::string_at(params, "text");
                auto staged = session.stage_file(path, text);
                if (!staged) {
                    return command::Reply::failure(staged.error());
                }
                session.add_undo_file(path, before.value(), text);
                return command::Reply::success(json::Value(json::Object{}));
            },
    });
}

// A command that removes one project file through the session.
void add_remove_command(HistorySession& run) {
    run.commands.add({
        .name = "test.remove",
        .description = "Removes a project file.",
        .capabilities = {command::Capability::Edit, command::Capability::Filesystem},
        .effect = command::Effect::Edit,
        .params = parse(R"({"type": "object", "additionalProperties": false,
            "properties": {"path": {"type": "string"}}})"),
        .handler =
            [](command::Session& session, const json::Value& params) {
                const std::string path = json::string_at(params, "path");
                auto before = session.read_project_file(path);
                if (!before) {
                    return command::Reply::failure(before.error());
                }
                auto staged = session.stage_remove(path);
                if (!staged) {
                    return command::Reply::failure(staged.error());
                }
                session.add_undo_file(path, before.value(), std::nullopt);
                return command::Reply::success(json::Value(json::Object{}));
            },
    });
}

std::string last_entry_id(HistorySession& run) {
    const std::vector<json::Value> entries = run.entries();
    REQUIRE(!entries.empty());
    const json::Value* id = entries.back().find("id");
    REQUIRE(id != nullptr);
    return id->as_string();
}

std::string file_text(HistorySession& run, const std::string& name) {
    auto text = platform::read_file(run.root + "/" + name);
    REQUIRE(text.ok());
    return text.value();
}

bool file_exists(HistorySession& run, const std::string& name) {
    return std::filesystem::exists(run.root + "/" + name);
}

void write_text(HistorySession& run, const std::string& name, const std::string& text) {
    REQUIRE(platform::write_file(run.root + "/" + name, text).ok());
}

// An entity's Transform2D position in the session's world, or null.
json::Value world_position(HistorySession& run, const std::string& id) {
    const json::Value scene = run.session->save().scene;
    const json::Value* entities = scene.find("entities");
    const json::Value* entity = entities != nullptr ? entities->find(id) : nullptr;
    const json::Value* components = entity != nullptr ? entity->find("components") : nullptr;
    const json::Value* transform =
        components != nullptr ? components->find("Transform2D") : nullptr;
    const json::Value* position = transform != nullptr ? transform->find("position") : nullptr;
    return position != nullptr ? *position : json::Value();
}

// Like world_position, through entity.get: components an entity gets from its prefab show too.
json::Value entity_position(HistorySession& run, const std::string& id) {
    const command::Reply got = run.session->call("entity.get", json::Object{{"id", id}});
    REQUIRE_MESSAGE(got.ok, got.message);
    const json::Value* components = got.value.find("components");
    const json::Value* transform =
        components != nullptr ? components->find("Transform2D") : nullptr;
    const json::Value* position = transform != nullptr ? transform->find("position") : nullptr;
    return position != nullptr ? *position : json::Value();
}

bool world_has(HistorySession& run, const std::string& id) {
    const json::Value scene = run.session->save().scene;
    const json::Value* entities = scene.find("entities");
    return entities != nullptr && entities->find(id) != nullptr;
}

// The 64-hex ID of the snapshot a reply's short ID names.
std::string full_snapshot_id(HistorySession& run, const std::string& short_id) {
    auto listed = history::list_snapshots(run.recorder->store());
    REQUIRE(listed.ok());
    for (const history::SnapshotInfo& info : listed.value()) {
        if (info.id.starts_with(short_id)) {
            return info.id;
        }
    }
    FAIL("no snapshot starts with " << short_id);
    return {};
}

// The short ID of the newest snapshot or dropped world whose label is `label`.
std::string snapshot_named(HistorySession& run, const std::string& label) {
    const command::Reply listed = run.call("history.log", R"({"snapshots": true, "limit": 50})");
    REQUIRE(listed.ok);
    for (const json::Value& item : listed.value.find("snapshots")->as_array()) {
        if (json::string_at(item, "label") == label) {
            return json::string_at(item, "id");
        }
    }
    FAIL("no snapshot labelled " << label);
    return {};
}

std::size_t outside_lines(history::Recorder& recorder, const history::Writer& writer) {
    auto lines = recorder.store().read_log(writer);
    REQUIRE(lines.ok());
    std::size_t count = 0;
    for (const json::Value& line : lines.value()) {
        if (line.find("command") != nullptr && json::string_at(line, "client") == "outside") {
            ++count;
        }
    }
    return count;
}

// A saved yard with a crate at (10, 20), notes.txt, and a snapshot labelled "before" of it.
std::string setup_yard_snapshot(HistorySession& run) {
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    write_text(run, "notes.txt", "first");
    *run.now += 2000;
    const command::Reply snapshot = run.call("history.snapshot", R"({"label": "before"})");
    REQUIRE_MESSAGE(snapshot.ok, snapshot.message);
    *run.now += 5000;
    return json::string_at(snapshot.value, "id");
}

const json::Value& files_of(const json::Value& value) {
    const json::Value* files = value.find("files");
    REQUIRE(files != nullptr);
    return *files;
}

// A member of `value` (or of the value `value` points at), failing the case when it is missing.
const json::Value* at_key(const json::Value& value, std::string_view key) {
    const json::Value* found = value.find(key);
    REQUIRE_MESSAGE(found != nullptr, "missing key \"" << key << "\"");
    return found;
}

const json::Value* at_key(const json::Value* value, std::string_view key) {
    REQUIRE(value != nullptr);
    return at_key(*value, key);
}

} // namespace

TEST_CASE("history.restore puts files and the world back as one entry and one undo step") {
    HistorySession run("restore_basic");
    add_write_command(run);
    const std::string before_id = setup_yard_snapshot(run);

    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    REQUIRE(run.call("test.write", R"({"path": "notes.txt", "text": "second"})").ok);
    REQUIRE(run.call("test.write", R"({"path": "extra.txt", "text": "outside"})").ok);
    *run.now += 5000;
    const std::string moved_yard = file_text(run, "yard.scene.json");
    const std::size_t steps_before = run.session->undo_labels().size();
    const std::size_t entries_before = run.entries().size();

    const command::Reply restored = run.call("history.restore", R"({"snapshot": "before"})");
    REQUIRE_MESSAGE(restored.ok, restored.message);
    CHECK(json::string_at(restored.value, "snapshot") == before_id);
    CHECK(json::string_at(restored.value, "label") == "before");
    const json::Value& files = files_of(restored.value);
    CHECK(files.find("written")->as_int() == 2);
    CHECK(files.find("removed")->as_int() == 1);
    CHECK(files.find("paths")->as_array().size() == 3);
    const json::Value* world = restored.value.find("world");
    REQUIRE(world != nullptr);
    REQUIRE(world->is_object());
    CHECK(json::string_at(*world, "scene") == "yard.scene.json");
    CHECK_FALSE(world->find("unsaved")->as_bool());

    CHECK(world_position(run, "crate") == parse("[10, 20]"));
    CHECK(file_text(run, "notes.txt") == "first");
    CHECK_FALSE(file_exists(run, "extra.txt"));
    CHECK(file_text(run, "yard.scene.json") != moved_yard);
    CHECK(run.session->scene_path() == "yard.scene.json");
    CHECK_FALSE(run.session->unsaved());

    // One entry that names the snapshot, and one undo step.
    const std::vector<json::Value> entries = run.entries();
    REQUIRE(entries.size() == entries_before + 1);
    CHECK(entries.back().find("command")->as_string() == "history.restore");
    CHECK(listed(entries.back(), "restores") ==
          std::vector<std::string>{full_snapshot_id(run, before_id)});
    CHECK(run.session->undo_labels().size() == steps_before + 1);

    const command::Reply shown = run.session->call(
        "history.show", json::Object{{"id", entries.back().find("id")->as_string()}});
    REQUIRE_MESSAGE(shown.ok, shown.message);
    const json::Value& shown_entry = shown.value.find("entries")->as_array().back();
    REQUIRE(shown_entry.find("restores") != nullptr);
    CHECK(shown_entry.find("restores")->as_array().size() == 1);

    // Undo puts all three back as they were before the restore.
    REQUIRE(run.call("undo").ok);
    CHECK(world_position(run, "crate") == parse("[30, 40]"));
    CHECK(file_text(run, "notes.txt") == "second");
    CHECK(file_text(run, "extra.txt") == "outside");
    CHECK(file_text(run, "yard.scene.json") == moved_yard);
    CHECK(run.session->scene_path() == "yard.scene.json");
    CHECK_FALSE(run.session->unsaved());
    REQUIRE(run.call("redo").ok);
    CHECK(world_position(run, "crate") == parse("[10, 20]"));
    CHECK(file_text(run, "notes.txt") == "first");
    CHECK_FALSE(file_exists(run, "extra.txt"));
}

TEST_CASE("a restore that writes the open scene's file reloads the world") {
    SUBCASE("with paths, while the world is moved") {
        HistorySession run("restore_reload_paths");
        setup_yard_snapshot(run);
        REQUIRE(
            run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
        REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
        *run.now += 5000;

        const command::Reply restored =
            run.call("history.restore", R"({"snapshot": "before", "paths": ["yard.scene.json"]})");
        REQUIRE_MESSAGE(restored.ok, restored.message);
        CHECK(files_of(restored.value).find("written")->as_int() == 1);
        CHECK(restored.value.find("world")->find("reopened")->as_bool());
        CHECK(world_position(run, "crate") == parse("[10, 20]"));
        CHECK_FALSE(run.session->unsaved());
        // The next save writes the restored world, not the old one over it.
        REQUIRE(run.call("scene.save").ok);
        const json::Value saved = parse(file_text(run, "yard.scene.json"));
        CHECK(*saved.find("entities")
                   ->find("crate")
                   ->find("components")
                   ->find("Transform2D")
                   ->find("position") == parse("[10, 20]"));
    }
    SUBCASE("with a snapshot that holds no world") {
        HistorySession run("restore_reload_files_only");
        REQUIRE(
            run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})")
                .ok);
        REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
        *run.now += 2000;
        history::SnapshotInput input;
        input.label = "files only";
        input.client = "test";
        auto taken = run.recorder->snapshot(input);
        REQUIRE(taken.ok());
        *run.now += 5000;
        REQUIRE(
            run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
        REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
        *run.now += 5000;

        const command::Reply restored =
            run.call("history.restore", R"({"snapshot": "files only"})");
        REQUIRE_MESSAGE(restored.ok, restored.message);
        CHECK(world_position(run, "crate") == parse("[10, 20]"));
        CHECK_FALSE(run.session->unsaved());
        REQUIRE(run.call("scene.save").ok);
        const json::Value saved = parse(file_text(run, "yard.scene.json"));
        CHECK(*saved.find("entities")
                   ->find("crate")
                   ->find("components")
                   ->find("Transform2D")
                   ->find("position") == parse("[10, 20]"));
    }
}

TEST_CASE("undo puts back the world, scene and unsaved flag a restore replaced") {
    HistorySession run("restore_undo_scene");
    setup_yard_snapshot(run);
    REQUIRE(run.call("scene.new").ok);
    REQUIRE(run.call("entity.create", R"({"id": "barrel"})").ok);
    CHECK(run.session->scene_path().empty());
    CHECK(run.session->unsaved());
    *run.now += 5000;

    const command::Reply restored = run.call("history.restore", R"({"snapshot": "before"})");
    REQUIRE_MESSAGE(restored.ok, restored.message);
    CHECK(run.session->scene_path() == "yard.scene.json");
    CHECK_FALSE(run.session->unsaved());
    CHECK(world_has(run, "crate"));
    CHECK_FALSE(world_has(run, "barrel"));
    std::size_t dropped = 0;
    for (const json::Value& line : run.lines()) {
        if (line.find("dropped") != nullptr) {
            ++dropped;
        }
    }
    CHECK(dropped == 1);

    REQUIRE(run.call("undo").ok);
    CHECK(run.session->scene_path().empty());
    CHECK(run.session->unsaved());
    CHECK(world_has(run, "barrel"));
    CHECK_FALSE(world_has(run, "crate"));

    REQUIRE(run.call("redo").ok);
    CHECK(run.session->scene_path() == "yard.scene.json");
    CHECK_FALSE(run.session->unsaved());
    CHECK(world_has(run, "crate"));
    CHECK_FALSE(world_has(run, "barrel"));

    // The dropped world opens again, unsaved, and changes no file.
    const std::string notes = file_text(run, "notes.txt");
    const std::string yard = file_text(run, "yard.scene.json");
    *run.now += 5000;
    const command::Reply reopened = run.session->call(
        "history.restore",
        json::Object{{"snapshot", snapshot_named(run, "dropped: unsaved world")}});
    REQUIRE_MESSAGE(reopened.ok, reopened.message);
    const json::Value* world = reopened.value.find("world");
    REQUIRE(world != nullptr);
    CHECK(world->find("unsaved")->as_bool());
    CHECK(files_of(reopened.value).find("written")->as_int() == 0);
    CHECK(files_of(reopened.value).find("removed")->as_int() == 0);
    CHECK(run.session->scene_path().empty());
    CHECK(run.session->unsaved());
    CHECK(world_has(run, "barrel"));
    CHECK(file_text(run, "notes.txt") == notes);
    CHECK(file_text(run, "yard.scene.json") == yard);
}

TEST_CASE("a restored world reads the prefabs the same restore writes") {
    HistorySession run("restore_prefab");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})")
                .ok);
    REQUIRE(run.call("prefab.save", R"({"id": "crate", "path": "crate.prefab.json"})").ok);
    REQUIRE(run.call("entity.create", R"({"id": "b", "extends": "crate.prefab.json"})").ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    CHECK(entity_position(run, "b") == parse("[10, 20]"));
    *run.now += 2000;
    REQUIRE(run.call("history.snapshot", R"({"label": "with prefab", "frame": false})").ok);
    *run.now += 5000;

    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [99, 99]}}})")
                .ok);
    REQUIRE(run.call("prefab.save", R"({"id": "crate", "path": "crate.prefab.json"})").ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    CHECK(entity_position(run, "b") == parse("[99, 99]"));
    *run.now += 5000;

    const command::Reply restored = run.call("history.restore", R"({"snapshot": "with prefab"})");
    REQUIRE_MESSAGE(restored.ok, restored.message);
    // Before any other command refreshes the prefab: the restored instance's base is the
    // snapshot-time prefab, read through the files this restore staged.
    const command::Session::SavedWorld saved = run.session->save();
    const auto link = saved.links.find("b");
    REQUIRE(link != saved.links.end());
    REQUIRE(link->second.base != nullptr);
    CHECK(*link->second.base == parse(R"({"Transform2D": {"position": [10, 20]}})"));
    CHECK(entity_position(run, "b") == parse("[10, 20]"));
    CHECK(world_position(run, "crate") == parse("[10, 20]"));
}

TEST_CASE("a restore's writes are no outside edit to another session") {
    HistorySession run("restore_no_outside");
    add_write_command(run);
    setup_yard_snapshot(run);
    OtherSession other(run, {"m1", "s2"});
    REQUIRE(other.session->call("history.status", json::Object{}).ok);
    REQUIRE(run.call("test.write", R"({"path": "notes.txt", "text": "second"})").ok);
    REQUIRE(run.call("test.write", R"({"path": "extra.txt", "text": "outside"})").ok);
    *run.now += 5000;
    REQUIRE(other.session->call("history.status", json::Object{}).ok);
    const std::size_t outside_before = outside_lines(*other.recorder, {"m1", "s2"});
    const std::size_t own_outside_before = outside_lines(*run.recorder, run.writer);
    *run.now += 5000;

    const command::Reply restored = run.call("history.restore", R"({"snapshot": "before"})");
    REQUIRE_MESSAGE(restored.ok, restored.message);
    *run.now += 5000;
    REQUIRE(other.session->call("history.status", json::Object{}).ok);
    CHECK(outside_lines(*other.recorder, {"m1", "s2"}) == outside_before);
    CHECK(outside_lines(*run.recorder, run.writer) == own_outside_before);
}

TEST_CASE("history.restore refuses bad paths and scenes open in other sessions") {
    HistorySession run("restore_refused");
    add_write_command(run);
    setup_yard_snapshot(run);

    for (const char* bad : {".slash/x", "../x", "/abs", ".slash"}) {
        const command::Reply refused = run.session->call(
            "history.restore", json::Object{{"snapshot", "before"}, {"paths", json::Array{bad}}});
        INFO(bad);
        CHECK_FALSE(refused.ok);
        CHECK(refused.code == command::code::kInvalidArgument);
        const json::Value* pointer = refused.data.find("path");
        REQUIRE(pointer != nullptr);
        CHECK(pointer->as_string() == "/paths/0");
    }

    const command::Reply unknown = run.call("history.restore", R"({"snapshot": "befor"})");
    CHECK_FALSE(unknown.ok);
    CHECK(unknown.code == command::code::kNotFound);
    CHECK(unknown.message.find("did you mean") != std::string::npos);

    // Another session with yard open blocks a restore that writes it.
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    REQUIRE(run.call("test.write", R"({"path": "notes.txt", "text": "second"})").ok);
    *run.now += 5000;
    OtherSession other(run, {"m1", "s2"});
    other.session->set_client("other-client");
    REQUIRE(other.session->call("scene.open", json::Object{{"path", "yard.scene.json"}}).ok);
    const std::string yard = file_text(run, "yard.scene.json");
    const std::size_t entries = run.entries().size();
    const std::size_t steps = run.session->undo_labels().size();

    for (const char* params :
         {R"({"snapshot": "before"})", R"({"snapshot": "before", "dry_run": true})"}) {
        const command::Reply blocked = run.call("history.restore", params);
        INFO(params);
        CHECK_FALSE(blocked.ok);
        CHECK(blocked.code == command::code::kConflict);
        CHECK(blocked.data.find("session")->as_string() == "s2");
        CHECK(blocked.data.find("client")->as_string() == "other-client");
        CHECK(blocked.data.find("scene")->as_string() == "yard.scene.json");
        CHECK(file_text(run, "yard.scene.json") == yard);
        CHECK(file_text(run, "notes.txt") == "second");
        CHECK(run.entries().size() == entries);
        CHECK(run.session->undo_labels().size() == steps);
    }

    // A restore that leaves yard alone is fine.
    const command::Reply allowed =
        run.call("history.restore", R"({"snapshot": "before", "paths": ["notes.txt"]})");
    REQUIRE_MESSAGE(allowed.ok, allowed.message);
    CHECK(file_text(run, "notes.txt") == "first");
    CHECK(file_text(run, "yard.scene.json") == yard);
}

TEST_CASE("a dry run of history.restore changes nothing") {
    HistorySession run("restore_dry_run");
    add_write_command(run);
    setup_yard_snapshot(run);
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    REQUIRE(run.call("test.write", R"({"path": "notes.txt", "text": "second"})").ok);
    REQUIRE(run.call("test.write", R"({"path": "extra.txt", "text": "outside"})").ok);
    *run.now += 5000;
    const std::string yard = file_text(run, "yard.scene.json");
    const std::size_t entries = run.entries().size();
    const std::size_t steps = run.session->undo_labels().size();
    const std::size_t lines = run.lines().size();
    const std::uint64_t bytes = run.recorder->store().bytes();
    auto snapshots_before = history::list_snapshots(run.recorder->store());
    REQUIRE(snapshots_before.ok());

    const command::Reply dry =
        run.call("history.restore", R"({"snapshot": "before", "dry_run": true})");
    REQUIRE_MESSAGE(dry.ok, dry.message);
    CHECK(dry.value.find("dry_run")->as_bool());
    const json::Value* result = dry.value.find("result");
    REQUIRE(result != nullptr);
    CHECK(files_of(*result).find("written")->as_int() == 2);
    CHECK(files_of(*result).find("removed")->as_int() == 1);
    CHECK(json::string_at(*result, "label") == "before");
    REQUIRE(dry.value.find("changes") != nullptr);

    CHECK(world_position(run, "crate") == parse("[30, 40]"));
    CHECK(file_text(run, "notes.txt") == "second");
    CHECK(file_text(run, "extra.txt") == "outside");
    CHECK(file_text(run, "yard.scene.json") == yard);
    CHECK(run.session->scene_path() == "yard.scene.json");
    CHECK_FALSE(run.session->unsaved());
    CHECK(run.entries().size() == entries);
    CHECK(run.lines().size() == lines);
    CHECK(run.session->undo_labels().size() == steps);
    CHECK(run.recorder->store().bytes() == bytes);
    auto snapshots_after = history::list_snapshots(run.recorder->store());
    REQUIRE(snapshots_after.ok());
    CHECK(snapshots_after.value().size() == snapshots_before.value().size());
}

TEST_CASE("reverting a restore puts the later state back") {
    HistorySession run("restore_revert");
    add_write_command(run);
    setup_yard_snapshot(run);
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    REQUIRE(run.call("test.write", R"({"path": "notes.txt", "text": "second"})").ok);
    REQUIRE(run.call("test.write", R"({"path": "extra.txt", "text": "outside"})").ok);
    *run.now += 5000;
    const std::string yard = file_text(run, "yard.scene.json");

    REQUIRE(run.call("history.restore", R"({"snapshot": "before"})").ok);
    const std::string restore_entry = run.entries().back().find("id")->as_string();
    *run.now += 5000;
    CHECK(world_position(run, "crate") == parse("[10, 20]"));

    const command::Reply reverted =
        run.session->call("history.revert", json::Object{{"id", restore_entry}, {"entry", true}});
    REQUIRE_MESSAGE(reverted.ok, reverted.message);
    CHECK(world_position(run, "crate") == parse("[30, 40]"));
    CHECK(file_text(run, "notes.txt") == "second");
    CHECK(file_text(run, "extra.txt") == "outside");
    CHECK(file_text(run, "yard.scene.json") == yard);
}

namespace {

std::size_t dropped_lines(HistorySession& run) {
    std::size_t count = 0;
    for (const json::Value& line : run.lines()) {
        if (line.find("dropped") != nullptr) {
            ++count;
        }
    }
    return count;
}

// The newest entry made by `command`, or null.
json::Value last_entry_of(HistorySession& run, std::string_view command) {
    const std::vector<json::Value> entries = run.entries();
    for (auto it = entries.rbegin(); it != entries.rend(); ++it) {
        if (json::string_at(*it, "command") == command) {
            return *it;
        }
    }
    return {};
}

bool names(const json::Value& world, const char* key, const char* id) {
    const json::Value* group = world.find(key);
    return group != nullptr && group->is_object() && group->find(id) != nullptr;
}

} // namespace

TEST_CASE(
    "undo of merged steps ending in a switching restore goes back to the first step's scene") {
    HistorySession run("restore_merge_undo");
    setup_yard_snapshot(run);
    REQUIRE(run.call("scene.new").ok);
    const bool unsaved_before = run.session->unsaved();
    CHECK(run.session->scene_path().empty());
    const std::string yard = file_text(run, "yard.scene.json");
    *run.now += 5000;

    REQUIRE(run.call("entity.create", R"({"id": "barrel"})").ok);
    REQUIRE(run.call("history.restore", R"({"snapshot": "before"})").ok);
    CHECK(run.session->scene_path() == "yard.scene.json");
    run.session->merge_undo(2, "prompt");
    REQUIRE(run.session->undo_labels().size() == 1);

    REQUIRE(run.call("undo").ok);
    CHECK(run.session->scene_path().empty());
    CHECK(run.session->unsaved() == unsaved_before);
    CHECK_FALSE(world_has(run, "crate"));
    CHECK_FALSE(world_has(run, "barrel"));
    // A save with no path has nowhere to write: yard's file is not overwritten.
    const command::Reply saved = run.call("scene.save");
    CHECK_FALSE(saved.ok);
    CHECK(file_text(run, "yard.scene.json") == yard);
    CHECK(run.session->scene_path().empty());

    // Redo goes forward to where the session was after both steps.
    REQUIRE(run.call("redo").ok);
    CHECK(run.session->scene_path() == "yard.scene.json");
    CHECK_FALSE(run.session->unsaved());
    CHECK(world_has(run, "crate"));
}

TEST_CASE("a restore that opens its saved world with its scene file records the world diff too") {
    HistorySession run("restore_world_diff_with_file");
    setup_yard_snapshot(run);
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    *run.now += 5000;
    const command::Reply log_before = run.call("history.log", R"({"entity": "crate"})");
    REQUIRE(log_before.ok);
    REQUIRE(run.call("history.restore", R"({"snapshot": "before"})").ok);
    const json::Value entry = last_entry_of(run, "history.restore");
    const json::Value* world = entry.find("world");
    REQUIRE(world != nullptr);
    CHECK(json::string_at(*world, "scene") == "yard.scene.json");
    CHECK(names(*world, "changed", "crate"));
    REQUIRE(entry.find("files") != nullptr);
    CHECK(entry.find("files")->find("yard.scene.json") != nullptr);
    // The entity's history finds the restore.
    const command::Reply log_after = run.call("history.log", R"({"entity": "crate"})");
    REQUIRE(log_after.ok);
    CHECK(log_after.value.find("changes")->as_array().size() ==
          log_before.value.find("changes")->as_array().size() + 1);
}

TEST_CASE("a restore over unsaved edits of the same scene keeps them as a dropped world") {
    SUBCASE("a snapshot that opens its saved world with its scene file") {
        HistorySession run("restore_dropped_same");
        setup_yard_snapshot(run);
        REQUIRE(
            run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
        REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
        REQUIRE(run.call("entity.create", R"({"id": "barrel"})").ok);
        CHECK(run.session->unsaved());
        *run.now += 5000;
        const std::size_t dropped_before = dropped_lines(run);

        REQUIRE(run.call("history.restore", R"({"snapshot": "before"})").ok);
        CHECK_FALSE(world_has(run, "barrel"));
        CHECK(dropped_lines(run) == dropped_before + 1);
        const std::string dropped_id = snapshot_named(run, "dropped: yard.scene.json");
        *run.now += 5000;
        REQUIRE(run.session->call("history.restore", json::Object{{"snapshot", dropped_id}}).ok);
        CHECK(world_has(run, "barrel"));
        CHECK(run.session->unsaved());
    }
    SUBCASE("a reload of the open scene's file") {
        HistorySession run("restore_dropped_reload");
        setup_yard_snapshot(run);
        REQUIRE(
            run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
        REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
        REQUIRE(run.call("entity.create", R"({"id": "barrel"})").ok);
        *run.now += 5000;
        const std::size_t dropped_before = dropped_lines(run);

        REQUIRE(
            run.call("history.restore", R"({"snapshot": "before", "paths": ["yard.scene.json"]})")
                .ok);
        CHECK_FALSE(world_has(run, "barrel"));
        CHECK(dropped_lines(run) == dropped_before + 1);
    }
}

TEST_CASE("reverting a restore that opened an unsaved world puts the scene file back too") {
    HistorySession run("restore_revert_unsaved");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    const std::string f1 = file_text(run, "yard.scene.json");
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [15, 25]}}})")
                .ok);
    *run.now += 2000;
    REQUIRE(run.call("history.snapshot", R"({"label": "u", "frame": false})").ok);
    *run.now += 5000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    const std::string f2 = file_text(run, "yard.scene.json");
    *run.now += 5000;

    REQUIRE(run.call("history.restore", R"({"snapshot": "u"})").ok);
    CHECK(file_text(run, "yard.scene.json") == f1);
    CHECK(world_position(run, "crate") == parse("[15, 25]"));
    CHECK(run.session->unsaved());
    const std::string restore_entry = run.entries().back().find("id")->as_string();
    *run.now += 5000;

    SUBCASE("with nothing after the restore") {
        const command::Reply reverted = run.session->call(
            "history.revert", json::Object{{"id", restore_entry}, {"entry", true}});
        REQUIRE_MESSAGE(reverted.ok, reverted.message);
        CHECK(file_text(run, "yard.scene.json") == f2);
        CHECK(world_position(run, "crate") == parse("[30, 40]"));
        CHECK_FALSE(run.session->unsaved());
        CHECK(run.session->scene_path() == "yard.scene.json");
    }
    SUBCASE("with an unsaved edit of another entity after it") {
        REQUIRE(run.call("entity.create", R"({"id": "barrel"})").ok);
        const command::Reply reverted = run.session->call(
            "history.revert", json::Object{{"id", restore_entry}, {"entry", true}});
        REQUIRE_MESSAGE(reverted.ok, reverted.message);
        CHECK(file_text(run, "yard.scene.json") == f2);
        CHECK(world_position(run, "crate") == parse("[30, 40]"));
        CHECK(world_has(run, "barrel"));
        CHECK(run.session->unsaved());
    }
}

namespace {

// A saved yard whose crate was at [10, 20] in F1, taken to [15, 25] unsaved in snapshot "u", then
// moved to [30, 40] and saved as F2.
void setup_unsaved_snapshot(HistorySession& run) {
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [15, 25]}}})")
                .ok);
    *run.now += 2000;
    REQUIRE(run.call("history.snapshot", R"({"label": "u", "frame": false})").ok);
    *run.now += 5000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    *run.now += 5000;
}

} // namespace

TEST_CASE("a restore that was saved since can still be reverted, without include_later") {
    HistorySession run("restore_revert_saved_since");
    setup_unsaved_snapshot(run);
    REQUIRE(run.call("history.restore", R"({"snapshot": "u"})").ok);
    const std::string restore_entry = run.entries().back().find("id")->as_string();
    *run.now += 5000;
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    const std::string f3 = file_text(run, "yard.scene.json");
    CHECK_FALSE(run.session->unsaved());
    *run.now += 5000;

    const command::Reply reverted =
        run.session->call("history.revert", json::Object{{"id", restore_entry}, {"entry", true}});
    REQUIRE_MESSAGE(reverted.ok, reverted.message);
    // The world is as it was before the restore and unsaved: the file the save wrote is kept, and
    // the next save writes the world.
    CHECK(world_position(run, "crate") == parse("[30, 40]"));
    CHECK(run.session->unsaved());
    CHECK(file_text(run, "yard.scene.json") == f3);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    CHECK(file_text(run, "yard.scene.json") != f3);
    CHECK(world_position(run, "crate") == parse("[30, 40]"));
}

namespace {

// A saved yard (F1, crate at [10, 20]) moved to [30, 40] and saved as F2, then in one change a
// file-only restore of "before" and an edit; returns the change's ID.
std::string restore_and_edit_change(HistorySession& run) {
    setup_yard_snapshot(run);
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    *run.now += 5000;
    REQUIRE(run.call("history.restore", R"({"snapshot": "before"})").ok);
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [11, 21]}}})")
                .ok);
    const command::Reply log = run.call("history.log", R"({"limit": 1})");
    REQUIRE(log.ok);
    *run.now += 5000;
    return log.value.find("changes")->as_array()[0].find("id")->as_string();
}

} // namespace

TEST_CASE(
    "reverting a change with a restore of the open scene's file and an edit goes edit by edit") {
    HistorySession run("restore_revert_edit_by_edit");
    const std::string change = restore_and_edit_change(run);
    // F1 is what the restore wrote; F2 is what it found.
    const std::string f1 = file_text(run, "yard.scene.json");

    SUBCASE("with nothing after it") {
        const command::Reply reverted =
            run.session->call("history.revert", json::Object{{"id", change}});
        REQUIRE_MESSAGE(reverted.ok, reverted.message);
        const std::string f2 = file_text(run, "yard.scene.json");
        CHECK(f2 != f1);
        CHECK(world_position(run, "crate") == parse("[30, 40]"));
        CHECK_FALSE(run.session->unsaved());
        CHECK(run.session->scene_path() == "yard.scene.json");
        // A later save changes nothing: the revert doesn't undo itself.
        REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
        CHECK(file_text(run, "yard.scene.json") == f2);
    }
    SUBCASE("with a later edit that is not in the revert") {
        REQUIRE(run.call("entity.create", R"({"id": "barrel"})").ok);
        const command::Reply reverted =
            run.session->call("history.revert", json::Object{{"id", change}});
        REQUIRE_MESSAGE(reverted.ok, reverted.message);
        // The barrel is no entry's to revert: it stays, unsaved, over the file the revert wrote.
        const std::string f2 = file_text(run, "yard.scene.json");
        CHECK(f2 != f1);
        CHECK(world_has(run, "barrel"));
        CHECK(world_position(run, "crate") == parse("[30, 40]"));
        CHECK(run.session->unsaved());
        // Saving writes the barrel with the crate.
        REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
        CHECK(file_text(run, "yard.scene.json") != f2);
        CHECK(world_has(run, "barrel"));
    }
    SUBCASE("with a save after it, which is no dead end") {
        REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
        const std::string f3 = file_text(run, "yard.scene.json");
        const command::Reply reverted =
            run.session->call("history.revert", json::Object{{"id", change}});
        REQUIRE_MESSAGE(reverted.ok, reverted.message);
        // The save took the file over, so the restore's file edit is a save again: the world
        // reverts, stays unsaved and the next save writes it.
        CHECK(world_position(run, "crate") == parse("[30, 40]"));
        CHECK(run.session->unsaved());
        CHECK(file_text(run, "yard.scene.json") == f3);
        REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
        CHECK(file_text(run, "yard.scene.json") != f3);
        CHECK(world_position(run, "crate") == parse("[30, 40]"));
    }
}

TEST_CASE("a revert loses no unsaved edit that no entry records") {
    // Review 3, finding 1: a batch that opens the scene and edits it records no world entry.
    HistorySession run("restore_revert_unrecorded_edit");
    const std::string change = restore_and_edit_change(run);
    const std::string f1 = file_text(run, "yard.scene.json");
    REQUIRE(run.session
                ->call("batch", parse(R"({"commands": [
                    {"command": "scene.open", "params": {"path": "yard.scene.json"}},
                    {"command": "entity.create", "params": {"id": "barrel"}}]})"))
                .ok);
    CHECK(world_has(run, "barrel"));
    CHECK(run.session->unsaved());
    *run.now += 5000;

    const command::Reply refused =
        run.session->call("history.revert", json::Object{{"id", change}});
    // The set of the crate no longer holds what the entry says: a field conflict, and nothing lost.
    REQUIRE_FALSE(refused.ok);
    CHECK(refused.code == command::code::kConflict);
    const json::Value* conflicts = refused.data.find("conflicts");
    REQUIRE(conflicts != nullptr);
    REQUIRE_FALSE(conflicts->as_array().empty());
    CHECK(json::string_at(conflicts->as_array()[0], "kind") == "field");
    CHECK(world_has(run, "barrel"));
    CHECK(run.session->unsaved());
    CHECK(file_text(run, "yard.scene.json") == f1);
}

TEST_CASE(
    "a revert that crosses two restores of the open scene's file keeps what they don't cover") {
    // Review 3, finding 2.
    HistorySession run("restore_revert_two_restores");
    setup_yard_snapshot(run);
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    const std::string f2 = file_text(run, "yard.scene.json");
    *run.now += 2000;
    REQUIRE(run.call("history.snapshot", R"({"label": "mid", "frame": false})").ok);
    *run.now += 5000;
    REQUIRE(run.call("history.restore", R"({"snapshot": "before"})").ok);
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [11, 21]}}})")
                .ok);
    const command::Reply log = run.call("history.log", R"({"limit": 1})");
    REQUIRE(log.ok);
    const std::string change = log.value.find("changes")->as_array()[0].find("id")->as_string();
    *run.now += 5000;
    REQUIRE(run.call("history.restore", R"({"snapshot": "mid"})").ok);
    CHECK(file_text(run, "yard.scene.json") == f2);
    *run.now += 5000;
    REQUIRE(run.call("entity.create", R"({"id": "barrel"})").ok);

    const command::Reply refused =
        run.session->call("history.revert", json::Object{{"id", change}});
    REQUIRE_FALSE(refused.ok);
    CHECK(refused.code == command::code::kConflict);
    // The set of the crate no longer holds what the entry says, and the second restore, which
    // changed it, is named in the conflict.
    const json::Value* conflicts = refused.data.find("conflicts");
    REQUIRE(conflicts != nullptr);
    REQUIRE_FALSE(conflicts->as_array().empty());
    CHECK(json::string_at(conflicts->as_array()[0], "kind") == "field");
    CHECK_FALSE(conflicts->as_array()[0].find("later")->as_array().empty());

    const command::Reply reverted =
        run.session->call("history.revert", json::Object{{"id", change}, {"include_later", true}});
    REQUIRE_MESSAGE(reverted.ok, reverted.message);
    // The world edits are really reverted, not skipped as covered by a reload.
    CHECK(reverted.value.find("scenes")->as_array().size() == 1);
    // Every entry reported reverted is reverted: the crate is where the project had it, the
    // barrel (no entry the revert names) stays, and the world, which differs from the file,
    // is unsaved.
    CHECK(world_position(run, "crate") == parse("[30, 40]"));
    CHECK(world_has(run, "barrel"));
    CHECK(file_text(run, "yard.scene.json") == f2);
    CHECK(run.session->unsaved());
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    CHECK(file_text(run, "yard.scene.json") != f2);
    CHECK(world_has(run, "barrel"));
    CHECK(world_position(run, "crate") == parse("[30, 40]"));
}

TEST_CASE("a revert of a held change reverts its edits older than the restore too") {
    // Review 3, finding 3: an editor prompt holds one change across a save and a restore.
    HistorySession run("restore_revert_held");
    setup_yard_snapshot(run);
    run.recorder->hold("agent");
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    REQUIRE(run.call("history.restore", R"({"snapshot": "before"})").ok);
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [11, 21]}}})")
                .ok);
    run.recorder->release();
    const command::Reply log = run.call("history.log", R"({"limit": 1})");
    REQUIRE(log.ok);
    const std::string change = log.value.find("changes")->as_array()[0].find("id")->as_string();
    *run.now += 5000;

    const command::Reply reverted =
        run.session->call("history.revert", json::Object{{"id", change}});
    REQUIRE_MESSAGE(reverted.ok, reverted.message);
    // The first edit is reverted too: the crate is where the project had it before the change,
    // and the world, which differs from the file, is unsaved.
    CHECK(world_position(run, "crate") == parse("[10, 20]"));
    CHECK(run.session->unsaved());
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    CHECK(world_position(run, "crate") == parse("[10, 20]"));
    const std::string saved = file_text(run, "yard.scene.json");
    CHECK(saved.find("30") == std::string::npos);
}

TEST_CASE("an outside edit after a save leaves a restore's change revertible") {
    // Review 3, finding 4: with and without include_later.
    for (const bool include_later : {false, true}) {
        HistorySession run(include_later ? "restore_revert_outside_later"
                                         : "restore_revert_outside");
        const std::string change = restore_and_edit_change(run);
        REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
        const std::string saved = file_text(run, "yard.scene.json");
        write_text(run, "yard.scene.json", saved + "\n");
        const std::string outside = file_text(run, "yard.scene.json");
        *run.now += 5000;

        json::Object params{{"id", change}};
        if (include_later) {
            params["include_later"] = true;
        }
        const command::Reply reverted =
            run.session->call("history.revert", json::Value(std::move(params)));
        REQUIRE_MESSAGE(reverted.ok, reverted.message);
        // The world is reverted; the file the outside edit changed is no restore's any more, so
        // it stays, and the next save writes the world.
        CHECK(world_position(run, "crate") == parse("[30, 40]"));
        CHECK(run.session->unsaved());
        CHECK(file_text(run, "yard.scene.json") == outside);
        REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
        CHECK(world_position(run, "crate") == parse("[30, 40]"));
        CHECK(file_text(run, "yard.scene.json").find("30") != std::string::npos);
    }
}

TEST_CASE("two restores of the open scene's file, both selected, revert together") {
    HistorySession run("restore_revert_chain");
    setup_yard_snapshot(run);
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    const std::string f2 = file_text(run, "yard.scene.json");
    *run.now += 2000;
    REQUIRE(run.call("history.snapshot", R"({"label": "mid", "frame": false})").ok);
    *run.now += 5000;
    REQUIRE(run.call("history.restore", R"({"snapshot": "before"})").ok);
    const std::string first = run.entries().back().find("id")->as_string();
    *run.now += 5000;
    REQUIRE(run.call("history.restore", R"({"snapshot": "mid"})").ok);
    *run.now += 5000;

    // The first restore's world edit conflicts with the second's: include_later brings the second
    // in, and the file, as the revert has planned it so far, is the first one's again.
    const command::Reply refused =
        run.session->call("history.revert", json::Object{{"id", first}, {"entry", true}});
    REQUIRE_FALSE(refused.ok);
    const command::Reply reverted = run.session->call(
        "history.revert", json::Object{{"id", first}, {"entry", true}, {"include_later", true}});
    REQUIRE_MESSAGE(reverted.ok, reverted.message);
    CHECK(reverted.value.find("reverted")->as_array().size() == 2);
    CHECK(world_position(run, "crate") == parse("[30, 40]"));
    CHECK(file_text(run, "yard.scene.json") == f2);
}

TEST_CASE("reverting a restore of the open scene's file keeps unsaved edits no entry records") {
    HistorySession run("restore_revert_keeps_unsaved");
    setup_yard_snapshot(run);
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    const std::string f2 = file_text(run, "yard.scene.json");
    *run.now += 5000;
    REQUIRE(run.call("history.restore", R"({"snapshot": "before"})").ok);
    const std::string restore_entry = run.entries().back().find("id")->as_string();
    *run.now += 5000;
    REQUIRE(run.call("entity.create", R"({"id": "barrel"})").ok);

    // The restore's world edit and its file revert; the barrel, which the revert doesn't name,
    // stays and keeps the world unsaved.
    const command::Reply reverted =
        run.session->call("history.revert", json::Object{{"id", restore_entry}, {"entry", true}});
    REQUIRE_MESSAGE(reverted.ok, reverted.message);
    CHECK(file_text(run, "yard.scene.json") == f2);
    CHECK(world_position(run, "crate") == parse("[30, 40]"));
    CHECK(world_has(run, "barrel"));
    CHECK(run.session->unsaved());
}

TEST_CASE("a dry run of reverting a restore whose world edit conflicts reports the conflicts") {
    HistorySession run("restore_revert_dry_conflict");
    setup_unsaved_snapshot(run);
    REQUIRE(run.call("history.restore", R"({"snapshot": "u"})").ok);
    const std::string restore_entry = run.entries().back().find("id")->as_string();
    *run.now += 5000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [50, 60]}}})")
                .ok);
    const std::string before = file_text(run, "yard.scene.json");

    const command::Reply dry = run.session->call(
        "history.revert", json::Object{{"id", restore_entry}, {"entry", true}, {"dry_run", true}});
    REQUIRE_MESSAGE(dry.ok, dry.message);
    const json::Value* result = dry.value.find("result");
    REQUIRE(result != nullptr);
    const json::Value* conflicts = result->find("conflicts");
    REQUIRE(conflicts != nullptr);
    REQUIRE_FALSE(conflicts->as_array().empty());
    CHECK(json::string_at(conflicts->as_array()[0], "kind") == "field");
    CHECK(file_text(run, "yard.scene.json") == before);
    CHECK(world_position(run, "crate") == parse("[50, 60]"));
}

TEST_CASE("undo and redo across a scene switch are recorded under the scene entered") {
    HistorySession run("restore_undo_entries");
    setup_yard_snapshot(run);
    REQUIRE(run.call("scene.new").ok);
    REQUIRE(run.call("entity.create", R"({"id": "barrel"})").ok);
    const std::string barrel_entry = run.entries().back().find("id")->as_string();
    *run.now += 5000;
    REQUIRE(run.call("history.restore", R"({"snapshot": "before"})").ok);
    *run.now += 5000;
    CHECK(dropped_lines(run) == 1);

    REQUIRE(run.call("undo").ok);
    {
        const json::Value entry = last_entry_of(run, "undo");
        const json::Value* world = entry.find("world");
        REQUIRE(world != nullptr);
        // The unsaved world came back: its barrel is added to nothing, and yard lost nothing.
        CHECK(json::string_at(*world, "scene").empty());
        CHECK(names(*world, "added", "barrel"));
        CHECK_FALSE(names(*world, "removed", "crate"));
    }
    CHECK(dropped_lines(run) == 1);
    *run.now += 5000;

    SUBCASE("an earlier draft entry of that world can be reverted again") {
        const command::Reply reverted = run.session->call(
            "history.revert", json::Object{{"id", barrel_entry}, {"entry", true}});
        REQUIRE_MESSAGE(reverted.ok, reverted.message);
        CHECK_FALSE(world_has(run, "barrel"));
    }
    SUBCASE("redo leaves the unsaved world as a dropped one, under the scene it enters") {
        REQUIRE(run.call("redo").ok);
        CHECK(run.session->scene_path() == "yard.scene.json");
        CHECK(dropped_lines(run) == 2);
        // Yard's world equals its file, so the entry records no world at all.
        const json::Value entry = last_entry_of(run, "redo");
        CHECK(entry.find("world") == nullptr);
    }
}

TEST_CASE("redo into an unsaved snapshot's scene records its diff from the scene file") {
    HistorySession run("restore_redo_unsaved");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [15, 25]}}})")
                .ok);
    *run.now += 2000;
    REQUIRE(run.call("history.snapshot", R"({"label": "u", "frame": false})").ok);
    *run.now += 5000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    *run.now += 5000;
    REQUIRE(run.call("scene.new").ok);
    REQUIRE(run.call("entity.create", R"({"id": "barrel"})").ok);
    *run.now += 5000;
    REQUIRE(run.call("history.restore", R"({"snapshot": "u"})").ok);
    *run.now += 5000;
    const json::Value restored = last_entry_of(run, "history.restore");
    const json::Value* restored_world = restored.find("world");
    REQUIRE(restored_world != nullptr);
    CHECK(json::string_at(*restored_world, "scene") == "yard.scene.json");
    REQUIRE(restored_world->find("changed") != nullptr);

    REQUIRE(run.call("undo").ok);
    *run.now += 5000;
    REQUIRE(run.call("redo").ok);
    CHECK(run.session->scene_path() == "yard.scene.json");
    CHECK(run.session->unsaved());
    const json::Value redone = last_entry_of(run, "redo");
    const json::Value* redone_world = redone.find("world");
    REQUIRE(redone_world != nullptr);
    CHECK(json::string_at(*redone_world, "scene") == "yard.scene.json");
    // The same diff the restore recorded: from the file the restore found (crate at [30, 40]),
    // not from the file the redo's own writes leave.
    REQUIRE(redone_world->find("changed") != nullptr);
    CHECK(*redone_world->find("changed") == *restored_world->find("changed"));
}

TEST_CASE("undoing out of a restored scene writes no dropped line for a world equal to its file") {
    HistorySession run("restore_no_noise_dropped");
    setup_yard_snapshot(run);
    REQUIRE(run.call("scene.new").ok);
    REQUIRE(run.call("entity.create", R"({"id": "barrel"})").ok);
    *run.now += 5000;
    REQUIRE(run.call("history.restore", R"({"snapshot": "before"})").ok);
    CHECK_FALSE(run.session->unsaved());
    *run.now += 5000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [11, 21]}}})")
                .ok);
    const std::size_t dropped_before = dropped_lines(run);
    REQUIRE(run.call("undo").ok);
    CHECK(dropped_lines(run) == dropped_before);
    // The world is back to yard's file: leaving it loses nothing.
    REQUIRE(run.call("undo").ok);
    CHECK(run.session->scene_path().empty());
    CHECK(dropped_lines(run) == dropped_before);
}

TEST_CASE("history.restore refuses empty paths") {
    HistorySession run("restore_empty_paths");
    add_write_command(run);
    setup_yard_snapshot(run);
    REQUIRE(run.call("test.write", R"({"path": "notes.txt", "text": "second"})").ok);
    *run.now += 5000;
    const std::size_t steps = run.session->undo_labels().size();

    const command::Reply refused =
        run.call("history.restore", R"({"snapshot": "before", "paths": []})");
    CHECK_FALSE(refused.ok);
    CHECK(refused.code == command::code::kInvalidParams);
    CHECK(file_text(run, "notes.txt") == "second");
    CHECK(run.session->undo_labels().size() == steps);
}

TEST_CASE("history.restore refuses a world whose scene path is not a scene file") {
    HistorySession run("restore_bad_scene");
    setup_yard_snapshot(run);
    const json::Value manifest = manifest_of(run, snapshot_named(run, "before"));
    int next = 0;
    for (const char* scene : {".slash/x.scene.json", "notes.txt", "../x.scene.json"}) {
        json::Value changed = manifest;
        const std::string id(64, static_cast<char>('a' + next++));
        changed["id"] = id;
        changed["label"] = std::string("bad ") + scene;
        (*changed.find("world"))["scene"] = std::string(scene);
        REQUIRE(run.recorder->store().put_snapshot(id, changed).ok());
        INFO(scene);
        const std::size_t steps = run.session->undo_labels().size();
        const command::Reply refused = run.session->call(
            "history.restore", json::Object{{"snapshot", std::string("bad ") + scene}});
        CHECK_FALSE(refused.ok);
        CHECK(refused.code == command::code::kInvalidArgument);
        CHECK(refused.message.find("scene") != std::string::npos);
        CHECK(run.session->scene_path() == "yard.scene.json");
        CHECK(run.session->undo_labels().size() == steps);
    }
}

TEST_CASE("history.restore refuses a world whose scene the history ignores or stores in") {
    history::Settings shared;
    shared.mode = history::Settings::Mode::Shared;
    HistorySession run("restore_ignored_scene", true, false, shared);
    setup_yard_snapshot(run);
    const json::Value manifest = manifest_of(run, snapshot_named(run, "before"));
    int next = 0;
    for (const char* scene : {"history/x.scene.json", "build/x.scene.json"}) {
        json::Value changed = manifest;
        const std::string id(64, static_cast<char>('a' + next++));
        changed["id"] = id;
        changed["label"] = std::string("ignored ") + scene;
        (*changed.find("world"))["scene"] = std::string(scene);
        REQUIRE(run.recorder->store().put_snapshot(id, changed).ok());
        INFO(scene);
        const std::size_t steps = run.session->undo_labels().size();
        const command::Reply refused = run.session->call(
            "history.restore", json::Object{{"snapshot", std::string("ignored ") + scene}});
        CHECK_FALSE(refused.ok);
        CHECK(refused.code == command::code::kInvalidArgument);
        CHECK(run.session->scene_path() == "yard.scene.json");
        CHECK(run.session->undo_labels().size() == steps);
    }
}

TEST_CASE("a switching restore's entry diffs the world from the target scene file") {
    HistorySession run("restore_base_diff");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    // Snapshot an unsaved world: the crate moved, the file holds the old place.
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [15, 25]}}})")
                .ok);
    *run.now += 2000;
    REQUIRE(run.call("history.snapshot", R"({"label": "moved", "frame": false})").ok);
    *run.now += 5000;
    REQUIRE(run.call("scene.new").ok);
    REQUIRE(run.call("entity.create", R"({"id": "barrel"})").ok);
    *run.now += 5000;

    REQUIRE(run.call("history.restore", R"({"snapshot": "moved"})").ok);
    CHECK(run.session->scene_path() == "yard.scene.json");
    CHECK(run.session->unsaved());
    const json::Value entry = last_entry_of(run, "history.restore");
    const json::Value* world = entry.find("world");
    REQUIRE(world != nullptr);
    CHECK(json::string_at(*world, "scene") == "yard.scene.json");
    // From the file: the crate's position changed. Not from the barrel world: no crate added.
    CHECK(names(*world, "changed", "crate"));
    CHECK_FALSE(names(*world, "added", "crate"));
    CHECK_FALSE(names(*world, "removed", "barrel"));
}

TEST_CASE("a revert that leaves the open scene's file unlike the world marks the world unsaved") {
    // Review 4, finding 1: a later restore's file edit reverts as a file and the earlier one's
    // is a save (an outside edit took the file over), so the world ends unlike its file.
    HistorySession run("restore_revert_unsaved_mark");
    setup_yard_snapshot(run);
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    *run.now += 2000;
    REQUIRE(run.call("history.snapshot", R"({"label": "mid", "frame": false})").ok);
    *run.now += 5000;
    REQUIRE(run.call("history.restore", R"({"snapshot": "before"})").ok);
    const std::string first = run.entries().back().find("id")->as_string();
    *run.now += 5000;
    write_text(run, "yard.scene.json", file_text(run, "yard.scene.json") + "\n");
    *run.now += 5000;
    REQUIRE(run.call("history.restore", R"({"snapshot": "mid"})").ok);
    *run.now += 5000;

    const command::Reply reverted = run.session->call(
        "history.revert", json::Object{{"id", first}, {"entry", true}, {"include_later", true}});
    REQUIRE_MESSAGE(reverted.ok, reverted.message);
    CHECK(world_position(run, "crate") == parse("[30, 40]"));
    const std::string file = file_text(run, "yard.scene.json");
    CHECK(file.find("30") == std::string::npos);
    // The world differs from its file, so it is unsaved and reopening keeps it as a dropped one.
    CHECK(run.session->unsaved());
    const std::size_t dropped = dropped_lines(run);
    REQUIRE(run.call("scene.open", R"({"path": "yard.scene.json"})").ok);
    CHECK(dropped_lines(run) == dropped + 1);
}

TEST_CASE("reverting a restore of a scene no longer open writes its file once, and undo works") {
    // Review 4, finding 2: the restore's world edits and its file edit both put the closed scene
    // back; they agree, so the file is written once and undo of the revert puts it back.
    HistorySession run("restore_revert_closed_scene");
    setup_yard_snapshot(run);
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    const std::string f2 = file_text(run, "yard.scene.json");
    *run.now += 5000;
    REQUIRE(run.call("history.restore", R"({"snapshot": "before"})").ok);
    const std::string restore_entry = run.entries().back().find("id")->as_string();
    const std::string f1 = file_text(run, "yard.scene.json");
    *run.now += 5000;
    REQUIRE(run.call("scene.new").ok);
    *run.now += 5000;

    const command::Reply reverted =
        run.session->call("history.revert", json::Object{{"id", restore_entry}, {"entry", true}});
    REQUIRE_MESSAGE(reverted.ok, reverted.message);
    CHECK(file_text(run, "yard.scene.json") == f2);
    const command::Reply undone = run.call("undo");
    REQUIRE_MESSAGE(undone.ok, undone.message);
    CHECK(file_text(run, "yard.scene.json") == f1);
}

TEST_CASE("a closed scene whose world edits and restore put it back differently is a conflict") {
    // A held change edits and saves the scene, then restores it: its world edits go back past the
    // restore, its file edit only to the save. Closed, the scene can't take both; open, it can.
    HistorySession run("restore_revert_closed_conflict");
    setup_yard_snapshot(run);
    run.recorder->hold("agent");
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    REQUIRE(run.call("history.restore", R"({"snapshot": "before"})").ok);
    run.recorder->release();
    const command::Reply log = run.call("history.log", R"({"limit": 1})");
    REQUIRE(log.ok);
    const std::string change = log.value.find("changes")->as_array()[0].find("id")->as_string();
    *run.now += 5000;
    REQUIRE(run.call("scene.new").ok);
    const std::string f1 = file_text(run, "yard.scene.json");
    *run.now += 5000;

    for (const bool dry_run : {true, false}) {
        CAPTURE(dry_run);
        json::Object params{{"id", change}};
        if (dry_run) {
            params["dry_run"] = true;
        }
        const command::Reply refused =
            run.session->call("history.revert", json::Value(std::move(params)));
        // A dry run answers with what the real one would; the real one fails with the conflicts.
        const json::Value* result = dry_run ? refused.value.find("result") : &refused.data;
        REQUIRE(result != nullptr);
        const json::Value* conflicts = result->find("conflicts");
        REQUIRE(conflicts != nullptr);
        bool named = false;
        for (const json::Value& conflict : conflicts->as_array()) {
            named = named || (json::string_at(conflict, "kind") == "scene" &&
                              json::string_at(conflict, "path") == "yard.scene.json");
        }
        CHECK(named);
        CHECK(file_text(run, "yard.scene.json") == f1);
    }

    REQUIRE(run.call("scene.open", R"({"path": "yard.scene.json"})").ok);
    const command::Reply reverted =
        run.session->call("history.revert", json::Object{{"id", change}});
    REQUIRE_MESSAGE(reverted.ok, reverted.message);
    CHECK(world_position(run, "crate") == parse("[10, 20]"));
}

TEST_CASE("history.diff compares two snapshots and a snapshot with now") {
    HistorySession run("diff_snapshots");
    REQUIRE(run.call("scene.new").ok);
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    write_text(run, "notes.txt", "one\ntwo\n");
    *run.now += 2000;
    REQUIRE(run.call("history.snapshot", R"({"label": "a", "frame": false})").ok);

    write_text(run, "b.txt", "new file\n");
    write_text(run, "notes.txt", "one\nchanged\n");
    *run.now += 3000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    *run.now += 2000;
    const command::Reply snap_b = run.call("history.snapshot", R"({"label": "b", "frame": false})");
    REQUIRE_MESSAGE(snap_b.ok, snap_b.message);

    const command::Reply diff = run.call("history.diff", R"({"from": "a", "to": "b"})");
    REQUIRE_MESSAGE(diff.ok, diff.message);
    CHECK(json::string_at(diff.value, "from") == snapshot_named(run, "a"));
    CHECK(json::string_at(diff.value, "to") == json::string_at(snap_b.value, "id"));
    const json::Value& files = files_of(diff.value);
    const json::Value* added = files.find("added");
    REQUIRE(added != nullptr);
    REQUIRE(added->as_array().size() == 1);
    CHECK(added->as_array()[0].as_string() == "b.txt");
    const json::Value* changed = files.find("changed");
    REQUIRE(changed != nullptr);
    REQUIRE(changed->as_array().size() == 1);
    CHECK(changed->as_array()[0] == parse(R"({"path": "notes.txt", "lines": "+1 -1"})"));
    const json::Value* counts = files.find("counts");
    REQUIRE(counts != nullptr);
    CHECK(at_key(counts, "added")->as_int() == 1);
    CHECK(at_key(counts, "removed")->as_int() == 0);
    CHECK(at_key(counts, "changed")->as_int() == 1);

    const json::Value* world = at_key(diff.value, "world");
    CHECK(json::string_at(*at_key(world, "from"), "scene") == "yard.scene.json");
    CHECK(json::string_at(*at_key(world, "to"), "scene") == "yard.scene.json");
    const json::Value* entities = at_key(world, "entities");
    const json::Value* changed_entities = at_key(entities, "changed");
    const json::Value* crate = at_key(changed_entities, "crate");
    CHECK(crate->find("Transform2D") != nullptr);

    std::filesystem::remove(run.root + "/b.txt");
    *run.now += 2000;
    const command::Reply now_diff = run.call("history.diff", R"({"from": "b"})");
    REQUIRE_MESSAGE(now_diff.ok, now_diff.message);
    CHECK(json::string_at(now_diff.value, "from") == json::string_at(snap_b.value, "id"));
    CHECK(json::string_at(now_diff.value, "to") == "now");
    const json::Value& now_files = files_of(now_diff.value);
    const json::Value* removed = now_files.find("removed");
    REQUIRE(removed != nullptr);
    REQUIRE(removed->as_array().size() == 1);
    CHECK(removed->as_array()[0].as_string() == "b.txt");
}

TEST_CASE("history.diff sums the entries between two entries") {
    HistorySession run("diff_entries");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [1, 0]}}})")
                .ok);
    *run.now += 5000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [2, 0]}}})")
                .ok);
    *run.now += 5000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [3, 0]}}})")
                .ok);
    *run.now += 5000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [3, 3.5]}}})")
                .ok);
    std::vector<std::string> moves;
    for (const json::Value& entry : run.entries()) {
        if (json::string_at(entry, "command") == "component.set") {
            moves.push_back(json::string_at(entry, "id"));
        }
    }
    REQUIRE(moves.size() == 3);

    const command::Reply summed =
        run.session->call("history.diff", json::Object{{"from", moves[0]}, {"to", moves[2]}});
    REQUIRE_MESSAGE(summed.ok, summed.message);
    CHECK(json::string_at(summed.value, "from").size() >= 8);
    CHECK(json::string_at(summed.value, "to").size() >= 8);
    CHECK(at_key(summed.value, "entries")->as_int() == 2);
    const json::Value* scenes = at_key(summed.value, "scenes");
    const json::Value* unsaved = at_key(scenes, "");
    const json::Value* changed = at_key(unsaved, "changed");
    const json::Value* crate = at_key(changed, "crate");
    const json::Value* transform = at_key(crate, "Transform2D");
    REQUIRE(transform->is_array());
    bool has_position = false;
    for (const json::Value& pointer : transform->as_array()) {
        has_position = has_position || (pointer.is_string() && pointer.as_string() == "/position");
    }
    CHECK(has_position);

    const command::Reply valued = run.session->call(
        "history.diff", json::Object{{"from", moves[0]}, {"to", moves[2]}, {"values", true}});
    REQUIRE_MESSAGE(valued.ok, valued.message);
    const json::Value* value_transform =
        at_key(at_key(at_key(at_key(valued.value, "scenes"), ""), "changed"), "crate");
    value_transform = at_key(value_transform, "Transform2D");
    const json::Value* span = at_key(value_transform, "/position");
    REQUIRE(span->is_array());
    REQUIRE(span->as_array().size() == 2);
    const json::Value& before = span->as_array()[0];
    const json::Value& after = span->as_array()[1];
    REQUIRE(before.is_array());
    REQUIRE(after.is_array());
    CHECK(before.as_array()[0].as_double() == 2.0);
    CHECK(after.as_array()[1].as_double() == 3.5);
}

TEST_CASE("history.diff refuses mixed kinds and reversed order") {
    HistorySession run("diff_refuses");
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    *run.now += 2000;
    REQUIRE(run.call("history.snapshot", R"({"label": "shot", "frame": false})").ok);
    *run.now += 5000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [1, 2]}}})")
                .ok);
    *run.now += 5000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [3, 4]}}})")
                .ok);
    std::vector<std::string> moves;
    for (const json::Value& entry : run.entries()) {
        if (json::string_at(entry, "command") == "component.set") {
            moves.push_back(json::string_at(entry, "id"));
        }
    }
    REQUIRE(moves.size() == 2);

    const command::Reply snapshot_first =
        run.session->call("history.diff", json::Object{{"from", "shot"}, {"to", moves[0]}});
    CHECK_FALSE(snapshot_first.ok);
    CHECK(snapshot_first.code == command::code::kInvalidArgument);
    REQUIRE(snapshot_first.data.find("path") != nullptr);
    CHECK(snapshot_first.data.find("path")->as_string() == "/to");
    CHECK(snapshot_first.message.find(
              "compare a snapshot with a snapshot, or an entry with an entry") !=
          std::string::npos);

    const command::Reply entry_first =
        run.session->call("history.diff", json::Object{{"from", moves[0]}, {"to", "shot"}});
    CHECK_FALSE(entry_first.ok);
    CHECK(entry_first.code == command::code::kInvalidArgument);
    REQUIRE(entry_first.data.find("path") != nullptr);
    CHECK(entry_first.data.find("path")->as_string() == "/to");
    CHECK(
        entry_first.message.find("compare a snapshot with a snapshot, or an entry with an entry") !=
        std::string::npos);

    const command::Reply reversed =
        run.session->call("history.diff", json::Object{{"from", moves[1]}, {"to", moves[0]}});
    CHECK_FALSE(reversed.ok);
    CHECK(reversed.code == command::code::kInvalidArgument);
    REQUIRE(reversed.data.find("path") != nullptr);
    CHECK(reversed.data.find("path")->as_string() == "/to");
}

TEST_CASE("work.compare's line counts are unchanged") {
    CHECK(history::line_counts("a\nb\n", "a\nc\nd\n") == std::pair<std::size_t, std::size_t>{2, 1});
}

TEST_CASE("history.diff cancels entities created and destroyed inside the range") {
    {
        HistorySession run("diff_net_temp");
        REQUIRE(run.call("entity.create",
                         R"({"id": "keep", "components": {"Transform2D": {"position": [1, 0]}}})")
                    .ok);
        const std::string first = last_entry_id(run);
        *run.now += 5000;
        REQUIRE(run.call("entity.create", R"({"id": "temp"})").ok);
        *run.now += 5000;
        REQUIRE(run.call("entity.destroy", R"({"id": "temp"})").ok);
        *run.now += 5000;
        REQUIRE(run.call("component.set",
                         R"({"id": "keep", "components": {"Transform2D": {"position": [2, 0]}}})")
                    .ok);
        const std::string last = last_entry_id(run);
        const command::Reply diff =
            run.session->call("history.diff", json::Object{{"from", first}, {"to", last}});
        REQUIRE_MESSAGE(diff.ok, diff.message);
        CHECK(json::write(diff.value, json::Style::Compact).find("temp") == std::string::npos);
        const json::Value* unsaved = at_key(at_key(diff.value, "scenes"), "");
        const json::Value* changed = at_key(unsaved, "changed");
        CHECK(changed->find("keep") != nullptr);
    }
    {
        HistorySession run("diff_net_recreate_same");
        REQUIRE(run.call("entity.create",
                         R"({"id": "keep", "components": {"Transform2D": {"position": [1, 0]}}})")
                    .ok);
        const std::string first = last_entry_id(run);
        *run.now += 5000;
        REQUIRE(run.call("entity.destroy", R"({"id": "keep"})").ok);
        *run.now += 5000;
        REQUIRE(run.call("entity.create",
                         R"({"id": "keep", "components": {"Transform2D": {"position": [1, 0]}}})")
                    .ok);
        const std::string last = last_entry_id(run);
        const command::Reply diff =
            run.session->call("history.diff", json::Object{{"from", first}, {"to", last}});
        REQUIRE_MESSAGE(diff.ok, diff.message);
        CHECK(json::write(diff.value, json::Style::Compact).find("keep") == std::string::npos);
    }
    {
        HistorySession run("diff_net_set_recreate_old");
        REQUIRE(run.call("entity.create",
                         R"({"id": "keep", "components": {"Transform2D": {"position": [1, 0]}}})")
                    .ok);
        const std::string first = last_entry_id(run);
        *run.now += 5000;
        REQUIRE(run.call("component.set",
                         R"({"id": "keep", "components": {"Transform2D": {"position": [2, 0]}}})")
                    .ok);
        *run.now += 5000;
        REQUIRE(run.call("entity.destroy", R"({"id": "keep"})").ok);
        *run.now += 5000;
        REQUIRE(run.call("entity.create",
                         R"({"id": "keep", "components": {"Transform2D": {"position": [1, 0]}}})")
                    .ok);
        const std::string last = last_entry_id(run);
        const command::Reply diff =
            run.session->call("history.diff", json::Object{{"from", first}, {"to", last}});
        REQUIRE_MESSAGE(diff.ok, diff.message);
        CHECK(json::write(diff.value, json::Style::Compact).find("keep") == std::string::npos);
    }
    {
        HistorySession run("diff_net_recreate_new");
        REQUIRE(run.call("entity.create",
                         R"({"id": "keep", "components": {"Transform2D": {"position": [1, 0]}}})")
                    .ok);
        const std::string first = last_entry_id(run);
        *run.now += 5000;
        REQUIRE(run.call("entity.destroy", R"({"id": "keep"})").ok);
        *run.now += 5000;
        REQUIRE(run.call("entity.create",
                         R"({"id": "keep", "components": {"Transform2D": {"position": [5, 0]}}})")
                    .ok);
        const std::string last = last_entry_id(run);
        const command::Reply diff =
            run.session->call("history.diff", json::Object{{"from", first}, {"to", last}});
        REQUIRE_MESSAGE(diff.ok, diff.message);
        const json::Value* transform =
            at_key(at_key(at_key(at_key(diff.value, "scenes"), ""), "changed"), "keep");
        transform = at_key(transform, "Transform2D");
        REQUIRE(transform->is_array());
        REQUIRE(transform->as_array().size() == 1);
        CHECK(transform->as_array()[0].as_string() == "/position");
        const command::Reply valued = run.session->call(
            "history.diff", json::Object{{"from", first}, {"to", last}, {"values", true}});
        REQUIRE_MESSAGE(valued.ok, valued.message);
        const json::Value* valued_keep =
            at_key(at_key(at_key(at_key(valued.value, "scenes"), ""), "changed"), "keep");
        const json::Value* valued_transform = at_key(valued_keep, "Transform2D");
        const json::Value* span = at_key(valued_transform, "/position");
        REQUIRE(span->is_array());
        REQUIRE(span->as_array().size() == 2);
        REQUIRE(span->as_array()[0].is_array());
        REQUIRE(span->as_array()[1].is_array());
        CHECK(span->as_array()[0].as_array()[0].as_double() == 1.0);
        CHECK(span->as_array()[1].as_array()[0].as_double() == 5.0);
    }
}

TEST_CASE("history.diff cancels a component added and removed inside the range") {
    HistorySession run("diff_component_cancel");
    REQUIRE(run.call("entity.create",
                     R"({"id": "box", "components": {"Transform2D": {"position": [1, 0]}}})")
                .ok);
    const std::string first = last_entry_id(run);
    *run.now += 5000;
    REQUIRE(
        run.call("component.set", R"({"id": "box", "components": {"Label": {"text": "a"}}})").ok);
    *run.now += 5000;
    REQUIRE(
        run.call("component.set", R"({"id": "box", "components": {"Label": {"text": "b"}}})").ok);
    *run.now += 5000;
    REQUIRE(run.call("component.remove", R"({"id": "box", "components": ["Label"]})").ok);
    const std::string last = last_entry_id(run);
    const command::Reply diff =
        run.session->call("history.diff", json::Object{{"from", first}, {"to", last}});
    REQUIRE_MESSAGE(diff.ok, diff.message);
    CHECK(json::write(diff.value, json::Style::Compact).find("box") == std::string::npos);
}

TEST_CASE("history.diff reports a component added inside the range at the empty pointer") {
    HistorySession run("diff_component_added");
    REQUIRE(run.call("entity.create",
                     R"({"id": "box", "components": {"Transform2D": {"position": [1, 0]}}})")
                .ok);
    const std::string first = last_entry_id(run);
    *run.now += 5000;
    REQUIRE(
        run.call("component.set", R"({"id": "box", "components": {"Label": {"text": "a"}}})").ok);
    *run.now += 5000;
    REQUIRE(
        run.call("component.set", R"({"id": "box", "components": {"Label": {"text": "b"}}})").ok);
    const std::string last = last_entry_id(run);
    const command::Reply diff =
        run.session->call("history.diff", json::Object{{"from", first}, {"to", last}});
    REQUIRE_MESSAGE(diff.ok, diff.message);
    const json::Value* label =
        at_key(at_key(at_key(at_key(diff.value, "scenes"), ""), "changed"), "box");
    label = at_key(label, "Label");
    REQUIRE(label->is_array());
    REQUIRE(label->as_array().size() == 1);
    CHECK(label->as_array()[0].as_string().empty());

    const command::Reply valued = run.session->call(
        "history.diff", json::Object{{"from", first}, {"to", last}, {"values", true}});
    REQUIRE_MESSAGE(valued.ok, valued.message);
    const json::Value* valued_label =
        at_key(at_key(at_key(at_key(valued.value, "scenes"), ""), "changed"), "box");
    valued_label = at_key(valued_label, "Label");
    const json::Value* span = at_key(valued_label, "");
    REQUIRE(span->is_array());
    REQUIRE(span->as_array().size() == 2);
    CHECK(span->as_array()[0].is_null());
    CHECK(span->as_array()[1] == parse(R"({"text": "b"})"));
    CHECK(valued_label->as_object().size() == 1);
}

TEST_CASE("history.diff reports a component removed inside the range at the empty pointer") {
    HistorySession run("diff_component_removed");
    REQUIRE(
        run.call(
               "entity.create",
               R"({"id": "box", "components": {"Transform2D": {"position": [1, 0]}, "Label": {"text": "a"}}})")
            .ok);
    const std::string first = last_entry_id(run);
    *run.now += 5000;
    REQUIRE(
        run.call("component.set", R"({"id": "box", "components": {"Label": {"text": "b"}}})").ok);
    *run.now += 5000;
    REQUIRE(run.call("component.remove", R"({"id": "box", "components": ["Label"]})").ok);
    const std::string last = last_entry_id(run);
    const command::Reply diff =
        run.session->call("history.diff", json::Object{{"from", first}, {"to", last}});
    REQUIRE_MESSAGE(diff.ok, diff.message);
    const json::Value* box =
        at_key(at_key(at_key(at_key(diff.value, "scenes"), ""), "changed"), "box");
    const json::Value* label = at_key(box, "Label");
    REQUIRE(label->is_array());
    REQUIRE(label->as_array().size() == 1);
    CHECK(label->as_array()[0].as_string().empty());

    const command::Reply valued = run.session->call(
        "history.diff", json::Object{{"from", first}, {"to", last}, {"values", true}});
    REQUIRE_MESSAGE(valued.ok, valued.message);
    const json::Value* valued_box =
        at_key(at_key(at_key(at_key(valued.value, "scenes"), ""), "changed"), "box");
    const json::Value* valued_label = at_key(valued_box, "Label");
    const json::Value* span = at_key(valued_label, "");
    REQUIRE(span->is_array());
    REQUIRE(span->as_array().size() == 2);
    CHECK(span->as_array()[0] == parse(R"({"text": "a"})"));
    CHECK(span->as_array()[1].is_null());
    CHECK(valued_label->as_object().size() == 1);
}

TEST_CASE("history.diff reports a component removed by destroy and re-create without it") {
    HistorySession run("diff_recreate_without_component");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Sprite2D": {"texture": "a.png"}}})")
                .ok);
    const std::string first = last_entry_id(run);
    *run.now += 5000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Sprite2D": {"texture": "b.png"}}})")
                .ok);
    *run.now += 5000;
    REQUIRE(run.call("entity.destroy", R"({"id": "crate"})").ok);
    *run.now += 5000;
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    const std::string last = last_entry_id(run);
    const command::Reply diff =
        run.session->call("history.diff", json::Object{{"from", first}, {"to", last}});
    REQUIRE_MESSAGE(diff.ok, diff.message);
    const json::Value* crate =
        at_key(at_key(at_key(at_key(diff.value, "scenes"), ""), "changed"), "crate");
    const json::Value* sprite = at_key(crate, "Sprite2D");
    REQUIRE(sprite->is_array());
    REQUIRE(sprite->as_array().size() == 1);
    CHECK(sprite->as_array()[0].as_string().empty());
    CHECK(crate->as_object().size() == 1);

    const command::Reply valued = run.session->call(
        "history.diff", json::Object{{"from", first}, {"to", last}, {"values", true}});
    REQUIRE_MESSAGE(valued.ok, valued.message);
    const json::Value* valued_crate =
        at_key(at_key(at_key(at_key(valued.value, "scenes"), ""), "changed"), "crate");
    const json::Value* valued_sprite = at_key(valued_crate, "Sprite2D");
    const json::Value* span = at_key(valued_sprite, "");
    REQUIRE(span->is_array());
    REQUIRE(span->as_array().size() == 2);
    CHECK(span->as_array()[0] == parse(R"({"texture": "a.png"})"));
    CHECK(span->as_array()[1].is_null());
    CHECK(valued_sprite->as_object().size() == 1);
}

TEST_CASE("history.diff patches keys inside a component the history stored as an object") {
    // A component over 4 KiB added or removed whole is stored as an $object reference; a field
    // set back to its default afterwards removes a key inside it.
    const std::string big(5000, 'x');
    HistorySession run("diff_stored_component");
    REQUIRE(run.session
                ->call("entity.create",
                       json::Object{{"id", "ui"},
                                    {"components",
                                     json::Object{{"Label", json::Object{{"text", big},
                                                                         {"uppercase", true}}}}}})
                .ok);
    const std::string first = last_entry_id(run);
    *run.now += 5000;
    REQUIRE(run.call("component.remove", R"({"id": "ui", "components": ["Label"]})").ok);
    *run.now += 5000;
    REQUIRE(run.session
                ->call("component.set",
                       json::Object{{"id", "ui"},
                                    {"components",
                                     json::Object{{"Label", json::Object{{"text", big},
                                                                         {"uppercase", true}}}}}})
                .ok);
    *run.now += 5000;
    REQUIRE(run.session
                ->call("component.set",
                       json::Object{{"id", "ui"},
                                    {"components",
                                     json::Object{{"Label", json::Object{{"text", big},
                                                                         {"uppercase", false}}}}}})
                .ok);
    const std::string last = last_entry_id(run);

    const command::Reply diff =
        run.session->call("history.diff", json::Object{{"from", first}, {"to", last}});
    REQUIRE_MESSAGE(diff.ok, diff.message);
    const json::Value* label =
        at_key(at_key(at_key(at_key(at_key(diff.value, "scenes"), ""), "changed"), "ui"), "Label");
    CHECK(*label == parse(R"(["/uppercase"])"));

    const command::Reply valued = run.session->call(
        "history.diff", json::Object{{"from", first}, {"to", last}, {"values", true}});
    REQUIRE_MESSAGE(valued.ok, valued.message);
    const json::Value* span =
        at_key(at_key(at_key(at_key(at_key(at_key(valued.value, "scenes"), ""), "changed"), "ui"),
                      "Label"),
               "/uppercase");
    CHECK(*span == parse("[true, null]"));
}

TEST_CASE("history.diff nets a key added inside a stored component that is removed and re-added") {
    const std::string big(5000, 'x');
    HistorySession run("diff_stored_component_cancels");
    REQUIRE(run.session
                ->call("entity.create",
                       json::Object{
                           {"id", "ui"},
                           {"components", json::Object{{"Transform2D", json::Object{}},
                                                       {"Label", json::Object{{"text", big}}}}}})
                .ok);
    const std::string first = last_entry_id(run);
    *run.now += 5000;
    REQUIRE(run.session
                ->call("component.set",
                       json::Object{{"id", "ui"},
                                    {"components",
                                     json::Object{{"Label", json::Object{{"text", big},
                                                                         {"uppercase", true}}}}}})
                .ok);
    *run.now += 5000;
    REQUIRE(run.call("component.remove", R"({"id": "ui", "components": ["Label"]})").ok);
    *run.now += 5000;
    REQUIRE(run.session
                ->call("component.set",
                       json::Object{
                           {"id", "ui"},
                           {"components", json::Object{{"Label", json::Object{{"text", big}}}}}})
                .ok);
    const std::string last = last_entry_id(run);

    const command::Reply diff =
        run.session->call("history.diff", json::Object{{"from", first}, {"to", last}});
    REQUIRE_MESSAGE(diff.ok, diff.message);
    // Nothing changed, so the unsaved world's scene isn't listed at all.
    CHECK(at_key(diff.value, "scenes")->find("") == nullptr);
}

TEST_CASE("history.diff lists no entity keys for an entity that has none") {
    // An unsaved world's crate is edited, the world is thrown away, and a crate is made again.
    HistorySession run("diff_no_entity_keys");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [1, 0]}}})")
                .ok);
    const std::string first = last_entry_id(run);
    *run.now += 5000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [2, 0]}}})")
                .ok);
    *run.now += 5000;
    REQUIRE(run.call("scene.new").ok);
    *run.now += 5000;
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [3, 0]}}})")
                .ok);
    const std::string last = last_entry_id(run);

    const command::Reply diff =
        run.session->call("history.diff", json::Object{{"from", first}, {"to", last}});
    REQUIRE_MESSAGE(diff.ok, diff.message);
    const json::Value* crate =
        at_key(at_key(at_key(at_key(diff.value, "scenes"), ""), "changed"), "crate");
    CHECK(crate->find("$entity") == nullptr);
    CHECK(crate->find("Transform2D") != nullptr);
}

TEST_CASE("history.diff reports a missing removed form as missing") {
    HistorySession run("diff_missing_form");
    const std::string big(5000, 'a');
    const command::Reply created = run.session->call(
        "entity.create",
        json::Object{{"id", "sign"},
                     {"components", json::Object{{"Label", json::Object{{"text", big}}}}}});
    REQUIRE_MESSAGE(created.ok, created.message);
    const std::string first = last_entry_id(run);
    *run.now += 5000;
    REQUIRE(run.call("entity.destroy", R"({"id": "sign"})").ok);
    const json::Value destroyed = run.entries().back();
    const json::Value* removed_ref =
        at_key(at_key(at_key(at_key(destroyed, "world"), "removed"), "sign"), "$object");
    const std::string hash = removed_ref->as_string();
    REQUIRE(hash.size() == 64);
    *run.now += 5000;
    REQUIRE(
        run.call("entity.create", R"({"id": "sign", "components": {"Label": {"text": "small"}}})")
            .ok);
    const std::string last = last_entry_id(run);
    const std::string objects = run.recorder->store().dir() + "/objects/";
    REQUIRE(std::filesystem::remove(objects + hash.substr(0, 2) + "/" + hash.substr(2)));
    const command::Reply diff =
        run.session->call("history.diff", json::Object{{"from", first}, {"to", last}});
    REQUIRE_MESSAGE(diff.ok, diff.message);
    const json::Value* sign =
        at_key(at_key(at_key(at_key(diff.value, "scenes"), ""), "changed"), "sign");
    CHECK(*sign == parse(R"({"missing": ")" + hash + R"("})"));
}

TEST_CASE("history.diff reports a snapshot component added on one side at the empty pointer") {
    {
        HistorySession run("diff_snapshot_added_default");
        REQUIRE(run.call("scene.new").ok);
        REQUIRE(run.call("entity.create", R"({"id": "anchor"})").ok);
        *run.now += 2000;
        REQUIRE(run.call("history.snapshot", R"({"label": "a", "frame": false})").ok);
        *run.now += 2000;
        REQUIRE(run.call("component.set", R"({"id": "anchor", "components": {"Label": {}}})").ok);
        *run.now += 2000;
        REQUIRE(run.call("history.snapshot", R"({"label": "b", "frame": false})").ok);
        const command::Reply diff = run.call("history.diff", R"({"from": "a", "to": "b"})");
        REQUIRE_MESSAGE(diff.ok, diff.message);
        const json::Value* anchor =
            at_key(at_key(at_key(at_key(diff.value, "world"), "entities"), "changed"), "anchor");
        CHECK(*at_key(anchor, "Label") == parse(R"([""])"));
    }
    {
        HistorySession run("diff_snapshot_added_fields");
        REQUIRE(run.call("scene.new").ok);
        REQUIRE(run.call("entity.create", R"({"id": "anchor"})").ok);
        *run.now += 2000;
        REQUIRE(run.call("history.snapshot", R"({"label": "a", "frame": false})").ok);
        *run.now += 2000;
        REQUIRE(run.call("component.set",
                         R"({"id": "anchor", "components": {"Label": {"text": "hello"}}})")
                    .ok);
        *run.now += 2000;
        REQUIRE(run.call("history.snapshot", R"({"label": "b", "frame": false})").ok);
        const command::Reply diff = run.call("history.diff", R"({"from": "a", "to": "b"})");
        REQUIRE_MESSAGE(diff.ok, diff.message);
        const json::Value* anchor =
            at_key(at_key(at_key(at_key(diff.value, "world"), "entities"), "changed"), "anchor");
        CHECK(*at_key(anchor, "Label") == parse(R"([""])"));
    }
}

TEST_CASE("history.diff caps added and removed entities and counts scenes") {
    {
        HistorySession run("diff_caps_added");
        REQUIRE(run.call("scene.new").ok);
        REQUIRE(run.call("entity.create", R"({"id": "anchor"})").ok);
        const std::string first = last_entry_id(run);
        *run.now += 5000;
        json::Array creates;
        for (int i = 0; i < 150; ++i) {
            creates.emplace_back(json::Object{
                {"command", "entity.create"},
                {"params", json::Object{{"id", "e" + std::to_string(i)}}},
            });
        }
        const command::Reply batch =
            run.session->call("batch", json::Object{{"commands", creates}});
        REQUIRE_MESSAGE(batch.ok, batch.message);
        const std::string last = last_entry_id(run);
        const command::Reply diff =
            run.session->call("history.diff", json::Object{{"from", first}, {"to", last}});
        REQUIRE_MESSAGE(diff.ok, diff.message);
        const json::Value* unsaved = at_key(at_key(diff.value, "scenes"), "");
        const json::Value* added = at_key(unsaved, "added");
        REQUIRE(added->as_array().size() == 100);
        const json::Value* counts = at_key(unsaved, "counts");
        CHECK(at_key(counts, "added")->as_int() == 150);
        CHECK(at_key(counts, "removed")->as_int() == 0);
        CHECK(at_key(counts, "changed")->as_int() == 0);
    }
    {
        HistorySession run("diff_caps_removed");
        REQUIRE(run.call("scene.new").ok);
        REQUIRE(run.call("entity.create", R"({"id": "anchor"})").ok);
        json::Array creates;
        for (int i = 0; i < 150; ++i) {
            creates.emplace_back(json::Object{
                {"command", "entity.create"},
                {"params", json::Object{{"id", "e" + std::to_string(i)}}},
            });
        }
        const command::Reply created =
            run.session->call("batch", json::Object{{"commands", creates}});
        REQUIRE_MESSAGE(created.ok, created.message);
        const std::string first = last_entry_id(run);
        *run.now += 5000;
        json::Array destroys;
        for (int i = 0; i < 150; ++i) {
            destroys.emplace_back(json::Object{
                {"command", "entity.destroy"},
                {"params", json::Object{{"id", "e" + std::to_string(i)}}},
            });
        }
        const command::Reply destroyed =
            run.session->call("batch", json::Object{{"commands", destroys}});
        REQUIRE_MESSAGE(destroyed.ok, destroyed.message);
        const std::string last = last_entry_id(run);
        const command::Reply diff =
            run.session->call("history.diff", json::Object{{"from", first}, {"to", last}});
        REQUIRE_MESSAGE(diff.ok, diff.message);
        const json::Value* unsaved = at_key(at_key(diff.value, "scenes"), "");
        const json::Value* removed = at_key(unsaved, "removed");
        REQUIRE(removed->as_array().size() == 100);
        const json::Value* counts = at_key(unsaved, "counts");
        CHECK(at_key(counts, "added")->as_int() == 0);
        CHECK(at_key(counts, "removed")->as_int() == 150);
        CHECK(at_key(counts, "changed")->as_int() == 0);
    }
    {
        HistorySession run("diff_scene_count");
        REQUIRE(run.call("scene.new").ok);
        REQUIRE(run.call("entity.create", R"({"id": "anchor"})").ok);
        const std::string first = last_entry_id(run);
        REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
        *run.now += 5000;
        REQUIRE(run.call("entity.create", R"({"id": "saved_one"})").ok);
        *run.now += 5000;
        REQUIRE(run.call("scene.new").ok);
        *run.now += 5000;
        REQUIRE(run.call("entity.create", R"({"id": "unsaved_one"})").ok);
        const std::string last = last_entry_id(run);
        const command::Reply diff =
            run.session->call("history.diff", json::Object{{"from", first}, {"to", last}});
        REQUIRE_MESSAGE(diff.ok, diff.message);
        CHECK(at_key(diff.value, "scene_count")->as_int() == 2);
        const json::Value* scenes = at_key(diff.value, "scenes");
        CHECK(scenes->as_object().size() == 2);
        CHECK(scenes->find("yard.scene.json") != nullptr);
        CHECK(scenes->find("") != nullptr);
    }
}

TEST_CASE("history.diff sums files over an entry range") {
    HistorySession run("diff_files_range");
    add_write_command(run);
    add_remove_command(run);
    REQUIRE(run.call("test.write", R"({"path": "notes.txt", "text": "one\ntwo\n"})").ok);
    *run.now += 5000;
    REQUIRE(run.call("entity.create", R"({"id": "anchor"})").ok);
    const std::string first = last_entry_id(run);
    *run.now += 5000;
    REQUIRE(run.call("test.write", R"({"path": "notes.txt", "text": "one\nchanged\n"})").ok);
    *run.now += 5000;
    REQUIRE(run.call("test.write", R"({"path": "temp.txt", "text": "gone\n"})").ok);
    *run.now += 5000;
    REQUIRE(run.call("test.remove", R"({"path": "temp.txt"})").ok);
    *run.now += 5000;
    REQUIRE(run.call("test.write", R"({"path": "notes.txt", "text": "one\nchanged\nthree\n"})").ok);
    const std::string last = last_entry_id(run);
    const command::Reply diff =
        run.session->call("history.diff", json::Object{{"from", first}, {"to", last}});
    REQUIRE_MESSAGE(diff.ok, diff.message);
    const json::Value& files = files_of(diff.value);
    const json::Value* added = files.find("added");
    if (added != nullptr) {
        REQUIRE(added->is_array());
        CHECK(added->as_array().empty());
    }
    const json::Value* removed = files.find("removed");
    if (removed != nullptr) {
        REQUIRE(removed->is_array());
        CHECK(removed->as_array().empty());
    }
    const json::Value* changed = files.find("changed");
    REQUIRE(changed != nullptr);
    REQUIRE(changed->as_array().size() == 1);
    CHECK(changed->as_array()[0] == parse(R"({"path": "notes.txt", "lines": "+2 -1"})"));
    CHECK(at_key(at_key(&files, "counts"), "changed")->as_int() == 1);
    CHECK(json::write(diff.value, json::Style::Compact).find("temp.txt") == std::string::npos);

    const command::Reply newest = run.session->call("history.diff", json::Object{{"from", first}});
    REQUIRE_MESSAGE(newest.ok, newest.message);
    CHECK(newest.value.find("entries")->as_int() == 4);
    CHECK(last.starts_with(json::string_at(newest.value, "to")));
    const json::Value* newest_changed = files_of(newest.value).find("changed");
    REQUIRE(newest_changed != nullptr);
    REQUIRE(newest_changed->as_array().size() == 1);
    CHECK(newest_changed->as_array()[0] == parse(R"({"path": "notes.txt", "lines": "+2 -1"})"));
}

TEST_CASE("history.diff accepts now for snapshots and refuses it for entries") {
    HistorySession run("diff_to_now");
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    *run.now += 2000;
    const command::Reply snap =
        run.call("history.snapshot", R"({"label": "shot", "frame": false})");
    REQUIRE_MESSAGE(snap.ok, snap.message);
    const std::string entry = last_entry_id(run);
    *run.now += 5000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [1, 2]}}})")
                .ok);
    const command::Reply diff = run.call("history.diff", R"({"from": "shot", "to": "now"})");
    REQUIRE_MESSAGE(diff.ok, diff.message);
    CHECK(json::string_at(diff.value, "to") == "now");
    CHECK(diff.value.find("world") != nullptr);
    const command::Reply entries =
        run.session->call("history.diff", json::Object{{"from", entry}, {"to", "now"}});
    CHECK_FALSE(entries.ok);
    CHECK(entries.code == command::code::kInvalidArgument);
    REQUIRE(entries.data.find("path") != nullptr);
    CHECK(entries.data.find("path")->as_string() == "/to");
}

TEST_CASE("history.diff resolves start and labels and rejects unknown names") {
    HistorySession run("diff_names");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [1, 0]}}})")
                .ok);
    *run.now += 2000;
    const command::Reply snap =
        run.call("history.snapshot", R"({"label": "after crate", "frame": false})");
    REQUIRE_MESSAGE(snap.ok, snap.message);
    const std::string snap_short = json::string_at(snap.value, "id");
    *run.now += 5000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [2, 0]}}})")
                .ok);
    const command::Reply from_start =
        run.session->call("history.diff", json::Object{{"from", "start"}, {"to", "after crate"}});
    REQUIRE_MESSAGE(from_start.ok, from_start.message);
    CHECK(json::string_at(from_start.value, "to") == snap_short);
    CHECK(from_start.value.find("files") != nullptr);
    const command::Reply from_label =
        run.session->call("history.diff", json::Object{{"from", "after crate"}});
    REQUIRE_MESSAGE(from_label.ok, from_label.message);
    CHECK(json::string_at(from_label.value, "from") == snap_short);
    CHECK(json::string_at(from_label.value, "to") == "now");

    const command::Reply beef = run.call("history.diff", R"({"from": "beef"})");
    CHECK_FALSE(beef.ok);
    CHECK(beef.code == command::code::kNotFound);
    REQUIRE(beef.data.find("path") != nullptr);
    CHECK(beef.data.find("path")->as_string() == "/from");
    CHECK(beef.message.find(R"(no snapshot, change or entry is named or numbered "beef")") !=
          std::string::npos);
    const command::Reply typo = run.call("history.diff", R"({"from": "after crat"})");
    CHECK_FALSE(typo.ok);
    CHECK(typo.code == command::code::kNotFound);
    CHECK(typo.message.find(R"(no snapshot, change or entry is named or numbered "after crat")") !=
          std::string::npos);
    CHECK(typo.message.find(R"(did you mean "after crate"?)") != std::string::npos);
}

TEST_CASE("history.diff caps lists and reports counts") {
    HistorySession run("diff_caps");
    REQUIRE(run.call("scene.new").ok);
    REQUIRE(run.call("entity.create", R"({"id": "anchor"})").ok);
    *run.now += 2000;
    const command::Reply before =
        run.call("history.snapshot", R"({"label": "before", "frame": false})");
    REQUIRE_MESSAGE(before.ok, before.message);
    const std::string before_short = json::string_at(before.value, "id");
    *run.now += 5000;

    json::Array creates;
    for (int i = 0; i < 150; ++i) {
        const std::string id = "e" + std::to_string(i);
        const std::int64_t x = static_cast<std::int64_t>(i);
        creates.emplace_back(json::Object{
            {"command", "entity.create"},
            {"params",
             json::Object{
                 {"id", id},
                 {"components",
                  json::Object{{"Transform2D", json::Object{{"position", json::Array{x, 0}}}}}}}},
        });
    }
    const command::Reply first_batch =
        run.session->call("batch", json::Object{{"commands", creates}});
    REQUIRE_MESSAGE(first_batch.ok, first_batch.message);
    const std::string first_id = last_entry_id(run);
    *run.now += 5000;

    json::Array moves;
    for (int i = 0; i < 150; ++i) {
        const std::string id = "e" + std::to_string(i);
        const std::int64_t x = static_cast<std::int64_t>(i);
        moves.emplace_back(json::Object{
            {"command", "component.set"},
            {"params",
             json::Object{
                 {"id", id},
                 {"components",
                  json::Object{{"Transform2D", json::Object{{"position", json::Array{x, 1}}}}}}}},
        });
    }
    const command::Reply second_batch =
        run.session->call("batch", json::Object{{"commands", moves}});
    REQUIRE_MESSAGE(second_batch.ok, second_batch.message);
    const std::string second_id = last_entry_id(run);

    const command::Reply entries =
        run.session->call("history.diff", json::Object{{"from", first_id}, {"to", second_id}});
    REQUIRE_MESSAGE(entries.ok, entries.message);
    CHECK(at_key(entries.value, "entries")->as_int() == 1);
    const json::Value* unsaved = at_key(at_key(entries.value, "scenes"), "");
    const json::Value* counts = at_key(unsaved, "counts");
    CHECK(at_key(counts, "changed")->as_int() == 150);
    const json::Value* changed = at_key(unsaved, "changed");
    CHECK(changed->as_object().size() == 100);

    const command::Reply snapshot_diff =
        run.session->call("history.diff", json::Object{{"from", before_short}});
    REQUIRE_MESSAGE(snapshot_diff.ok, snapshot_diff.message);
    const json::Value* world = at_key(snapshot_diff.value, "world");
    const json::Value* entities = at_key(world, "entities");
    const json::Value* added = at_key(entities, "added");
    CHECK(added->as_array().size() == 100);
    const json::Value* entity_counts = at_key(entities, "counts");
    CHECK(at_key(entity_counts, "added")->as_int() == 150);
    CHECK(at_key(entity_counts, "changed")->as_int() == 0);
}

TEST_CASE("history.diff reports no files for a dropped world") {
    HistorySession run("diff_dropped");
    REQUIRE(run.call("scene.new").ok);
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    *run.now += 2000;
    REQUIRE(run.call("scene.new").ok);
    *run.now += 2000;
    const std::string dropped = snapshot_named(run, "dropped: unsaved world");
    const command::Reply diff = run.session->call("history.diff", json::Object{{"from", dropped}});
    REQUIRE_MESSAGE(diff.ok, diff.message);
    const json::Value* files = diff.value.find("files");
    REQUIRE(files != nullptr);
    CHECK(files->is_null());
    const json::Value* world = at_key(diff.value, "world");
    const json::Value* from_world = at_key(world, "from");
    CHECK(from_world->is_object());
}

TEST_CASE("history.diff names binary and too_large changed files") {
    HistorySession run("diff_binary");
    REQUIRE(run.call("scene.new").ok);
    REQUIRE(platform::write_file(run.root + "/blob.bin", std::string("a\0b", 3)).ok());
    const std::string big_before(std::size_t{300} * 1024, 'x');
    REQUIRE(platform::write_file(run.root + "/big.txt", big_before).ok());
    *run.now += 2000;
    const command::Reply snap_a = run.call("history.snapshot", R"({"label": "a", "frame": false})");
    REQUIRE_MESSAGE(snap_a.ok, snap_a.message);
    REQUIRE(platform::write_file(run.root + "/blob.bin", std::string("c\0d", 3)).ok());
    REQUIRE(platform::write_file(run.root + "/big.txt", big_before + "y").ok());
    *run.now += 2000;
    const command::Reply snap_b = run.call("history.snapshot", R"({"label": "b", "frame": false})");
    REQUIRE_MESSAGE(snap_b.ok, snap_b.message);
    const command::Reply diff = run.call("history.diff", R"({"from": "a", "to": "b"})");
    REQUIRE_MESSAGE(diff.ok, diff.message);
    const json::Value& files = files_of(diff.value);
    const json::Value* changed = files.find("changed");
    REQUIRE(changed != nullptr);
    REQUIRE(changed->as_array().size() == 2);
    CHECK(changed->as_array()[0] == parse(R"({"path": "big.txt", "lines": "too_large"})"));
    CHECK(changed->as_array()[1] == parse(R"({"path": "blob.bin", "lines": "binary"})"));
}

TEST_CASE("history.diff reports missing objects instead of failing") {
    HistorySession run("diff_missing_object");
    add_write_command(run);
    REQUIRE(run.call("scene.new").ok);
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [1, 0]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    REQUIRE(run.call("test.write", R"({"path": "notes.txt", "text": "first\n"})").ok);
    *run.now += 2000;
    const command::Reply snap_a = run.call("history.snapshot", R"({"label": "a", "frame": false})");
    REQUIRE_MESSAGE(snap_a.ok, snap_a.message);
    const std::string a_id = json::string_at(snap_a.value, "id");
    const json::Value manifest_a = manifest_of(run, a_id);
    const std::string notes_hash = at_key(at_key(manifest_a, "files"), "notes.txt")->as_string();
    const std::string world_hash = at_key(at_key(manifest_a, "world"), "object")->as_string();
    *run.now += 5000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [2, 0]}}})")
                .ok);
    REQUIRE(run.call("test.write", R"({"path": "notes.txt", "text": "second\n"})").ok);
    *run.now += 2000;
    const command::Reply snap_b = run.call("history.snapshot", R"({"label": "b", "frame": false})");
    REQUIRE_MESSAGE(snap_b.ok, snap_b.message);

    const std::string objects = run.recorder->store().dir() + "/objects/";
    REQUIRE(
        std::filesystem::remove(objects + notes_hash.substr(0, 2) + "/" + notes_hash.substr(2)));
    REQUIRE(
        std::filesystem::remove(objects + world_hash.substr(0, 2) + "/" + world_hash.substr(2)));
    const command::Reply diff = run.call("history.diff", R"({"from": "a", "to": "b"})");
    REQUIRE_MESSAGE(diff.ok, diff.message);
    const json::Value& files = files_of(diff.value);
    const json::Value* changed = files.find("changed");
    REQUIRE(changed != nullptr);
    REQUIRE(changed->as_array().size() == 1);
    CHECK(changed->as_array()[0] == parse(R"({"path": "notes.txt", "lines": "missing"})"));
    const json::Value* world = at_key(diff.value, "world");
    const json::Value* from_world = at_key(world, "from");
    const json::Value* missing = at_key(from_world, "missing");
    CHECK(missing->as_string() == world_hash);
    CHECK(world->find("entities") == nullptr);
}

TEST_CASE("history.diff resolves and cuts large values with values true") {
    HistorySession run("diff_values_large");
    REQUIRE(
        run.call("entity.create", R"({"id": "sign", "components": {"Label": {"text": "small"}}})")
            .ok);
    const std::string first = last_entry_id(run);
    *run.now += 5000;
    const std::string big(5000, 'a');
    const command::Reply set = run.session->call(
        "component.set",
        json::Object{{"id", "sign"},
                     {"components", json::Object{{"Label", json::Object{{"text", big}}}}}});
    REQUIRE_MESSAGE(set.ok, set.message);
    const std::string second = last_entry_id(run);
    const command::Reply diff = run.session->call(
        "history.diff", json::Object{{"from", first}, {"to", second}, {"values", true}});
    REQUIRE_MESSAGE(diff.ok, diff.message);
    const json::Value* label =
        at_key(at_key(at_key(at_key(diff.value, "scenes"), ""), "changed"), "sign");
    label = at_key(label, "Label");
    const json::Value* span = at_key(label, "/text");
    REQUIRE(span->is_array());
    REQUIRE(span->as_array().size() == 2);
    CHECK(span->as_array()[0].as_string() == "small");
    REQUIRE(span->as_array()[1].is_string());
    const std::string after = span->as_array()[1].as_string();
    CHECK(after.size() < big.size());
    CHECK(after.find("…(") != std::string::npos);
}

TEST_CASE("history.diff refuses a prefix matching both a snapshot and an entry") {
    HistorySession run("diff_cross_prefix");
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    const std::string entry_id = last_entry_id(run);
    const std::string wanted = entry_id.substr(0, 4);
    *run.now += 2000;
    REQUIRE(run.call("history.snapshot", R"({"label": "probe", "frame": false})").ok);
    auto manifests = run.recorder->store().snapshots();
    REQUIRE(manifests.ok());
    json::Value probe;
    bool found_probe = false;
    for (const json::Value& manifest : manifests.value()) {
        if (json::string_at(manifest, "label") == "probe") {
            probe = manifest;
            found_probe = true;
        }
    }
    REQUIRE(found_probe);
    json::Object base = probe.as_object();
    base.erase("id");
    std::string chosen;
    std::string chosen_id;
    for (int i = 0; i < 200000 && chosen.empty(); ++i) {
        const std::string label = "n" + std::to_string(i);
        base["label"] = json::Value(label);
        const std::string hash =
            slash::sha256_hex(json::write(json::Value(base), json::Style::Compact));
        if (hash.starts_with(wanted)) {
            chosen = label;
            chosen_id = hash;
        }
    }
    REQUIRE_FALSE(chosen.empty());
    const command::Reply taken =
        run.session->call("history.snapshot", json::Object{{"label", chosen}, {"frame", false}});
    REQUIRE_MESSAGE(taken.ok, taken.message);
    const std::string short_id = json::string_at(taken.value, "id");
    CHECK(full_snapshot_id(run, short_id) == chosen_id);
    const command::Reply ambiguous =
        run.session->call("history.diff", json::Object{{"from", wanted}});
    CHECK_FALSE(ambiguous.ok);
    CHECK(ambiguous.code == command::code::kInvalidArgument);
    REQUIRE(ambiguous.data.find("path") != nullptr);
    CHECK(ambiguous.data.find("path")->as_string() == "/from");
    CHECK(ambiguous.message.find("snapshots") != std::string::npos);
    CHECK(ambiguous.message.find("changes or entries") != std::string::npos);
    CHECK(ambiguous.message.find(short_id) != std::string::npos);
    CHECK(ambiguous.message.find(entry_id.substr(0, 8)) != std::string::npos);
}

TEST_CASE("history.diff fails when history is off") {
    HistorySession off("diff_off", false);
    const command::Reply refused = off.call("history.diff", R"({"from": "start"})");
    CHECK_FALSE(refused.ok);
    CHECK(refused.message.find("history is off for this session") != std::string::npos);
}

TEST_CASE("snapshot_files records files only and names sessions with unsaved edits") {
    HistorySession run("snapshot_files");
    REQUIRE(platform::write_file(run.root + "/notes.txt", "one").ok());
    REQUIRE(run.call("scene.new").ok);
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    REQUIRE(run.session->unsaved());
    *run.now += 1000;

    OtherSession other(run, history::Writer{"m1", "s2"});
    CHECK_FALSE(command::snapshot_files(*other.recorder, "").ok());
    // history.restore names snapshots by labels of at most 200 characters.
    CHECK_FALSE(command::snapshot_files(*other.recorder, std::string(201, 'x')).ok());
    CHECK(command::snapshot_files(*other.recorder, std::string(200, 'x')).ok());
    // Characters count, not bytes, as history.restore's schema counts them.
    std::string wide;
    for (int i = 0; i < 200; ++i) {
        wide += "\xC3\xA9";
    }
    CHECK(command::snapshot_files(*other.recorder, wide).ok());
    CHECK_FALSE(command::snapshot_files(*other.recorder, wide + "x").ok());
    const Result<json::Value> taken = command::snapshot_files(*other.recorder, "from a terminal");
    REQUIRE_MESSAGE(taken.ok(), (taken.ok() ? std::string() : taken.error().message));
    const std::string id = json::string_at(taken.value(), "id");
    CHECK(is_hex(id));
    CHECK(json::string_at(taken.value(), "label") == "from a terminal");
    CHECK(taken.value().find("files")->as_int() >= 1);
    const json::Value* elsewhere = taken.value().find("unsaved_elsewhere");
    REQUIRE(elsewhere != nullptr);
    REQUIRE(elsewhere->is_array());
    REQUIRE(elsewhere->as_array().size() == 1);
    CHECK(json::string_at(elsewhere->as_array()[0], "session") == "s1");
    CHECK(json::string_at(elsewhere->as_array()[0], "scene").empty());
    CHECK_FALSE(json::string_at(elsewhere->as_array()[0], "client").empty());

    const json::Value manifest = manifest_of(run, id);
    CHECK(json::string_at(manifest, "client") == "slash-cli");
    const json::Value* world = manifest.find("world");
    CHECK((world == nullptr || world->is_null()));
    const json::Value* frame = manifest.find("frame");
    CHECK((frame == nullptr || frame->is_null()));
}

namespace {

// How many snapshots the store holds.
std::size_t snapshot_count(history::Recorder& recorder) {
    const auto snapshots = history::list_snapshots(recorder.store());
    REQUIRE(snapshots.ok());
    return snapshots.value().size();
}

// How many lines the writer's log holds (entries, labels, dropped worlds).
std::size_t log_lines(history::Recorder& recorder, const history::Writer& writer) {
    const auto lines = recorder.store().read_log(writer);
    REQUIRE(lines.ok());
    return lines.value().size();
}

// How many history.restore entries the writer's log holds.
std::size_t restore_entries(history::Recorder& recorder, const history::Writer& writer) {
    const auto lines = recorder.store().read_log(writer);
    REQUIRE(lines.ok());
    std::size_t count = 0;
    for (const json::Value& line : lines.value()) {
        count += json::string_at(line, "command") == "history.restore" ? 1U : 0U;
    }
    return count;
}

} // namespace

TEST_CASE("restore_project refuses while a session runs and restores when none does") {
    HistorySession run("restore_project");
    REQUIRE(platform::write_file(run.root + "/notes.txt", "one").ok());
    const command::Reply one = run.call("history.snapshot", R"({"label": "one", "frame": false})");
    REQUIRE_MESSAGE(one.ok, one.message);
    *run.now += 10000;
    REQUIRE(platform::write_file(run.root + "/notes.txt", "two").ok());

    {
        OtherSession other(run, history::Writer{"m1", "s2"});
        const std::size_t snapshots_before = snapshot_count(*other.recorder);
        const std::size_t lines_before = log_lines(*other.recorder, history::Writer{"m1", "s2"});
        const command::Reply refused = command::restore_project(*other.session, "one", {}, false);
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.code == command::code::kConflict);
        CHECK(refused.message.find("s1") != std::string::npos);
        CHECK(json::string_at(refused.data, "session") == "s1");
        // The host is there too, for a session with no client, whose message names its host.
        CHECK(refused.data.find("host") != nullptr);
        CHECK(platform::read_file(run.root + "/notes.txt").value() == "two");
        // Refused before anything is kept or logged.
        CHECK(snapshot_count(*other.recorder) == snapshots_before);
        CHECK(log_lines(*other.recorder, history::Writer{"m1", "s2"}) == lines_before);
    }

    // The first session ends, as a terminal's find the project when no agent is working.
    run.session.reset();
    run.recorder.reset();
    OtherSession later(run, history::Writer{"m1", "s3"});
    later.session->set_client("slash-cli");
    const std::size_t snapshots_before = snapshot_count(*later.recorder);
    const std::size_t restores_before =
        restore_entries(*later.recorder, history::Writer{"m1", "s3"});
    const command::Reply dry = command::restore_project(*later.session, "one", {}, true);
    REQUIRE_MESSAGE(dry.ok, dry.message);
    CHECK(dry.value.find("kept") == nullptr);
    CHECK(platform::read_file(run.root + "/notes.txt").value() == "two");
    // A dry run keeps no snapshot, writes no file and records no restore.
    CHECK(snapshot_count(*later.recorder) == snapshots_before);
    CHECK(restore_entries(*later.recorder, history::Writer{"m1", "s3"}) == restores_before);

    const command::Reply restored = command::restore_project(*later.session, "one", {}, false);
    REQUIRE_MESSAGE(restored.ok, restored.message);
    CHECK(platform::read_file(run.root + "/notes.txt").value() == "one");
    const std::string kept = json::string_at(restored.value, "kept");
    REQUIRE_FALSE(kept.empty());
    auto snapshots = history::list_snapshots(later.recorder->store());
    REQUIRE(snapshots.ok());
    bool found = false;
    for (const history::SnapshotInfo& info : snapshots.value()) {
        if (info.id.starts_with(kept)) {
            CHECK(info.label == "before restoring one");
            CHECK(info.client == "slash-cli");
            found = true;
        }
    }
    CHECK(found);

    // The restore's entry carries the session's client.
    const command::Reply log =
        later.session->call("history.log", json::Object{{"limit", std::int64_t{1}}});
    REQUIRE_MESSAGE(log.ok, log.message);
    const json::Value* changes = log.value.find("changes");
    REQUIRE(changes != nullptr);
    REQUIRE(changes->as_array().size() == 1);
    CHECK(json::string_at(changes->as_array()[0], "label") == "history.restore");
    CHECK(json::string_at(changes->as_array()[0], "client") == "slash-cli");
}

TEST_CASE("labels the engine makes are cut to 200 characters, never inside one") {
    CHECK(command::label_length("") == 0);
    CHECK(command::label_length("abc") == 3);
    CHECK(command::label_length("\xC3\xA9\xF0\x9F\x98\x80") == 2);
    CHECK(command::fit_snapshot_label("short") == "short");
    // 199 letters and a four-byte character fit; one more letter is cut whole.
    const std::string fits = std::string(199, 'a') + "\xF0\x9F\x98\x80";
    CHECK(command::fit_snapshot_label(fits) == fits);
    CHECK(command::fit_snapshot_label(fits + "b") == fits);
    const std::string over = std::string(199, 'a') + "b\xF0\x9F\x98\x80";
    CHECK(command::fit_snapshot_label(over) == std::string(199, 'a') + "b");
}

TEST_CASE("restore_project keeps a snapshot whose label restores it, even for a long label") {
    HistorySession run("restore_project_long");
    REQUIRE(platform::write_file(run.root + "/notes.txt", "one").ok());
    // 200 characters of two bytes each: the longest label a snapshot takes.
    std::string label;
    for (int i = 0; i < 200; ++i) {
        label += "\xC3\xA9";
    }
    const command::Reply one =
        run.session->call("history.snapshot", json::Object{{"label", label}, {"frame", false}});
    REQUIRE_MESSAGE(one.ok, one.message);
    *run.now += 10000;
    REQUIRE(platform::write_file(run.root + "/notes.txt", "two").ok());
    run.session.reset();
    run.recorder.reset();

    OtherSession later(run, history::Writer{"m1", "s3"});
    later.session->set_client("slash-cli");
    const command::Reply restored = command::restore_project(*later.session, label, {}, false);
    REQUIRE_MESSAGE(restored.ok, restored.message);
    CHECK(platform::read_file(run.root + "/notes.txt").value() == "one");
    const std::string kept = json::string_at(restored.value, "kept");
    auto snapshots = history::list_snapshots(later.recorder->store());
    REQUIRE(snapshots.ok());
    std::string kept_label;
    for (const history::SnapshotInfo& info : snapshots.value()) {
        if (info.id.starts_with(kept)) {
            kept_label = info.label;
        }
    }
    // "before restoring " and the first 183 characters of the label: 200 in all.
    CHECK(command::label_length(kept_label) == 200);
    CHECK(kept_label == "before restoring " + label.substr(0, 183 * 2));

    // The kept snapshot restores by its label, as any snapshot does.
    *run.now += 10000;
    const command::Reply back = command::restore_project(*later.session, kept_label, {}, false);
    REQUIRE_MESSAGE(back.ok, back.message);
    CHECK(platform::read_file(run.root + "/notes.txt").value() == "two");
}

TEST_CASE("restore_project refuses a dropped world before keeping anything") {
    HistorySession run("restore_project_dropped");
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    *run.now += 1000;
    REQUIRE(run.call("scene.new").ok); // keeps the unsaved edits as a dropped world
    *run.now += 1000;
    run.session.reset();
    run.recorder.reset();

    OtherSession later(run, history::Writer{"m1", "s3"});
    const std::size_t snapshots_before = snapshot_count(*later.recorder);
    const std::size_t restores_before =
        restore_entries(*later.recorder, history::Writer{"m1", "s3"});
    // With paths too: the refusal says why, rather than the dry run's "restore it without
    // paths", which would only lead to this refusal.
    const std::vector<std::vector<std::string>> path_lists = {{}, {"notes.txt"}};
    for (const std::vector<std::string>& paths : path_lists) {
        for (const bool dry_run : {true, false}) {
            const command::Reply refused =
                command::restore_project(*later.session, "dropped: unsaved world", paths, dry_run);
            REQUIRE_FALSE(refused.ok);
            CHECK(refused.code == command::code::kInvalidArgument);
            CHECK(refused.message.find("running session") != std::string::npos);
            CHECK(json::string_at(refused.data, "path") == "/snapshot");
            CHECK(snapshot_count(*later.recorder) == snapshots_before);
            CHECK(restore_entries(*later.recorder, history::Writer{"m1", "s3"}) == restores_before);
        }
    }
}

TEST_CASE("restore_project keeps the failing command's code and data") {
    HistorySession run("restore_project_errors");
    REQUIRE(platform::write_file(run.root + "/notes.txt", "one").ok());
    REQUIRE(run.call("history.snapshot", R"({"label": "one", "frame": false})").ok);
    run.session.reset();
    run.recorder.reset();

    OtherSession later(run, history::Writer{"m1", "s3"});
    const std::size_t snapshots_before = snapshot_count(*later.recorder);
    const auto same_as_command = [&](std::string_view snapshot, const json::Array& paths) {
        std::vector<std::string> only;
        for (const json::Value& path : paths) {
            only.push_back(path.as_string());
        }
        json::Object params;
        params["snapshot"] = std::string(snapshot);
        if (!only.empty()) {
            params["paths"] = paths;
        }
        const command::Reply direct = later.session->call("history.restore", json::Value(params));
        const command::Reply through =
            command::restore_project(*later.session, snapshot, only, false);
        REQUIRE_FALSE(direct.ok);
        REQUIRE_FALSE(through.ok);
        CHECK(through.code == direct.code);
        CHECK(through.message == direct.message);
        CHECK(json::write(through.data, json::Style::Compact) ==
              json::write(direct.data, json::Style::Compact));
        return direct.code;
    };
    CHECK(same_as_command("nope", {}) == command::code::kNotFound);
    CHECK(same_as_command("one", json::Array{"../outside.txt"}) == command::code::kInvalidArgument);
    CHECK(same_as_command("", {}) == command::code::kInvalidParams);
    CHECK(snapshot_count(*later.recorder) == snapshots_before);
}

TEST_CASE("history.show gives a snapshot's files and its picture") {
    HistorySession run("show_snapshot");
    REQUIRE(run.call("scene.new").ok);
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    REQUIRE(platform::write_file(run.root + "/b.txt", "two").ok());
    REQUIRE(platform::write_file(run.root + "/a.txt", "one").ok());
    *run.now += 1000;
    const command::Reply taken = run.call("history.snapshot", R"({"label": "one"})");
    REQUIRE_MESSAGE(taken.ok, taken.message);

    const command::Reply shown = run.call("history.show", R"({"snapshot": "one", "frame": true})");
    REQUIRE_MESSAGE(shown.ok, shown.message);
    const json::Value* item = shown.value.find("snapshot");
    REQUIRE(item != nullptr);
    CHECK(json::string_at(*item, "label") == "one");
    CHECK(json::string_at(*item, "id") == json::string_at(taken.value, "id"));
    CHECK(shown.value.find("change") == nullptr);
    const json::Value* count = shown.value.find("file_count");
    REQUIRE(count != nullptr);
    CHECK(count->as_int() == taken.value.find("files")->as_int());
    const json::Value* files = shown.value.find("files");
    REQUIRE(files != nullptr);
    REQUIRE(files->is_array());
    CHECK(files->as_array().size() == static_cast<std::size_t>(count->as_int()));
    std::vector<std::string> paths;
    for (const json::Value& path : files->as_array()) {
        paths.push_back(path.as_string());
    }
    CHECK(std::ranges::is_sorted(paths));
    CHECK(std::ranges::find(paths, "a.txt") != paths.end());

    const json::Value* frame = shown.value.find("frame");
    REQUIRE(frame != nullptr);
    CHECK(frame->find("width")->as_int() == 480);
    CHECK(frame->find("height")->as_int() == 270);
    CHECK(frame->find("missing") == nullptr);
    const json::Value* png = shown.value.find("png");
    REQUIRE(png != nullptr);
    const auto bytes = slash::base64_decode(png->as_string());
    REQUIRE(bytes.has_value());
    const auto image = slash::render::decode_image(*bytes);
    REQUIRE(image.ok());
    CHECK(image.value().width == 480);
    CHECK(image.value().height == 270);

    // The snapshot is history.log's item for it, short IDs included.
    const command::Reply listed = run.call("history.log", R"({"snapshots": true, "limit": 200})");
    REQUIRE_MESSAGE(listed.ok, listed.message);
    const json::Value* logged = nullptr;
    for (const json::Value& entry : listed.value.find("snapshots")->as_array()) {
        if (json::string_at(entry, "label") == "one") {
            logged = &entry;
        }
    }
    REQUIRE(logged != nullptr);
    CHECK(*item == *logged);

    // Without frame: the files and no picture.
    const command::Reply plain = run.call("history.show", R"({"snapshot": "one"})");
    REQUIRE_MESSAGE(plain.ok, plain.message);
    CHECK(plain.value.find("png") == nullptr);
    CHECK(plain.value.find("frame") == nullptr);
    CHECK(plain.value.find("file_count") != nullptr);
}

TEST_CASE("history.show lists at most 100 files and counts them all") {
    HistorySession run("show_snapshot_many");
    // Over 256 files, so the snapshot keeps its list as an object of its own.
    for (int i = 0; i < 300; ++i) {
        REQUIRE(
            platform::write_file(run.root + "/f" + std::to_string(1000 + i) + ".txt", "x").ok());
    }
    *run.now += 1000;
    const command::Reply taken =
        run.call("history.snapshot", R"({"label": "many", "frame": false})");
    REQUIRE_MESSAGE(taken.ok, taken.message);
    const command::Reply shown = run.call("history.show", R"({"snapshot": "many"})");
    REQUIRE_MESSAGE(shown.ok, shown.message);
    CHECK(shown.value.find("file_count")->as_int() == taken.value.find("files")->as_int());
    CHECK(shown.value.find("file_count")->as_int() >= 300);
    CHECK(shown.value.find("files")->as_array().size() == 100);
    CHECK(shown.value.find("files")->as_array().front().as_string() == "f1000.txt");
}

TEST_CASE("history.show refuses a snapshot and an id together and frame with an id") {
    HistorySession run("show_snapshot_refuses");
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    *run.now += 1000;
    REQUIRE(run.call("history.snapshot", R"({"label": "one", "frame": false})").ok);
    const command::Reply log = run.call("history.log");
    REQUIRE(log.ok);
    const std::string change = json::string_at(log.value.find("changes")->as_array().front(), "id");

    const command::Reply both =
        run.session->call("history.show", json::Object{{"id", change}, {"snapshot", "one"}});
    CHECK_FALSE(both.ok);
    CHECK(both.code == command::code::kInvalidArgument);
    REQUIRE(both.data.find("path") != nullptr);
    CHECK(both.data.find("path")->as_string() == "/snapshot");

    const command::Reply neither = run.call("history.show", "{}");
    CHECK_FALSE(neither.ok);
    CHECK(neither.code == command::code::kInvalidArgument);
    REQUIRE(neither.data.find("path") != nullptr);
    CHECK(neither.data.find("path")->as_string() == "/id");

    const command::Reply framed =
        run.session->call("history.show", json::Object{{"id", change}, {"frame", true}});
    CHECK_FALSE(framed.ok);
    CHECK(framed.code == command::code::kInvalidArgument);
    REQUIRE(framed.data.find("path") != nullptr);
    CHECK(framed.data.find("path")->as_string() == "/frame");

    const command::Reply typo = run.call("history.show", R"({"snapshot": "onf"})");
    CHECK_FALSE(typo.ok);
    CHECK(typo.code == command::code::kNotFound);
    REQUIRE(typo.data.find("path") != nullptr);
    CHECK(typo.data.find("path")->as_string() == "/snapshot");
    CHECK(typo.message.find(R"(did you mean "one"?)") != std::string::npos);

    // What applies only to a change is refused with a snapshot, unless it is its default.
    const command::Reply full = run.call("history.show", R"({"snapshot": "one", "full": true})");
    CHECK_FALSE(full.ok);
    CHECK(full.code == command::code::kInvalidArgument);
    CHECK(json::string_at(full.data, "path") == "/full");
    const command::Reply values =
        run.call("history.show", R"({"snapshot": "one", "values": false})");
    CHECK_FALSE(values.ok);
    CHECK(values.code == command::code::kInvalidArgument);
    CHECK(json::string_at(values.data, "path") == "/values");
    CHECK(run.call("history.show", R"({"snapshot": "one", "values": true, "full": false})").ok);

    // A snapshot's ID given as id says how to ask for it.
    const command::Reply listed = run.call("history.log", R"({"snapshots": true})");
    REQUIRE(listed.ok);
    const std::string snapshot_id =
        json::string_at(listed.value.find("snapshots")->as_array().front(), "id");
    const command::Reply as_id =
        run.session->call("history.show", json::Object{{"id", snapshot_id}});
    CHECK_FALSE(as_id.ok);
    CHECK(as_id.message.find("that is a snapshot: pass it as snapshot") != std::string::npos);

    // id with values and full still works as before.
    const command::Reply plain = run.session->call("history.show", json::Object{{"id", change}});
    CHECK(plain.ok);
    CHECK(plain.value.find("change") != nullptr);
}

TEST_CASE("history.show reports a snapshot frame that is gone") {
    HistorySession run("show_snapshot_gone");
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    *run.now += 1000;
    const command::Reply taken = run.call("history.snapshot", R"({"label": "one"})");
    REQUIRE_MESSAGE(taken.ok, taken.message);
    const json::Value manifest = manifest_of(run, json::string_at(taken.value, "id"));
    const std::string object = json::string_at(*manifest.find("frame"), "object");
    REQUIRE(object.size() == 64);
    const std::string file =
        run.recorder->store().dir() + "/objects/" + object.substr(0, 2) + "/" + object.substr(2);
    REQUIRE(std::filesystem::remove(file));

    const command::Reply shown = run.call("history.show", R"({"snapshot": "one", "frame": true})");
    REQUIRE_MESSAGE(shown.ok, shown.message);
    CHECK(shown.value.find("png") == nullptr);
    const json::Value* frame = shown.value.find("frame");
    REQUIRE(frame != nullptr);
    CHECK(json::string_at(*frame, "missing") == object);
    CHECK(json::string_at(*shown.value.find("snapshot"), "label") == "one");
}

TEST_CASE("history.show of a files-only snapshot and a dropped world has no picture") {
    HistorySession run("show_snapshot_no_frame");
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    *run.now += 1000;
    REQUIRE(command::snapshot_files(*run.recorder, "files only").ok());
    *run.now += 1000;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [9, 9]}}})")
                .ok);
    *run.now += 1000;
    REQUIRE(run.call("scene.new").ok); // keeps the unsaved edits as a dropped world

    const command::Reply files_only =
        run.call("history.show", R"({"snapshot": "files only", "frame": true})");
    REQUIRE_MESSAGE(files_only.ok, files_only.message);
    CHECK(files_only.value.find("png") == nullptr);
    CHECK(files_only.value.find("frame") == nullptr);
    CHECK(json::string_at(*files_only.value.find("snapshot"), "label") == "files only");

    const command::Reply dropped =
        run.call("history.show", R"({"snapshot": "dropped: unsaved world", "frame": true})");
    REQUIRE_MESSAGE(dropped.ok, dropped.message);
    CHECK(dropped.value.find("png") == nullptr);
    CHECK(dropped.value.find("frame") == nullptr);
    CHECK(dropped.value.find("snapshot")->find("dropped")->as_bool());
    CHECK(dropped.value.find("file_count")->as_int() == 0);
}

#ifndef _WIN32
TEST_CASE("restore_project names the snapshot it kept when the restore then fails") {
    HistorySession run("restore_project_failed");
    std::filesystem::create_directories(run.root + "/sub");
    REQUIRE(platform::write_file(run.root + "/sub/a.txt", "one").ok());
    REQUIRE(run.call("history.snapshot", R"({"label": "one", "frame": false})").ok);
    run.session.reset();
    run.recorder.reset();
    std::filesystem::remove(run.root + "/sub/a.txt");
    // Gives the folder its permissions back however the test ends.
    struct Writable {
        std::string path;
        ~Writable() {
            std::error_code ignored;
            std::filesystem::permissions(path, std::filesystem::perms::owner_all, ignored);
        }
    };
    const Writable writable_again{run.root + "/sub"};
    std::filesystem::permissions(run.root + "/sub", std::filesystem::perms::owner_read |
                                                        std::filesystem::perms::owner_exec);
    const bool writable = platform::write_file(run.root + "/sub/probe.txt", "x").ok();
    if (!writable) {
        OtherSession later(run, history::Writer{"m1", "s3"});
        const command::Reply failed = command::restore_project(*later.session, "one", {}, false);
        REQUIRE_FALSE(failed.ok);
        // The restore's own code for the write it could not make.
        CHECK(failed.code == command::code::kPlatformFailure);
        const std::string kept = json::string_at(failed.data, "kept");
        REQUIRE_FALSE(kept.empty());
        CHECK(failed.message.find(kept) != std::string::npos);
        CHECK(failed.message.find("kept as snapshot") != std::string::npos);
        bool found = false;
        const auto snapshots = history::list_snapshots(later.recorder->store());
        REQUIRE(snapshots.ok());
        for (const history::SnapshotInfo& info : snapshots.value()) {
            found = found || (info.id.starts_with(kept) && info.label == "before restoring one");
        }
        CHECK(found);
    } else {
        MESSAGE("skipped: the read-only folder stays writable (running as root?)");
    }
}
#endif
