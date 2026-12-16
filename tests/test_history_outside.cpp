#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/log.hpp"
#include "slash/core/sha256.hpp"
#include "slash/history/index.hpp"
#include "slash/history/log.hpp"
#include "slash/history/recorder.hpp"
#include "slash/history/settings.hpp"
#include "slash/history/store.hpp"
#include "slash/platform/file.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace json = slash::json;
namespace history = slash::history;
namespace platform = slash::platform;
namespace command = slash::command;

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

void put(const std::string& root, const std::string& path, std::string_view text) {
    const std::string full = root + "/" + path;
    const std::size_t slash = full.find_last_of('/');
    REQUIRE(platform::create_directories(full.substr(0, slash)).ok());
    REQUIRE(platform::write_file(full, text).ok());
}

std::unique_ptr<history::Recorder> open_recorder(const std::string& root,
                                                 history::Writer writer = {"m1", "s1"},
                                                 std::shared_ptr<std::int64_t> clock = nullptr,
                                                 history::Settings settings = {}) {
    history::RecorderOptions options;
    options.project_root = root;
    options.settings = std::move(settings);
    options.writer = std::move(writer);
    if (clock) {
        options.clock = [clock] { return *clock; };
    }
    auto opened = history::Recorder::open(std::move(options));
    REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
    return std::move(opened).value();
}

// Every entry line (lines with an "id") of every writer's log, oldest first.
std::vector<json::Value> entries(const history::Store& store) {
    std::vector<json::Value> out;
    auto writers = store.writers();
    REQUIRE(writers.ok());
    for (const history::Writer& writer : writers.value()) {
        auto lines = store.read_log(writer);
        REQUIRE(lines.ok());
        for (const json::Value& line : lines.value()) {
            if (line.find("id") != nullptr) {
                out.push_back(line);
            }
        }
    }
    return out;
}

std::vector<json::Value> outside_entries(const history::Store& store) {
    std::vector<json::Value> out;
    for (const json::Value& line : entries(store)) {
        if (json::string_at(line, "client") == "outside") {
            out.push_back(line);
        }
    }
    return out;
}

} // namespace

TEST_CASE("a file edited outside the engine is recorded once") {
    TempDir dir("history_outside_once");
    put(dir.path, "notes.txt", "one");
    put(dir.path, "levels/yard.scene.json", "{}\n");
    auto recorder = open_recorder(dir.path);
    // Nothing changed since the history opened.
    auto none = recorder->scan_outside();
    REQUIRE(none.ok());
    CHECK(none.value().empty());

    put(dir.path, "notes.txt", "two, longer");
    auto scanned = recorder->scan_outside();
    REQUIRE(scanned.ok());
    REQUIRE(scanned.value().size() == 1);
    CHECK(scanned.value()[0] == "notes.txt");

    const std::vector<json::Value> outside = outside_entries(recorder->store());
    REQUIRE(outside.size() == 1);
    CHECK(json::string_at(outside[0], "command") == "outside");
    const json::Value* files = outside[0].find("files");
    REQUIRE(files != nullptr);
    const json::Value* pair = files->find("notes.txt");
    REQUIRE(pair != nullptr);
    CHECK(pair->as_array()[0].as_string() == slash::sha256_hex("one"));
    CHECK(pair->as_array()[1].as_string() == slash::sha256_hex("two, longer"));
    CHECK(recorder->store().get(pair->as_array()[0].as_string()).value() == "one");

    auto again = recorder->scan_outside();
    REQUIRE(again.ok());
    CHECK(again.value().empty());
    CHECK(outside_entries(recorder->store()).size() == 1);
}

TEST_CASE("a touched file whose bytes are the same records nothing") {
    TempDir dir("history_outside_touch");
    put(dir.path, "notes.txt", "same");
    auto recorder = open_recorder(dir.path);
    put(dir.path, "notes.txt", "same");
    auto scanned = recorder->scan_outside();
    REQUIRE(scanned.ok());
    CHECK(scanned.value().empty());
    CHECK(outside_entries(recorder->store()).empty());
}

