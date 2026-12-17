#include "slash/core/json.hpp"
#include "slash/core/sha256.hpp"
#include "slash/core/time.hpp"
#include "slash/history/diff.hpp"
#include "slash/history/log.hpp"
#include "slash/history/open_scenes.hpp"
#include "slash/history/recorder.hpp"
#include "slash/history/settings.hpp"
#include "slash/history/store.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/process.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace json = slash::json;
namespace history = slash::history;
namespace platform = slash::platform;

namespace {

struct TempDir {
    std::string path;

    explicit TempDir(std::string name) : path(std::move(name)) {
        std::filesystem::remove_all(path);
        REQUIRE(platform::create_directories(path).ok());
    }
    ~TempDir() { std::filesystem::remove_all(path); }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;
};

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE_MESSAGE(parsed.ok(), (parsed.ok() ? std::string() : parsed.error().message));
    return std::move(parsed).value();
}

std::unique_ptr<history::Recorder> open_recorder(const std::string& root, history::Clock clock,
                                                 history::Writer writer = {"m1", "s1"}) {
    history::RecorderOptions options;
    options.project_root = root;
    options.writer = std::move(writer);
    options.clock = std::move(clock);
    auto opened = history::Recorder::open(std::move(options));
    REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
    return std::move(opened).value();
}

history::EntryInput entry(std::string client, std::string command) {
    history::EntryInput input;
    input.client = std::move(client);
    input.command = std::move(command);
    input.params = json::Object{{"id", "crate"}};
    return input;
}

std::int64_t entry_time(const std::string& time_text) {
    // Only used for the one known time in these tests.
    REQUIRE(time_text == "2026-11-22T13:05:03.120Z");
    return 1795352703120;
}

} // namespace

TEST_CASE("open_scenes lists live writers' scenes and skips dead ones") {
    const TempDir root("history_recorder_open_scenes");
    auto now = std::make_shared<std::int64_t>(0);
    CHECK(history::open_scenes(root.path).empty());
    auto a = open_recorder(root.path, [now] { return *now; }, {"m1", "a"});
    auto b = open_recorder(root.path, [now] { return *now; }, {"m1", "b"});
    REQUIRE(a->set_open_scene("a.scene.json", "agent").ok());
    REQUIRE(b->set_open_scene("b.scene.json", "editor").ok());

    std::vector<history::OpenScene> scenes = history::open_scenes(root.path);
    REQUIRE(scenes.size() == 2);
    CHECK(scenes[0].session == "a");
    CHECK(scenes[0].scene == "a.scene.json");
    CHECK(scenes[0].client == "agent");
    CHECK(scenes[0].pid == platform::process_id());
    CHECK(scenes[1].session == "b");
    CHECK(scenes[1].scene == "b.scene.json");
    CHECK(scenes[1].client == "editor");
    CHECK(scenes[1].pid == platform::process_id());

    // A dead process's file, a malformed file and one missing a field are skipped.
    const std::string open_dir = root.path + "/.slash/history-state/open";
    REQUIRE(platform::create_directories(open_dir).ok());
    REQUIRE(
        platform::write_file(open_dir + "/dead.json",
                             R"({"client": "agent", "pid": 999999999, "scene": "dead.scene.json"})")
            .ok());
    REQUIRE(platform::write_file(open_dir + "/bad.json", "not json").ok());
    REQUIRE(platform::write_file(open_dir + "/missing.json", R"({"client": "agent"})").ok());
    scenes = history::open_scenes(root.path);
    REQUIRE(scenes.size() == 2);
    CHECK(scenes[0].session == "a");
    CHECK(scenes[1].session == "b");

    a.reset();
    CHECK_FALSE(platform::exists(open_dir + "/a.json"));
    scenes = history::open_scenes(root.path);
    REQUIRE(scenes.size() == 1);
    CHECK(scenes[0].session == "b");
}

