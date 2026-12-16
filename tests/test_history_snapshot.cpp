#include "slash/core/json.hpp"
#include "slash/core/sha256.hpp"
#include "slash/core/time.hpp"
#include "slash/history/log.hpp"
#include "slash/history/recorder.hpp"
#include "slash/history/snapshot.hpp"
#include "slash/history/store.hpp"
#include "slash/platform/file.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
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

void write(const std::string& root, std::string_view path, std::string_view text) {
    const std::string full = root + "/" + std::string(path);
    const std::size_t separator = full.find_last_of('/');
    REQUIRE(platform::create_directories(full.substr(0, separator)).ok());
    REQUIRE(platform::write_file(full, text).ok());
}

std::unique_ptr<history::Recorder> open_recorder(const std::string& root, history::Clock clock) {
    history::RecorderOptions options;
    options.project_root = root;
    options.writer = {"m1", "s1"};
    options.clock = std::move(clock);
    auto opened = history::Recorder::open(std::move(options));
    REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
    return std::move(opened).value();
}

history::SnapshotResult take(history::Recorder& recorder, std::string label,
                             history::SnapshotInput input = {}) {
    input.label = std::move(label);
    input.client = "agent";
    auto taken = recorder.snapshot(input);
    REQUIRE_MESSAGE(taken.ok(), (taken.ok() ? std::string() : taken.error().message));
    return std::move(taken).value();
}

std::vector<history::SnapshotInfo> list(history::Recorder& recorder) {
    auto listed = history::list_snapshots(recorder.store());
    REQUIRE_MESSAGE(listed.ok(), (listed.ok() ? std::string() : listed.error().message));
    return std::move(listed).value();
}

// What is on disk in the store: snapshot manifests, objects and log lines.
struct StoreState {
    std::size_t snapshots = 0;
    std::size_t objects = 0;
    std::size_t log_lines = 0;
    bool operator==(const StoreState&) const = default;
};

StoreState state_of(const history::Store& store) {
    StoreState state;
    const auto count_files = [&](const std::string& folder) {
        std::size_t count = 0;
        if (!std::filesystem::exists(folder)) {
            return count;
        }
        for (const auto& entry : std::filesystem::recursive_directory_iterator(folder)) {
            if (entry.is_regular_file()) {
                ++count;
            }
        }
        return count;
    };
    state.snapshots = count_files(store.dir() + "/snapshots");
    state.objects = count_files(store.dir() + "/objects");
    const std::string logs = store.dir() + "/logs";
    if (std::filesystem::exists(logs)) {
        for (const auto& entry : std::filesystem::recursive_directory_iterator(logs)) {
            if (!entry.is_regular_file()) {
                continue;
            }
            auto text = platform::read_file(entry.path().string());
            REQUIRE(text.ok());
            state.log_lines += static_cast<std::size_t>(std::ranges::count(text.value(), '\n'));
        }
    }
    return state;
}

using ReadNow = std::function<slash::Result<std::optional<std::string>>(const std::string&)>;

ReadNow read_now_in(const std::string& root) {
    return [root](const std::string& path) -> slash::Result<std::optional<std::string>> {
        const std::string full = root + "/" + path;
        if (!platform::exists(full)) {
            return std::optional<std::string>{};
        }
        auto bytes = platform::read_file(full);
        if (!bytes) {
            return bytes.error();
        }
        return std::optional<std::string>(std::move(bytes).value());
    };
}

bool has_outside_entry(history::Recorder& recorder, std::string_view path) {
    auto changes = history::read_changes(recorder.store());
    REQUIRE(changes.ok());
    for (const history::Change& change : changes.value()) {
        for (const history::Entry& entry : change.entries) {
            const json::Value* files = entry.line.find("files");
            if (json::string_at(entry.line, "client") == "outside" && files != nullptr &&
                files->find(path) != nullptr) {
                return true;
            }
        }
    }
    return false;
}

history::SnapshotInput input_named(std::string label) {
    history::SnapshotInput input;
    input.label = std::move(label);
    input.client = "agent";
    return input;
}

} // namespace