TEST_CASE("a new file is recorded with no before") {
    TempDir dir("history_outside_new");
    put(dir.path, "a.txt", "a");
    auto recorder = open_recorder(dir.path);
    put(dir.path, "sub/b.txt", "b");
    auto scanned = recorder->scan_outside();
    REQUIRE(scanned.ok());
    REQUIRE(scanned.value().size() == 1);
    const std::vector<json::Value> outside = outside_entries(recorder->store());
    REQUIRE(outside.size() == 1);
    const json::Value* pair = outside[0].find("files")->find("sub/b.txt");
    REQUIRE(pair != nullptr);
    CHECK(pair->as_array()[0].is_null());
    CHECK(pair->as_array()[1].as_string() == slash::sha256_hex("b"));
}

TEST_CASE("files a command writes are not outside edits") {
    TempDir dir("history_outside_own");
    put(dir.path, "notes.txt", "one");
    auto recorder = open_recorder(dir.path);
    // The engine writes the file, then records it as its own edit.
    put(dir.path, "notes.txt", "two");
    history::EntryInput input;
    input.client = "agent";
    input.command = "storyboard.edit";
    input.files.push_back({"notes.txt", "one", "two"});
    REQUIRE(recorder->record(std::move(input)).ok());
    auto scanned = recorder->scan_outside();
    REQUIRE(scanned.ok());
    CHECK(scanned.value().empty());
    CHECK(outside_entries(recorder->store()).empty());
}

TEST_CASE("a write after the engine's at the same size is still an outside edit") {
    TempDir dir("history_outside_same_size");
    put(dir.path, "notes.txt", "one");
    auto recorder = open_recorder(dir.path);
    // The engine wrote "two", then another writer put "six" (the same size) before the history
    // indexed it: the index may not take the stamp for the engine's bytes.
    put(dir.path, "notes.txt", "six");
    history::EntryInput input;
    input.client = "agent";
    input.command = "storyboard.edit";
    input.files.push_back({"notes.txt", "one", "two"});
    REQUIRE(recorder->record(std::move(input)).ok());
    auto scanned = recorder->scan_outside();
    REQUIRE(scanned.ok());
    REQUIRE(scanned.value().size() == 1);
    const std::vector<json::Value> outside = outside_entries(recorder->store());
    REQUIRE(outside.size() == 1);
    const json::Value* pair = outside[0].find("files")->find("notes.txt");
    REQUIRE(pair != nullptr);
    CHECK(pair->as_array()[0].as_string() == slash::sha256_hex("two"));
    CHECK(pair->as_array()[1].as_string() == slash::sha256_hex("six"));
}

// File times are coarse (Windows keeps them to a tick of about 16 ms), so a second write of the
// same size in the tick of the first leaves the stamp as it was. A time ahead of the history's
// clock stands for the tick the history reads its clock in.
namespace {

std::filesystem::file_time_type ahead_of_clock() {
    return std::filesystem::file_time_type::clock::now() + std::chrono::hours(1);
}

history::IndexedFile indexed(const std::string& root, const std::string& path) {
    auto index = history::FileIndex::load(root + "/.slash/history-state");
    REQUIRE(index.ok());
    const auto found = index.value().files().find(path);
    REQUIRE(found != index.value().files().end());
    return found->second;
}

} // namespace

TEST_CASE("the file index keeps a stamp only from before its clock") {
    history::FileIndex index("unused");
    const platform::FileStamp stamp{.modified = 1000, .size = 3};
    CHECK(index.set("a", stamp, "h", 1001));
    CHECK(index.files().at("a") == history::IndexedFile{1000, 3, "h"});
    CHECK_FALSE(index.set("a", stamp, "h", 2000));
    CHECK(index.set("b", stamp, "h", 1000));
    CHECK(index.files().at("b") == history::IndexedFile{0, 0, "h"});
    CHECK(index.set("c", stamp, "h", std::nullopt));
    CHECK(index.files().at("c") == history::IndexedFile{0, 0, "h"});
    CHECK(index.set("a", stamp, "h", 999));
    CHECK(index.files().at("a") == history::IndexedFile{0, 0, "h"});
}