TEST_CASE("open_scenes reports unsaved worlds") {
    const TempDir root("history_recorder_open_unsaved");
    auto now = std::make_shared<std::int64_t>(0);
    auto a = open_recorder(root.path, [now] { return *now; }, {"m1", "a"});
    REQUIRE(a->set_open_scene("a.scene.json", "agent").ok());
    std::vector<history::OpenScene> scenes = history::open_scenes(root.path);
    REQUIRE(scenes.size() == 1);
    CHECK_FALSE(scenes[0].unsaved);

    // Only a change of the flag rewrites the file.
    REQUIRE(a->set_open_scene("a.scene.json", "agent", true).ok());
    scenes = history::open_scenes(root.path);
    REQUIRE(scenes.size() == 1);
    CHECK(scenes[0].unsaved);
    CHECK(scenes[0].scene == "a.scene.json");
    REQUIRE(a->set_open_scene("a.scene.json", "agent", false).ok());
    scenes = history::open_scenes(root.path);
    REQUIRE(scenes.size() == 1);
    CHECK_FALSE(scenes[0].unsaved);
}

TEST_CASE("edits within 3 seconds by one client are one change") {
    const TempDir root("history_recorder_change");
    auto now = std::make_shared<std::int64_t>(0);
    auto recorder = open_recorder(root.path, [now] { return *now; });

    auto first = recorder->record(entry("claude-code", "entity.create"));
    REQUIRE(first.ok());
    CHECK(first.value().size() == 64);

    *now = 3000;
    auto second = recorder->record(entry("claude-code", "component.set"));
    REQUIRE(second.ok());

    auto changes = history::read_changes(recorder->store());
    REQUIRE_MESSAGE(changes.ok(), (changes.ok() ? std::string() : changes.error().message));
    REQUIRE(changes.value().size() == 1);
    const history::Change& change = changes.value()[0];
    CHECK(change.writer == history::Writer{"m1", "s1"});
    CHECK(change.number == 1);
    CHECK(change.entries.size() == 2);
    CHECK(change.label == "entity.create");
    CHECK(change.id() == first.value());
    CHECK(change.entries[0].id == first.value());
    CHECK(change.entries[1].id == second.value());
    CHECK(change.entries[0].line.find("n")->as_int() == 1);
    CHECK(change.entries[1].line.find("n")->as_int() == 2);
    CHECK(change.entries[0].line.find("change")->as_int() == 1);
    CHECK(change.entries[1].line.find("change")->as_int() == 1);
}

TEST_CASE("an idle gap, another client or close_change starts a new change") {
    const TempDir root("history_recorder_breaks");
    auto now = std::make_shared<std::int64_t>(0);
    auto recorder = open_recorder(root.path, [now] { return *now; });

    REQUIRE(recorder->record(entry("claude-code", "entity.create")).ok());
    *now = 2000;
    REQUIRE(recorder->record(entry("claude-code", "component.set")).ok());
    *now = 5001; // 3,001 ms after the last entry
    REQUIRE(recorder->record(entry("claude-code", "entity.destroy")).ok());
    *now = 5100;
    REQUIRE(recorder->record(entry("editor", "component.set")).ok());
    *now = 5200;
    REQUIRE(recorder->record(entry("editor", "entity.create")).ok());
    recorder->close_change();
    CHECK_FALSE(recorder->open_change().has_value());
    *now = 5300;
    REQUIRE(recorder->record(entry("editor", "entity.create")).ok());

    auto changes = history::read_changes(recorder->store());
    REQUIRE(changes.ok());
    REQUIRE(changes.value().size() == 4);
    CHECK(changes.value()[0].number == 1);
    CHECK(changes.value()[0].entries.size() == 2);
    CHECK(changes.value()[1].number == 2);
    CHECK(changes.value()[1].entries.size() == 1);
    CHECK(changes.value()[2].number == 3);
    CHECK(changes.value()[2].entries.size() == 2);
    CHECK(changes.value()[3].number == 4);
    CHECK(changes.value()[3].entries.size() == 1);
    CHECK(changes.value()[2].entries[0].line.find("client")->as_string() == "editor");

    auto lines = recorder->store().read_log({"m1", "s1"});
    REQUIRE(lines.ok());
    REQUIRE(lines.value().size() == 6);
    CHECK(lines.value()[5].find("change")->as_int() == 4);
    CHECK(lines.value()[5].find("n")->as_int() == 6);
}