TEST_CASE("a snapshot records outside edits first and reuses unchanged objects") {
    const TempDir root("history_snapshot_outside");
    write(root.path, "a.txt", "a");
    write(root.path, "b.txt", "b");
    auto now = std::make_shared<std::int64_t>(1000);
    auto recorder = open_recorder(root.path, [now] { return *now; });

    *now = 2000;
    const history::SnapshotResult one = take(*recorder, "one");
    CHECK(one.files == 2);
    CHECK(one.stored == 0);

    write(root.path, "b.txt", "bb edited");
    *now = 3000;
    const history::SnapshotResult two = take(*recorder, "two");
    CHECK(two.files == 2);
    CHECK(two.stored == 1);
    auto changes = history::read_changes(recorder->store());
    REQUIRE(changes.ok());
    bool found = false;
    for (const history::Change& change : changes.value()) {
        for (const history::Entry& entry : change.entries) {
            if (json::string_at(entry.line, "client") != "outside") {
                continue;
            }
            const json::Value* files = entry.line.find("files");
            REQUIRE(files != nullptr);
            CHECK(files->find("b.txt") != nullptr);
            found = true;
        }
    }
    CHECK(found);
    CHECK(two.manifest.find("files")->find("b.txt")->as_string() == slash::sha256_hex("bb edited"));

    *now = 4000;
    const history::SnapshotResult three = take(*recorder, "three");
    CHECK(three.stored == 0);
    CHECK(three.id != two.id);
}

TEST_CASE("the manifest extends start's") {
    const TempDir root("history_snapshot_manifest");
    write(root.path, "a.txt", "a");
    auto now = std::make_shared<std::int64_t>(1000);
    auto recorder = open_recorder(root.path, [now] { return *now; });

    *now = 2000;
    history::SnapshotInput input;
    input.world = history::SnapshotWorld{"yard.scene.json", true,
                                         json::parse(R"({"entities": {"crate": {}}})").value()};
    input.frame = history::SnapshotFrame{"PNGBYTES", 2, 1};
    const history::SnapshotResult plain = take(*recorder, "with world", input);
    CHECK(plain.stored == 2);

    const json::Object& manifest = plain.manifest.as_object();
    for (const char* key :
         {"id", "label", "time", "writer", "client", "files", "count", "world", "frame"}) {
        CHECK_MESSAGE(manifest.contains(key), key);
    }
    CHECK(manifest.size() == 9);
    CHECK(json::string_at(plain.manifest, "label") == "with world");
    CHECK(json::string_at(plain.manifest, "writer") == "m1/s1");
    CHECK(json::string_at(plain.manifest, "client") == "agent");
    CHECK(json::string_at(plain.manifest, "time") == slash::format_utc_time(2000));
    CHECK(plain.manifest.find("count")->as_int() == 1);

    CHECK(plain.id.size() == 64);
    json::Value without_id = plain.manifest;
    without_id.as_object().erase("id");
    CHECK(plain.id == slash::sha256_hex(json::write(without_id, json::Style::Compact)));
    CHECK(json::string_at(plain.manifest, "id") == plain.id);

    const json::Value* world = plain.manifest.find("world");
    REQUIRE(world != nullptr);
    CHECK(json::string_at(*world, "scene") == "yard.scene.json");
    CHECK(world->find("unsaved")->as_bool());
    auto content = recorder->store().get(json::string_at(*world, "object"));
    REQUIRE(content.ok());
    CHECK(content.value() == R"({"entities":{"crate":{}}})");

    const json::Value* frame = plain.manifest.find("frame");
    REQUIRE(frame != nullptr);
    CHECK(frame->find("width")->as_int() == 2);
    CHECK(frame->find("height")->as_int() == 1);
    auto png = recorder->store().get(json::string_at(*frame, "object"));
    REQUIRE(png.ok());
    CHECK(png.value() == "PNGBYTES");
    CHECK(recorder->store().has_snapshot(plain.id));

    // Extra keys land in the manifest and change the ID.
    history::SnapshotInput checkpoint = input;
    checkpoint.extra = json::parse(R"({"checkpoint": {"n": 1}})").value();
    const history::SnapshotResult marked = take(*recorder, "with world", checkpoint);
    CHECK(marked.manifest.find("checkpoint") != nullptr);
    CHECK(marked.manifest.find("checkpoint")->find("n")->as_int() == 1);
    CHECK(marked.id != plain.id);
}