TEST_CASE("the file index's clock is the file system's and leaves no file behind") {
    TempDir dir("history_outside_clock");
    const history::FileIndex index(dir.path + "/state");
    const auto clock = index.clock();
    REQUIRE(clock.has_value());
    put(dir.path, "after.txt", "a");
    const auto stamp = platform::file_stamp(dir.path + "/after.txt");
    REQUIRE(stamp.has_value());
    CHECK(stamp->modified >= *clock);
    // list_files skips names starting with '.', as the clock's file's does.
    CHECK(std::filesystem::is_empty(dir.path + "/state"));
}

TEST_CASE("a file written again in the tick the history indexed it in is an outside edit") {
    TempDir dir("history_outside_racy");
    const std::string file = dir.path + "/notes.txt";
    put(dir.path, "notes.txt", "one");
    const auto tick = ahead_of_clock();
    std::filesystem::last_write_time(file, tick);
    auto recorder = open_recorder(dir.path);
    // Written in the history's tick: the index keeps the hash but no stamp.
    CHECK(indexed(dir.path, "notes.txt") == history::IndexedFile{0, 0, slash::sha256_hex("one")});
    put(dir.path, "notes.txt", "two");
    std::filesystem::last_write_time(file, tick);
    auto scanned = recorder->scan_outside();
    REQUIRE(scanned.ok());
    CHECK(scanned.value() == std::vector<std::string>{"notes.txt"});

    // Written before the history's clock, the file keeps its stamp.
    std::filesystem::last_write_time(file, std::filesystem::file_time_type::clock::now() -
                                               std::chrono::hours(1));
    CHECK(recorder->scan_outside().value().empty());
    const auto stamp = platform::file_stamp(file);
    REQUIRE(stamp.has_value());
    CHECK(indexed(dir.path, "notes.txt") ==
          history::IndexedFile{stamp->modified, stamp->size, slash::sha256_hex("two")});
    CHECK(outside_entries(recorder->store()).size() == 1);
}

TEST_CASE("a write after the engine's in the same tick is an outside edit") {
    TempDir dir("history_outside_racy_own");
    const std::string file = dir.path + "/notes.txt";
    put(dir.path, "notes.txt", "one");
    auto recorder = open_recorder(dir.path);
    // The engine writes "two" and records it in one tick; another writer puts "six", the same
    // size, in that tick too.
    const auto tick = ahead_of_clock();
    put(dir.path, "notes.txt", "two");
    std::filesystem::last_write_time(file, tick);
    history::EntryInput input;
    input.client = "agent";
    input.command = "storyboard.edit";
    input.files.push_back({"notes.txt", "one", "two"});
    REQUIRE(recorder->record(std::move(input)).ok());
    CHECK(indexed(dir.path, "notes.txt") == history::IndexedFile{0, 0, slash::sha256_hex("two")});
    put(dir.path, "notes.txt", "six");
    std::filesystem::last_write_time(file, tick);
    auto scanned = recorder->scan_outside();
    REQUIRE(scanned.ok());
    CHECK(scanned.value() == std::vector<std::string>{"notes.txt"});
    const std::vector<json::Value> outside = outside_entries(recorder->store());
    REQUIRE(outside.size() == 1);
    const json::Value* pair = outside[0].find("files")->find("notes.txt");
    REQUIRE(pair != nullptr);
    CHECK(pair->as_array()[0].as_string() == slash::sha256_hex("two"));
    CHECK(pair->as_array()[1].as_string() == slash::sha256_hex("six"));
}

TEST_CASE("a damaged or missing index is made again, not read as empty") {
    TempDir dir("history_outside_damaged");
    put(dir.path, "a.txt", "alpha");
    put(dir.path, "b.txt", "beta");
    auto recorder = open_recorder(dir.path);
    const std::string index = dir.path + "/.slash/history-state/index.json";
    for (const std::string_view damaged :
         {std::string_view(R"({})"), std::string_view(R"({"files": []})"),
          std::string_view(R"([1, 2])"), std::string_view(R"({"files": {"a.txt": {"size": 5}}})"),
          std::string_view("")}) {
        CAPTURE(damaged);
        if (damaged.empty()) {
            REQUIRE(platform::remove_file(index).ok());
        } else {
            REQUIRE(platform::write_file(index, damaged).ok());
        }
        // Made again from the files as they are: nothing looks new.
        auto scanned = recorder->scan_outside();
        REQUIRE(scanned.ok());
        CHECK(scanned.value().empty());
        CHECK(outside_entries(recorder->store()).empty());
    }
    // And the index made again still knows each file's bytes.
    put(dir.path, "a.txt", "alpha, edited");
    auto scanned = recorder->scan_outside();
    REQUIRE(scanned.ok());
    REQUIRE(scanned.value().size() == 1);
    const std::vector<json::Value> outside = outside_entries(recorder->store());
    REQUIRE(outside.size() == 1);
    const json::Value* pair = outside[0].find("files")->find("a.txt");
    REQUIRE(pair != nullptr);
    CHECK(pair->as_array()[0].as_string() == slash::sha256_hex("alpha"));
}