TEST_CASE("a label names the client's latest change") {
    const TempDir root("history_recorder_label");
    auto now = std::make_shared<std::int64_t>(0);
    auto recorder = open_recorder(root.path, [now] { return *now; });

    CHECK_FALSE(recorder->label_client("nothing recorded", "claude-code").ok());
    REQUIRE(recorder->record(entry("claude-code", "entity.create")).ok());
    CHECK(recorder->label_client("crate on the shelf", "claude-code").ok());

    auto changes = history::read_changes(recorder->store());
    REQUIRE(changes.ok());
    REQUIRE(changes.value().size() == 1);
    CHECK(changes.value()[0].label == "crate on the shelf");
    CHECK(changes.value()[0].number == 1);

    CHECK(recorder->label_client("renamed", "claude-code").ok());
    auto relabeled = history::read_changes(recorder->store());
    REQUIRE(relabeled.ok());
    REQUIRE(relabeled.value().size() == 1);
    CHECK(relabeled.value()[0].label == "renamed");
    CHECK(relabeled.value()[0].entries.size() == 1);

    auto lines = recorder->store().read_log({"m1", "s1"});
    REQUIRE(lines.ok());
    REQUIRE(lines.value().size() == 3);
    CHECK_FALSE(lines.value()[1].find("id") != nullptr);
    CHECK_FALSE(lines.value()[1].find("n") != nullptr);
    CHECK(lines.value()[1].find("label")->find("change")->as_int() == 1);

    // A closed change is still the client's latest.
    recorder->close_change();
    auto closed = recorder->label_client("closed", "claude-code");
    REQUIRE(closed.ok());
    CHECK(closed.value() == 1);
}

TEST_CASE("a paused recorder labels nothing") {
    const TempDir root("history_recorder_paused_label");
    auto now = std::make_shared<std::int64_t>(0);
    auto recorder = open_recorder(root.path, [now] { return *now; });
    REQUIRE(recorder->record(entry("claude-code", "entity.create")).ok());
    recorder->pause();
    CHECK(recorder->label_client("while playing", "claude-code").ok());
    auto lines = recorder->store().read_log({"m1", "s1"});
    REQUIRE(lines.ok());
    CHECK(lines.value().size() == 1);
    recorder->resume();
    CHECK(recorder->label_client("after", "claude-code").ok());
    lines = recorder->store().read_log({"m1", "s1"});
    REQUIRE(lines.ok());
    CHECK(lines.value().size() == 2);
}

TEST_CASE("a held change takes its client's entries across quiet time and other clients") {
    const TempDir root("history_recorder_hold");
    auto now = std::make_shared<std::int64_t>(0);
    auto recorder = open_recorder(root.path, [now] { return *now; });
    const auto record = [&](std::string client, std::string command) {
        REQUIRE(recorder->record(entry(std::move(client), std::move(command))).ok());
    };

    recorder->hold("editor");
    record("editor", "entity.create"); // the held change: 1
    *now = 4000;
    record("outside", "outside"); // 2
    *now = 8000;
    record("editor", "component.set");      // back to 1, past the quiet time
    record("claude-code", "entity.create"); // 3
    recorder->close_change();               // a scene.save doesn't end a held change
    *now = 12000;
    record("editor", "entity.destroy"); // 1
    recorder->release();
    // The held change was the last written, so it stays open for its client.
    *now = 12100;
    record("editor", "component.set"); // 1
    *now = 20000;
    record("editor", "component.set"); // 4

    auto lines = recorder->store().read_log({"m1", "s1"});
    REQUIRE(lines.ok());
    std::vector<std::int64_t> numbers;
    for (const json::Value& line : lines.value()) {
        numbers.push_back(line.find("change")->as_int());
    }
    CHECK(numbers == std::vector<std::int64_t>{1, 2, 1, 3, 1, 1, 4});

    // Readers group a change's entries wherever they are in the log.
    auto changes = history::read_changes(recorder->store());
    REQUIRE(changes.ok());
    REQUIRE(changes.value().size() == 4);
    CHECK(changes.value()[0].number == 1);
    CHECK(changes.value()[0].entries.size() == 4);
    CHECK(changes.value()[0].label == "entity.create");
}