TEST_CASE("more than 256 files are kept as an object") {
    const TempDir root("history_snapshot_many");
    for (int i = 0; i < 300; ++i) {
        write(root.path, "f/" + std::to_string(i) + ".txt", "file " + std::to_string(i));
    }
    auto now = std::make_shared<std::int64_t>(1000);
    auto recorder = open_recorder(root.path, [now] { return *now; });
    *now = 2000;
    const history::SnapshotResult taken = take(*recorder, "many");
    CHECK(taken.files == 300);
    const json::Value* files = taken.manifest.find("files");
    REQUIRE(files != nullptr);
    CHECK(files->as_object().size() == 1);
    CHECK_FALSE(json::string_at(*files, "$object").empty());
    CHECK(taken.manifest.find("count")->as_int() == 300);

    const std::vector<history::SnapshotInfo> listed = list(*recorder);
    const history::SnapshotMatch match = history::find_snapshot(listed, "many");
    REQUIRE(match.found != nullptr);
    CHECK(match.found->files == 300);
    auto loaded = history::load_snapshot(recorder->store(), *match.found);
    REQUIRE(loaded.ok());
    const json::Value* full = loaded.value().find("files");
    REQUIRE(full != nullptr);
    CHECK(full->as_object().size() == 300);
    CHECK(json::string_at(*full, "f/7.txt") == slash::sha256_hex("file 7"));
}

TEST_CASE("a snapshot closes the open change and waits while paused") {
    const TempDir root("history_snapshot_change");
    write(root.path, "a.txt", "a");
    auto now = std::make_shared<std::int64_t>(1000);
    auto recorder = open_recorder(root.path, [now] { return *now; });

    history::EntryInput entry;
    entry.client = "agent";
    entry.command = "entity.create";
    REQUIRE(recorder->record(entry).ok());
    *now = 1100;
    take(*recorder, "between");
    *now = 1200;
    REQUIRE(recorder->record(entry).ok());

    auto changes = history::read_changes(recorder->store());
    REQUIRE(changes.ok());
    std::size_t agent_changes = 0;
    for (const history::Change& change : changes.value()) {
        if (change.entries.front().line.find("client")->as_string() == "agent") {
            ++agent_changes;
            CHECK(change.entries.size() == 1);
        }
    }
    CHECK(agent_changes == 2);

    recorder->pause();
    history::SnapshotInput paused_input;
    paused_input.label = "paused";
    paused_input.client = "agent";
    auto refused = recorder->snapshot(paused_input);
    REQUIRE_FALSE(refused.ok());
    CHECK(refused.error().code == slash::ErrorCode::InvalidArgument);
    CHECK(refused.error().message == "snapshots wait until the game stops playing");
    recorder->resume();
    *now = 1300;
    CHECK(recorder->snapshot(paused_input).ok());
}

TEST_CASE("list_snapshots without dropped worlds reads the manifests alone") {
    const TempDir root("history_snapshot_manifests_only");
    write(root.path, "a.txt", "a");
    auto now = std::make_shared<std::int64_t>(1000);
    auto recorder = open_recorder(root.path, [now] { return *now; });
    *now = 2000;
    const history::SnapshotResult first = take(*recorder, "before");
    *now = 4000;
    const json::Value world = json::parse(R"({"entities": {"crate": {}}})").value();
    REQUIRE(recorder->dropped("yard.scene.json", world, "agent").ok());

    const auto all = history::list_snapshots(recorder->store());
    REQUIRE(all.ok());
    CHECK(std::ranges::any_of(all.value(),
                              [](const history::SnapshotInfo& info) { return info.dropped; }));
    const auto manifests = history::list_snapshots(recorder->store(), false);
    REQUIRE(manifests.ok());
    CHECK(std::ranges::none_of(manifests.value(),
                               [](const history::SnapshotInfo& info) { return info.dropped; }));
    CHECK(std::ranges::any_of(
        manifests.value(), [&](const history::SnapshotInfo& info) { return info.id == first.id; }));
    CHECK(manifests.value().size() + 1 == all.value().size());
}

