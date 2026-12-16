#include "history_fixture.hpp"

#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/history/log.hpp"
#include "slash/history/recorder.hpp"
#include "slash/history/snapshot.hpp"
#include "slash/history/store.hpp"
#include "slash/ui/ui.hpp"

#include <doctest/doctest.h>

#include <cctype>
#include <cstddef>
#include <string>
#include <vector>

using namespace history_fixture;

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