TEST_CASE("a hold whose change isn't the last written leaves no change open") {
    const TempDir root("history_recorder_hold_closed");
    auto now = std::make_shared<std::int64_t>(0);
    auto recorder = open_recorder(root.path, [now] { return *now; });
    recorder->hold("editor");
    REQUIRE(recorder->record(entry("editor", "entity.create")).ok());
    REQUIRE(recorder->record(entry("outside", "outside")).ok());
    recorder->release();
    CHECK(recorder->open_change() == std::optional<std::int64_t>(2));
    REQUIRE(recorder->record(entry("editor", "component.set")).ok());
    auto lines = recorder->store().read_log({"m1", "s1"});
    REQUIRE(lines.ok());
    REQUIRE(lines.value().size() == 3);
    CHECK(lines.value()[2].find("change")->as_int() == 3);
}

TEST_CASE("a writer reopened on a held change that isn't the last written opens no change") {
    const TempDir root("history_recorder_reopen_held");
    auto now = std::make_shared<std::int64_t>(0);
    {
        auto first = open_recorder(root.path, [now] { return *now; });
        first->hold("editor");
        REQUIRE(first->record(entry("editor", "entity.create")).ok());
        REQUIRE(first->record(entry("outside", "outside")).ok());
        REQUIRE(first->record(entry("editor", "component.set")).ok());
    }
    *now = 100;
    auto second = open_recorder(root.path, [now] { return *now; });
    CHECK_FALSE(second->open_change().has_value());
    REQUIRE(second->record(entry("editor", "component.set")).ok());
    auto lines = second->store().read_log({"m1", "s1"});
    REQUIRE(lines.ok());
    REQUIRE(lines.value().size() == 4);
    CHECK(lines.value()[1].find("change")->as_int() == 2);
    CHECK(lines.value()[2].find("change")->as_int() == 1);
    // Not the outside change 2 the log's numbers end on: a change of its own.
    CHECK(lines.value()[3].find("change")->as_int() == 3);
}

TEST_CASE("a paused recorder records nothing") {
    const TempDir root("history_recorder_paused");
    auto now = std::make_shared<std::int64_t>(0);
    auto recorder = open_recorder(root.path, [now] { return *now; });

    recorder->pause();
    auto skipped = recorder->record(entry("claude-code", "entity.create"));
    REQUIRE(skipped.ok());
    CHECK(skipped.value().empty());
    auto lines = recorder->store().read_log({"m1", "s1"});
    REQUIRE(lines.ok());
    CHECK(lines.value().empty());
    CHECK_FALSE(recorder->open_change().has_value());

    recorder->resume();
    auto written = recorder->record(entry("claude-code", "entity.create"));
    REQUIRE(written.ok());
    CHECK(written.value().size() == 64);
    lines = recorder->store().read_log({"m1", "s1"});
    REQUIRE(lines.ok());
    CHECK(lines.value().size() == 1);
    CHECK(recorder->open_change().value() == 1);
}

TEST_CASE("big values and file texts go to objects") {
    const TempDir root("history_recorder_objects");
    auto now = std::make_shared<std::int64_t>(0);
    auto recorder = open_recorder(root.path, [now] { return *now; });

    const std::string big(5000, 'x');
    history::EntryInput input = entry("claude-code", "component.set");
    input.world.scene = "levels/yard.scene.json";
    input.world.changed = json::Object{
        {"crate",
         json::Object{{"Transform2D",
                       json::Object{{"/blob", json::Object{{"before", "old"}, {"after", big}}}}}}}};
    input.files.push_back(history::FileEdit{"a.txt", std::nullopt, "hi"});
    auto id = recorder->record(std::move(input));
    REQUIRE(id.ok());

    auto lines = recorder->store().read_log({"m1", "s1"});
    REQUIRE(lines.ok());
    REQUIRE(lines.value().size() == 1);
    const json::Value& line = lines.value()[0];
    const json::Value* ptr =
        line.find("world")->find("changed")->find("crate")->find("Transform2D")->find("/blob");
    REQUIRE(ptr != nullptr);
    const json::Value* after = ptr->find("after");
    REQUIRE(after != nullptr);
    REQUIRE(after->is_object());
    const json::Value* hash = after->find("$object");
    REQUIRE(hash != nullptr);
    const std::string expected_json = json::write(json::Value(big), json::Style::Compact);
    CHECK(hash->as_string() == slash::sha256_hex(expected_json));
    auto stored = recorder->store().get(hash->as_string());
    REQUIRE(stored.ok());
    CHECK(stored.value() == expected_json);
    CHECK(ptr->find("before")->as_string() == "old");
    CHECK(line.find("world")->find("scene")->as_string() == "levels/yard.scene.json");

    const json::Value* files = line.find("files");
    REQUIRE(files != nullptr);
    const json::Value* edit = files->find("a.txt");
    REQUIRE(edit != nullptr);
    REQUIRE(edit->is_array());
    REQUIRE(edit->as_array().size() == 2);
    CHECK(edit->as_array()[0].is_null());
    const std::string after_hash = edit->as_array()[1].as_string();
    CHECK(after_hash == slash::sha256_hex("hi"));
    auto contents = recorder->store().get(after_hash);
    REQUIRE(contents.ok());
    CHECK(contents.value() == "hi");
}