TEST_CASE("snapshots and dropped worlds are listed newest first and found by ID, prefix, start "
          "or label") {
    const TempDir root("history_snapshot_list");
    write(root.path, "a.txt", "a");
    auto now = std::make_shared<std::int64_t>(1000);
    auto recorder = open_recorder(root.path, [now] { return *now; });

    *now = 2000;
    const history::SnapshotResult first = take(*recorder, "before");
    write(root.path, "a.txt", "changed");
    *now = 3000;
    const history::SnapshotResult second = take(*recorder, "before");
    *now = 4000;
    const json::Value world = json::parse(R"({"entities": {"crate": {}}})").value();
    REQUIRE(recorder->dropped("yard.scene.json", world, "agent").ok());

    const std::vector<history::SnapshotInfo> listed = list(*recorder);
    REQUIRE(listed.size() == 4);
    CHECK(listed[0].dropped);
    CHECK(listed[0].label == "dropped: yard.scene.json");
    CHECK(listed[0].scene == std::optional<std::string>("yard.scene.json"));
    CHECK(listed[0].unsaved);
    CHECK(listed[0].id == slash::sha256_hex(json::write(world, json::Style::Compact)));
    CHECK(listed[1].id == second.id);
    CHECK(listed[2].id == first.id);
    CHECK(listed[3].id == "start");
    CHECK_FALSE(listed[1].scene.has_value());
    CHECK(listed[1].files == 1);
    CHECK(listed[1].writer == "m1/s1");
    CHECK(listed[1].client == "agent");

    CHECK(history::find_snapshot(listed, "start").found == &listed[3]);
    CHECK(history::find_snapshot(listed, "before").found == &listed[1]);
    CHECK(history::find_snapshot(listed, first.id).found == &listed[2]);
    CHECK(history::find_snapshot(listed, first.id.substr(0, 6)).found == &listed[2]);
    const history::SnapshotMatch dropped =
        history::find_snapshot(listed, listed[0].id.substr(0, 8));
    REQUIRE(dropped.found != nullptr);
    CHECK(dropped.found->dropped);
    const history::SnapshotMatch typo = history::find_snapshot(listed, "befor");
    CHECK(typo.found == nullptr);
    CHECK(typo.suggestion == "before");

    auto manifest = history::load_snapshot(recorder->store(), listed[0]);
    REQUIRE(manifest.ok());
    CHECK(manifest.value().find("dropped")->as_bool());
    CHECK(manifest.value().find("count")->as_int() == 0);
    CHECK(manifest.value().find("world")->find("object")->as_string() == listed[0].id);
    CHECK(manifest.value().find("world")->find("unsaved")->as_bool());

    // Two IDs that share their first four digits make a prefix ambiguous.
    std::string shared;
    std::map<std::string, std::string> by_prefix;
    for (int i = 0; i < 4000 && shared.empty(); ++i) {
        *now += 10;
        const history::SnapshotResult taken = take(*recorder, "n" + std::to_string(i));
        const auto [it, inserted] = by_prefix.emplace(taken.id.substr(0, 4), taken.id);
        if (!inserted) {
            shared = it->first;
        }
    }
    REQUIRE_FALSE(shared.empty());
    const std::vector<history::SnapshotInfo> more = list(*recorder);
    const history::SnapshotMatch ambiguous = history::find_snapshot(more, shared);
    CHECK(ambiguous.found == nullptr);
    CHECK(ambiguous.candidates.size() == 2);
}

TEST_CASE("plan_restore adds, changes and removes files, limited by paths") {
    const TempDir root("history_snapshot_restore");
    write(root.path, "a.txt", "1");
    write(root.path, "d/b.txt", "2");
    auto now = std::make_shared<std::int64_t>(1000);
    auto recorder = open_recorder(root.path, [now] { return *now; });
    *now = 2000;
    const history::SnapshotResult taken = take(*recorder, "base");

    write(root.path, "a.txt", "nine");
    REQUIRE(platform::remove_file(root.path + "/d/b.txt").ok());
    write(root.path, "c.txt", "new");
    auto hashes = recorder->tracked_hashes(false);
    REQUIRE(hashes.ok());
    const auto read_now =
        [&](const std::string& path) -> slash::Result<std::optional<std::string>> {
        const std::string full = root.path + "/" + path;
        if (!platform::exists(full)) {
            return std::optional<std::string>{};
        }
        auto bytes = platform::read_file(full);
        if (!bytes) {
            return bytes.error();
        }
        return std::optional<std::string>(std::move(bytes).value());
    };

    auto plan =
        history::plan_restore(recorder->store(), taken.manifest, hashes.value(), {}, read_now);
    REQUIRE_MESSAGE(plan.ok(), (plan.ok() ? std::string() : plan.error().message));
    REQUIRE(plan.value().files.size() == 3);
    CHECK(plan.value().files[0].path == "a.txt");
    CHECK(plan.value().files[0].before == std::optional<std::string>("nine"));
    CHECK(plan.value().files[0].after == std::optional<std::string>("1"));
    CHECK(plan.value().files[1].path == "c.txt");
    CHECK(plan.value().files[1].before == std::optional<std::string>("new"));
    CHECK_FALSE(plan.value().files[1].after.has_value());
    CHECK(plan.value().files[2].path == "d/b.txt");
    CHECK_FALSE(plan.value().files[2].before.has_value());
    CHECK(plan.value().files[2].after == std::optional<std::string>("2"));

    auto limited =
        history::plan_restore(recorder->store(), taken.manifest, hashes.value(), {"d"}, read_now);
    REQUIRE(limited.ok());
    REQUIRE(limited.value().files.size() == 1);
    CHECK(limited.value().files[0].path == "d/b.txt");

    CHECK_FALSE(history::restore_path_problem("/x").empty());
    CHECK_FALSE(history::restore_path_problem("../x").empty());
    CHECK_FALSE(history::restore_path_problem("d/../../x").empty());
    CHECK_FALSE(history::restore_path_problem(".slash/index.json").empty());
    CHECK_FALSE(history::restore_path_problem(".slash").empty());
    CHECK(history::restore_path_problem("d/b.txt").empty());
    CHECK(history::restore_path_problem("d").empty());

    // A missing object fails the plan and names the file.
    const std::string hash = slash::sha256_hex("1");
    REQUIRE(std::filesystem::remove(recorder->store().dir() + "/objects/" + hash.substr(0, 2) +
                                    "/" + hash.substr(2)));
    auto broken =
        history::plan_restore(recorder->store(), taken.manifest, hashes.value(), {}, read_now);
    REQUIRE_FALSE(broken.ok());
    CHECK(broken.error().message.find("a.txt") != std::string::npos);
}