TEST_CASE("a paused recorder scans nothing and keeps its once-a-second pace") {
    TempDir dir("history_outside_paused");
    put(dir.path, "a.txt", "alpha");
    auto clock = std::make_shared<std::int64_t>(1795352703120);
    auto recorder = open_recorder(dir.path, {"m1", "s1"}, clock);
    recorder->pause();
    put(dir.path, "a.txt", "beta");
    *clock += 1000;
    CHECK(recorder->maybe_scan().value().empty());
    CHECK(outside_entries(recorder->store()).empty());
    recorder->resume();
    // The paused look counted, so the next waits a second from it.
    CHECK(recorder->maybe_scan().value().empty());
    *clock += 1000;
    CHECK(recorder->maybe_scan().value().size() == 1);
}

TEST_CASE("two sessions see an outside edit once") {
    TempDir dir("history_outside_two");
    put(dir.path, "notes.txt", "one");
    auto first = open_recorder(dir.path, {"m1", "s1"});
    auto second = open_recorder(dir.path, {"m1", "s2"});
    put(dir.path, "notes.txt", "edited by an editor");
    auto a = first->scan_outside();
    auto b = second->scan_outside();
    REQUIRE(a.ok());
    REQUIRE(b.ok());
    CHECK(a.value().size() + b.value().size() == 1);

    // Both recorders read the one store: the edit is in it once.
    CHECK(outside_entries(first->store()).size() == 1);
    CHECK(outside_entries(second->store()).size() == 1);
}

TEST_CASE("ignored folders and the store are never tracked") {
    TempDir dir("history_outside_ignored");
    put(dir.path, "keep.txt", "k");
    put(dir.path, "build/x", "x");
    put(dir.path, ".slash/y", "y");
    put(dir.path, "node_modules/z", "z");
    history::Settings shared;
    shared.mode = history::Settings::Mode::Shared;
    auto recorder = open_recorder(dir.path, {"m1", "s1"}, nullptr, shared);
    put(dir.path, "build/x", "x2");
    put(dir.path, ".slash/y", "y2");
    put(dir.path, "node_modules/z", "z2");
    // A shared store sits in a visible folder of the project.
    put(dir.path, "history/objects/ab/cd", "o");
    auto scanned = recorder->scan_outside();
    REQUIRE(scanned.ok());
    CHECK(scanned.value().empty());

    auto index = history::FileIndex::load(dir.path + "/.slash/history-state");
    REQUIRE(index.ok());
    CHECK(index.value().files().size() == 1);
    CHECK(index.value().files().contains("keep.txt"));
}

TEST_CASE("the first open keeps every file as the start snapshot") {
    TempDir dir("history_outside_start");
    put(dir.path, "a.txt", "alpha");
    put(dir.path, "levels/b.scene.json", "{}\n");
    const std::string binary("\x89PNG\r\n\x1a\n\0\0\xff\xfe", 12);
    put(dir.path, "art/c.png", binary);
    auto recorder = open_recorder(dir.path);

    auto snapshots = recorder->store().snapshots();
    REQUIRE(snapshots.ok());
    REQUIRE(snapshots.value().size() == 1);
    const json::Value& start = snapshots.value()[0];
    CHECK(json::string_at(start, "id") == "start");
    CHECK(json::string_at(start, "label") == "start");
    CHECK(json::string_at(start, "writer") == "m1/s1");
    CHECK(start.find("world") != nullptr);
    CHECK(start.find("world")->is_null());
    CHECK(start.find("frame")->is_null());
    const json::Value* files = start.find("files");
    REQUIRE(files != nullptr);
    CHECK(files->as_object().size() == 3);
    const std::string hash = json::string_at(*files, "art/c.png");
    CHECK(hash == slash::sha256_hex(binary));
    CHECK(recorder->store().get(hash).value() == binary);
    CHECK(recorder->store().get(json::string_at(*files, "a.txt")).value() == "alpha");

    // A second open of the same project makes no second snapshot.
    auto reopened = open_recorder(dir.path, {"m1", "s2"});
    CHECK(reopened->store().snapshots().value().size() == 1);
}