TEST_CASE("an entry's ID is the hash of its line without the ID") {
    const TempDir root("history_recorder_id");
    auto now = std::make_shared<std::int64_t>(entry_time("2026-11-22T13:05:03.120Z"));
    auto recorder = open_recorder(root.path, [now] { return *now; });

    auto id = recorder->record(entry("claude-code", "entity.create"));
    REQUIRE(id.ok());
    CHECK(id.value().size() == 64);

    auto lines = recorder->store().read_log({"m1", "s1"});
    REQUIRE(lines.ok());
    REQUIRE(lines.value().size() == 1);
    const json::Value& line = lines.value()[0];
    REQUIRE(line.find("id") != nullptr);
    CHECK(line.find("id")->as_string() == id.value());
    CHECK(line.find("time")->as_string() == "2026-11-22T13:05:03.120Z");

    json::Object without_id = line.as_object();
    without_id.erase("id");
    const std::string expected =
        slash::sha256_hex(json::write(json::Value(without_id), json::Style::Compact));
    CHECK(id.value() == expected);
    CHECK(line.find("seen") == nullptr); // No other writer: nothing seen.
    CHECK(line.find("world") == nullptr);
    CHECK(line.find("files") == nullptr);
    CHECK(line.find("draft") == nullptr);
}

TEST_CASE("seen names the other writers that moved since the writer's last entry") {
    const TempDir root("history_recorder_seen");
    auto now = std::make_shared<std::int64_t>(0);
    auto recorder = open_recorder(root.path, [now] { return *now; });

    REQUIRE(recorder->record(entry("claude-code", "entity.create")).ok());
    auto lines = recorder->store().read_log({"m1", "s1"});
    REQUIRE(lines.ok());
    REQUIRE(lines.value().size() == 1);
    CHECK(lines.value()[0].find("seen") == nullptr);

    history::Store& store = recorder->store();
    REQUIRE(store.append({"m1", "s2"}, parse(R"({"id":"a","n":1})")).ok());
    REQUIRE(store.append({"m1", "s2"}, parse(R"({"id":"b","n":2})")).ok());

    *now = 500; // Other writers are looked at again only after a second.
    REQUIRE(recorder->record(entry("claude-code", "component.set")).ok());
    *now = 1000;
    REQUIRE(recorder->record(entry("claude-code", "component.set")).ok());
    lines = store.read_log({"m1", "s1"});
    REQUIRE(lines.ok());
    REQUIRE(lines.value().size() == 3);
    CHECK(lines.value()[1].find("seen") == nullptr);
    const json::Value* seen = lines.value()[2].find("seen");
    REQUIRE(seen != nullptr);
    REQUIRE(seen->find("m1/s2") != nullptr);
    CHECK(seen->find("m1/s2")->as_int() == 2);
    CHECK(seen->size() == 1);

    REQUIRE(store.append({"m1", "s2"}, parse(R"({"id":"c","n":3})")).ok());
    *now = 2000;
    REQUIRE(recorder->record(entry("claude-code", "component.set")).ok());
    lines = store.read_log({"m1", "s1"});
    REQUIRE(lines.ok());
    REQUIRE(lines.value().size() == 4);
    CHECK(lines.value()[3].find("seen")->find("m1/s2")->as_int() == 3);

    // Nothing moved since: no "seen" at all.
    *now = 3000;
    REQUIRE(recorder->record(entry("claude-code", "component.set")).ok());
    lines = store.read_log({"m1", "s1"});
    REQUIRE(lines.ok());
    REQUIRE(lines.value().size() == 5);
    CHECK(lines.value()[4].find("seen") == nullptr);
}