TEST_CASE("a snapshot waits for the index lock and records the outside edit it finds") {
    const TempDir root("history_snapshot_lock");
    write(root.path, "a.txt", "a");
    auto now = std::make_shared<std::int64_t>(1000);
    auto recorder = open_recorder(root.path, [now] { return *now; });
    write(root.path, "a.txt", "edited outside");
    *now = 2000;

    auto lock = platform::lock_file(root.path + "/.slash/history-state/index.lock");
    REQUIRE(lock.ok());
    std::optional<platform::FileLock> held(std::move(lock).value());
    auto pending = std::async(std::launch::async, [&recorder] {
        history::SnapshotInput input;
        input.label = "locked";
        input.client = "agent";
        return recorder->snapshot(input);
    });
    const bool waited =
        pending.wait_for(std::chrono::milliseconds(200)) != std::future_status::ready;
    held.reset(); // Lets the snapshot go on, so the test ends either way.
    auto taken = pending.get();
    CHECK(waited);
    REQUIRE_MESSAGE(taken.ok(), (taken.ok() ? std::string() : taken.error().message));
    CHECK(has_outside_entry(*recorder, "a.txt"));
    CHECK(taken.value().manifest.find("files")->find("a.txt")->as_string() ==
          slash::sha256_hex("edited outside"));
}

TEST_CASE("tracked_hashes waits for the index lock") {
    const TempDir root("history_snapshot_hashes_lock");
    write(root.path, "a.txt", "a");
    auto now = std::make_shared<std::int64_t>(1000);
    auto recorder = open_recorder(root.path, [now] { return *now; });

    auto lock = platform::lock_file(root.path + "/.slash/history-state/index.lock");
    REQUIRE(lock.ok());
    std::optional<platform::FileLock> held(std::move(lock).value());
    auto pending =
        std::async(std::launch::async, [&recorder] { return recorder->tracked_hashes(false); });
    const bool waited =
        pending.wait_for(std::chrono::milliseconds(200)) != std::future_status::ready;
    held.reset();
    auto hashes = pending.get();
    CHECK(waited);
    REQUIRE(hashes.ok());
    CHECK(hashes.value().at("a.txt") == slash::sha256_hex("a"));
}

TEST_CASE("a refused snapshot writes nothing") {
    const TempDir root("history_snapshot_refused");
    write(root.path, "a.txt", "a");
    auto now = std::make_shared<std::int64_t>(1000);
    auto recorder = open_recorder(root.path, [now] { return *now; });
    write(root.path, "a.txt", "edited outside, not yet recorded");
    *now = 2000;

    history::SnapshotInput input = input_named("refused");
    input.world = history::SnapshotWorld{"yard.scene.json", false,
                                         json::parse(R"({"entities": {"crate": {}}})").value()};
    input.frame = history::SnapshotFrame{"png bytes", 2, 1};
    const StoreState before = state_of(recorder->store());

    input.extra = json::parse("3").value();
    CHECK_FALSE(recorder->snapshot(input).ok());
    CHECK(state_of(recorder->store()) == before);

    input.extra = json::parse(R"({"label": 1})").value();
    auto reserved = recorder->snapshot(input);
    REQUIRE_FALSE(reserved.ok());
    CHECK(reserved.error().message == "a snapshot's extra fields cannot set \"label\"");
    CHECK(state_of(recorder->store()) == before);

    input.extra = json::Object{};
    recorder->pause();
    CHECK_FALSE(recorder->snapshot(input).ok());
    CHECK(state_of(recorder->store()) == before);
    recorder->resume();
    CHECK(recorder->snapshot(input).ok());
}