TEST_CASE("a machine with no index builds one from the files as they are") {
    TempDir dir("history_outside_noindex");
    put(dir.path, "a.txt", "alpha");
    { auto recorder = open_recorder(dir.path); }
    // Another machine joins a shared history: the store has a snapshot, this machine no index.
    REQUIRE(platform::remove_file(dir.path + "/.slash/history-state/index.json").ok());
    put(dir.path, "a.txt", "alpha, changed while no history was open");
    auto recorder = open_recorder(dir.path, {"m2", "s1"});
    CHECK(recorder->store().snapshots().value().size() == 1);
    CHECK(entries(recorder->store()).empty());
    auto scanned = recorder->scan_outside();
    REQUIRE(scanned.ok());
    CHECK(scanned.value().empty());
}

TEST_CASE("a removed file is recorded with no after") {
    TempDir dir("history_outside_removed");
    put(dir.path, "a.txt", "alpha");
    put(dir.path, "b.txt", "beta");
    auto recorder = open_recorder(dir.path);
    REQUIRE(platform::remove_file(dir.path + "/b.txt").ok());
    auto scanned = recorder->scan_outside();
    REQUIRE(scanned.ok());
    REQUIRE(scanned.value().size() == 1);
    CHECK(scanned.value()[0] == "b.txt");
    const std::vector<json::Value> outside = outside_entries(recorder->store());
    REQUIRE(outside.size() == 1);
    const json::Value* pair = outside[0].find("files")->find("b.txt");
    REQUIRE(pair != nullptr);
    CHECK(pair->as_array()[0].as_string() == slash::sha256_hex("beta"));
    CHECK(pair->as_array()[1].is_null());
    CHECK(recorder->scan_outside().value().empty());
}

TEST_CASE("maybe_scan looks at most once a second") {
    TempDir dir("history_outside_maybe");
    put(dir.path, "a.txt", "alpha");
    auto clock = std::make_shared<std::int64_t>(1795352703120);
    auto recorder = open_recorder(dir.path, {"m1", "s1"}, clock);
    put(dir.path, "a.txt", "beta");
    // Opening just indexed everything, so a scan right after it waits.
    CHECK(recorder->maybe_scan().value().empty());
    *clock += 999;
    CHECK(recorder->maybe_scan().value().empty());
    *clock += 1;
    CHECK(recorder->maybe_scan().value().size() == 1);
    put(dir.path, "a.txt", "gamma");
    CHECK(recorder->maybe_scan().value().empty());
    *clock += 1000;
    CHECK(recorder->maybe_scan().value().size() == 1);
}

namespace {

// A session over a temp project with a history recorder, as the hosts make one.
struct SavingSession {
    TempDir dir;
    slash::world::ComponentRegistry components;
    command::Registry commands;
    std::unique_ptr<history::Recorder> recorder;
    std::unique_ptr<command::Session> session;

    explicit SavingSession(std::string name) : dir(std::move(name)) {
        slash::world::register_builtin_components(components);
        command::register_builtin_commands(commands);
        recorder = open_recorder(dir.path);
        command::SessionOptions options;
        options.project_root = dir.path;
        options.capture_logs = false;
        options.history = recorder.get();
        session = std::make_unique<command::Session>(components, commands, options);
    }
};

} // namespace