TEST_CASE("seen stays small across many writers that don't move") {
    const TempDir root("history_recorder_seen_flat");
    auto now = std::make_shared<std::int64_t>(0);
    auto recorder = open_recorder(root.path, [now] { return *now; });
    history::Store& store = recorder->store();
    constexpr int kWriters = 40;
    for (int i = 0; i < kWriters; ++i) {
        REQUIRE(store.append({"m2", "s" + std::to_string(i)}, parse(R"({"id":"a","n":1})")).ok());
    }
    for (int k = 0; k < 10; ++k) {
        *now = static_cast<std::int64_t>(k) * 1000;
        REQUIRE(recorder->record(entry("claude-code", "component.set")).ok());
    }
    auto lines = store.read_log({"m1", "s1"});
    REQUIRE(lines.ok());
    REQUIRE(lines.value().size() == 10);
    REQUIRE(lines.value()[0].find("seen") != nullptr);
    CHECK(lines.value()[0].find("seen")->size() == kWriters);
    for (std::size_t k = 1; k < lines.value().size(); ++k) {
        CHECK(lines.value()[k].find("seen") == nullptr);
    }
}

TEST_CASE("a reopened writer's first entry names every writer it sees") {
    const TempDir root("history_recorder_seen_reopen");
    auto now = std::make_shared<std::int64_t>(0);
    {
        auto first = open_recorder(root.path, [now] { return *now; });
        REQUIRE(first->store().append({"m1", "s2"}, parse(R"({"id":"a","n":4})")).ok());
        REQUIRE(first->record(entry("claude-code", "entity.create")).ok());
    }
    *now = 1000;
    auto second = open_recorder(root.path, [now] { return *now; });
    REQUIRE(second->record(entry("claude-code", "component.set")).ok());
    auto lines = second->store().read_log({"m1", "s1"});
    REQUIRE(lines.ok());
    REQUIRE(lines.value().size() == 2);
    // A reader starting at the second entry sees the whole view without the first.
    const json::Value* seen = lines.value()[1].find("seen");
    REQUIRE(seen != nullptr);
    REQUIRE(seen->find("m1/s2") != nullptr);
    CHECK(seen->find("m1/s2")->as_int() == 4);
}

TEST_CASE("short IDs grow until unique") {
    const std::string shared = "012345678";
    const std::string id1 = shared + "a" + std::string(54, '0');
    const std::string id2 = shared + "b" + std::string(54, '0');
    REQUIRE(id1.size() == 64);
    REQUIRE(id2.size() == 64);
    CHECK(history::short_id(id1, {id1, id2}) == id1.substr(0, 10));
    CHECK(history::short_id(id2, {id1, id2}) == id2.substr(0, 10));
    CHECK(history::short_id(id1, {id1}) == id1.substr(0, 8));

    // Worked out once for many: the same forms, from each ID's sorted neighbours.
    const std::string id3 = shared + "a1" + std::string(53, '0');
    const history::ShortIds ids({id2, id3, id1, id1});
    CHECK(ids.of(id1) == history::short_id(id1, {id1, id2, id3}));
    CHECK(ids.of(id1) == id1.substr(0, 11));
    CHECK(ids.of(id2) == id2.substr(0, 10));
    CHECK(ids.of(id3) == id3.substr(0, 11));
    CHECK(history::ShortIds({id1}).of(id1) == id1.substr(0, 8));
    CHECK(ids.starting_with(shared + "a") == std::vector<std::string_view>{id1, id3});
    CHECK(ids.starting_with(shared + "c").empty());
}