#ifndef _WIN32
namespace {

// Puts a file's permissions back, so the temp folder can be removed.
struct RestoreMode {
    std::string path;
    ~RestoreMode() {
        std::error_code ignored;
        std::filesystem::permissions(path, std::filesystem::perms::owner_all,
                                     std::filesystem::perm_options::add, ignored);
    }
    RestoreMode(const RestoreMode&) = delete;
    RestoreMode& operator=(const RestoreMode&) = delete;
    explicit RestoreMode(std::string file) : path(std::move(file)) {}
    RestoreMode(RestoreMode&&) = delete;
    RestoreMode& operator=(RestoreMode&&) = delete;
};

} // namespace

TEST_CASE("an unreadable tracked file fails the snapshot") {
    const TempDir root("history_snapshot_unreadable");
    write(root.path, "a.txt", "a");
    write(root.path, "b.txt", "b");
    auto now = std::make_shared<std::int64_t>(1000);
    auto recorder = open_recorder(root.path, [now] { return *now; });
    write(root.path, "b.txt", "changed so its stamp differs");
    const std::string file = root.path + "/b.txt";
    const RestoreMode restore(file);
    std::filesystem::permissions(file, std::filesystem::perms::none);
    if (platform::read_file(file).ok()) {
        MESSAGE("the file is still readable (running as root); skipping");
        return;
    }
    *now = 2000;
    auto taken = recorder->snapshot(input_named("unreadable"));
    REQUIRE_FALSE(taken.ok());
    CHECK(taken.error().message.find("b.txt") != std::string::npos);
    auto hashes = recorder->tracked_hashes(false);
    REQUIRE_FALSE(hashes.ok());
    CHECK(hashes.error().message.find("b.txt") != std::string::npos);
}
#endif

TEST_CASE("256 files stay inline and 257 are kept as an object") {
    for (const int count : {256, 257}) {
        const TempDir root("history_snapshot_limit_" + std::to_string(count));
        for (int i = 0; i < count; ++i) {
            write(root.path, "f/" + std::to_string(i) + ".txt", "file " + std::to_string(i));
        }
        auto now = std::make_shared<std::int64_t>(1000);
        auto recorder = open_recorder(root.path, [now] { return *now; });
        *now = 2000;
        const history::SnapshotResult taken = take(*recorder, "edge");
        CHECK(taken.files == static_cast<std::size_t>(count));
        CHECK(taken.manifest.find("count")->as_int() == count);
        const json::Value* files = taken.manifest.find("files");
        REQUIRE(files != nullptr);
        if (count == 256) {
            CHECK(files->as_object().size() == 256);
            CHECK(files->find("$object") == nullptr);
        } else {
            CHECK(files->as_object().size() == 1);
            CHECK(files->find("$object") != nullptr);
        }
        const std::vector<history::SnapshotInfo> listed = list(*recorder);
        const history::SnapshotMatch match = history::find_snapshot(listed, "edge");
        REQUIRE(match.found != nullptr);
        auto loaded = history::load_snapshot(recorder->store(), *match.found);
        REQUIRE(loaded.ok());
        CHECK(loaded.value().find("files")->as_object().size() == static_cast<std::size_t>(count));
    }
}

TEST_CASE("a project file named $object is an ordinary file in a small snapshot") {
    const TempDir root("history_snapshot_dollar");
    write(root.path, "$object", "one");
    write(root.path, "a.txt", "two");
    auto now = std::make_shared<std::int64_t>(1000);
    auto recorder = open_recorder(root.path, [now] { return *now; });
    *now = 2000;
    const history::SnapshotResult taken = take(*recorder, "dollar");
    CHECK(taken.manifest.find("files")->as_object().size() == 2);

    const std::vector<history::SnapshotInfo> listed = list(*recorder);
    const history::SnapshotMatch match = history::find_snapshot(listed, "dollar");
    REQUIRE(match.found != nullptr);
    auto loaded = history::load_snapshot(recorder->store(), *match.found);
    REQUIRE(loaded.ok());
    CHECK(json::string_at(*loaded.value().find("files"), "$object") == slash::sha256_hex("one"));
    CHECK(json::string_at(*loaded.value().find("files"), "a.txt") == slash::sha256_hex("two"));

    write(root.path, "$object", "changed one");
    write(root.path, "a.txt", "changed two");
    auto hashes = recorder->tracked_hashes(false);
    REQUIRE(hashes.ok());
    auto plan = history::plan_restore(recorder->store(), loaded.value(), hashes.value(), {},
                                      read_now_in(root.path));
    REQUIRE_MESSAGE(plan.ok(), (plan.ok() ? std::string() : plan.error().message));
    REQUIRE(plan.value().files.size() == 2);
    CHECK(plan.value().files[0].path == "$object");
    CHECK(plan.value().files[0].after == std::optional<std::string>("one"));
    CHECK(plan.value().files[1].path == "a.txt");
    CHECK(plan.value().files[1].after == std::optional<std::string>("two"));
}

