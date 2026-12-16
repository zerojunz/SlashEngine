#include "slash/core/json.hpp"
#include "slash/core/sha256.hpp"
#include "slash/core/time.hpp"
#include "slash/history/log.hpp"
#include "slash/history/recorder.hpp"
#include "slash/history/snapshot.hpp"
#include "slash/history/store.hpp"
#include "slash/platform/file.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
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
            CHECK(json::string_at(entry.line, "time") <= json::string_at(two.manifest, "time"));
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