TEST_CASE("settings come from project.json") {
    const TempDir root("history_settings");
    const std::string project_file = root.path + "/project.json";

    auto defaults = history::read_settings(root.path);
    REQUIRE(defaults.ok());
    CHECK(defaults.value().mode == history::Settings::Mode::Local);
    CHECK(defaults.value().dir == ".slash/history");
    CHECK(defaults.value().max_mb == 1024);
    CHECK(defaults.value().token_env == "SLASH_HISTORY_TOKEN");
    CHECK(defaults.value().ignore.size() == 4);

    REQUIRE(platform::write_file(project_file, R"({"history": {"mode": "shared"}})").ok());
    auto shared = history::read_settings(root.path);
    REQUIRE(shared.ok());
    CHECK(shared.value().mode == history::Settings::Mode::Shared);
    CHECK(shared.value().dir == "history");

    REQUIRE(
        platform::write_file(project_file, R"({"history": {"mode": "shared", "dir": "custom"}})")
            .ok());
    auto custom = history::read_settings(root.path);
    REQUIRE(custom.ok());
    CHECK(custom.value().mode == history::Settings::Mode::Shared);
    CHECK(custom.value().dir == "custom");

    REQUIRE(platform::write_file(project_file, R"({"history": {"mode": "off"}})").ok());
    auto off = history::read_settings(root.path);
    REQUIRE(off.ok());
    CHECK(off.value().mode == history::Settings::Mode::Off);
    CHECK(off.value().dir == ".slash/history");

    REQUIRE(platform::write_file(project_file, R"({"history": {"mode": "nope"}})").ok());
    auto bad_mode = history::read_settings(root.path);
    REQUIRE_FALSE(bad_mode.ok());
    CHECK(bad_mode.error().message.find("/history/mode") != std::string::npos);

    REQUIRE(platform::write_file(project_file, R"({"history": {"nope": true}})").ok());
    auto unknown = history::read_settings(root.path);
    REQUIRE_FALSE(unknown.ok());
    CHECK(unknown.error().message.find("/history/nope") != std::string::npos);
}

TEST_CASE("a dropped world is kept as an object and is not an entry") {
    const TempDir root("history_recorder_dropped");
    auto now = std::make_shared<std::int64_t>(0);
    auto recorder = open_recorder(root.path, [now] { return *now; });
    REQUIRE(recorder->record(entry("claude-code", "entity.create")).ok());

    *now = 100;
    const json::Value world = parse(R"({"entities": {"crate": {"components": {}}}})");
    REQUIRE(recorder->dropped("levels/yard.scene.json", world, "claude-code").ok());

    auto lines = recorder->store().read_log({"m1", "s1"});
    REQUIRE(lines.ok());
    REQUIRE(lines.value().size() == 2);
    const json::Value& line = lines.value()[1];
    CHECK(line.find("id") == nullptr);
    CHECK(line.find("n") == nullptr);
    const json::Value* dropped = line.find("dropped");
    REQUIRE(dropped != nullptr);
    CHECK(dropped->find("scene")->as_string() == "levels/yard.scene.json");
    const json::Value* reference = dropped->find("world")->find("$object");
    REQUIRE(reference != nullptr);
    const std::string hash = reference->as_string();
    auto stored = recorder->store().get(hash);
    REQUIRE(stored.ok());
    CHECK(stored.value() == json::write(world, json::Style::Compact));
    CHECK(line.find("time")->as_string() == "1970-01-01T00:00:00.100Z");
    CHECK(line.find("client")->as_string() == "claude-code");

    auto changes = history::read_changes(recorder->store());
    REQUIRE(changes.ok());
    REQUIRE(changes.value().size() == 1);
    CHECK(changes.value()[0].entries.size() == 1);
}

TEST_CASE("a recorder reopened continues the writer's numbering") {
    const TempDir root("history_recorder_reopen");
    auto now = std::make_shared<std::int64_t>(0);
    {
        auto first = open_recorder(root.path, [now] { return *now; });
        REQUIRE(first->record(entry("claude-code", "entity.create")).ok());
        CHECK(first->open_change().value() == 1);
    }
    *now = 1000;
    auto second = open_recorder(root.path, [now] { return *now; });
    CHECK(second->open_change().value() == 1);
    REQUIRE(second->record(entry("claude-code", "component.set")).ok());
    *now = 10000;
    REQUIRE(second->record(entry("claude-code", "entity.destroy")).ok());

    auto lines = second->store().read_log({"m1", "s1"});
    REQUIRE(lines.ok());
    REQUIRE(lines.value().size() == 3);
    CHECK(lines.value()[1].find("n")->as_int() == 2);
    CHECK(lines.value()[1].find("change")->as_int() == 1);
    CHECK(lines.value()[2].find("n")->as_int() == 3);
    CHECK(lines.value()[2].find("change")->as_int() == 2);
}