TEST_CASE("a world dropped twice is listed once, at its newest time") {
    const TempDir root("history_snapshot_dropped");
    write(root.path, "a.txt", "a");
    auto now = std::make_shared<std::int64_t>(1000);
    auto recorder = open_recorder(root.path, [now] { return *now; });
    const json::Value world = json::parse(R"({"entities": {"crate": {}}})").value();
    *now = 2000;
    REQUIRE(recorder->dropped("yard.scene.json", world, "agent").ok());
    *now = 3000;
    REQUIRE(recorder->dropped("yard.scene.json", world, "agent").ok());
    const json::Value other = json::parse(R"({"entities": {"barrel": {}}})").value();
    *now = 2500;
    REQUIRE(recorder->dropped("", other, "agent").ok());

    const std::vector<history::SnapshotInfo> listed = list(*recorder);
    REQUIRE(listed.size() == 3);
    CHECK(listed[0].dropped);
    CHECK(listed[0].label == "dropped: yard.scene.json");
    CHECK(listed[0].time == slash::format_utc_time(3000));
    CHECK(listed[1].dropped);
    CHECK(listed[1].label == "dropped: unsaved world");
    CHECK(listed[1].scene == std::optional<std::string>(""));
    CHECK(listed[2].id == "start");
}

TEST_CASE("a path limit names a folder, not a prefix of names") {
    const TempDir root("history_snapshot_limits");
    write(root.path, "d/x", "1");
    write(root.path, "dd/x", "2");
    auto now = std::make_shared<std::int64_t>(1000);
    auto recorder = open_recorder(root.path, [now] { return *now; });
    *now = 2000;
    const history::SnapshotResult taken = take(*recorder, "base");
    write(root.path, "d/x", "changed 1");
    write(root.path, "dd/x", "changed 2");
    auto hashes = recorder->tracked_hashes(false);
    REQUIRE(hashes.ok());
    for (const std::string limit : {"d", "d/"}) {
        auto plan = history::plan_restore(recorder->store(), taken.manifest, hashes.value(),
                                          {limit}, read_now_in(root.path));
        REQUIRE(plan.ok());
        REQUIRE_MESSAGE(plan.value().files.size() == 1, limit);
        CHECK(plan.value().files[0].path == "d/x");
    }
}

TEST_CASE("restore_path_problem refuses odd spellings") {
    for (const char* bad :
         {"",          "/x",       "\\x",    "C:/x",     "C:x",
          "..",        "../x",     "d/../x", "d\\..\\x", ".slash",
          ".slash/x",  ".SLASH/x", ".Slash", "./d",      "d/./b",
          "d\\b.txt",  "d//x",     "d//",    "d/b:c",    ".slash./history-state/index.json",
          ".slash /x", "d/x.",     "d /x",   "x ",       "d/..."}) {
        CHECK_MESSAGE(!history::restore_path_problem(bad).empty(), bad);
    }
    for (const char* fine : {"d", "d/", "d/b.txt", "a.txt", "slash/x", ".slashed/x", "d/.slash",
                             ".gitignore", "a.b/c", "a b/c"}) {
        CHECK_MESSAGE(history::restore_path_problem(fine).empty(), fine);
    }
}

TEST_CASE("plan_restore refuses a manifest that names a path it can't restore") {
    const TempDir root("history_snapshot_bad_manifest");
    write(root.path, "a.txt", "a");
    auto recorder = open_recorder(root.path, [] { return std::int64_t{1000}; });
    const std::string hash = slash::sha256_hex("a");
    const std::map<std::string, std::string, std::less<>> now_hashes;
    const auto read_now = read_now_in(root.path);

    for (const char* path : {"../x", ".slash/history-state/index.json"}) {
        json::Object files;
        files[path] = hash;
        json::Object manifest;
        manifest["files"] = json::Value(std::move(files));
        auto plan = history::plan_restore(recorder->store(), json::Value(std::move(manifest)),
                                          now_hashes, {"a.txt"}, read_now);
        REQUIRE_FALSE(plan.ok());
        CHECK(plan.error().code == slash::ErrorCode::InvalidArgument);
        CHECK(plan.error().message.find(path) != std::string::npos);
    }

    json::Object files;
    files["a.txt"] = static_cast<std::int64_t>(3);
    json::Object manifest;
    manifest["files"] = json::Value(std::move(files));
    auto plan = history::plan_restore(recorder->store(), json::Value(std::move(manifest)),
                                      now_hashes, {"zzz"}, read_now);
    REQUIRE_FALSE(plan.ok());
    CHECK(plan.error().code == slash::ErrorCode::InvalidArgument);
    CHECK(plan.error().message.find("a.txt") != std::string::npos);
    CHECK(plan.error().message.find("damaged") != std::string::npos);
}

