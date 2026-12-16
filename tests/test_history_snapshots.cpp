#include "history_fixture.hpp"

#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/history/log.hpp"
#include "slash/history/recorder.hpp"
#include "slash/history/snapshot.hpp"
#include "slash/history/store.hpp"

#include <doctest/doctest.h>

#include <cctype>
#include <cstddef>
#include <string>
#include <vector>

namespace json = slash::json;
namespace command = slash::command;
namespace history = slash::history;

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
    CHECK(frame->find("width")->as_int() > 0);
    CHECK(frame->find("width")->as_int() <= 480);
    CHECK(frame->find("height")->as_int() > 0);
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

    // The snapshot closes the open change, so the next edit starts a new one.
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