TEST_CASE("scene.save is recorded, so the next scan finds no outside edit") {
    SavingSession s("history_outside_save");
    REQUIRE(s.session->call("entity.create", json::Object{{"id", "crate"}}).ok);
    const auto saved =
        s.session->call("scene.save", json::Object{{"path", "levels/yard.scene.json"}});
    REQUIRE(saved.ok);
    const std::string text = platform::read_file(s.dir.path + "/levels/yard.scene.json").value();

    std::vector<json::Value> saves;
    for (const json::Value& line : entries(s.recorder->store())) {
        if (json::string_at(line, "command") == "scene.save") {
            saves.push_back(line);
        }
    }
    REQUIRE(saves.size() == 1);
    const json::Value* pair = saves[0].find("files")->find("levels/yard.scene.json");
    REQUIRE(pair != nullptr);
    CHECK(pair->as_array()[0].is_null());
    CHECK(pair->as_array()[1].as_string() == slash::sha256_hex(text));
    CHECK(saves[0].find("draft") == nullptr);

    auto scanned = s.recorder->scan_outside();
    REQUIRE(scanned.ok());
    CHECK(scanned.value().empty());
    CHECK(outside_entries(s.recorder->store()).empty());

    // Saving again records the change from the first save.
    REQUIRE(s.session->call("entity.create", json::Object{{"id", "barrel"}}).ok);
    REQUIRE(s.session->call("scene.save", json::Object{}).ok);
    std::size_t save_entries = 0;
    for (const json::Value& line : entries(s.recorder->store())) {
        if (json::string_at(line, "command") == "scene.save") {
            ++save_entries;
        }
    }
    CHECK(save_entries == 2);
    CHECK(s.recorder->scan_outside().value().empty());
}

TEST_CASE("a session records an outside edit before the command that finds it") {
    TempDir dir("history_outside_session");
    put(dir.path, "notes.txt", "one");
    slash::world::ComponentRegistry components;
    command::Registry commands;
    slash::world::register_builtin_components(components);
    command::register_builtin_commands(commands);
    auto clock = std::make_shared<std::int64_t>(1795352703120);
    auto recorder = open_recorder(dir.path, {"m1", "s1"}, clock);
    command::SessionOptions options;
    options.project_root = dir.path;
    options.capture_logs = false;
    options.history = recorder.get();
    command::Session session(components, commands, options);

    put(dir.path, "notes.txt", "two");
    *clock += 1000;
    REQUIRE(session.call("entity.create", json::Object{{"id", "crate"}}).ok);
    const std::vector<json::Value> all = entries(recorder->store());
    REQUIRE(all.size() == 2);
    CHECK(json::string_at(all[0], "client") == "outside");
    CHECK(json::string_at(all[1], "command") == "entity.create");
}

TEST_CASE("a scan while another holds the index lock records nothing and doesn't wait") {
    TempDir dir("history_outside_contended");
    put(dir.path, "a.txt", "alpha");
    auto clock = std::make_shared<std::int64_t>(1795352703120);
    auto recorder = open_recorder(dir.path, {"m1", "s1"}, clock);
    put(dir.path, "a.txt", "beta");
    *clock += 1000;

    auto lock = platform::lock_file(dir.path + "/.slash/history-state/index.lock");
    REQUIRE(lock.ok());
    std::optional<platform::FileLock> held(std::move(lock).value());
    auto scan = std::async(std::launch::async, [&recorder] { return recorder->maybe_scan(); });
    const bool finished = scan.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    held.reset(); // Lets a scan that waits go on, so the test ends either way.
    auto scanned = scan.get();
    CHECK(finished);
    REQUIRE(scanned.ok());
    if (finished) {
        CHECK(scanned.value().empty());
        CHECK(outside_entries(recorder->store()).empty());
    }

    // The look counted for the once-a-second pace; a second later the edit is found.
    *clock += 999;
    CHECK(recorder->maybe_scan().value().empty());
    *clock += 1;
    CHECK(recorder->maybe_scan().value() == std::vector<std::string>{"a.txt"});
}