TEST_CASE("a writer reopened after the idle time starts a new change and still labels its "
          "clients' changes") {
    const TempDir root("history_recorder_reopen_idle");
    auto now = std::make_shared<std::int64_t>(0);
    {
        auto first = open_recorder(root.path, [now] { return *now; });
        REQUIRE(first->record(entry("claude-code", "entity.create")).ok());
        *now = 100;
        REQUIRE(first->record(entry("codex", "entity.create")).ok());
        CHECK(first->open_change().value() == 2);
    }
    *now = 100 + 3001;
    auto second = open_recorder(root.path, [now] { return *now; });
    CHECK_FALSE(second->open_change().has_value());
    // Each client's latest change is kept across the reopen.
    auto labelled = second->label_client("first", "claude-code");
    REQUIRE_MESSAGE(labelled.ok(), (labelled.ok() ? std::string() : labelled.error().message));
    CHECK(labelled.value() == 1);
    REQUIRE(second->record(entry("codex", "component.set")).ok());
    auto lines = second->store().read_log({"m1", "s1"});
    REQUIRE(lines.ok());
    REQUIRE(lines.value().size() == 4);
    CHECK(lines.value()[3].find("change")->as_int() == 3);
}

TEST_CASE("draft entries and extra fields go in the line") {
    const TempDir root("history_recorder_extra");
    auto now = std::make_shared<std::int64_t>(0);
    auto recorder = open_recorder(root.path, [now] { return *now; });
    history::EntryInput input = entry("claude-code", "undo");
    input.draft = true;
    input.extra = json::Object{{"reverts", "abc"}};
    REQUIRE(recorder->record(std::move(input)).ok());

    auto lines = recorder->store().read_log({"m1", "s1"});
    REQUIRE(lines.ok());
    REQUIRE(lines.value().size() == 1);
    const json::Value& line = lines.value()[0];
    CHECK(line.find("draft")->as_bool());
    CHECK(line.find("reverts")->as_string() == "abc");
    json::Object without_id = line.as_object();
    without_id.erase("id");
    CHECK(line.find("id")->as_string() ==
          slash::sha256_hex(json::write(json::Value(without_id), json::Style::Compact)));
}

TEST_CASE("edits to ignored paths are left out, and an entry left with nothing isn't written") {
    const TempDir root("history_recorder_ignored");
    auto now = std::make_shared<std::int64_t>(0);
    auto recorder = open_recorder(root.path, [now] { return *now; });

    history::EntryInput mixed = entry("claude-code", "frame.capture");
    mixed.files.push_back(history::FileEdit{"build/shot.png", std::nullopt, "pixels"});
    mixed.files.push_back(history::FileEdit{"notes.txt", std::nullopt, "kept"});
    REQUIRE(recorder->record(mixed).ok());

    history::EntryInput only_ignored = entry("claude-code", "audio.capture");
    only_ignored.files.push_back(history::FileEdit{".slash/take.wav", std::nullopt, "sound"});
    auto skipped = recorder->record(only_ignored);
    REQUIRE(skipped.ok());
    CHECK(skipped.value().empty());

    history::EntryInput world_and_ignored = entry("claude-code", "component.set");
    world_and_ignored.world.changed = json::Object{
        {"crate", json::Object{{"Transform2D",
                                json::Object{{"/x", json::Object{{"before", 1}, {"after", 2}}}}}}}};
    world_and_ignored.files.push_back(
        history::FileEdit{"node_modules/x.js", std::nullopt, "module"});
    REQUIRE(recorder->record(world_and_ignored).ok());

    auto lines = recorder->store().read_log({"m1", "s1"});
    REQUIRE(lines.ok());
    REQUIRE(lines.value().size() == 2);
    const json::Value* files = lines.value()[0].find("files");
    REQUIRE(files != nullptr);
    CHECK(files->as_object().size() == 1);
    CHECK(files->find("notes.txt") != nullptr);
    CHECK(lines.value()[1].find("command")->as_string() == "component.set");
    CHECK(lines.value()[1].find("files") == nullptr);
    CHECK_FALSE(recorder->store().get(slash::sha256_hex("pixels")).ok());
    CHECK_FALSE(recorder->store().get(slash::sha256_hex("sound")).ok());
    CHECK_FALSE(recorder->store().get(slash::sha256_hex("module")).ok());
}