TEST_CASE("plan_restore leaves out the paths the history ignores") {
    const TempDir root("history_snapshot_ignored");
    write(root.path, "a.txt", "a");
    auto recorder = open_recorder(root.path, [] { return std::int64_t{1000}; });
    // The store's own folder is always ignored; in shared mode it sits among the project's files.
    const std::string store_dir = recorder->options().settings.dir;
    CHECK(recorder->ignored(store_dir + "/logs/m2/s9.jsonl"));
    CHECK(recorder->ignored(store_dir));
    CHECK_FALSE(recorder->ignored("a.txt"));

    json::Object files;
    for (const char* path : {"a.txt", "build/x", "history/logs/m2/s9.jsonl"}) {
        files[path] = recorder->store().put(path).value();
    }
    json::Object manifest;
    manifest["files"] = json::Value(std::move(files));
    const json::Value value(std::move(manifest));
    const std::map<std::string, std::string, std::less<>> now_hashes;
    const auto read_now = read_now_in(root.path);
    const auto ignored = [](std::string_view path) {
        return path.starts_with("build/") || path.starts_with("history/");
    };

    auto plan = history::plan_restore(recorder->store(), value, now_hashes, {}, read_now, ignored);
    REQUIRE(plan.ok());
    REQUIRE(plan.value().files.size() == 1);
    CHECK(plan.value().files[0].path == "a.txt");
    CHECK(plan.value().files[0].after == std::optional<std::string>("a.txt"));

    // Naming an ignored folder changes nothing either.
    auto limited =
        history::plan_restore(recorder->store(), value, now_hashes, {"build"}, read_now, ignored);
    REQUIRE(limited.ok());
    CHECK(limited.value().files.empty());
}

TEST_CASE("plan_restore reads the file now for every path it plans") {
    const TempDir root("history_snapshot_read_now");
    write(root.path, "a.txt", "1");
    auto now = std::make_shared<std::int64_t>(1000);
    auto recorder = open_recorder(root.path, [now] { return *now; });
    *now = 2000;
    const history::SnapshotResult taken = take(*recorder, "base");

    // The recorder tracks nothing at a.txt now (an ignored path, say), yet bytes are there.
    const std::map<std::string, std::string, std::less<>> none;
    auto plan =
        history::plan_restore(recorder->store(), taken.manifest, none, {},
                              [](const std::string&) -> slash::Result<std::optional<std::string>> {
                                  return std::optional<std::string>("live bytes");
                              });
    REQUIRE(plan.ok());
    REQUIRE(plan.value().files.size() == 1);
    CHECK(plan.value().files[0].before == std::optional<std::string>("live bytes"));
    CHECK(plan.value().files[0].after == std::optional<std::string>("1"));
}

TEST_CASE("a hex prefix is found in upper case; a label that looks like hex is found last") {
    const TempDir root("history_snapshot_case");
    write(root.path, "a.txt", "a");
    auto now = std::make_shared<std::int64_t>(1000);
    auto recorder = open_recorder(root.path, [now] { return *now; });
    *now = 2000;
    const history::SnapshotResult taken = take(*recorder, "base");
    const std::vector<history::SnapshotInfo> listed = list(*recorder);
    std::string upper = taken.id.substr(0, 6);
    std::ranges::transform(upper, upper.begin(), [](char c) {
        return static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    });
    const history::SnapshotMatch found = history::find_snapshot(listed, upper);
    REQUIRE(found.found != nullptr);
    CHECK(found.found->id == taken.id);
    CHECK(history::find_snapshot(listed, "BASE").found == nullptr);

    // An ID that starts with a label's letters wins; here no ID starts with "cafe0".
    *now = 3000;
    take(*recorder, "cafe0");
    const std::vector<history::SnapshotInfo> more = list(*recorder);
    const history::SnapshotMatch label = history::find_snapshot(more, "cafe0");
    REQUIRE(label.found != nullptr);
    CHECK(label.found->label == "cafe0");
}