TEST_CASE("polling assets finds no outside edit; the next command does") {
    TempDir dir("history_outside_poll");
    put(dir.path, "notes.txt", "one");
    slash::world::ComponentRegistry components;
    command::Registry commands;
    slash::world::register_builtin_components(components);
    command::register_builtin_commands(commands);
    auto clock = std::make_shared<std::int64_t>(1795352703120);
    auto recorder = open_recorder(dir.path, {"m1", "s1"}, clock);
    command::SessionOptions options;
    options.project_root = dir.path;
    options.capture_logs = false;
    options.history = recorder.get();
    command::Session session(components, commands, options);

    put(dir.path, "notes.txt", "two");
    *clock += 1000;
    // The run, edit and serve loops poll every few ticks: no scan there.
    session.poll_assets();
    CHECK(outside_entries(recorder->store()).empty());
    REQUIRE(session.call("entity.create", json::Object{{"id", "crate"}}).ok);
    const std::vector<json::Value> all = entries(recorder->store());
    REQUIRE(all.size() == 2);
    CHECK(json::string_at(all[0], "client") == "outside");
    CHECK(json::string_at(all[1], "command") == "entity.create");
}

TEST_CASE("the first open stores files before it takes the index lock and keeps a start "
          "snapshot made meanwhile") {
    TempDir dir("history_outside_first_open");
    for (int i = 0; i < 20; ++i) {
        put(dir.path, "f" + std::to_string(i) + ".txt", "file " + std::to_string(i));
    }
    auto lock = platform::lock_file(dir.path + "/.slash/history-state/index.lock");
    REQUIRE(lock.ok());
    std::optional<platform::FileLock> held(std::move(lock).value());
    auto opening = std::async(std::launch::async, [&dir] {
        history::RecorderOptions options;
        options.project_root = dir.path;
        options.writer = {"m1", "s1"};
        return history::Recorder::open(std::move(options));
    });
    // The files reach the store while another process holds the lock.
    const std::string objects = dir.path + "/.slash/history/objects";
    bool stored = false;
    for (int tries = 0; tries < 500 && !stored; ++tries) {
        if (platform::exists(objects)) {
            auto listed = platform::list_files(objects);
            stored = listed.ok() && listed.value().size() >= 20;
        }
        if (!stored) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    CHECK(stored);
    // Another process makes the start snapshot meanwhile; the opener keeps it.
    {
        auto other = history::Store::open(dir.path + "/.slash/history");
        REQUIRE(other.ok());
        REQUIRE(other.value()
                    .put_snapshot("start", parse(R"({"id":"start","label":"theirs","files":{}})"))
                    .ok());
    }
    held.reset();
    auto opened = opening.get();
    REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
    auto snapshots = opened.value()->store().snapshots();
    REQUIRE(snapshots.ok());
    REQUIRE(snapshots.value().size() == 1);
    CHECK(json::string_at(snapshots.value()[0], "label") == "theirs");
    CHECK(platform::exists(dir.path + "/.slash/history-state/index.json"));
}

TEST_CASE("the first open of a large project says it is storing files") {
    TempDir dir("history_outside_many_files");
    for (int i = 0; i < 1001; ++i) {
        put(dir.path, "files/f" + std::to_string(i) + ".txt", std::to_string(i));
    }
    std::vector<std::string> lines;
    const slash::log::Sink previous = slash::log::sink();
    slash::log::set_sink(
        [&lines](slash::log::Level /*level*/, std::string_view line) { lines.emplace_back(line); });
    { auto recorder = open_recorder(dir.path); }
    slash::log::set_sink(previous);
    bool said = false;
    for (const std::string& line : lines) {
        if (line.find("history: storing files for the start snapshot") != std::string::npos &&
            line.find("1001") != std::string::npos) {
            said = true;
        }
    }
    CHECK(said);

    // A store with its start snapshot but no index of this machine's makes no snapshot: it
    // indexes the files without saying it is storing them for one.
    std::filesystem::remove(std::filesystem::path(dir.path) / ".slash/history-state/index.json");
    lines.clear();
    slash::log::set_sink(
        [&lines](slash::log::Level /*level*/, std::string_view line) { lines.emplace_back(line); });
    { auto recorder = open_recorder(dir.path); }
    slash::log::set_sink(previous);
    CHECK(std::filesystem::exists(std::filesystem::path(dir.path) /
                                  ".slash/history-state/index.json"));
    for (const std::string& line : lines) {
        CHECK(line.find("storing files for the start snapshot") == std::string::npos);
    }
}
