#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/sha256.hpp"
#include "slash/history/log.hpp"
#include "slash/history/recorder.hpp"
#include "slash/history/settings.hpp"
#include "slash/history/shared.hpp"
#include "slash/history/store.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/process.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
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

json::Value parse_json(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE_MESSAGE(parsed.ok(), (parsed.ok() ? std::string() : parsed.error().message));
    return std::move(parsed).value();
}

history::Store open_store(const std::string& path) {
    auto opened = history::Store::open(path);
    REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
    return std::move(opened).value();
}

std::unique_ptr<history::Recorder> open_recorder(const std::string& root, history::Clock clock,
                                                 history::Writer writer,
                                                 std::string machine_name = {}) {
    history::RecorderOptions options;
    options.project_root = root;
    options.writer = std::move(writer);
    options.clock = std::move(clock);
    options.machine_name = std::move(machine_name);
    auto opened = history::Recorder::open(std::move(options));
    REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
    return std::move(opened).value();
}

history::EntryInput make_entry(std::string client, std::string command) {
    history::EntryInput input;
    input.client = std::move(client);
    input.command = std::move(command);
    input.params = json::Object{{"id", "crate"}};
    return input;
}

json::Value raw_entry(std::string_view id, std::int64_t n, std::string_view time,
                      std::string_view client, json::Object seen = {},
                      std::string_view machine_name = {}) {
    json::Object line;
    line["id"] = std::string(id);
    line["n"] = n;
    line["time"] = std::string(time);
    line["client"] = std::string(client);
    line["change"] = n;
    line["command"] = "component.set";
    line["params"] = json::Object{};
    if (!seen.empty()) {
        line["seen"] = json::Value(std::move(seen));
    }
    if (!machine_name.empty()) {
        line["machine_name"] = std::string(machine_name);
    }
    return json::Value(std::move(line));
}

bool is_64_hex(std::string_view value) {
    if (value.size() != 64) {
        return false;
    }
    for (char c : value) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    return true;
}

history::Settings shared_settings(std::string dir = "history") {
    history::Settings settings;
    settings.mode = history::Settings::Mode::Shared;
    settings.dir = std::move(dir);
    return settings;
}

std::unique_ptr<history::Recorder> open_shared_recorder(const std::string& root,
                                                        history::Clock clock,
                                                        history::Writer writer,
                                                        std::string machine_name = {}) {
    history::RecorderOptions options;
    options.project_root = root;
    options.settings = shared_settings();
    options.writer = std::move(writer);
    options.clock = std::move(clock);
    options.machine_name = std::move(machine_name);
    auto opened = history::Recorder::open(std::move(options));
    REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
    return std::move(opened).value();
}

void write_project_file(const std::string& root, const std::string& rel,
                        const std::string& contents) {
    const std::string full = root + "/" + rel;
    const std::size_t slash = full.find_last_of('/');
    if (slash != std::string::npos) {
        REQUIRE(platform::create_directories(full.substr(0, slash)).ok());
    }
    REQUIRE(platform::write_file(full, contents).ok());
}

std::string read_project_file(const std::string& root, const std::string& rel) {
    auto bytes = platform::read_file(root + "/" + rel);
    REQUIRE_MESSAGE(bytes.ok(), (bytes.ok() ? std::string() : bytes.error().message));
    return std::move(bytes).value();
}

void sync_stores(const std::string& from_root, const std::string& to_root,
                 const std::string& store_rel = "history") {
    const std::filesystem::path src = std::filesystem::path(from_root) / store_rel;
    const std::filesystem::path dst = std::filesystem::path(to_root) / store_rel;
    if (!std::filesystem::exists(src)) {
        return;
    }
    for (const auto& entry : std::filesystem::recursive_directory_iterator(src)) {
        const auto rel = std::filesystem::relative(entry.path(), src);
        const auto target = dst / rel;
        if (entry.is_directory()) {
            std::filesystem::create_directories(target);
        } else if (entry.is_regular_file()) {
            std::filesystem::create_directories(target.parent_path());
            if (!std::filesystem::exists(target) ||
                entry.file_size() > std::filesystem::file_size(target)) {
                std::filesystem::copy_file(entry.path(), target,
                                           std::filesystem::copy_options::overwrite_existing);
            }
        }
    }
}

void exchange_stores(const std::string& a_root, const std::string& b_root,
                     const std::string& store_rel = "history") {
    sync_stores(a_root, b_root, store_rel);
    sync_stores(b_root, a_root, store_rel);
}

history::EntryInput make_file_entry(std::string client, std::string command, std::string path,
                                    std::optional<std::string> before,
                                    std::optional<std::string> after) {
    history::EntryInput input = make_entry(std::move(client), std::move(command));
    input.files.push_back(history::FileEdit{std::move(path), std::move(before), std::move(after)});
    return input;
}

void seed_two_machines(const std::string& root_a, const std::string& root_b, const std::string& rel,
                       const std::string& content) {
    write_project_file(root_a, rel, content);
    write_project_file(root_b, rel, content);
}

}

TEST_CASE("shared state path lives under .slash/history-state/shared.json") {
    CHECK(history::shared_state_path("/proj") == "/proj/.slash/history-state/shared.json");
    CHECK(history::shared_state_path("/proj/") == "/proj/.slash/history-state/shared.json");
}

TEST_CASE("shared state round-trips, treats missing as empty, and recovers corrupt JSON") {
    const TempDir root("history_shared_state");
    const std::string path = history::shared_state_path(root.path);

    bool recovered = true;
    auto missing = history::load_shared_state(path, &recovered);
    REQUIRE(missing.ok());
    CHECK_FALSE(recovered);
    CHECK(missing.value() == history::SharedState{});

    history::SharedState state;
    state.applied["m1/s1"] = 4;
    state.applied["m2/s2"] = 9;

    history::LastSet last;
    last.id = slash::sha256_hex("entry-last");
    last.writer = "m1/s1";
    last.n = 4;
    last.time = "2026-12-21T01:02:03.456Z";
    last.view = {{"m1/s1", 4}, {"m2/s2", 7}};
    last.deleted = false;
    last.object = slash::sha256_hex("file-bytes");
    state.last_set["levels/yard.scene.json"] = last;

    history::SharedConflict conflict;
    conflict.id = history::conflict_id("field", "levels/yard.scene.json", "levels/yard.scene.json",
                                       "crate", "Transform2D", "/position", "",
                                       slash::sha256_hex("mine"), slash::sha256_hex("theirs"));
    conflict.kind = "field";
    conflict.path = "levels/yard.scene.json";
    conflict.scene = "levels/yard.scene.json";
    conflict.entity = "crate";
    conflict.component = "Transform2D";
    conflict.pointer = "/position";
    conflict.at = "";
    conflict.base = json::Array{0, 0};
    conflict.mine = json::Array{10, 0};
    conflict.theirs = json::Array{20, 0};
    conflict.base_object = slash::sha256_hex("base");
    conflict.mine_object = slash::sha256_hex("mine-obj");
    conflict.theirs_object = slash::sha256_hex("theirs-obj");
    conflict.mine_entry = slash::sha256_hex("mine");
    conflict.theirs_entry = slash::sha256_hex("theirs");
    conflict.mine_writer = "m1/s1";
    conflict.theirs_writer = "m2/s2";
    conflict.mine_n = 3;
    conflict.theirs_n = 5;
    conflict.mine_client = "editor";
    conflict.theirs_client = "agent";
    conflict.mine_machine = "desk-a";
    conflict.theirs_machine = "desk-b";
    conflict.mine_view = {{"m1/s1", 3}};
    conflict.theirs_view = {{"m2/s2", 5}};
    state.conflicts.push_back(conflict);

    history::SupersededResolution superseded;
    superseded.conflict = conflict.id;
    superseded.winner_entry = slash::sha256_hex("win");
    superseded.winner_writer = "m2/s2";
    superseded.winner_time = "2026-12-21T01:05:00.000Z";
    superseded.loser_entry = slash::sha256_hex("lose");
    superseded.loser_writer = "m1/s1";
    superseded.loser_time = "2026-12-21T01:04:00.000Z";
    state.superseded.push_back(superseded);

    auto saved = history::save_shared_state(path, state);
    REQUIRE_MESSAGE(saved.ok(), (saved.ok() ? std::string() : saved.error().message));

    recovered = true;
    auto loaded = history::load_shared_state(path, &recovered);
    REQUIRE_MESSAGE(loaded.ok(), (loaded.ok() ? std::string() : loaded.error().message));
    CHECK_FALSE(recovered);
    CHECK(loaded.value() == state);

    REQUIRE(platform::write_file(path, "{corrupt json").ok());
    recovered = false;
    auto corrupt = history::load_shared_state(path, &recovered);
    REQUIRE(corrupt.ok());
    CHECK(recovered);
    CHECK(corrupt.value() == history::SharedState{});

    REQUIRE(platform::write_file(path, R"(["not", "an", "object"])").ok());
    recovered = false;
    auto wrong_root = history::load_shared_state(path, &recovered);
    REQUIRE(wrong_root.ok());
    CHECK(recovered);
    CHECK(wrong_root.value() == history::SharedState{});
}

TEST_CASE("conflict_id is deterministic 64-hex and symmetric across sides") {
    const std::string entry_a = slash::sha256_hex("entry-a");
    const std::string entry_b = slash::sha256_hex("entry-b");

    const std::string first =
        history::conflict_id("field", "levels/yard.scene.json", "levels/yard.scene.json", "crate",
                             "Transform2D", "/position", "", entry_a, entry_b);
    const std::string swapped =
        history::conflict_id("field", "levels/yard.scene.json", "levels/yard.scene.json", "crate",
                             "Transform2D", "/position", "", entry_b, entry_a);
    const std::string other_kind =
        history::conflict_id("json", "levels/yard.scene.json", "levels/yard.scene.json", "crate",
                             "Transform2D", "/position", "", entry_a, entry_b);

    CHECK(is_64_hex(first));
    CHECK(first == swapped);
    CHECK(first != other_kind);
}

TEST_CASE("causal_entries carries delta seen forward and captures machine_name") {
    const TempDir root("history_shared_carried_seen");
    history::Store store = open_store(root.path + "/store");
    const history::Writer a{"m-alpha", "s1"};
    const history::Writer b{"m-beta", "s2"};
    const history::Writer c{"m-gamma", "s3"};

    REQUIRE(store.append(a, raw_entry("a1", 1, "2026-12-21T10:00:00.000Z", "editor", {}, "alpha"))
                .ok());
    REQUIRE(store
                .append(b, raw_entry("b1", 1, "2026-12-21T10:00:01.000Z", "editor",
                                     {{"m-alpha/s1", 1}}, "beta"))
                .ok());
    REQUIRE(store
                .append(b, raw_entry("b2", 2, "2026-12-21T10:00:02.000Z", "editor",
                                     {{"m-gamma/s3", 1}}))
                .ok());
    REQUIRE(store
                .append(b, json::Object{{"label", json::Object{{"change", 2}, {"text", "skip"}}},
                                        {"time", "2026-12-21T10:00:02.500Z"},
                                        {"client", "editor"}})
                .ok());
    REQUIRE(store.append(c, raw_entry("c1", 1, "2026-12-21T10:00:00.500Z", "agent")).ok());

    auto ordered = history::causal_entries(store);
    REQUIRE_MESSAGE(ordered.ok(), (ordered.ok() ? std::string() : ordered.error().message));
    REQUIRE(ordered.value().size() == 4);

    const auto find_id = [&](std::string_view id) -> const history::CausalEntry& {
        for (const auto& item : ordered.value()) {
            if (item.id == id) {
                return item;
            }
        }
        FAIL("missing entry " << id);
        return ordered.value().front();
    };

    const auto& b1 = find_id("b1");
    CHECK(b1.machine_name == "beta");
    CHECK(b1.view == history::CausalView{{"m-alpha/s1", 1}, {"m-beta/s2", 1}});

    const auto& b2 = find_id("b2");
    CHECK(b2.machine_name == "beta");
    CHECK(b2.view == history::CausalView{{"m-alpha/s1", 1}, {"m-beta/s2", 2}, {"m-gamma/s3", 1}});

    const auto& c1 = find_id("c1");
    CHECK(c1.machine_name == "m-gamma");
    CHECK(c1.view == history::CausalView{{"m-gamma/s3", 1}});
}

TEST_CASE("causal_entries respects causal order even when timestamps are skewed") {
    const TempDir root("history_shared_order");
    const history::Writer a{"m1", "s1"};
    const history::Writer b{"m2", "s2"};

    history::Store::Logs forward;
    forward.writers.push_back(
        {a,
         1,
         0,
         {raw_entry("a1", 1, "2026-12-21T10:05:00.000Z", "editor"),
          raw_entry("a2", 2, "2026-12-21T09:55:00.000Z", "editor", {{"m2/s2", 1}})}});
    forward.writers.push_back(
        {b, 1, 0, {raw_entry("b1", 1, "2026-12-21T10:00:00.000Z", "agent", {{"m1/s1", 1}})}});

    history::Store::Logs reversed;
    reversed.writers.push_back(forward.writers[1]);
    reversed.writers.push_back(forward.writers[0]);

    const auto ord_forward = history::causal_entries(forward);
    const auto ord_reversed = history::causal_entries(reversed);

    REQUIRE(ord_forward.size() == 3);
    REQUIRE(ord_reversed.size() == 3);
    CHECK(ord_forward[0].id == "a1");
    CHECK(ord_forward[1].id == "b1");
    CHECK(ord_forward[2].id == "a2");
    CHECK(ord_reversed[0].id == "a1");
    CHECK(ord_reversed[1].id == "b1");
    CHECK(ord_reversed[2].id == "a2");
}

TEST_CASE("causal_entries breaks synthetic cycles deterministically and ignores missing writers") {
    const history::Writer a{"m1", "s1"};
    const history::Writer b{"m2", "s2"};

    history::Store::Logs logs;
    logs.writers.push_back({a,
                            1,
                            0,
                            {raw_entry("a1", 1, "2026-12-21T10:00:02.000Z", "editor",
                                       {{"m2/s2", 1}, {"missing/s9", 5}})}});
    logs.writers.push_back(
        {b, 1, 0, {raw_entry("b1", 1, "2026-12-21T10:00:01.000Z", "agent", {{"m1/s1", 1}})}});

    const auto ordered = history::causal_entries(logs);
    REQUIRE(ordered.size() == 2);
    CHECK(ordered[0].id == "b1");
    CHECK(ordered[1].id == "a1");
}

TEST_CASE("covers distinguishes causal and concurrent pairs") {
    const history::CausalView view{{"m1/s1", 3}, {"m2/s2", 1}};

    CHECK(history::covers(view, "m1/s1", 1));
    CHECK(history::covers(view, "m1/s1", 3));
    CHECK_FALSE(history::covers(view, "m1/s1", 4));
    CHECK(history::covers(view, "m2/s2", 1));
    CHECK_FALSE(history::covers(view, "m2/s2", 2));
    CHECK_FALSE(history::covers(view, "m3/s3", 1));

    history::LastSet empty_last;
    CHECK(history::covers(view, empty_last));

    history::LastSet covered_last;
    covered_last.writer = "m1/s1";
    covered_last.n = 2;
    CHECK(history::covers(view, covered_last));

    history::LastSet concurrent_last;
    concurrent_last.writer = "m2/s2";
    concurrent_last.n = 2;
    CHECK_FALSE(history::covers(view, concurrent_last));
}

TEST_CASE("recorder writes seen_override within 1s, resolves, and refreshes invalidated cache") {
    const TempDir root("history_shared_recorder_seen");
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    auto a = open_recorder(root.path, [now] { return *now; }, {"m1", "s1"});
    auto b = open_recorder(root.path, [now] { return *now; }, {"m2", "s2"});

    auto b1 = b->record(make_entry("agent", "component.set"));
    REQUIRE(b1.ok());

    auto a1 = a->record(make_entry("editor", "component.set"));
    REQUIRE(a1.ok());

    *now += 100;
    auto b2 = b->record(make_entry("agent", "component.set"));
    REQUIRE(b2.ok());

    history::EntryInput override_input = make_entry("editor", "history.resolve");
    override_input.seen_override["m2/s2"] = 2;
    override_input.resolves = {slash::sha256_hex("conflict-1"), a1.value(), b2.value()};
    auto a2 = a->record(override_input);
    REQUIRE(a2.ok());

    *now += 100;
    auto b3 = b->record(make_entry("agent", "component.set"));
    REQUIRE(b3.ok());
    a->invalidate_seen_cache();
    auto a3 = a->record(make_entry("editor", "component.set"));
    REQUIRE(a3.ok());

    auto log = a->store().read_log({"m1", "s1"});
    REQUIRE(log.ok());
    REQUIRE(log.value().size() == 3);

    const json::Value* seen2 = log.value()[1].find("seen");
    REQUIRE(seen2 != nullptr);
    REQUIRE(seen2->is_object());
    REQUIRE(seen2->find("m2/s2") != nullptr);
    CHECK(seen2->find("m2/s2")->as_int() == 2);

    const json::Value* resolves = log.value()[1].find("resolves");
    REQUIRE(resolves != nullptr);
    REQUIRE(resolves->is_array());
    REQUIRE(resolves->size() == 3);
    CHECK(resolves->as_array()[0].as_string() == slash::sha256_hex("conflict-1"));

    const json::Value* seen3 = log.value()[2].find("seen");
    REQUIRE(seen3 != nullptr);
    REQUIRE(seen3->is_object());
    REQUIRE(seen3->find("m2/s2") != nullptr);
    CHECK(seen3->find("m2/s2")->as_int() == 3);
}

TEST_CASE("machine_info populates name on creation, falls back to 8-hex, and logs on entry 1") {
    const TempDir root("history_shared_machine_name");
    const std::string created_dir = root.path + "/created";
    auto info = history::machine_info(created_dir);
    REQUIRE_MESSAGE(info.ok(), (info.ok() ? std::string() : info.error().message));
    CHECK(info.value().id.size() == 16);
    CHECK_FALSE(info.value().name.empty());
    CHECK(info.value().name.size() <= 64);

    auto raw_created = platform::read_file(created_dir + "/machine.json");
    REQUIRE(raw_created.ok());
    const json::Value parsed_created = parse_json(raw_created.value());
    CHECK(json::string_at(parsed_created, "machine") == info.value().id);
    CHECK(json::string_at(parsed_created, "name") == info.value().name);

    const std::string legacy_dir = root.path + "/legacy";
    REQUIRE(platform::create_directories(legacy_dir).ok());
    REQUIRE(platform::write_file(legacy_dir + "/machine.json", R"({"machine":"0123456789abcdef"})")
                .ok());
    auto legacy = history::machine_info(legacy_dir);
    REQUIRE(legacy.ok());
    CHECK(legacy.value().id == "0123456789abcdef");
    CHECK(legacy.value().name == "01234567");

    const std::string named_project = root.path + "/named_project";
    REQUIRE(platform::create_directories(named_project + "/.slash/history-state").ok());
    REQUIRE(platform::write_file(named_project + "/.slash/history-state/machine.json",
                                 R"({"machine":"fedcba9876543210","name":"studio-box"})")
                .ok());
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    auto rec_from_file =
        open_recorder(named_project, [now] { return *now; }, {"fedcba9876543210", "s1"});
    CHECK(rec_from_file->machine_name() == "studio-box");
    REQUIRE(rec_from_file->record(make_entry("editor", "component.set")).ok());
    REQUIRE(rec_from_file->record(make_entry("editor", "component.set")).ok());

    auto file_log = rec_from_file->store().read_log({"fedcba9876543210", "s1"});
    REQUIRE(file_log.ok());
    REQUIRE(file_log.value().size() == 2);
    CHECK(json::string_at(file_log.value()[0], "machine_name") == "studio-box");
    CHECK(file_log.value()[1].find("machine_name") == nullptr);

    const std::string override_project = root.path + "/override_project";
    auto rec_override =
        open_recorder(override_project, [now] { return *now; }, {"m1", "s1"}, "ci-runner");
    CHECK(rec_override->machine_name() == "ci-runner");
    REQUIRE(rec_override->record(make_entry("agent", "component.set")).ok());
    auto override_log = rec_override->store().read_log({"m1", "s1"});
    REQUIRE(override_log.ok());
    REQUIRE(override_log.value().size() == 1);
    CHECK(json::string_at(override_log.value()[0], "machine_name") == "ci-runner");

    const std::string short_project = root.path + "/short_project";
    auto rec_short = open_recorder(
        short_project, [now] { return *now; }, {"0123456789abcdef", "s1"}, "01234567");
    CHECK(rec_short->machine_name() == "01234567");
    REQUIRE(rec_short->record(make_entry("agent", "component.set")).ok());
    auto short_log = rec_short->store().read_log({"0123456789abcdef", "s1"});
    REQUIRE(short_log.ok());
    REQUIRE(short_log.value().size() == 1);
    CHECK(short_log.value()[0].find("machine_name") == nullptr);
}

TEST_CASE("recorder does not re-emit lower delta seen after seen_override within cache window") {
    const TempDir root("history_shared_seen_no_regress");
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    auto a = open_recorder(root.path, [now] { return *now; }, {"m1", "s1"});
    auto b = open_recorder(root.path, [now] { return *now; }, {"m2", "s2"});

    REQUIRE(b->record(make_entry("agent", "component.set")).ok());
    REQUIRE(a->record(make_entry("editor", "component.set")).ok());

    *now += 100;
    REQUIRE(b->record(make_entry("agent", "component.set")).ok());
    history::EntryInput override_input = make_entry("editor", "history.resolve");
    override_input.seen_override["m2/s2"] = 2;
    REQUIRE(a->record(override_input).ok());

    *now += 100;
    REQUIRE(a->record(make_entry("editor", "component.set")).ok());

    auto log = a->store().read_log({"m1", "s1"});
    REQUIRE(log.ok());
    REQUIRE(log.value().size() == 3);
    CHECK(log.value()[2].find("seen") == nullptr);
}

TEST_CASE("apply_shared is a no-op in local mode and reports lock_busy when locked") {
    const TempDir root("history_shared_apply_noop_lock");
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    auto local_rec = open_recorder(root.path, [now] { return *now; }, {"m1", "s1"});
    auto local_apply = local_rec->apply_shared();
    REQUIRE(local_apply.ok());
    CHECK(local_apply.value().applied_entries == 0);
    CHECK_FALSE(local_apply.value().lock_busy);
    CHECK_FALSE(platform::exists(history::shared_state_path(root.path)));

    const TempDir shared_root("history_shared_apply_busy");
    auto shared_rec = open_shared_recorder(shared_root.path, [now] { return *now; }, {"m1", "s1"});
    const std::string lock_path = shared_root.path + "/.slash/history-state/index.lock";
    auto held = platform::lock_file(lock_path);
    REQUIRE(held.ok());
    auto busy = shared_rec->apply_shared(false);
    REQUIRE(busy.ok());
    CHECK(busy.value().lock_busy);
    CHECK(busy.value().applied_entries == 0);
}

TEST_CASE("apply_shared applies teammate file edit and updates index without outside duplicate") {
    const TempDir a_dir("history_shared_apply_basic_a");
    const TempDir b_dir("history_shared_apply_basic_b");
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    seed_two_machines(a_dir.path, b_dir.path, "data.txt", "v1\n");

    auto a = open_shared_recorder(a_dir.path, [now] { return *now; }, {"m1", "s1"}, "desk-a");
    auto b = open_shared_recorder(b_dir.path, [now] { return *now; }, {"m2", "s2"}, "desk-b");

    *now += 1000;
    write_project_file(b_dir.path, "data.txt", "v2\n");
    REQUIRE(b->record(make_file_entry("agent", "file.write", "data.txt", "v1\n", "v2\n")).ok());

    sync_stores(b_dir.path, a_dir.path);
    auto applied = a->apply_shared();
    REQUIRE_MESSAGE(applied.ok(), (applied.ok() ? std::string() : applied.error().message));
    CHECK(applied.value().applied_entries == 1);
    REQUIRE(applied.value().files_changed == std::vector<std::string>{"data.txt"});
    CHECK(applied.value().new_conflicts.empty());
    CHECK(read_project_file(a_dir.path, "data.txt") == "v2\n");

    auto outside = a->scan_outside();
    REQUIRE(outside.ok());
    CHECK(outside.value().empty());
}

TEST_CASE("apply_shared step 3 marks matching disk file applied without rewriting or conflict") {
    const TempDir a_dir("history_shared_step3_a");
    const TempDir b_dir("history_shared_step3_b");
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    seed_two_machines(a_dir.path, b_dir.path, "data.txt", "v1\n");

    auto a = open_shared_recorder(a_dir.path, [now] { return *now; }, {"m1", "s1"}, "desk-a");
    auto b = open_shared_recorder(b_dir.path, [now] { return *now; }, {"m2", "s2"}, "desk-b");

    *now += 1000;
    write_project_file(a_dir.path, "data.txt", "pulled\n");
    write_project_file(b_dir.path, "data.txt", "pulled\n");
    REQUIRE(a->record(make_file_entry("outside", "outside", "data.txt", "v1\n", "pulled\n")).ok());
    REQUIRE(b->record(make_file_entry("outside", "outside", "data.txt", "v1\n", "pulled\n")).ok());

    exchange_stores(a_dir.path, b_dir.path);
    auto res_a = a->apply_shared();
    REQUIRE(res_a.ok());
    CHECK(res_a.value().applied_entries == 1);
    CHECK(res_a.value().files_changed.empty());
    CHECK(res_a.value().new_conflicts.empty());
    CHECK(read_project_file(a_dir.path, "data.txt") == "pulled\n");
}

TEST_CASE("apply_shared step 4 causal override applies regardless of value") {
    const TempDir a_dir("history_shared_causal_a");
    const TempDir b_dir("history_shared_causal_b");
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    seed_two_machines(a_dir.path, b_dir.path, "config.json", R"({"x":0})");

    auto a = open_shared_recorder(a_dir.path, [now] { return *now; }, {"m1", "s1"}, "desk-a");
    auto b = open_shared_recorder(b_dir.path, [now] { return *now; }, {"m2", "s2"}, "desk-b");

    *now += 1000;
    write_project_file(a_dir.path, "config.json", R"({"x":1})");
    REQUIRE(a->record(
                 make_file_entry("editor", "file.write", "config.json", R"({"x":0})", R"({"x":1})"))
                .ok());

    sync_stores(a_dir.path, b_dir.path);
    auto b_apply = b->apply_shared();
    REQUIRE(b_apply.ok());
    CHECK(read_project_file(b_dir.path, "config.json") == R"({"x":1})");

    *now += 2000;
    write_project_file(b_dir.path, "config.json", R"({"x":0})");
    REQUIRE(
        b->record(make_file_entry("agent", "file.write", "config.json", R"({"x":1})", R"({"x":0})"))
            .ok());

    sync_stores(b_dir.path, a_dir.path);
    auto a_apply = a->apply_shared();
    REQUIRE(a_apply.ok());
    CHECK(a_apply.value().new_conflicts.empty());
    CHECK(read_project_file(a_dir.path, "config.json") == R"({"x":0})");
}

TEST_CASE("apply_shared merges concurrent non-overlapping scene and text edits identically") {
    const TempDir a_dir("history_shared_merge_clean_a");
    const TempDir b_dir("history_shared_merge_clean_b");
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);

    const std::string base_scene = R"({
  "entities": {
    "crate": {"components": {"Transform2D": {"position": [0, 0]}, "Sprite2D": {"flip": false}}},
    "lamp": {"components": {"Transform2D": {"position": [10, 10]}}}
  }
})";
    const std::string scene_a = R"({
  "entities": {
    "crate": {"components": {"Transform2D": {"position": [5, 0]}, "Sprite2D": {"flip": false}}},
    "lamp": {"components": {"Transform2D": {"position": [10, 10]}}}
  }
})";
    const std::string scene_b = R"({
  "entities": {
    "crate": {"components": {"Transform2D": {"position": [0, 0]}, "Sprite2D": {"flip": true}}},
    "lamp": {"components": {"Transform2D": {"position": [20, 30]}}}
  }
})";
    const std::string base_text = "line1\nline2\nline3\n";
    const std::string text_a = "LINE1\nline2\nline3\n";
    const std::string text_b = "line1\nline2\nLINE3\n";

    seed_two_machines(a_dir.path, b_dir.path, "levels/yard.scene.json", base_scene);
    seed_two_machines(a_dir.path, b_dir.path, "notes.txt", base_text);

    auto a = open_shared_recorder(a_dir.path, [now] { return *now; }, {"m1", "s1"}, "desk-a");
    auto b = open_shared_recorder(b_dir.path, [now] { return *now; }, {"m2", "s2"}, "desk-b");

    *now += 1000;
    write_project_file(a_dir.path, "levels/yard.scene.json", scene_a);
    REQUIRE(a->record(make_file_entry("editor", "scene.save", "levels/yard.scene.json", base_scene,
                                      scene_a))
                .ok());
    write_project_file(a_dir.path, "notes.txt", text_a);
    REQUIRE(
        a->record(make_file_entry("editor", "file.write", "notes.txt", base_text, text_a)).ok());

    *now += 500;
    write_project_file(b_dir.path, "levels/yard.scene.json", scene_b);
    REQUIRE(b->record(make_file_entry("agent", "scene.save", "levels/yard.scene.json", base_scene,
                                      scene_b))
                .ok());
    write_project_file(b_dir.path, "notes.txt", text_b);
    REQUIRE(b->record(make_file_entry("agent", "file.write", "notes.txt", base_text, text_b)).ok());

    exchange_stores(a_dir.path, b_dir.path);
    auto res_a = a->apply_shared();
    auto res_b = b->apply_shared();
    REQUIRE(res_a.ok());
    REQUIRE(res_b.ok());
    CHECK(res_a.value().new_conflicts.empty());
    CHECK(res_b.value().new_conflicts.empty());
    CHECK(res_a.value().scenes_changed.size() == 1);
    CHECK(res_b.value().scenes_changed.size() == 1);
    CHECK(res_a.value().scenes_changed[0].path == "levels/yard.scene.json");
    CHECK(res_a.value().scenes_changed[0].existed_before);
    CHECK_FALSE(res_a.value().scenes_changed[0].deleted);

    const std::string final_scene_a = read_project_file(a_dir.path, "levels/yard.scene.json");
    const std::string final_scene_b = read_project_file(b_dir.path, "levels/yard.scene.json");
    CHECK(final_scene_a == final_scene_b);
    json::Value parsed = parse_json(final_scene_a);
    CHECK(parsed["entities"]["crate"]["components"]["Transform2D"]["position"] ==
          json::Array{5, 0});
    CHECK(parsed["entities"]["crate"]["components"]["Sprite2D"]["flip"].as_bool());
    CHECK(parsed["entities"]["lamp"]["components"]["Transform2D"]["position"] ==
          json::Array{20, 30});

    CHECK(read_project_file(a_dir.path, "notes.txt") == "LINE1\nline2\nLINE3\n");
    CHECK(read_project_file(b_dir.path, "notes.txt") == "LINE1\nline2\nLINE3\n");
}

TEST_CASE(
    "apply_shared conflicts keep local value with symmetric ids across field text binary delete") {
    const TempDir a_dir("history_shared_conflicts_a");
    const TempDir b_dir("history_shared_conflicts_b");
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);

    const std::string base_scene =
        R"({"entities":{"crate":{"components":{"Transform2D":{"position":[0,0],"rotation":0}}}}})";
    const std::string scene_a =
        R"({"entities":{"crate":{"components":{"Transform2D":{"position":[1,0],"rotation":15}}}}})";
    const std::string scene_b =
        R"({"entities":{"crate":{"components":{"Transform2D":{"position":[2,0],"rotation":0}}}}})";
    const std::string base_txt = "a\nb\n";
    const std::string txt_a = "A\nb\n";
    const std::string txt_b = "Z\nb\n";
    const std::string base_bin = std::string("\x00\x01\x02", 3);
    const std::string bin_a = std::string("\x00\xaa\x02", 3);
    const std::string bin_b = std::string("\x00\xbb\x02", 3);
    const std::string base_del = "keep or drop\n";

    seed_two_machines(a_dir.path, b_dir.path, "levels/yard.scene.json", base_scene);
    seed_two_machines(a_dir.path, b_dir.path, "notes.txt", base_txt);
    seed_two_machines(a_dir.path, b_dir.path, "blob.bin", base_bin);
    seed_two_machines(a_dir.path, b_dir.path, "drop.txt", base_del);

    auto a = open_shared_recorder(a_dir.path, [now] { return *now; }, {"m1", "s1"}, "desk-a");
    auto b = open_shared_recorder(b_dir.path, [now] { return *now; }, {"m2", "s2"}, "desk-b");

    *now += 1000;
    write_project_file(b_dir.path, "levels/yard.scene.json", scene_b);
    REQUIRE(b->record(make_file_entry("agent", "scene.save", "levels/yard.scene.json", base_scene,
                                      scene_b))
                .ok());
    write_project_file(b_dir.path, "notes.txt", txt_b);
    REQUIRE(b->record(make_file_entry("agent", "file.write", "notes.txt", base_txt, txt_b)).ok());
    write_project_file(b_dir.path, "blob.bin", bin_b);
    REQUIRE(b->record(make_file_entry("agent", "file.write", "blob.bin", base_bin, bin_b)).ok());
    REQUIRE(platform::remove_file(b_dir.path + "/drop.txt").ok());
    REQUIRE(b->record(make_file_entry("agent", "file.remove", "drop.txt", base_del, std::nullopt))
                .ok());

    *now += 1000;
    write_project_file(a_dir.path, "levels/yard.scene.json", scene_a);
    REQUIRE(a->record(make_file_entry("editor", "scene.save", "levels/yard.scene.json", base_scene,
                                      scene_a))
                .ok());
    write_project_file(a_dir.path, "notes.txt", txt_a);
    REQUIRE(a->record(make_file_entry("editor", "file.write", "notes.txt", base_txt, txt_a)).ok());
    write_project_file(a_dir.path, "blob.bin", bin_a);
    REQUIRE(a->record(make_file_entry("editor", "file.write", "blob.bin", base_bin, bin_a)).ok());
    write_project_file(a_dir.path, "drop.txt", "edited\n");
    REQUIRE(
        a->record(make_file_entry("editor", "file.write", "drop.txt", base_del, "edited\n")).ok());

    exchange_stores(a_dir.path, b_dir.path);
    auto res_a = a->apply_shared();
    auto res_b = b->apply_shared();
    REQUIRE(res_a.ok());
    REQUIRE(res_b.ok());
    REQUIRE(res_a.value().new_conflicts.size() == 4);
    REQUIRE(res_b.value().new_conflicts.size() == 4);

    json::Value final_a_json = parse_json(read_project_file(a_dir.path, "levels/yard.scene.json"));
    json::Value final_b_json = parse_json(read_project_file(b_dir.path, "levels/yard.scene.json"));
    CHECK(final_a_json["entities"]["crate"]["components"]["Transform2D"]["position"] ==
          json::Array{1, 0});
    CHECK(final_b_json["entities"]["crate"]["components"]["Transform2D"]["position"] ==
          json::Array{2, 0});
    CHECK(final_b_json["entities"]["crate"]["components"]["Transform2D"]["rotation"].as_int() ==
          15);
    CHECK(read_project_file(a_dir.path, "notes.txt") == txt_a);
    CHECK(read_project_file(b_dir.path, "notes.txt") == txt_b);
    CHECK(read_project_file(a_dir.path, "blob.bin") == bin_a);
    CHECK(read_project_file(b_dir.path, "blob.bin") == bin_b);
    CHECK(read_project_file(a_dir.path, "drop.txt") == "edited\n");
    CHECK_FALSE(platform::exists(b_dir.path + "/drop.txt"));

    const auto find_conflict = [](const std::vector<history::SharedConflict>& list,
                                  std::string_view path) -> const history::SharedConflict& {
        for (const auto& c : list) {
            if (c.path == path) {
                return c;
            }
        }
        FAIL("missing conflict for " << path);
        return list.front();
    };
    const auto& field_a = find_conflict(res_a.value().new_conflicts, "levels/yard.scene.json");
    const auto& field_b = find_conflict(res_b.value().new_conflicts, "levels/yard.scene.json");
    CHECK(field_a.id == field_b.id);
    CHECK(field_a.kind == "field");
    CHECK(field_a.entity == "crate");
    CHECK(field_a.component == "Transform2D");
    CHECK(field_a.pointer == "/position");
    CHECK(field_a.at == "/entities/crate/components/Transform2D/position");
    CHECK(field_a.mine == json::Array{1, 0});
    CHECK(field_a.theirs == json::Array{2, 0});
    CHECK(field_b.mine == json::Array{2, 0});
    CHECK(field_b.theirs == json::Array{1, 0});

    CHECK(find_conflict(res_a.value().new_conflicts, "notes.txt").id ==
          find_conflict(res_b.value().new_conflicts, "notes.txt").id);
    CHECK(find_conflict(res_a.value().new_conflicts, "notes.txt").kind == "text");
    CHECK(find_conflict(res_a.value().new_conflicts, "blob.bin").id ==
          find_conflict(res_b.value().new_conflicts, "blob.bin").id);
    CHECK(find_conflict(res_a.value().new_conflicts, "blob.bin").kind == "binary");
    CHECK(find_conflict(res_a.value().new_conflicts, "drop.txt").id ==
          find_conflict(res_b.value().new_conflicts, "drop.txt").id);
    CHECK(find_conflict(res_a.value().new_conflicts, "drop.txt").kind == "delete");
}

TEST_CASE("apply_shared resolves conflicts and tie-breaks concurrent resolutions identically") {
    const TempDir a_dir("history_shared_res_a");
    const TempDir b_dir("history_shared_res_b");
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    seed_two_machines(a_dir.path, b_dir.path, "config.json", R"({"x":0})");

    auto a = open_shared_recorder(a_dir.path, [now] { return *now; }, {"m1", "s1"}, "desk-a");
    auto b = open_shared_recorder(b_dir.path, [now] { return *now; }, {"m2", "s2"}, "desk-b");

    *now += 1000;
    write_project_file(a_dir.path, "config.json", R"({"x":1})");
    auto a1 = a->record(
        make_file_entry("editor", "file.write", "config.json", R"({"x":0})", R"({"x":1})"));
    REQUIRE(a1.ok());

    write_project_file(b_dir.path, "config.json", R"({"x":2})");
    auto b1 = b->record(
        make_file_entry("agent", "file.write", "config.json", R"({"x":0})", R"({"x":2})"));
    REQUIRE(b1.ok());

    exchange_stores(a_dir.path, b_dir.path);
    auto ca = a->apply_shared();
    auto cb = b->apply_shared();
    REQUIRE(ca.ok());
    REQUIRE(cb.ok());
    REQUIRE(ca.value().new_conflicts.size() == 1);
    REQUIRE(cb.value().new_conflicts.size() == 1);
    const std::string cid = ca.value().new_conflicts[0].id;
    CHECK(cid == cb.value().new_conflicts[0].id);

    *now += 500;
    write_project_file(a_dir.path, "config.json", R"({"x":3})");
    history::EntryInput res_in_a =
        make_file_entry("editor", "history.resolve", "config.json", R"({"x":1})", R"({"x":3})");
    res_in_a.resolves = {cid, a1.value(), b1.value()};
    res_in_a.seen_override["m2/s2"] = 1;
    auto ra = a->record(res_in_a);
    REQUIRE(ra.ok());

    *now += 500;
    write_project_file(b_dir.path, "config.json", R"({"x":4})");
    history::EntryInput res_in_b =
        make_file_entry("agent", "history.resolve", "config.json", R"({"x":2})", R"({"x":4})");
    res_in_b.resolves = {cid, a1.value(), b1.value()};
    res_in_b.seen_override["m1/s1"] = 1;
    auto rb = b->record(res_in_b);
    REQUIRE(rb.ok());

    exchange_stores(a_dir.path, b_dir.path);
    auto final_a = a->apply_shared();
    auto final_b = b->apply_shared();
    REQUIRE(final_a.ok());
    REQUIRE(final_b.ok());
    CHECK(read_project_file(a_dir.path, "config.json") == R"({"x":4})");
    CHECK(read_project_file(b_dir.path, "config.json") == R"({"x":4})");
    REQUIRE(final_a.value().superseded.size() == 1);
    REQUIRE(final_b.value().superseded.size() == 1);
    CHECK(final_a.value().superseded[0] == final_b.value().superseded[0]);
    CHECK(final_a.value().superseded[0].conflict == cid);
    CHECK(final_a.value().superseded[0].winner_entry == rb.value());
    CHECK(final_a.value().superseded[0].loser_entry == ra.value());

    auto state_a = history::load_shared_state(history::shared_state_path(a_dir.path));
    auto state_b = history::load_shared_state(history::shared_state_path(b_dir.path));
    REQUIRE(state_a.ok());
    REQUIRE(state_b.ok());
    CHECK(state_a.value().conflicts.empty());
    CHECK(state_b.value().conflicts.empty());
    CHECK(state_a.value().superseded == state_b.value().superseded);
}

TEST_CASE("apply_shared single resolution causally overrides both machines and clears conflict") {
    const TempDir a_dir("history_shared_single_res_a");
    const TempDir b_dir("history_shared_single_res_b");
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    seed_two_machines(a_dir.path, b_dir.path, "config.json", R"({"x":0})");

    auto a = open_shared_recorder(a_dir.path, [now] { return *now; }, {"m1", "s1"}, "desk-a");
    auto b = open_shared_recorder(b_dir.path, [now] { return *now; }, {"m2", "s2"}, "desk-b");

    *now += 1000;
    write_project_file(a_dir.path, "config.json", R"({"x":1})");
    auto a1 = a->record(
        make_file_entry("editor", "file.write", "config.json", R"({"x":0})", R"({"x":1})"));
    write_project_file(b_dir.path, "config.json", R"({"x":2})");
    auto b1 = b->record(
        make_file_entry("agent", "file.write", "config.json", R"({"x":0})", R"({"x":2})"));
    REQUIRE(a1.ok());
    REQUIRE(b1.ok());

    exchange_stores(a_dir.path, b_dir.path);
    auto ca = a->apply_shared();
    auto cb = b->apply_shared();
    REQUIRE(ca.ok());
    REQUIRE(cb.ok());
    const std::string cid = ca.value().new_conflicts[0].id;

    *now += 1000;
    write_project_file(a_dir.path, "config.json", R"({"x":9})");
    history::EntryInput res_in =
        make_file_entry("editor", "history.resolve", "config.json", R"({"x":1})", R"({"x":9})");
    res_in.resolves = {cid, a1.value(), b1.value()};
    res_in.seen_override["m2/s2"] = 1;
    REQUIRE(a->record(res_in).ok());

    sync_stores(a_dir.path, b_dir.path);
    auto b_done = b->apply_shared();
    REQUIRE(b_done.ok());
    CHECK(read_project_file(b_dir.path, "config.json") == R"({"x":9})");
    auto b_state = history::load_shared_state(history::shared_state_path(b_dir.path));
    REQUIRE(b_state.ok());
    CHECK(b_state.value().conflicts.empty());
}

TEST_CASE("apply_shared rejects unsafe or ignored paths and skips draft world-only entries") {
    const TempDir root("history_shared_safety");
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    const std::string project = root.path + "/proj";
    REQUIRE(platform::create_directories(project).ok());

    auto rec = open_shared_recorder(project, [now] { return *now; }, {"m1", "s1"}, "desk-a");
    auto payload_hash = rec->store().put("evil");
    REQUIRE(payload_hash.ok());

    const std::vector<std::string> bad_paths = {"../escape.txt", "/abs.txt", ".slash/secret",
                                                "history/tamper", "bad./file.txt"};
    json::Object files;
    for (const std::string& bad : bad_paths) {
        files[bad] = json::Array{nullptr, payload_hash.value()};
    }
    json::Object bad_entry;
    bad_entry["id"] = slash::sha256_hex("bad-paths");
    bad_entry["n"] = 1;
    bad_entry["time"] = "2026-12-21T10:00:00.000Z";
    bad_entry["client"] = "agent";
    bad_entry["change"] = 1;
    bad_entry["command"] = "file.write";
    bad_entry["params"] = json::Object{};
    bad_entry["files"] = json::Value(std::move(files));
    REQUIRE(rec->store().append({"m2", "s2"}, json::Value(std::move(bad_entry))).ok());

    json::Object draft_entry;
    draft_entry["id"] = slash::sha256_hex("draft-world");
    draft_entry["n"] = 2;
    draft_entry["time"] = "2026-12-21T10:00:01.000Z";
    draft_entry["client"] = "editor";
    draft_entry["change"] = 2;
    draft_entry["command"] = "component.set";
    draft_entry["params"] = json::Object{};
    draft_entry["draft"] = true;
    draft_entry["world"] = json::Object{{"scene", "levels/yard.scene.json"}};
    REQUIRE(rec->store().append({"m2", "s2"}, json::Value(std::move(draft_entry))).ok());

    auto missing_hash = slash::sha256_hex("compacted-away");
    json::Object missing_entry;
    missing_entry["id"] = slash::sha256_hex("missing-obj");
    missing_entry["n"] = 3;
    missing_entry["time"] = "2026-12-21T10:00:02.000Z";
    missing_entry["client"] = "agent";
    missing_entry["change"] = 3;
    missing_entry["command"] = "file.write";
    missing_entry["params"] = json::Object{};
    missing_entry["files"] = json::Object{{"missing.txt", json::Array{nullptr, missing_hash}}};
    REQUIRE(rec->store().append({"m2", "s2"}, json::Value(std::move(missing_entry))).ok());

    auto applied = rec->apply_shared();
    REQUIRE(applied.ok());
    CHECK(applied.value().files_changed.empty());
    CHECK(applied.value().warnings.size() == bad_paths.size() + 1);
    CHECK_FALSE(platform::exists(root.path + "/escape.txt"));
    CHECK_FALSE(platform::exists(project + "/.slash/secret"));
    CHECK_FALSE(platform::exists(project + "/history/tamper"));
    CHECK_FALSE(platform::exists(project + "/bad./file.txt"));
    CHECK_FALSE(platform::exists(project + "/missing.txt"));
}

TEST_CASE("apply_shared protects local concurrent edit even when teammate timestamp is earlier") {
    const TempDir a_dir("history_shared_skew_a");
    const TempDir b_dir("history_shared_skew_b");
    auto now_a = std::make_shared<std::int64_t>(1'700'000'010'000);
    auto now_b = std::make_shared<std::int64_t>(1'700'000'001'000);
    seed_two_machines(a_dir.path, b_dir.path, "config.json", R"({"x":0})");

    auto a = open_shared_recorder(a_dir.path, [now_a] { return *now_a; }, {"m1", "s1"}, "desk-a");
    auto b = open_shared_recorder(b_dir.path, [now_b] { return *now_b; }, {"m2", "s2"}, "desk-b");

    write_project_file(a_dir.path, "config.json", R"({"x":1})");
    REQUIRE(a->record(
                 make_file_entry("editor", "file.write", "config.json", R"({"x":0})", R"({"x":1})"))
                .ok());
    write_project_file(b_dir.path, "config.json", R"({"x":2})");
    REQUIRE(
        b->record(make_file_entry("agent", "file.write", "config.json", R"({"x":0})", R"({"x":2})"))
            .ok());

    sync_stores(b_dir.path, a_dir.path);
    auto res_a = a->apply_shared();
    REQUIRE(res_a.ok());
    REQUIRE(res_a.value().new_conflicts.size() == 1);
    CHECK(read_project_file(a_dir.path, "config.json") == R"({"x":1})");
    CHECK(res_a.value().new_conflicts[0].mine == json::Value(1));
    CHECK(res_a.value().new_conflicts[0].theirs == json::Value(2));
}

TEST_CASE("apply_shared step 3 updates index after external modify and delete without duplicate "
          "outside") {
    const TempDir a_dir("history_shared_i1_a");
    const TempDir b_dir("history_shared_i1_b");
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    seed_two_machines(a_dir.path, b_dir.path, "pulled.txt", "old\n");
    seed_two_machines(a_dir.path, b_dir.path, "gone.txt", "bye\n");

    auto a = open_shared_recorder(a_dir.path, [now] { return *now; }, {"m1", "s1"}, "desk-a");
    auto b = open_shared_recorder(b_dir.path, [now] { return *now; }, {"m2", "s2"}, "desk-b");

    *now += 1000;
    write_project_file(b_dir.path, "pulled.txt", "new\n");
    REQUIRE(b->record(make_file_entry("agent", "file.write", "pulled.txt", "old\n", "new\n")).ok());
    REQUIRE(platform::remove_file(b_dir.path + "/gone.txt").ok());
    REQUIRE(
        b->record(make_file_entry("agent", "file.remove", "gone.txt", "bye\n", std::nullopt)).ok());

    write_project_file(a_dir.path, "pulled.txt", "new\n");
    REQUIRE(platform::remove_file(a_dir.path + "/gone.txt").ok());
    sync_stores(b_dir.path, a_dir.path);

    auto res_a = a->apply_shared();
    REQUIRE(res_a.ok());
    CHECK(res_a.value().applied_entries == 2);
    CHECK(res_a.value().files_changed.empty());
    CHECK(res_a.value().new_conflicts.empty());

    auto outside = a->scan_outside();
    REQUIRE(outside.ok());
    CHECK(outside.value().empty());
}

TEST_CASE("apply_shared resolution merges non-overlapping concurrent edit and conflicts on "
          "overlap") {
    SUBCASE("non-overlapping concurrent edit survives") {
        const TempDir a_dir("history_shared_i2_clean_a");
        const TempDir b_dir("history_shared_i2_clean_b");
        auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
        seed_two_machines(a_dir.path, b_dir.path, "f.json", R"({"x":0,"y":0})");

        auto a = open_shared_recorder(a_dir.path, [now] { return *now; }, {"m1", "s1"}, "desk-a");
        auto b = open_shared_recorder(b_dir.path, [now] { return *now; }, {"m2", "s2"}, "desk-b");

        *now += 1000;
        write_project_file(a_dir.path, "f.json", R"({"x":1,"y":0})");
        auto a1 = a->record(make_file_entry("editor", "file.write", "f.json", R"({"x":0,"y":0})",
                                            R"({"x":1,"y":0})"));
        write_project_file(b_dir.path, "f.json", R"({"x":2,"y":0})");
        auto b1 = b->record(make_file_entry("agent", "file.write", "f.json", R"({"x":0,"y":0})",
                                            R"({"x":2,"y":0})"));
        REQUIRE(a1.ok());
        REQUIRE(b1.ok());

        exchange_stores(a_dir.path, b_dir.path);
        auto ca = a->apply_shared();
        auto cb = b->apply_shared();
        REQUIRE(ca.ok());
        REQUIRE(cb.ok());
        REQUIRE(ca.value().new_conflicts.size() == 1);
        const std::string cid = ca.value().new_conflicts[0].id;

        *now += 1000;
        write_project_file(a_dir.path, "f.json", R"({"x":3,"y":0})");
        history::EntryInput res_in = make_file_entry("editor", "history.resolve", "f.json",
                                                     R"({"x":1,"y":0})", R"({"x":3,"y":0})");
        res_in.resolves = {cid, a1.value(), b1.value()};
        res_in.seen_override["m2/s2"] = 1;
        REQUIRE(a->record(res_in).ok());

        write_project_file(b_dir.path, "f.json", R"({"x":2,"y":9})");
        auto b2 = b->record(make_file_entry("agent", "file.write", "f.json", R"({"x":2,"y":0})",
                                            R"({"x":2,"y":9})"));
        REQUIRE(b2.ok());

        sync_stores(a_dir.path, b_dir.path);
        auto res_b = b->apply_shared();
        REQUIRE(res_b.ok());
        CHECK(res_b.value().new_conflicts.empty());
        json::Value final_b = parse_json(read_project_file(b_dir.path, "f.json"));
        CHECK(final_b["x"].as_int() == 3);
        CHECK(final_b["y"].as_int() == 9);
    }

    SUBCASE("overlapping concurrent edit is kept and recorded as a new conflict") {
        const TempDir a_dir("history_shared_i2_conflict_a");
        const TempDir b_dir("history_shared_i2_conflict_b");
        auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
        seed_two_machines(a_dir.path, b_dir.path, "f.json", R"({"x":0})");

        auto a = open_shared_recorder(a_dir.path, [now] { return *now; }, {"m1", "s1"}, "desk-a");
        auto b = open_shared_recorder(b_dir.path, [now] { return *now; }, {"m2", "s2"}, "desk-b");

        *now += 1000;
        write_project_file(a_dir.path, "f.json", R"({"x":1})");
        auto a1 = a->record(
            make_file_entry("editor", "file.write", "f.json", R"({"x":0})", R"({"x":1})"));
        write_project_file(b_dir.path, "f.json", R"({"x":2})");
        auto b1 =
            b->record(make_file_entry("agent", "file.write", "f.json", R"({"x":0})", R"({"x":2})"));
        REQUIRE(a1.ok());
        REQUIRE(b1.ok());

        exchange_stores(a_dir.path, b_dir.path);
        auto ca = a->apply_shared();
        auto cb = b->apply_shared();
        REQUIRE(ca.ok());
        REQUIRE(cb.ok());
        REQUIRE(ca.value().new_conflicts.size() == 1);
        const std::string cid = ca.value().new_conflicts[0].id;

        *now += 1000;
        write_project_file(a_dir.path, "f.json", R"({"x":3})");
        history::EntryInput res_in =
            make_file_entry("editor", "history.resolve", "f.json", R"({"x":1})", R"({"x":3})");
        res_in.resolves = {cid, a1.value(), b1.value()};
        res_in.seen_override["m2/s2"] = 1;
        auto r = a->record(res_in);
        REQUIRE(r.ok());

        write_project_file(b_dir.path, "f.json", R"({"x":4})");
        auto b2 =
            b->record(make_file_entry("agent", "file.write", "f.json", R"({"x":2})", R"({"x":4})"));
        REQUIRE(b2.ok());

        sync_stores(a_dir.path, b_dir.path);
        auto res_b = b->apply_shared();
        REQUIRE(res_b.ok());
        json::Value final_b = parse_json(read_project_file(b_dir.path, "f.json"));
        CHECK(final_b["x"].as_int() == 4);
        REQUIRE(res_b.value().new_conflicts.size() == 1);
        CHECK(res_b.value().new_conflicts[0].mine == json::Value(4));
        CHECK(res_b.value().new_conflicts[0].theirs == json::Value(3));
        CHECK(res_b.value().new_conflicts[0].mine_entry == b2.value());
        CHECK(res_b.value().new_conflicts[0].theirs_entry == r.value());
        CHECK(res_b.value().new_conflicts[0].id != cid);
    }
}

TEST_CASE("apply_shared defers missing objects until they arrive and fetches before lazily") {
    SUBCASE("late-arriving object is retried and dependent entries wait") {
        const TempDir a_dir("history_shared_i3_late_a");
        const TempDir b_dir("history_shared_i3_late_b");
        const TempDir c_dir("history_shared_i3_late_c");
        const TempDir d_dir("history_shared_i3_late_d");
        auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
        write_project_file(a_dir.path, "b.txt", "b0\n");
        write_project_file(b_dir.path, "b.txt", "b0\n");
        write_project_file(a_dir.path, "c.txt", "c0\n");
        write_project_file(c_dir.path, "c.txt", "c0\n");
        write_project_file(a_dir.path, "d.txt", "d0\n");
        write_project_file(d_dir.path, "d.txt", "d0\n");

        auto a = open_shared_recorder(a_dir.path, [now] { return *now; }, {"m1", "s1"}, "desk-a");
        auto b = open_shared_recorder(b_dir.path, [now] { return *now; }, {"m2", "s2"}, "desk-b");
        auto c = open_shared_recorder(c_dir.path, [now] { return *now; }, {"m3", "s3"}, "desk-c");
        auto d = open_shared_recorder(d_dir.path, [now] { return *now; }, {"m4", "s4"}, "desk-d");

        *now += 1000;
        write_project_file(b_dir.path, "b.txt", "b1\n");
        REQUIRE(b->record(make_file_entry("agent", "file.write", "b.txt", "b0\n", "b1\n")).ok());

        sync_stores(b_dir.path, c_dir.path);
        REQUIRE(c->apply_shared().ok());
        c->invalidate_seen_cache();
        *now += 1000;
        write_project_file(c_dir.path, "c.txt", "c1\n");
        REQUIRE(c->record(make_file_entry("agent", "file.write", "c.txt", "c0\n", "c1\n")).ok());

        *now += 1000;
        write_project_file(d_dir.path, "d.txt", "d1\n");
        REQUIRE(d->record(make_file_entry("agent", "file.write", "d.txt", "d0\n", "d1\n")).ok());

        const std::string b_log_src = b_dir.path + "/history/logs/m2/s2.jsonl";
        const std::string b_log_dst = a_dir.path + "/history/logs/m2/s2.jsonl";
        std::filesystem::create_directories(std::filesystem::path(b_log_dst).parent_path());
        std::filesystem::copy_file(b_log_src, b_log_dst,
                                   std::filesystem::copy_options::overwrite_existing);
        const std::string c_log_src = c_dir.path + "/history/logs/m3/s3.jsonl";
        const std::string c_log_dst = a_dir.path + "/history/logs/m3/s3.jsonl";
        std::filesystem::create_directories(std::filesystem::path(c_log_dst).parent_path());
        std::filesystem::copy_file(c_log_src, c_log_dst,
                                   std::filesystem::copy_options::overwrite_existing);
        sync_stores(d_dir.path, a_dir.path);

        auto first = a->apply_shared();
        REQUIRE(first.ok());
        CHECK_FALSE(first.value().warnings.empty());
        CHECK(read_project_file(a_dir.path, "b.txt") == "b0\n");
        CHECK(read_project_file(a_dir.path, "c.txt") == "c0\n");
        CHECK(read_project_file(a_dir.path, "d.txt") == "d1\n");

        auto state1 = history::load_shared_state(history::shared_state_path(a_dir.path));
        REQUIRE(state1.ok());
        CHECK(state1.value().applied["m2/s2"] == 0);
        CHECK(state1.value().applied["m3/s3"] == 0);
        CHECK(state1.value().applied["m4/s4"] == 1);

        sync_stores(b_dir.path, a_dir.path);
        sync_stores(c_dir.path, a_dir.path);
        auto second = a->apply_shared();
        REQUIRE(second.ok());
        CHECK(second.value().warnings.empty());
        CHECK(read_project_file(a_dir.path, "b.txt") == "b1\n");
        CHECK(read_project_file(a_dir.path, "c.txt") == "c1\n");
        auto state2 = history::load_shared_state(history::shared_state_path(a_dir.path));
        REQUIRE(state2.ok());
        CHECK(state2.value().applied["m2/s2"] == 1);
        CHECK(state2.value().applied["m3/s3"] == 1);
    }

    SUBCASE("causal override succeeds when compacted before object is missing") {
        const TempDir a_dir("history_shared_i3_compact_a");
        const TempDir b_dir("history_shared_i3_compact_b");
        auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
        seed_two_machines(a_dir.path, b_dir.path, "config.json", R"({"x":0})");

        auto a = open_shared_recorder(a_dir.path, [now] { return *now; }, {"m1", "s1"}, "desk-a");
        auto b = open_shared_recorder(b_dir.path, [now] { return *now; }, {"m2", "s2"}, "desk-b");

        *now += 1000;
        write_project_file(b_dir.path, "config.json", R"({"x":1})");
        REQUIRE(b->record(make_file_entry("agent", "file.write", "config.json", R"({"x":0})",
                                          R"({"x":1})"))
                    .ok());

        sync_stores(b_dir.path, a_dir.path);
        const std::string before_hash = slash::sha256_hex(R"({"x":0})");
        const std::string before_obj = a_dir.path + "/history/objects/" + before_hash.substr(0, 2) +
                                       "/" + before_hash.substr(2);
        std::filesystem::remove(before_obj);

        auto res = a->apply_shared();
        REQUIRE(res.ok());
        CHECK(res.value().warnings.empty());
        CHECK(read_project_file(a_dir.path, "config.json") == R"({"x":1})");
        auto state = history::load_shared_state(history::shared_state_path(a_dir.path));
        REQUIRE(state.ok());
        CHECK(state.value().applied["m2/s2"] == 1);
    }
}

TEST_CASE("apply_shared attributes JSON conflicts per pointer across three writers regardless of "
          "order") {
    const TempDir a_dir("history_shared_i4_a");
    const TempDir b_dir("history_shared_i4_b");
    const TempDir b_rev_dir("history_shared_i4_b_rev");
    const TempDir c_dir("history_shared_i4_c");
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    const std::string base = R"({"x":0,"y":0})";
    write_project_file(a_dir.path, "doc.json", base);
    write_project_file(b_dir.path, "doc.json", base);
    write_project_file(b_rev_dir.path, "doc.json", base);
    write_project_file(c_dir.path, "doc.json", base);

    auto a = open_shared_recorder(a_dir.path, [now] { return *now; }, {"m1", "s1"}, "desk-a");
    auto b = open_shared_recorder(b_dir.path, [now] { return *now; }, {"m2", "s2"}, "desk-b");
    auto b_rev =
        open_shared_recorder(b_rev_dir.path, [now] { return *now; }, {"m2", "s2"}, "desk-b");
    auto c = open_shared_recorder(c_dir.path, [now] { return *now; }, {"m3", "s3"}, "desk-c");

    *now += 1000;
    write_project_file(a_dir.path, "doc.json", R"({"x":1,"y":0})");
    auto a1 =
        a->record(make_file_entry("editor", "file.write", "doc.json", base, R"({"x":1,"y":0})"));
    REQUIRE(a1.ok());

    *now += 100;
    write_project_file(b_dir.path, "doc.json", R"({"x":0,"y":2})");
    auto b1 =
        b->record(make_file_entry("agent", "file.write", "doc.json", base, R"({"x":0,"y":2})"));
    REQUIRE(b1.ok());
    write_project_file(b_rev_dir.path, "doc.json", R"({"x":0,"y":2})");
    REQUIRE(
        b_rev->record(make_file_entry("agent", "file.write", "doc.json", base, R"({"x":0,"y":2})"))
            .ok());

    *now += 100;
    write_project_file(c_dir.path, "doc.json", R"({"x":9,"y":0})");
    auto c1 =
        c->record(make_file_entry("agent", "file.write", "doc.json", base, R"({"x":9,"y":0})"));
    REQUIRE(c1.ok());

    sync_stores(b_dir.path, a_dir.path);
    REQUIRE(a->apply_shared().ok());
    sync_stores(c_dir.path, a_dir.path);
    auto res_a = a->apply_shared();
    REQUIRE(res_a.ok());

    sync_stores(a_dir.path, b_dir.path);
    std::filesystem::remove_all(b_dir.path + "/history/logs/m3");
    REQUIRE(b->apply_shared().ok());
    sync_stores(c_dir.path, b_dir.path);
    auto res_b = b->apply_shared();
    REQUIRE(res_b.ok());

    sync_stores(c_dir.path, b_rev_dir.path);
    REQUIRE(b_rev->apply_shared().ok());
    sync_stores(a_dir.path, b_rev_dir.path);
    auto res_b_rev = b_rev->apply_shared();
    REQUIRE(res_b_rev.ok());

    json::Value json_a = parse_json(read_project_file(a_dir.path, "doc.json"));
    json::Value json_b = parse_json(read_project_file(b_dir.path, "doc.json"));
    json::Value json_b_rev = parse_json(read_project_file(b_rev_dir.path, "doc.json"));
    CHECK(json_a["y"].as_int() == 2);
    CHECK(json_b["y"].as_int() == 2);
    CHECK(json_b_rev["y"].as_int() == 2);

    REQUIRE(res_a.value().new_conflicts.size() == 1);
    REQUIRE(res_b.value().new_conflicts.size() == 1);
    REQUIRE(res_b_rev.value().new_conflicts.size() == 1);

    const auto& ca = res_a.value().new_conflicts[0];
    const auto& cb = res_b.value().new_conflicts[0];
    const auto& cr = res_b_rev.value().new_conflicts[0];
    CHECK(is_64_hex(ca.id));
    CHECK(ca.id == cb.id);
    CHECK(ca.id == cr.id);
    CHECK(ca.pointer == "/x");
    CHECK(ca.mine_entry == a1.value());
    CHECK(ca.theirs_entry == c1.value());
    CHECK(cb.mine_entry == a1.value());
    CHECK(cb.theirs_entry == c1.value());
    CHECK(cr.mine_entry == c1.value());
    CHECK(cr.theirs_entry == a1.value());
    CHECK(ca.mine_entry != b1.value());
    CHECK(cb.mine_entry != b1.value());
    CHECK(cr.mine_entry != b1.value());
}

TEST_CASE("apply_shared ignores case-variant ignored prefixes") {
    const TempDir root("history_shared_m4_case");
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    auto rec = open_shared_recorder(root.path, [now] { return *now; }, {"m1", "s1"}, "desk-a");
    auto payload_hash = rec->store().put("evil");
    REQUIRE(payload_hash.ok());

    json::Object entry;
    entry["id"] = slash::sha256_hex("case-ignore");
    entry["n"] = 1;
    entry["time"] = "2026-12-21T10:00:00.000Z";
    entry["client"] = "agent";
    entry["change"] = 1;
    entry["command"] = "file.write";
    entry["params"] = json::Object{};
    entry["files"] =
        json::Object{{".Git/hooks/post-merge", json::Array{nullptr, payload_hash.value()}},
                     {"Build/out.txt", json::Array{nullptr, payload_hash.value()}}};
    REQUIRE(rec->store().append({"m2", "s2"}, json::Value(std::move(entry))).ok());

    auto applied = rec->apply_shared();
    REQUIRE(applied.ok());
    CHECK(applied.value().files_changed.empty());
    CHECK(applied.value().warnings.size() == 2);
    CHECK_FALSE(platform::exists(root.path + "/.Git/hooks/post-merge"));
    CHECK_FALSE(platform::exists(root.path + "/Build/out.txt"));
}

TEST_CASE("apply_shared skips while paused and handles A1 -> B1 -> A2 causal chain") {
    SUBCASE("paused recorder apply_shared is a no-op") {
        const TempDir a_dir("history_shared_m8_pause_a");
        const TempDir b_dir("history_shared_m8_pause_b");
        auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
        seed_two_machines(a_dir.path, b_dir.path, "data.txt", "v1\n");

        auto a = open_shared_recorder(a_dir.path, [now] { return *now; }, {"m1", "s1"}, "desk-a");
        auto b = open_shared_recorder(b_dir.path, [now] { return *now; }, {"m2", "s2"}, "desk-b");

        write_project_file(b_dir.path, "data.txt", "v2\n");
        REQUIRE(b->record(make_file_entry("agent", "file.write", "data.txt", "v1\n", "v2\n")).ok());
        sync_stores(b_dir.path, a_dir.path);

        a->pause();
        auto paused = a->apply_shared();
        REQUIRE(paused.ok());
        CHECK(paused.value().applied_entries == 0);
        CHECK(read_project_file(a_dir.path, "data.txt") == "v1\n");

        a->resume();
        auto resumed = a->apply_shared();
        REQUIRE(resumed.ok());
        CHECK(resumed.value().applied_entries == 1);
        CHECK(read_project_file(a_dir.path, "data.txt") == "v2\n");
    }

    SUBCASE("A1 -> B1 -> A2 skips superseded B1 without disk write or conflict") {
        const TempDir a_dir("history_shared_m8_chain_a");
        const TempDir b_dir("history_shared_m8_chain_b");
        auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
        seed_two_machines(a_dir.path, b_dir.path, "config.json", R"({"x":0})");

        auto a = open_shared_recorder(a_dir.path, [now] { return *now; }, {"m1", "s1"}, "desk-a");
        auto b = open_shared_recorder(b_dir.path, [now] { return *now; }, {"m2", "s2"}, "desk-b");

        *now += 1000;
        write_project_file(a_dir.path, "config.json", R"({"x":1})");
        REQUIRE(a->record(make_file_entry("editor", "file.write", "config.json", R"({"x":0})",
                                          R"({"x":1})"))
                    .ok());

        sync_stores(a_dir.path, b_dir.path);
        REQUIRE(b->apply_shared().ok());
        b->invalidate_seen_cache();
        *now += 1000;
        write_project_file(b_dir.path, "config.json", R"({"x":2})");
        REQUIRE(b->record(make_file_entry("agent", "file.write", "config.json", R"({"x":1})",
                                          R"({"x":2})"))
                    .ok());

        sync_stores(b_dir.path, a_dir.path);
        REQUIRE(a->apply_shared().ok());
        a->invalidate_seen_cache();
        *now += 1000;
        write_project_file(a_dir.path, "config.json", R"({"x":3})");
        REQUIRE(a->record(make_file_entry("editor", "file.write", "config.json", R"({"x":2})",
                                          R"({"x":3})"))
                    .ok());

        auto res_a = a->apply_shared();
        REQUIRE(res_a.ok());
        CHECK(res_a.value().files_changed.empty());
        CHECK(res_a.value().new_conflicts.empty());
        CHECK(read_project_file(a_dir.path, "config.json") == R"({"x":3})");
    }
}

namespace {

namespace command = slash::command;

struct SharedSessionRun {
    std::string root;
    slash::world::ComponentRegistry components;
    command::Registry commands;
    std::shared_ptr<std::int64_t> now;
    std::unique_ptr<history::Recorder> recorder;
    std::unique_ptr<command::Session> session;

    SharedSessionRun(std::string dir, history::Writer writer, std::string machine_name,
                     std::shared_ptr<std::int64_t> clock,
                     history::Settings::Mode mode = history::Settings::Mode::Shared,
                     bool with_history = true)
        : root(std::move(dir)), now(std::move(clock)) {
        std::filesystem::remove_all(root);
        REQUIRE(platform::create_directories(root).ok());
        slash::world::register_builtin_components(components);
        command::register_builtin_commands(commands);
        if (with_history) {
            history::RecorderOptions options;
            options.project_root = root;
            options.settings.mode = mode;
            options.settings.dir =
                mode == history::Settings::Mode::Shared ? "history" : ".slash/history";
            options.writer = std::move(writer);
            options.clock = [this] { return *now; };
            options.machine_name = std::move(machine_name);
            auto opened = history::Recorder::open(std::move(options));
            REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
            recorder = std::move(opened).value();
        }
        command::SessionOptions options;
        options.project_root = root;
        options.capture_logs = false;
        if (recorder != nullptr) {
            options.history = recorder.get();
        }
        session = std::make_unique<command::Session>(components, commands, options);
    }

    ~SharedSessionRun() { std::filesystem::remove_all(root); }
    SharedSessionRun(const SharedSessionRun&) = delete;
    SharedSessionRun& operator=(const SharedSessionRun&) = delete;
    SharedSessionRun(SharedSessionRun&&) = delete;
    SharedSessionRun& operator=(SharedSessionRun&&) = delete;

    command::Reply call(std::string_view name, std::string_view params = "{}") {
        return session->call(name, parse_json(params));
    }

    command::Reply call(std::string_view name, const json::Object& params) {
        return session->call(name, json::Value(params));
    }
};

std::pair<std::string, std::string>
make_json_conflict(SharedSessionRun& a, SharedSessionRun& b, const std::string& rel,
                   const std::string& base, const std::string& val_a, const std::string& val_b) {
    write_project_file(a.root, rel, base);
    write_project_file(b.root, rel, base);
    *a.now += 1000;
    write_project_file(a.root, rel, val_a);
    REQUIRE(a.recorder->record(make_file_entry("editor", "file.write", rel, base, val_a)).ok());
    write_project_file(b.root, rel, val_b);
    REQUIRE(b.recorder->record(make_file_entry("agent", "file.write", rel, base, val_b)).ok());
    exchange_stores(a.root, b.root);
    auto ra = a.recorder->apply_shared();
    auto rb = b.recorder->apply_shared();
    REQUIRE(ra.ok());
    REQUIRE(rb.ok());
    REQUIRE(ra.value().new_conflicts.size() == 1);
    REQUIRE(rb.value().new_conflicts.size() == 1);
    return {ra.value().new_conflicts[0].id, rb.value().new_conflicts[0].id};
}

}

TEST_CASE("history.conflicts reports empty, off, populated fields, path filter and truncation") {
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);

    {
        SharedSessionRun off("history_shared_cmd_off", {"m1", "s1"}, "desk-a", now,
                             history::Settings::Mode::Shared, false);
        auto reply = off.call("history.conflicts");
        CHECK_FALSE(reply.ok);
        CHECK(reply.code == command::code::kInvalidArgument);
        CHECK(reply.message.find("history is off") != std::string::npos);
    }

    {
        SharedSessionRun local("history_shared_cmd_local", {"m1", "s1"}, "desk-a", now,
                               history::Settings::Mode::Local);
        auto reply = local.call("history.conflicts");
        REQUIRE_MESSAGE(reply.ok, reply.message);
        CHECK(reply.value["conflicts"].as_array().empty());
        CHECK(reply.value["superseded"].as_array().empty());
    }

    {
        SharedSessionRun a("history_shared_cmd_list_a", {"m1", "s1"}, "desk-a", now);
        SharedSessionRun b("history_shared_cmd_list_b", {"m2", "s2"}, "desk-b", now);
        auto empty_reply = a.call("history.conflicts");
        REQUIRE_MESSAGE(empty_reply.ok, empty_reply.message);
        CHECK(empty_reply.value["conflicts"].as_array().empty());
        CHECK(empty_reply.value["superseded"].as_array().empty());

        const std::string huge(5000, 'x');
        const std::string base = R"({"msg":"base"})";
        const std::string val_a = json::write(json::Object{{"msg", huge}}, json::Style::Compact);
        const std::string val_b = R"({"msg":"theirs"})";
        const auto [cid_a, cid_b] = make_json_conflict(a, b, "huge.json", base, val_a, val_b);
        CHECK(cid_a == cid_b);

        auto listed = a.call("history.conflicts");
        REQUIRE_MESSAGE(listed.ok, listed.message);
        REQUIRE(listed.value["conflicts"].size() == 1);
        const json::Value& item = listed.value["conflicts"].as_array()[0];
        CHECK(json::string_at(item, "id") == cid_a);
        CHECK(json::string_at(item, "kind") == "json");
        CHECK(json::string_at(item, "path") == "huge.json");
        CHECK(json::string_at(item, "pointer") == "/msg");
        CHECK(json::string_at(item, "mine_client") == "editor");
        CHECK(json::string_at(item, "theirs_client") == "agent");
        CHECK(json::string_at(item, "mine_machine") == "desk-a");
        CHECK(json::string_at(item, "theirs_machine") == "desk-b");
        const json::Value* mine_val = item.find("mine");
        REQUIRE(mine_val != nullptr);
        REQUIRE(mine_val->is_string());
        CHECK(mine_val->as_string().size() < 4200);
        CHECK(mine_val->as_string().find("bytes)") != std::string::npos);

        auto filtered_hit = a.call("history.conflicts", R"({"path":"huge.json"})");
        REQUIRE(filtered_hit.ok);
        CHECK(filtered_hit.value["conflicts"].size() == 1);

        auto filtered_miss = a.call("history.conflicts", R"({"path":"other.json"})");
        REQUIRE(filtered_miss.ok);
        CHECK(filtered_miss.value["conflicts"].as_array().empty());
    }
}

TEST_CASE("history.resolve mine records unchanged file and converges teammate") {
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    SharedSessionRun a("history_shared_resolve_mine_a", {"m1", "s1"}, "desk-a", now);
    SharedSessionRun b("history_shared_resolve_mine_b", {"m2", "s2"}, "desk-b", now);

    const auto [cid, _] =
        make_json_conflict(a, b, "config.json", R"({"x":0})", R"({"x":1})", R"({"x":2})");

    const std::string before_resolve = read_project_file(a.root, "config.json");
    auto reply =
        a.call("history.resolve", json::Object{{"conflict", cid.substr(0, 8)}, {"take", "mine"}});
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(json::string_at(reply.value, "conflict") == cid);
    CHECK(json::string_at(reply.value, "path") == "config.json");
    CHECK(json::string_at(reply.value, "kind") == "json");
    CHECK(json::string_at(reply.value, "choice") == "mine");
    CHECK(is_64_hex(json::string_at(reply.value, "entry")));
    CHECK(reply.value["remaining_conflicts"].as_int() == 0);
    CHECK(read_project_file(a.root, "config.json") == before_resolve);

    auto a_conflicts = a.call("history.conflicts");
    REQUIRE(a_conflicts.ok);
    CHECK(a_conflicts.value["conflicts"].as_array().empty());

    auto log_a = a.recorder->store().read_log({"m1", "s1"});
    REQUIRE(log_a.ok());
    REQUIRE(log_a.value().size() == 2);
    const json::Value& res_entry = log_a.value()[1];
    CHECK(json::string_at(res_entry, "command") == "history.resolve");
    const json::Value* resolves = res_entry.find("resolves");
    REQUIRE(resolves != nullptr);
    REQUIRE(resolves->is_array());
    CHECK(resolves->as_array()[0].as_string() == cid);
    const json::Value* seen = res_entry.find("seen");
    REQUIRE(seen != nullptr);
    REQUIRE(seen->is_object());
    REQUIRE(seen->find("m2/s2") != nullptr);
    CHECK(seen->find("m2/s2")->as_int() == 1);

    sync_stores(a.root, b.root);
    auto b_applied = b.recorder->apply_shared();
    REQUIRE(b_applied.ok());
    CHECK(parse_json(read_project_file(b.root, "config.json"))["x"].as_int() == 1);
    auto b_conflicts = b.call("history.conflicts");
    REQUIRE(b_conflicts.ok);
    CHECK(b_conflicts.value["conflicts"].as_array().empty());
}

TEST_CASE("history.resolve theirs updates file, supports undo, and converges both machines") {
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    SharedSessionRun a("history_shared_resolve_theirs_a", {"m1", "s1"}, "desk-a", now);
    SharedSessionRun b("history_shared_resolve_theirs_b", {"m2", "s2"}, "desk-b", now);

    const auto [cid, _] =
        make_json_conflict(a, b, "config.json", R"({"x":0})", R"({"x":1})", R"({"x":2})");

    auto reply = a.call("history.resolve", json::Object{{"conflict", cid}, {"take", "theirs"}});
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(json::string_at(reply.value, "choice") == "theirs");
    CHECK(parse_json(read_project_file(a.root, "config.json"))["x"].as_int() == 2);

    auto undone = a.call("undo");
    REQUIRE_MESSAGE(undone.ok, undone.message);
    CHECK(parse_json(read_project_file(a.root, "config.json"))["x"].as_int() == 1);

    auto redone = a.call("redo");
    REQUIRE_MESSAGE(redone.ok, redone.message);
    CHECK(parse_json(read_project_file(a.root, "config.json"))["x"].as_int() == 2);

    sync_stores(a.root, b.root);
    auto b_applied = b.recorder->apply_shared();
    REQUIRE(b_applied.ok());
    CHECK(parse_json(read_project_file(b.root, "config.json"))["x"].as_int() == 2);
    auto b_conflicts = b.call("history.conflicts");
    REQUIRE(b_conflicts.ok);
    CHECK(b_conflicts.value["conflicts"].as_array().empty());
}

TEST_CASE("history.resolve accepts explicit JSON value and literal mine via value param") {
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    SharedSessionRun a("history_shared_resolve_value_a", {"m1", "s1"}, "desk-a", now);
    SharedSessionRun b("history_shared_resolve_value_b", {"m2", "s2"}, "desk-b", now);

    const auto [cid1, _1] =
        make_json_conflict(a, b, "num.json", R"({"v":0})", R"({"v":1})", R"({"v":2})");
    auto r1 = a.call("history.resolve", json::Object{{"conflict", cid1}, {"take", 42}});
    REQUIRE_MESSAGE(r1.ok, r1.message);
    CHECK(json::string_at(r1.value, "choice") == "value");
    CHECK(parse_json(read_project_file(a.root, "num.json"))["v"].as_int() == 42);

    const auto [cid2, _2] = make_json_conflict(a, b, "obj.json", R"({"v":null})",
                                               R"({"v":{"a":0}})", R"({"v":{"b":0}})");
    auto r2 = a.call("history.resolve",
                     json::Object{{"conflict", cid2}, {"take", json::Object{{"a", 1}}}});
    REQUIRE_MESSAGE(r2.ok, r2.message);
    CHECK(parse_json(read_project_file(a.root, "obj.json"))["v"]["a"].as_int() == 1);

    const auto [cid3, _3] = make_json_conflict(a, b, "str.json", R"({"label":"base"})",
                                               R"({"label":"alpha"})", R"({"label":"beta"})");
    auto r3 = a.call("history.resolve", json::Object{{"conflict", cid3}, {"value", "mine"}});
    REQUIRE_MESSAGE(r3.ok, r3.message);
    CHECK(json::string_at(r3.value, "choice") == "value");
    CHECK(json::string_at(parse_json(read_project_file(a.root, "str.json")), "label") == "mine");
}

TEST_CASE("history.resolve handles text line conflicts and validates string value") {
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    SharedSessionRun a("history_shared_resolve_text_a", {"m1", "s1"}, "desk-a", now);
    SharedSessionRun b("history_shared_resolve_text_b", {"m2", "s2"}, "desk-b", now);

    const auto make_text_conflict = [&](const std::string& rel) -> std::string {
        const std::string base = "first\nsecond\nthird\n";
        const std::string mine = "MINE\nsecond\nthird\n";
        const std::string theirs = "THEIRS\nsecond\nthird\n";
        write_project_file(a.root, rel, base);
        write_project_file(b.root, rel, base);
        *now += 1000;
        write_project_file(a.root, rel, mine);
        REQUIRE(a.recorder->record(make_file_entry("editor", "file.write", rel, base, mine)).ok());
        write_project_file(b.root, rel, theirs);
        REQUIRE(b.recorder->record(make_file_entry("agent", "file.write", rel, base, theirs)).ok());
        exchange_stores(a.root, b.root);
        auto ra = a.recorder->apply_shared();
        auto rb = b.recorder->apply_shared();
        REQUIRE(ra.ok());
        REQUIRE(rb.ok());
        REQUIRE(ra.value().new_conflicts.size() == 1);
        return ra.value().new_conflicts[0].id;
    };

    const std::string c_mine = make_text_conflict("t_mine.txt");
    auto r_mine = a.call("history.resolve", json::Object{{"conflict", c_mine}, {"take", "mine"}});
    REQUIRE_MESSAGE(r_mine.ok, r_mine.message);
    CHECK(read_project_file(a.root, "t_mine.txt") == "MINE\nsecond\nthird\n");

    const std::string c_theirs = make_text_conflict("t_theirs.txt");
    auto r_theirs =
        a.call("history.resolve", json::Object{{"conflict", c_theirs}, {"take", "theirs"}});
    REQUIRE_MESSAGE(r_theirs.ok, r_theirs.message);
    CHECK(read_project_file(a.root, "t_theirs.txt") == "THEIRS\nsecond\nthird\n");

    const std::string c_custom = make_text_conflict("t_custom.txt");
    auto bad_num = a.call("history.resolve", json::Object{{"conflict", c_custom}, {"take", 123}});
    CHECK_FALSE(bad_num.ok);
    CHECK(bad_num.code == command::code::kInvalidArgument);
    CHECK(json::string_at(bad_num.data, "path") == "/take");

    auto bad_val = a.call("history.resolve", json::Object{{"conflict", c_custom}, {"value", true}});
    CHECK_FALSE(bad_val.ok);
    CHECK(bad_val.code == command::code::kInvalidArgument);
    CHECK(json::string_at(bad_val.data, "path") == "/value");

    auto r_custom =
        a.call("history.resolve", json::Object{{"conflict", c_custom}, {"take", "custom line"}});
    REQUIRE_MESSAGE(r_custom.ok, r_custom.message);
    CHECK(read_project_file(a.root, "t_custom.txt") == "custom line\nsecond\nthird\n");
}

TEST_CASE("history.resolve handles binary and delete conflicts and rejects inline values") {
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    SharedSessionRun a("history_shared_resolve_bin_a", {"m1", "s1"}, "desk-a", now);
    SharedSessionRun b("history_shared_resolve_bin_b", {"m2", "s2"}, "desk-b", now);

    const std::string base_bin = std::string("\x00\x01\x02", 3);
    const std::string bin_a = std::string("\x00\xaa\x02", 3);
    const std::string bin_b = std::string("\x00\xbb\x02", 3);
    write_project_file(a.root, "blob.bin", base_bin);
    write_project_file(b.root, "blob.bin", base_bin);
    *now += 1000;
    write_project_file(a.root, "blob.bin", bin_a);
    REQUIRE(a.recorder->record(make_file_entry("editor", "file.write", "blob.bin", base_bin, bin_a))
                .ok());
    write_project_file(b.root, "blob.bin", bin_b);
    REQUIRE(b.recorder->record(make_file_entry("agent", "file.write", "blob.bin", base_bin, bin_b))
                .ok());
    exchange_stores(a.root, b.root);
    auto bin_ra = a.recorder->apply_shared();
    REQUIRE(bin_ra.ok());
    REQUIRE(bin_ra.value().new_conflicts.size() == 1);
    const std::string bin_cid = bin_ra.value().new_conflicts[0].id;

    auto bin_bad = a.call("history.resolve", json::Object{{"conflict", bin_cid}, {"value", "x"}});
    CHECK_FALSE(bin_bad.ok);
    CHECK(bin_bad.code == command::code::kInvalidArgument);
    CHECK(json::string_at(bin_bad.data, "path") == "/value");

    auto bin_ok =
        a.call("history.resolve", json::Object{{"conflict", bin_cid}, {"take", "theirs"}});
    REQUIRE_MESSAGE(bin_ok.ok, bin_ok.message);
    CHECK(read_project_file(a.root, "blob.bin") == bin_b);

    const std::string base_del = "keep or delete\n";
    write_project_file(a.root, "drop.txt", base_del);
    write_project_file(b.root, "drop.txt", base_del);
    *now += 1000;
    write_project_file(a.root, "drop.txt", "edited\n");
    REQUIRE(a.recorder
                ->record(make_file_entry("editor", "file.write", "drop.txt", base_del, "edited\n"))
                .ok());
    REQUIRE(platform::remove_file(b.root + "/drop.txt").ok());
    REQUIRE(
        b.recorder
            ->record(make_file_entry("agent", "file.remove", "drop.txt", base_del, std::nullopt))
            .ok());
    exchange_stores(a.root, b.root);
    auto del_ra = a.recorder->apply_shared();
    REQUIRE(del_ra.ok());
    REQUIRE(del_ra.value().new_conflicts.size() == 1);
    const std::string del_cid = del_ra.value().new_conflicts[0].id;

    auto del_bad = a.call("history.resolve", json::Object{{"conflict", del_cid}, {"take", 7}});
    CHECK_FALSE(del_bad.ok);
    CHECK(del_bad.code == command::code::kInvalidArgument);
    CHECK(json::string_at(del_bad.data, "path") == "/take");

    auto del_ok =
        a.call("history.resolve", json::Object{{"conflict", del_cid}, {"take", "theirs"}});
    REQUIRE_MESSAGE(del_ok.ok, del_ok.message);
    CHECK_FALSE(platform::exists(a.root + "/drop.txt"));
}

TEST_CASE("history.resolve reports validation, unknown, ambiguous, history-off, and dry_run") {
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);

    {
        SharedSessionRun off("history_shared_resolve_off", {"m1", "s1"}, "desk-a", now,
                             history::Settings::Mode::Shared, false);
        auto reply = off.call("history.resolve", R"({"conflict":"abcd","take":"mine"})");
        CHECK_FALSE(reply.ok);
        CHECK(reply.code == command::code::kInvalidArgument);
        CHECK(reply.message.find("history is off") != std::string::npos);
    }

    SharedSessionRun a("history_shared_resolve_errs_a", {"m1", "s1"}, "desk-a", now);
    SharedSessionRun b("history_shared_resolve_errs_b", {"m2", "s2"}, "desk-b", now);
    const auto [cid, _] =
        make_json_conflict(a, b, "config.json", R"({"x":0})", R"({"x":1})", R"({"x":2})");

    auto both = a.call("history.resolve",
                       json::Object{{"conflict", cid}, {"take", "mine"}, {"value", "x"}});
    CHECK_FALSE(both.ok);
    CHECK(both.code == command::code::kInvalidArgument);
    CHECK(json::string_at(both.data, "path") == "/take");

    auto neither = a.call("history.resolve", json::Object{{"conflict", cid}});
    CHECK_FALSE(neither.ok);
    CHECK(neither.code == command::code::kInvalidArgument);
    CHECK(json::string_at(neither.data, "path") == "/take");

    auto unknown = a.call("history.resolve", R"({"conflict":"deadbeefdeadbeef","take":"mine"})");
    CHECK_FALSE(unknown.ok);
    CHECK(unknown.code == command::code::kInvalidArgument);

    const std::string state_path = history::shared_state_path(a.root);
    auto state = history::load_shared_state(state_path);
    REQUIRE(state.ok());
    history::SharedConflict dup = state.value().conflicts[0];
    dup.id = cid.substr(0, 6) + std::string(58, '0');
    state.value().conflicts.push_back(dup);
    REQUIRE(history::save_shared_state(state_path, state.value()).ok());

    auto ambig =
        a.call("history.resolve", json::Object{{"conflict", cid.substr(0, 4)}, {"take", "mine"}});
    CHECK_FALSE(ambig.ok);
    CHECK(ambig.code == command::code::kInvalidArgument);
    REQUIRE(ambig.data.find("matches") != nullptr);
    REQUIRE(ambig.data["matches"].is_array());
    CHECK(ambig.data["matches"].size() == 2);

    const std::string log_before = read_project_file(a.root, "history/logs/m1/s1.jsonl");
    const std::string state_before = read_project_file(a.root, ".slash/history-state/shared.json");
    auto dry = a.call("history.resolve",
                      json::Object{{"conflict", cid}, {"take", "theirs"}, {"dry_run", true}});
    REQUIRE_MESSAGE(dry.ok, dry.message);
    CHECK(dry.value["dry_run"].as_bool());
    CHECK(parse_json(read_project_file(a.root, "config.json"))["x"].as_int() == 1);
    CHECK(read_project_file(a.root, "history/logs/m1/s1.jsonl") == log_before);
    CHECK(read_project_file(a.root, ".slash/history-state/shared.json") == state_before);
}

TEST_CASE("history.resolve concurrent resolutions converge identically in both arrival orders") {
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    SharedSessionRun a("history_shared_resolve_conc_a", {"m1", "s1"}, "desk-a", now);
    SharedSessionRun b("history_shared_resolve_conc_b", {"m2", "s2"}, "desk-b", now);
    SharedSessionRun c1("history_shared_resolve_conc_c1", {"m3", "s3"}, "desk-c1", now);
    SharedSessionRun c2("history_shared_resolve_conc_c2", {"m4", "s4"}, "desk-c2", now);

    const std::string base = R"({"x":0})";
    write_project_file(c1.root, "config.json", base);
    write_project_file(c2.root, "config.json", base);
    const auto [cid, _] = make_json_conflict(a, b, "config.json", base, R"({"x":1})", R"({"x":2})");

    *now += 500;
    auto ra = a.call("history.resolve", json::Object{{"conflict", cid}, {"take", 10}});
    REQUIRE_MESSAGE(ra.ok, ra.message);
    *now += 500;
    auto rb = b.call("history.resolve", json::Object{{"conflict", cid}, {"take", 20}});
    REQUIRE_MESSAGE(rb.ok, rb.message);

    sync_stores(a.root, c1.root);
    REQUIRE(c1.recorder->apply_shared().ok());
    sync_stores(b.root, c1.root);
    REQUIRE(c1.recorder->apply_shared().ok());

    sync_stores(b.root, c2.root);
    REQUIRE(c2.recorder->apply_shared().ok());
    sync_stores(a.root, c2.root);
    REQUIRE(c2.recorder->apply_shared().ok());

    exchange_stores(a.root, b.root);
    REQUIRE(a.recorder->apply_shared().ok());
    REQUIRE(b.recorder->apply_shared().ok());

    const std::string expected = read_project_file(c1.root, "config.json");
    CHECK(parse_json(expected)["x"].as_int() == 20);
    CHECK(read_project_file(c2.root, "config.json") == expected);
    CHECK(read_project_file(a.root, "config.json") == expected);
    CHECK(read_project_file(b.root, "config.json") == expected);

    auto sc1 = c1.call("history.conflicts");
    auto sc2 = c2.call("history.conflicts");
    auto sa = a.call("history.conflicts");
    auto sb = b.call("history.conflicts");
    REQUIRE(sc1.ok);
    REQUIRE(sc2.ok);
    REQUIRE(sa.ok);
    REQUIRE(sb.ok);
    CHECK(sc1.value["conflicts"].as_array().empty());
    CHECK(sc2.value["conflicts"].as_array().empty());
    CHECK(sa.value["conflicts"].as_array().empty());
    CHECK(sb.value["conflicts"].as_array().empty());
    REQUIRE(sc1.value["superseded"].size() == 1);
    CHECK(sc1.value["superseded"] == sc2.value["superseded"]);
    CHECK(sc1.value["superseded"] == sa.value["superseded"]);
    CHECK(sc1.value["superseded"] == sb.value["superseded"]);
    const json::Value& sup = sc1.value["superseded"].as_array()[0];
    CHECK(json::string_at(sup, "conflict") == cid);
    CHECK(json::string_at(sup, "winner_entry") == json::string_at(rb.value, "entry"));
    CHECK(json::string_at(sup, "loser_entry") == json::string_at(ra.value, "entry"));
}

TEST_CASE("history.resolve reloads open scene when resolving its conflict") {
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    SharedSessionRun a("history_shared_resolve_scene_a", {"m1", "s1"}, "desk-a", now);
    SharedSessionRun b("history_shared_resolve_scene_b", {"m2", "s2"}, "desk-b", now);

    REQUIRE(a.call("scene.new").ok);
    REQUIRE(
        a.call("entity.create", R"({"id":"crate","components":{"Transform2D":{"position":[0,0]}}})")
            .ok);
    REQUIRE(a.call("scene.save", R"({"path":"levels/yard.scene.json"})").ok);
    const std::string base_scene = read_project_file(a.root, "levels/yard.scene.json");
    write_project_file(b.root, "levels/yard.scene.json", base_scene);
    sync_stores(a.root, b.root);
    REQUIRE(b.recorder->apply_shared().ok());

    *now += 1000;
    REQUIRE(a.call("component.set",
                   R"({"id":"crate","components":{"Transform2D":{"position":[10,0]}}})")
                .ok);
    REQUIRE(a.call("scene.save").ok);
    const std::string scene_a = read_project_file(a.root, "levels/yard.scene.json");

    REQUIRE(b.call("scene.open", R"({"path":"levels/yard.scene.json"})").ok);
    REQUIRE(b.call("component.set",
                   R"({"id":"crate","components":{"Transform2D":{"position":[20,0]}}})")
                .ok);
    REQUIRE(b.call("scene.save").ok);

    exchange_stores(a.root, b.root);
    auto ca = a.recorder->apply_shared();
    REQUIRE(ca.ok());
    REQUIRE(ca.value().new_conflicts.size() == 1);
    const std::string cid = ca.value().new_conflicts[0].id;
    CHECK(ca.value().new_conflicts[0].kind == "field");
    CHECK(read_project_file(a.root, "levels/yard.scene.json") == scene_a);

    auto resolved = a.call("history.resolve", json::Object{{"conflict", cid}, {"take", "theirs"}});
    REQUIRE_MESSAGE(resolved.ok, resolved.message);
    auto entity = a.call("entity.get", R"({"id":"crate"})");
    REQUIRE_MESSAGE(entity.ok, entity.message);
    CHECK(entity.value["components"]["Transform2D"]["position"] == json::Array{20, 0});
}

TEST_CASE("apply_shared persists state updates from earlier file when later file defers") {
    const TempDir root("history_shared_n1_defer");
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    write_project_file(root.path, "a.txt", "a0\n");

    auto rec = open_shared_recorder(root.path, [now] { return *now; }, {"m1", "s1"}, "desk-a");
    auto a1_hash = rec->store().put("a1\n");
    REQUIRE(a1_hash.ok());
    const std::string missing_hash = slash::sha256_hex("missing-b1");

    json::Object entry;
    entry["id"] = slash::sha256_hex("multi-defer");
    entry["n"] = 1;
    entry["time"] = "2026-12-21T10:00:00.000Z";
    entry["client"] = "agent";
    entry["change"] = 1;
    entry["command"] = "file.write";
    entry["params"] = json::Object{};
    entry["files"] = json::Object{{"a.txt", json::Array{nullptr, a1_hash.value()}},
                                  {"b.txt", json::Array{nullptr, missing_hash}}};
    REQUIRE(rec->store().append({"m2", "s2"}, json::Value(std::move(entry))).ok());

    auto applied = rec->apply_shared();
    REQUIRE(applied.ok());
    CHECK(read_project_file(root.path, "a.txt") == "a1\n");
    auto state = history::load_shared_state(history::shared_state_path(root.path));
    REQUIRE(state.ok());
    CHECK(state.value().applied["m2/s2"] == 0);
    CHECK(state.value().last_set.contains("a.txt"));
}

TEST_CASE("history.resolve no-op take mine preserves saved state and open scene edits") {
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    SharedSessionRun a("history_shared_resolve_noop_a", {"m1", "s1"}, "desk-a", now);
    SharedSessionRun b("history_shared_resolve_noop_b", {"m2", "s2"}, "desk-b", now);

    REQUIRE(a.call("scene.new").ok);
    REQUIRE(
        a.call("entity.create", R"({"id":"crate","components":{"Transform2D":{"position":[0,0]}}})")
            .ok);
    REQUIRE(a.call("scene.save", R"({"path":"levels/yard.scene.json"})").ok);
    const std::string base_scene = read_project_file(a.root, "levels/yard.scene.json");
    write_project_file(b.root, "levels/yard.scene.json", base_scene);
    write_project_file(a.root, "config.json", R"({"x":0})");
    write_project_file(b.root, "config.json", R"({"x":0})");
    REQUIRE(a.recorder->scan_outside().ok());
    sync_stores(a.root, b.root);
    REQUIRE(b.recorder->apply_shared().ok());

    *now += 1000;
    write_project_file(a.root, "config.json", R"({"x":1})");
    REQUIRE(a.recorder->scan_outside().ok());
    write_project_file(b.root, "config.json", R"({"x":2})");
    REQUIRE(b.recorder->scan_outside().ok());
    exchange_stores(a.root, b.root);
    auto ca_cfg = a.recorder->apply_shared();
    REQUIRE(ca_cfg.ok());
    REQUIRE(ca_cfg.value().new_conflicts.size() == 1);
    const std::string cfg_cid = ca_cfg.value().new_conflicts[0].id;

    CHECK_FALSE(a.session->unsaved());
    auto res_cfg = a.call("history.resolve", json::Object{{"conflict", cfg_cid}, {"take", "mine"}});
    REQUIRE_MESSAGE(res_cfg.ok, res_cfg.message);
    CHECK_FALSE(a.session->unsaved());

    *now += 1000;
    REQUIRE(a.call("component.set",
                   R"({"id":"crate","components":{"Transform2D":{"position":[10,0]}}})")
                .ok);
    REQUIRE(a.call("scene.save").ok);
    REQUIRE(b.call("scene.open", R"({"path":"levels/yard.scene.json"})").ok);
    REQUIRE(b.call("component.set",
                   R"({"id":"crate","components":{"Transform2D":{"position":[20,0]}}})")
                .ok);
    REQUIRE(b.call("scene.save").ok);

    exchange_stores(a.root, b.root);
    auto ca_scene = a.recorder->apply_shared();
    REQUIRE(ca_scene.ok());
    REQUIRE(ca_scene.value().new_conflicts.size() == 1);
    const std::string scene_cid = ca_scene.value().new_conflicts[0].id;

    *now += 1000;
    REQUIRE(a.call("component.set",
                   R"({"id":"crate","components":{"Transform2D":{"position":[99,0]}}})")
                .ok);
    CHECK(a.session->unsaved());

    auto res_scene =
        a.call("history.resolve", json::Object{{"conflict", scene_cid}, {"take", "mine"}});
    REQUIRE_MESSAGE(res_scene.ok, res_scene.message);
    CHECK(a.session->unsaved());
    auto entity = a.call("entity.get", R"({"id":"crate"})");
    REQUIRE_MESSAGE(entity.ok, entity.message);
    CHECK(entity.value["components"]["Transform2D"]["position"] == json::Array{99, 0});
}

TEST_CASE("session startup applies teammates shared files immediately") {
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    SharedSessionRun b("history_shared_startup_b", {"m2", "s2"}, "desk-b", now);
    write_project_file(b.root, "notes.txt", "from teammate\n");
    REQUIRE(b.recorder->scan_outside().ok());

    const TempDir a_root("history_shared_startup_a");
    auto a_rec = open_shared_recorder(a_root.path, [now] { return *now; }, {"m1", "s1"}, "desk-a");
    sync_stores(b.root, a_root.path);

    slash::world::ComponentRegistry components;
    slash::world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::SessionOptions options;
    options.project_root = a_root.path;
    options.history = a_rec.get();
    command::Session session(components, commands, std::move(options));

    CHECK(platform::exists(a_root.path + "/notes.txt"));
    CHECK(read_project_file(a_root.path, "notes.txt") == "from teammate\n");
}

TEST_CASE("poll applies teammate scene save to clean open scene") {
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    SharedSessionRun a("history_shared_poll_clean_a", {"m1", "s1"}, "desk-a", now);
    SharedSessionRun b("history_shared_poll_clean_b", {"m2", "s2"}, "desk-b", now);

    REQUIRE(a.call("scene.new").ok);
    REQUIRE(
        a.call("entity.create", R"({"id":"crate","components":{"Transform2D":{"position":[0,0]}}})")
            .ok);
    REQUIRE(a.call("scene.save", R"({"path":"levels/yard.scene.json"})").ok);
    write_project_file(b.root, "levels/yard.scene.json",
                       read_project_file(a.root, "levels/yard.scene.json"));
    REQUIRE(b.recorder->scan_outside().ok());
    sync_stores(a.root, b.root);
    REQUIRE(b.recorder->apply_shared().ok());

    *now += 1100;
    REQUIRE(b.call("scene.open", R"({"path":"levels/yard.scene.json"})").ok);
    REQUIRE(b.call("component.set",
                   R"({"id":"crate","components":{"Transform2D":{"position":[20,0]}}})")
                .ok);
    REQUIRE(b.call("scene.save").ok);
    sync_stores(b.root, a.root);

    *now += 1100;
    CHECK_FALSE(a.session->unsaved());
    auto entity = a.call("entity.get", R"({"id":"crate"})");
    REQUIRE_MESSAGE(entity.ok, entity.message);
    CHECK(entity.value["components"]["Transform2D"]["position"] == json::Array{20, 0});
    CHECK_FALSE(a.session->unsaved());
}

TEST_CASE("poll merges teammate scene save into unsaved open scene without losing local edits") {
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    SharedSessionRun a("history_shared_poll_unsaved_a", {"m1", "s1"}, "desk-a", now);
    SharedSessionRun b("history_shared_poll_unsaved_b", {"m2", "s2"}, "desk-b", now);

    REQUIRE(a.call("scene.new").ok);
    REQUIRE(
        a.call("entity.create", R"({"id":"crate","components":{"Transform2D":{"position":[0,0]}}})")
            .ok);
    REQUIRE(
        a.call("entity.create", R"({"id":"lamp","components":{"Transform2D":{"position":[1,1]}}})")
            .ok);
    REQUIRE(a.call("scene.save", R"({"path":"levels/yard.scene.json"})").ok);
    write_project_file(b.root, "levels/yard.scene.json",
                       read_project_file(a.root, "levels/yard.scene.json"));
    REQUIRE(b.recorder->scan_outside().ok());
    sync_stores(a.root, b.root);
    REQUIRE(b.recorder->apply_shared().ok());

    *now += 1100;
    REQUIRE(
        a.call("component.set", R"({"id":"lamp","components":{"Transform2D":{"position":[5,6]}}})")
            .ok);
    CHECK(a.session->unsaved());

    REQUIRE(b.call("scene.open", R"({"path":"levels/yard.scene.json"})").ok);
    REQUIRE(b.call("component.set",
                   R"({"id":"crate","components":{"Transform2D":{"position":[20,0]}}})")
                .ok);
    REQUIRE(b.call("scene.save").ok);
    sync_stores(b.root, a.root);

    *now += 1100;
    auto crate = a.call("entity.get", R"({"id":"crate"})");
    REQUIRE_MESSAGE(crate.ok, crate.message);
    CHECK(crate.value["components"]["Transform2D"]["position"] == json::Array{20, 0});
    auto lamp = a.call("entity.get", R"({"id":"lamp"})");
    REQUIRE_MESSAGE(lamp.ok, lamp.message);
    CHECK(lamp.value["components"]["Transform2D"]["position"] == json::Array{5, 6});
    CHECK(a.session->unsaved());
    auto conflicts = a.call("history.conflicts");
    REQUIRE_MESSAGE(conflicts.ok, conflicts.message);
    CHECK(conflicts.value["conflicts"].as_array().empty());
}

TEST_CASE("poll records conflict when teammate scene save collides with unsaved open scene edit") {
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    SharedSessionRun a("history_shared_poll_conflict_a", {"m1", "s1"}, "desk-a", now);
    SharedSessionRun b("history_shared_poll_conflict_b", {"m2", "s2"}, "desk-b", now);

    REQUIRE(a.call("scene.new").ok);
    REQUIRE(
        a.call("entity.create", R"({"id":"crate","components":{"Transform2D":{"position":[0,0]}}})")
            .ok);
    REQUIRE(a.call("scene.save", R"({"path":"levels/yard.scene.json"})").ok);
    write_project_file(b.root, "levels/yard.scene.json",
                       read_project_file(a.root, "levels/yard.scene.json"));
    REQUIRE(b.recorder->scan_outside().ok());
    sync_stores(a.root, b.root);
    REQUIRE(b.recorder->apply_shared().ok());

    *now += 1100;
    REQUIRE(a.call("component.set",
                   R"({"id":"crate","components":{"Transform2D":{"position":[99,0]}}})")
                .ok);
    CHECK(a.session->unsaved());

    REQUIRE(b.call("scene.open", R"({"path":"levels/yard.scene.json"})").ok);
    REQUIRE(b.call("component.set",
                   R"({"id":"crate","components":{"Transform2D":{"position":[20,0]}}})")
                .ok);
    REQUIRE(b.call("scene.save").ok);
    sync_stores(b.root, a.root);

    *now += 1100;
    auto crate = a.call("entity.get", R"({"id":"crate"})");
    REQUIRE_MESSAGE(crate.ok, crate.message);
    CHECK(crate.value["components"]["Transform2D"]["position"] == json::Array{99, 0});
    CHECK(a.session->unsaved());

    auto conflicts = a.call("history.conflicts");
    REQUIRE_MESSAGE(conflicts.ok, conflicts.message);
    REQUIRE(conflicts.value["conflicts"].as_array().size() == 1);
    const json::Value& item = conflicts.value["conflicts"].as_array()[0];
    CHECK(json::string_at(item, "kind") == "field");
    CHECK(json::string_at(item, "path") == "levels/yard.scene.json");
    CHECK(json::string_at(item, "entity") == "crate");
    CHECK(json::string_at(item, "component") == "Transform2D");
    CHECK(json::string_at(item, "pointer") == "/position");
    const json::Value* mine = item.find("mine");
    const json::Value* theirs = item.find("theirs");
    REQUIRE(mine != nullptr);
    REQUIRE(theirs != nullptr);
    CHECK(*mine == json::Array{99, 0});
    CHECK(*theirs == json::Array{20, 0});
    CHECK(json::string_at(item, "theirs_machine") == "desk-b");
    CHECK(json::string_at(item, "mine_machine") == "desk-a");

    auto status = a.call("history.status");
    REQUIRE_MESSAGE(status.ok, status.message);
    const json::Value* open_conflicts = status.value.find("open_conflicts");
    REQUIRE(open_conflicts != nullptr);
    CHECK(open_conflicts->as_int() == 1);
}

TEST_CASE("history.status reports open_conflicts and teammates_waiting accurately") {
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    SharedSessionRun local("history_shared_status_local", {"m1", "s1"}, "desk-a", now,
                           history::Settings::Mode::Local);
    auto local_status = local.call("history.status");
    REQUIRE_MESSAGE(local_status.ok, local_status.message);
    REQUIRE(local_status.value.find("teammates_waiting") != nullptr);
    REQUIRE(local_status.value.find("open_conflicts") != nullptr);
    CHECK(local_status.value["teammates_waiting"].as_int() == 0);
    CHECK(local_status.value["open_conflicts"].as_int() == 0);

    SharedSessionRun a("history_shared_status_shared_a", {"m1", "s1"}, "desk-a", now);
    auto initial = a.call("history.status");
    REQUIRE_MESSAGE(initial.ok, initial.message);
    REQUIRE(initial.value.find("teammates_waiting") != nullptr);
    REQUIRE(initial.value.find("open_conflicts") != nullptr);
    CHECK(initial.value["teammates_waiting"].as_int() == 0);
    CHECK(initial.value["open_conflicts"].as_int() == 0);

    const std::string late_bytes = "late payload\n";
    const std::string late_hash = slash::sha256_hex(late_bytes);
    json::Object entry;
    entry["id"] = slash::sha256_hex("waiting-entry");
    entry["n"] = 1;
    entry["time"] = "2026-12-21T10:00:00.000Z";
    entry["client"] = "agent";
    entry["change"] = 1;
    entry["command"] = "file.write";
    entry["params"] = json::Object{};
    entry["files"] = json::Object{{"late.txt", json::Array{nullptr, late_hash}}};
    REQUIRE(a.recorder->store().append({"m2", "s2"}, json::Value(std::move(entry))).ok());

    *now += 1100;
    auto waiting = a.call("history.status");
    REQUIRE_MESSAGE(waiting.ok, waiting.message);
    REQUIRE(waiting.value.find("teammates_waiting") != nullptr);
    REQUIRE(waiting.value.find("open_conflicts") != nullptr);
    CHECK(waiting.value["teammates_waiting"].as_int() == 1);
    CHECK(waiting.value["open_conflicts"].as_int() == 0);

    auto put = a.recorder->store().put(late_bytes);
    REQUIRE(put.ok());
    CHECK(put.value() == late_hash);

    *now += 1100;
    auto cleared = a.call("history.status");
    REQUIRE_MESSAGE(cleared.ok, cleared.message);
    REQUIRE(cleared.value.find("teammates_waiting") != nullptr);
    REQUIRE(cleared.value.find("open_conflicts") != nullptr);
    CHECK(cleared.value["teammates_waiting"].as_int() == 0);
    CHECK(cleared.value["open_conflicts"].as_int() == 0);
}

TEST_CASE("history.log and history.show include writer and resolved machine names") {
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    SharedSessionRun a("history_shared_log_machine_a", {"m1abcdef12345678", "s1"}, "desk-a", now);
    SharedSessionRun b("history_shared_log_machine_b", {"m2abcdef12345678", "s2"}, "desk-b", now);
    SharedSessionRun c("history_shared_log_machine_c", {"deadbeef12345678", "s3"}, "", now);

    REQUIRE(a.call("scene.new").ok);
    REQUIRE(a.call("entity.create", R"({"id":"a_item"})").ok);
    *now += 1000;
    write_project_file(b.root, "b.txt", "from b\n");
    REQUIRE(b.recorder->scan_outside().ok());
    *now += 1000;
    write_project_file(c.root, "c.txt", "from c\n");
    REQUIRE(c.recorder->scan_outside().ok());

    sync_stores(b.root, a.root);
    sync_stores(c.root, a.root);
    *now += 1100;

    auto log = a.call("history.log", R"({"limit": 10})");
    REQUIRE_MESSAGE(log.ok, log.message);
    const json::Array& changes = log.value["changes"].as_array();
    REQUIRE(changes.size() == 3);

    bool saw_a = false;
    bool saw_b = false;
    bool saw_c = false;
    for (const json::Value& change : changes) {
        const std::string writer = json::string_at(change, "writer");
        const std::string machine = json::string_at(change, "machine");
        if (writer == "m1abcdef12345678/s1") {
            CHECK(machine == "desk-a");
            saw_a = true;
        } else if (writer == "m2abcdef12345678/s2") {
            CHECK(machine == "desk-b");
            saw_b = true;
        } else if (writer == "deadbeef12345678/s3") {
            CHECK(machine == "deadbeef");
            saw_c = true;
        }
        auto shown = a.call("history.show", json::Object{{"id", json::string_at(change, "id")}});
        REQUIRE_MESSAGE(shown.ok, shown.message);
        CHECK(json::string_at(shown.value["change"], "writer") == writer);
        CHECK(json::string_at(shown.value["change"], "machine") == machine);
    }
    CHECK(saw_a);
    CHECK(saw_b);
    CHECK(saw_c);
}

TEST_CASE("history.resolve on unsaved open scene conflict preserves unrelated edits") {
    const auto run_choice = [](const std::string& suffix, const json::Value& take_value,
                               const json::Array& expected_crate) {
        auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
        SharedSessionRun a("history_shared_c1_a_" + suffix, {"m1", "s1"}, "desk-a", now);
        SharedSessionRun b("history_shared_c1_b_" + suffix, {"m2", "s2"}, "desk-b", now);

        REQUIRE(a.call("scene.new").ok);
        REQUIRE(a.call("entity.create",
                       R"({"id":"crate","components":{"Transform2D":{"position":[0,0]}}})")
                    .ok);
        REQUIRE(a.call("entity.create",
                       R"({"id":"lamp","components":{"Transform2D":{"position":[1,1]}}})")
                    .ok);
        REQUIRE(a.call("scene.save", R"({"path":"levels/yard.scene.json"})").ok);
        write_project_file(b.root, "levels/yard.scene.json",
                           read_project_file(a.root, "levels/yard.scene.json"));
        REQUIRE(b.recorder->scan_outside().ok());
        sync_stores(a.root, b.root);
        REQUIRE(b.recorder->apply_shared().ok());

        *now += 1100;
        REQUIRE(a.call("component.set",
                       R"({"id":"crate","components":{"Transform2D":{"position":[99,0]}}})")
                    .ok);
        REQUIRE(a.call("component.set",
                       R"({"id":"lamp","components":{"Transform2D":{"position":[7,8]}}})")
                    .ok);
        CHECK(a.session->unsaved());

        REQUIRE(b.call("scene.open", R"({"path":"levels/yard.scene.json"})").ok);
        REQUIRE(b.call("component.set",
                       R"({"id":"crate","components":{"Transform2D":{"position":[20,0]}}})")
                    .ok);
        REQUIRE(b.call("scene.save").ok);
        sync_stores(b.root, a.root);

        *now += 1100;
        auto conflicts = a.call("history.conflicts");
        REQUIRE_MESSAGE(conflicts.ok, conflicts.message);
        REQUIRE(conflicts.value["conflicts"].as_array().size() == 1);
        const std::string cid = json::string_at(conflicts.value["conflicts"].as_array()[0], "id");

        auto resolved =
            a.call("history.resolve", json::Object{{"conflict", cid}, {"take", take_value}});
        REQUIRE_MESSAGE(resolved.ok, resolved.message);
        CHECK(resolved.value["remaining_conflicts"].as_int() == 0);
        CHECK(a.session->unsaved());

        auto crate = a.call("entity.get", R"({"id":"crate"})");
        REQUIRE_MESSAGE(crate.ok, crate.message);
        CHECK(crate.value["components"]["Transform2D"]["position"] == expected_crate);

        auto lamp = a.call("entity.get", R"({"id":"lamp"})");
        REQUIRE_MESSAGE(lamp.ok, lamp.message);
        CHECK(lamp.value["components"]["Transform2D"]["position"] == json::Array{7, 8});

        json::Value disk_doc = parse_json(read_project_file(a.root, "levels/yard.scene.json"));
        CHECK(disk_doc["entities"]["crate"]["components"]["Transform2D"]["position"] ==
              expected_crate);

        auto status = a.call("history.status");
        REQUIRE_MESSAGE(status.ok, status.message);
        CHECK(status.value["open_conflicts"].as_int() == 0);
    };

    run_choice("mine", json::Value("mine"), json::Array{99, 0});
    run_choice("theirs", json::Value("theirs"), json::Array{20, 0});
    run_choice("value", json::Value(json::Array{55, 0}), json::Array{55, 0});
}

TEST_CASE("session startup scans outside edits before applying shared entries") {
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    const TempDir a_root("history_shared_i1_a");
    SharedSessionRun b("history_shared_i1_b", {"m2", "s2"}, "desk-b", now);

    {
        auto rec_a =
            open_shared_recorder(a_root.path, [now] { return *now; }, {"m1", "s1"}, "desk-a");
        write_project_file(a_root.path, "cfg.json", R"({"a":0,"b":0})");
        write_project_file(b.root, "cfg.json", R"({"a":0,"b":0})");
        REQUIRE(rec_a->scan_outside().ok());
        sync_stores(a_root.path, b.root);
        REQUIRE(b.recorder->apply_shared().ok());
    }

    *now += 1000;
    write_project_file(a_root.path, "cfg.json", R"({"a":1,"b":0})");

    write_project_file(b.root, "cfg.json", R"({"a":0,"b":2})");
    REQUIRE(b.recorder->scan_outside().ok());
    sync_stores(b.root, a_root.path);

    *now += 1000;
    auto rec_a2 = open_shared_recorder(a_root.path, [now] { return *now; }, {"m1", "s2"}, "desk-a");
    slash::world::ComponentRegistry components;
    slash::world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::SessionOptions options;
    options.project_root = a_root.path;
    options.history = rec_a2.get();
    command::Session session(components, commands, std::move(options));

    json::Value merged = parse_json(read_project_file(a_root.path, "cfg.json"));
    CHECK(merged["a"].as_int() == 1);
    CHECK(merged["b"].as_int() == 2);

    auto lines = rec_a2->store().read_log({"m1", "s2"});
    REQUIRE(lines.ok());
    bool saw_outside = false;
    for (const json::Value& line : lines.value()) {
        if (json::string_at(line, "command") == "outside") {
            const json::Value* files = line.find("files");
            if (files != nullptr && files->is_object() && files->find("cfg.json") != nullptr) {
                saw_outside = true;
            }
        }
    }
    CHECK(saw_outside);
}

TEST_CASE("shared history.status with nothing new lists no folders") {
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    SharedSessionRun a("history_shared_i2_a", {"m1", "s1"}, "desk-a", now);
    SharedSessionRun b("history_shared_i2_b", {"m2", "s2"}, "desk-b", now);

    a.recorder->store().set_cache_margin(0);
    write_project_file(b.root, "note.txt", "hello\n");
    REQUIRE(b.recorder->scan_outside().ok());
    sync_stores(b.root, a.root);

    *now += 1100;
    auto warm = a.call("history.status");
    REQUIRE_MESSAGE(warm.ok, warm.message);
    CHECK(warm.value["teammates_waiting"].as_int() == 0);
    CHECK(warm.value["open_conflicts"].as_int() == 0);

    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const history::Store::Stats before = a.recorder->store().stats();
    *now += 1100;
    auto cold = a.call("history.status");
    REQUIRE_MESSAGE(cold.ok, cold.message);
    const history::Store::Stats after = a.recorder->store().stats();
    CHECK(after.folders_listed == before.folders_listed);
    CHECK(after.lines_parsed == before.lines_parsed);
    CHECK(after.bytes_read == before.bytes_read);
}

TEST_CASE("failing or dry_run history.resolve keeps teammate open scene reload without echoing") {
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    SharedSessionRun a("history_shared_i3_a", {"m1", "s1"}, "desk-a", now);
    SharedSessionRun b("history_shared_i3_b", {"m2", "s2"}, "desk-b", now);

    REQUIRE(a.call("scene.new").ok);
    REQUIRE(
        a.call("entity.create", R"({"id":"crate","components":{"Transform2D":{"position":[0,0]}}})")
            .ok);
    REQUIRE(a.call("scene.save", R"({"path":"levels/yard.scene.json"})").ok);
    write_project_file(b.root, "levels/yard.scene.json",
                       read_project_file(a.root, "levels/yard.scene.json"));
    REQUIRE(b.recorder->scan_outside().ok());
    sync_stores(a.root, b.root);
    REQUIRE(b.recorder->apply_shared().ok());

    const auto a_lines_before = a.recorder->store().read_log({"m1", "s1"});
    REQUIRE(a_lines_before.ok());
    const std::size_t a_count_before = a_lines_before.value().size();

    REQUIRE(b.call("scene.open", R"({"path":"levels/yard.scene.json"})").ok);
    REQUIRE(b.call("component.set",
                   R"({"id":"crate","components":{"Transform2D":{"position":[20,0]}}})")
                .ok);
    REQUIRE(b.call("scene.save").ok);
    sync_stores(b.root, a.root);

    auto fail_res = a.call("history.resolve", R"({"conflict":"deadbeefdeadbeef","take":"theirs"})");
    CHECK_FALSE(fail_res.ok);

    auto crate = a.call("entity.get", R"({"id":"crate"})");
    REQUIRE_MESSAGE(crate.ok, crate.message);
    CHECK(crate.value["components"]["Transform2D"]["position"] == json::Array{20, 0});
    CHECK_FALSE(a.session->unsaved());

    const auto a_lines_after = a.recorder->store().read_log({"m1", "s1"});
    REQUIRE(a_lines_after.ok());
    CHECK(a_lines_after.value().size() == a_count_before);

    *now += 1100;
    REQUIRE(b.call("component.set",
                   R"({"id":"crate","components":{"Transform2D":{"position":[30,0]}}})")
                .ok);
    REQUIRE(b.call("scene.save").ok);
    sync_stores(b.root, a.root);

    auto dry_res = a.call("history.resolve",
                          R"({"conflict":"deadbeefdeadbeef","take":"theirs","dry_run":true})");
    CHECK_FALSE(dry_res.ok);
    auto crate2 = a.call("entity.get", R"({"id":"crate"})");
    REQUIRE_MESSAGE(crate2.ok, crate2.message);
    CHECK(crate2.value["components"]["Transform2D"]["position"] == json::Array{30, 0});
    CHECK_FALSE(a.session->unsaved());

    const auto a_lines_after_dry = a.recorder->store().read_log({"m1", "s1"});
    REQUIRE(a_lines_after_dry.ok());
    CHECK(a_lines_after_dry.value().size() == a_count_before);
}

TEST_CASE("teammate deleting open scene keeps world and marks unsaved") {
    for (const bool dirty : {false, true}) {
        auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
        const std::string tag = dirty ? "dirty" : "clean";
        SharedSessionRun a("history_shared_del_open_a_" + tag, {"m1", "s1"}, "desk-a", now);
        SharedSessionRun b("history_shared_del_open_b_" + tag, {"m2", "s2"}, "desk-b", now);

        REQUIRE(a.call("scene.new").ok);
        REQUIRE(a.call("entity.create",
                       R"({"id":"crate","components":{"Transform2D":{"position":[0,0]}}})")
                    .ok);
        REQUIRE(a.call("scene.save", R"({"path":"levels/yard.scene.json"})").ok);
        write_project_file(b.root, "levels/yard.scene.json",
                           read_project_file(a.root, "levels/yard.scene.json"));
        REQUIRE(b.recorder->scan_outside().ok());
        sync_stores(a.root, b.root);
        REQUIRE(b.recorder->apply_shared().ok());

        if (dirty) {
            *now += 1000;
            REQUIRE(a.call("component.set",
                           R"({"id":"crate","components":{"Transform2D":{"position":[9,9]}}})")
                        .ok);
            CHECK(a.session->unsaved());
        } else {
            CHECK_FALSE(a.session->unsaved());
        }

        *now += 1100;
        REQUIRE(platform::remove_file(b.root + "/levels/yard.scene.json").ok());
        REQUIRE(b.recorder->scan_outside().ok());
        sync_stores(b.root, a.root);

        *now += 1100;
        auto crate = a.call("entity.get", R"({"id":"crate"})");
        REQUIRE_MESSAGE(crate.ok, crate.message);
        CHECK(crate.value["components"]["Transform2D"]["position"] ==
              (dirty ? json::Array{9, 9} : json::Array{0, 0}));
        CHECK(a.session->unsaved());
    }
}

TEST_CASE("incremental change log updates machine name when it arrives in a later entry") {
    const TempDir root("history_shared_late_machine_name");
    history::Store store = open_store(root.path + "/history");
    const history::Writer writer{"deadbeef12345678", "s1"};

    REQUIRE(store.append(writer, raw_entry("1111", 1, "2026-12-21T10:00:00.000Z", "agent")).ok());
    auto first = history::read_change_log(store);
    REQUIRE(first.ok());
    REQUIRE(first.value()->changes.size() == 1);
    CHECK(first.value()->changes[0].machine == "deadbeef");

    REQUIRE(store
                .append(writer,
                        raw_entry("2222", 2, "2026-12-21T10:00:01.000Z", "agent", {}, "artist-pc"))
                .ok());
    auto second = history::read_change_log(store);
    REQUIRE(second.ok());
    REQUIRE(second.value()->changes.size() == 2);
    CHECK(second.value()->changes[0].machine == "artist-pc");
    CHECK(second.value()->changes[1].machine == "artist-pc");
}

namespace {

void write_open_session(const std::string& root, const std::string& session_id,
                        const std::string& client, const std::string& scene) {
    json::Object obj;
    obj["client"] = client;
    obj["pid"] = platform::process_id();
    obj["scene"] = scene;
    obj["unsaved"] = false;
    write_project_file(root, ".slash/history-state/open/" + session_id + ".json",
                       json::write(json::Value(std::move(obj)), json::Style::Compact) + "\n");
}

void remove_open_session(const std::string& root, const std::string& session_id) {
    (void)platform::remove_file(root + "/.slash/history-state/open/" + session_id + ".json");
}

}

TEST_CASE("resolve_file_from_history rebuilds git-conflicted scene and updates index") {
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    SharedSessionRun a("history_shared_rebuild_scene_a", {"m1", "s1"}, "desk-a", now);
    SharedSessionRun b("history_shared_rebuild_scene_b", {"m2", "s2"}, "desk-b", now);

    REQUIRE(a.call("scene.new").ok);
    REQUIRE(
        a.call("entity.create", R"({"id":"crate","components":{"Transform2D":{"position":[0,0]}}})")
            .ok);
    REQUIRE(
        a.call("entity.create", R"({"id":"lamp","components":{"Transform2D":{"position":[1,1]}}})")
            .ok);
    REQUIRE(a.call("scene.save", R"({"path":"levels/yard.scene.json"})").ok);
    write_project_file(b.root, "levels/yard.scene.json",
                       read_project_file(a.root, "levels/yard.scene.json"));
    REQUIRE(b.recorder->scan_outside().ok());
    exchange_stores(a.root, b.root);
    REQUIRE(a.recorder->apply_shared().ok());
    REQUIRE(b.recorder->apply_shared().ok());

    *now += 1000;
    REQUIRE(a.call("component.set",
                   R"({"id":"crate","components":{"Transform2D":{"position":[10,0]}}})")
                .ok);
    REQUIRE(a.call("scene.save").ok);

    *now += 1100;
    REQUIRE(b.call("scene.open", R"({"path":"levels/yard.scene.json"})").ok);
    REQUIRE(
        b.call("component.set", R"({"id":"lamp","components":{"Transform2D":{"position":[0,20]}}})")
            .ok);
    REQUIRE(b.call("scene.save").ok);

    sync_stores(b.root, a.root);
    sync_stores(a.root, b.root);
    REQUIRE(a.call("scene.new").ok);
    REQUIRE(b.call("scene.new").ok);

    const std::string conflicted =
        "<<<<<<< HEAD\n{\"bad\":1}\n=======\n{\"bad\":2}\n>>>>>>> other\n";
    write_project_file(a.root, "levels/yard.scene.json", conflicted);

    const auto dry = history::resolve_file_from_history(a.root, a.recorder->store(),
                                                        a.recorder->options().settings,
                                                        "levels/yard.scene.json", true);
    REQUIRE_MESSAGE(dry.ok(), (dry.ok() ? std::string() : dry.error().message));
    CHECK(dry.value().dry_run);
    CHECK_FALSE(dry.value().deleted);
    CHECK(dry.value().conflicts.empty());
    CHECK(dry.value().bytes > 0);
    CHECK(is_64_hex(dry.value().hash));
    CHECK(read_project_file(a.root, "levels/yard.scene.json") == conflicted);

    const auto rebuilt = history::resolve_file_from_history(
        a.root, a.recorder->store(), a.recorder->options().settings, "levels/yard.scene.json");
    REQUIRE_MESSAGE(rebuilt.ok(), (rebuilt.ok() ? std::string() : rebuilt.error().message));
    CHECK_FALSE(rebuilt.value().dry_run);
    CHECK_FALSE(rebuilt.value().deleted);
    CHECK(rebuilt.value().conflicts.empty());
    CHECK(rebuilt.value().hash == dry.value().hash);

    json::Value doc = parse_json(read_project_file(a.root, "levels/yard.scene.json"));
    CHECK(doc["entities"]["crate"]["components"]["Transform2D"]["position"] == json::Array{10, 0});
    CHECK(doc["entities"]["lamp"]["components"]["Transform2D"]["position"] == json::Array{0, 20});

    const auto outside = a.recorder->scan_outside();
    REQUIRE_MESSAGE(outside.ok(), (outside.ok() ? std::string() : outside.error().message));
    CHECK(outside.value().empty());
}

TEST_CASE("resolve_file_from_history rebuilds git-conflicted text file") {
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    SharedSessionRun a("history_shared_rebuild_text_a", {"m1", "s1"}, "desk-a", now);
    SharedSessionRun b("history_shared_rebuild_text_b", {"m2", "s2"}, "desk-b", now);

    write_project_file(a.root, "notes.txt", "line1\nline2\nline3\nline4\n");
    REQUIRE(a.recorder->scan_outside().ok());
    write_project_file(b.root, "notes.txt", "line1\nline2\nline3\nline4\n");
    REQUIRE(b.recorder->scan_outside().ok());
    sync_stores(a.root, b.root);
    REQUIRE(b.recorder->apply_shared().ok());

    *now += 1000;
    write_project_file(a.root, "notes.txt", "LINE1\nline2\nline3\nline4\n");
    REQUIRE(a.recorder->scan_outside().ok());

    *now += 1100;
    write_project_file(b.root, "notes.txt", "line1\nline2\nline3\nLINE4\n");
    REQUIRE(b.recorder->scan_outside().ok());

    sync_stores(b.root, a.root);
    write_project_file(a.root, "notes.txt", "<<<<<<< HEAD\nLINE1\n=======\nLINE4\n>>>>>>> b\n");

    const auto rebuilt = history::resolve_file_from_history(
        a.root, a.recorder->store(), a.recorder->options().settings, "notes.txt");
    REQUIRE_MESSAGE(rebuilt.ok(), (rebuilt.ok() ? std::string() : rebuilt.error().message));
    CHECK(rebuilt.value().conflicts.empty());
    CHECK(read_project_file(a.root, "notes.txt") == "LINE1\nline2\nline3\nLINE4\n");
    const auto outside = a.recorder->scan_outside();
    REQUIRE(outside.ok());
    CHECK(outside.value().empty());
}

TEST_CASE("resolve_file_from_history returns open conflicts and succeeds after history.resolve") {
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    SharedSessionRun a("history_shared_rebuild_conflict_a", {"m1", "s1"}, "desk-a", now);
    SharedSessionRun b("history_shared_rebuild_conflict_b", {"m2", "s2"}, "desk-b", now);

    write_project_file(a.root, "notes.txt", "base\n");
    REQUIRE(a.recorder->scan_outside().ok());
    sync_stores(a.root, b.root);
    REQUIRE(b.recorder->apply_shared().ok());
    CHECK(read_project_file(b.root, "notes.txt") == "base\n");

    *now += 1000;
    write_project_file(a.root, "notes.txt", "mine\n");
    REQUIRE(a.recorder->scan_outside().ok());

    *now += 1100;
    write_project_file(b.root, "notes.txt", "theirs\n");
    REQUIRE(b.recorder->scan_outside().ok());

    sync_stores(b.root, a.root);
    const auto applied = a.recorder->apply_shared();
    REQUIRE(applied.ok());
    REQUIRE(applied.value().new_conflicts.size() == 1);
    const std::string cid = applied.value().new_conflicts[0].id;

    const std::string marker = "<<<<<<< HEAD\nmine\n=======\ntheirs\n>>>>>>> b\n";
    write_project_file(a.root, "notes.txt", marker);

    const auto blocked = history::resolve_file_from_history(
        a.root, a.recorder->store(), a.recorder->options().settings, "notes.txt");
    REQUIRE_MESSAGE(blocked.ok(), (blocked.ok() ? std::string() : blocked.error().message));
    CHECK(blocked.value().conflicts.size() == 1);
    CHECK(read_project_file(a.root, "notes.txt") == marker);

    *now += 1200;
    write_project_file(a.root, "notes.txt", "mine\n");
    const auto resolved =
        a.call("history.resolve", json::write(json::Object{{"conflict", cid}, {"take", "theirs"}},
                                              json::Style::Compact));
    REQUIRE_MESSAGE(resolved.ok, resolved.message);

    write_project_file(a.root, "notes.txt", marker);
    const auto rebuilt = history::resolve_file_from_history(
        a.root, a.recorder->store(), a.recorder->options().settings, "notes.txt");
    REQUIRE_MESSAGE(rebuilt.ok(), (rebuilt.ok() ? std::string() : rebuilt.error().message));
    CHECK(rebuilt.value().conflicts.empty());
    CHECK(read_project_file(a.root, "notes.txt") == "theirs\n");
}

TEST_CASE("resolve_file_from_history rejects unsafe, unknown, ignored, and open-scene paths") {
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    SharedSessionRun a("history_shared_rebuild_guards", {"m1", "s1"}, "desk-a", now);

    const auto bad_rel = history::resolve_file_from_history(
        a.root, a.recorder->store(), a.recorder->options().settings, "../outside.txt");
    CHECK_FALSE(bad_rel.ok());
    CHECK(bad_rel.error().code == slash::ErrorCode::InvalidArgument);

    const auto bad_slash = history::resolve_file_from_history(
        a.root, a.recorder->store(), a.recorder->options().settings, ".slash/secret.json");
    CHECK_FALSE(bad_slash.ok());
    CHECK(bad_slash.error().code == slash::ErrorCode::InvalidArgument);

    const auto ignored = history::resolve_file_from_history(
        a.root, a.recorder->store(), a.recorder->options().settings, "build/out.txt");
    CHECK_FALSE(ignored.ok());
    CHECK(ignored.error().code == slash::ErrorCode::InvalidArgument);

    const auto missing = history::resolve_file_from_history(
        a.root, a.recorder->store(), a.recorder->options().settings, "never_existed.txt");
    CHECK_FALSE(missing.ok());
    CHECK(missing.error().code == slash::ErrorCode::NotFound);

    write_project_file(a.root, "levels/open.scene.json", "{}");
    REQUIRE(a.recorder->scan_outside().ok());
    write_open_session(a.root, "other-session", "claude-code", "levels/open.scene.json");
    const auto open_err = history::resolve_file_from_history(
        a.root, a.recorder->store(), a.recorder->options().settings, "levels/open.scene.json");
    remove_open_session(a.root, "other-session");
    CHECK_FALSE(open_err.ok());
    CHECK(open_err.error().code == slash::ErrorCode::Conflict);
    CHECK(open_err.error().message.find("other-session") != std::string::npos);
    CHECK(open_err.error().message.find("claude-code") != std::string::npos);
}

TEST_CASE("compact_store respects dry-run, keep sets, open sessions, and off mode") {
    const std::int64_t t_base = 1'700'000'000'000;
    auto now = std::make_shared<std::int64_t>(t_base);
    SharedSessionRun a("history_shared_compact_a", {"m1", "s1"}, "desk-a", now);
    SharedSessionRun b("history_shared_compact_b", {"m2", "s2"}, "desk-b", now);

    const std::string v_start = std::string(120, '0');
    const std::string v_old_mid = std::string(120, '1');
    const std::string v_untouched_latest = std::string(120, '2');
    const std::string v_recent_before = std::string(120, '3');
    const std::string v_recent_after = std::string(120, '4');
    const std::string v_snap_world = std::string(120, '5');
    const std::string v_snap_frame = std::string(120, '6');
    const std::string v_dropped_world = std::string(120, '7');
    const std::string v_conflict_base = std::string(120, '8');
    const std::string v_conflict_mine = std::string(120, '9');
    const std::string v_conflict_theirs = std::string(120, 'a');

    write_project_file(a.root, "untouched.txt", v_start);
    write_project_file(a.root, "recent.txt", v_start);
    write_project_file(a.root, "conflict.txt", v_conflict_base);
    REQUIRE(a.recorder->scan_outside().ok());
    const std::string h_start = slash::sha256_hex(v_start);

    *now = t_base + 1'000;
    write_project_file(a.root, "untouched.txt", v_old_mid);
    REQUIRE(a.recorder->scan_outside().ok());
    const std::string h_old_mid = slash::sha256_hex(v_old_mid);
    const auto old_mid_entries = a.recorder->store().read_log({"m1", "s1"});
    REQUIRE(old_mid_entries.ok());
    const std::string old_mid_id = json::string_at(old_mid_entries.value().back(), "id");

    *now = t_base + 2'000;
    write_project_file(a.root, "untouched.txt", v_untouched_latest);
    REQUIRE(a.recorder->scan_outside().ok());
    const std::string h_untouched_latest = slash::sha256_hex(v_untouched_latest);

    const std::int64_t cutoff = t_base + 10'000;

    *now = t_base + 11'000;
    write_project_file(a.root, "recent.txt", v_recent_before);
    REQUIRE(a.recorder->scan_outside().ok());
    const std::string h_recent_before = slash::sha256_hex(v_recent_before);

    *now = t_base + 12'000;
    write_project_file(a.root, "recent.txt", v_recent_after);
    REQUIRE(a.recorder->scan_outside().ok());
    const std::string h_recent_after = slash::sha256_hex(v_recent_after);

    const auto h_snap_world = a.recorder->store().put(v_snap_world);
    REQUIRE(h_snap_world.ok());
    const auto h_snap_frame = a.recorder->store().put(v_snap_frame);
    REQUIRE(h_snap_frame.ok());
    json::Object snap_manifest;
    snap_manifest["id"] = "deadbeef";
    snap_manifest["label"] = "keep-me";
    snap_manifest["time"] = "2023-11-14T22:13:20.000Z";
    snap_manifest["files"] = json::Object{{"untouched.txt", h_start}};
    snap_manifest["world"] =
        json::Object{{"scene", "a.scene.json"}, {"object", h_snap_world.value()}};
    snap_manifest["frame"] = json::Object{{"object", h_snap_frame.value()}};
    REQUIRE(
        a.recorder->store().put_snapshot("deadbeef", json::Value(std::move(snap_manifest))).ok());

    sync_stores(a.root, b.root);
    REQUIRE(b.recorder->apply_shared().ok());
    *now = t_base + 3'000;
    write_project_file(a.root, "conflict.txt", v_conflict_mine);
    REQUIRE(a.recorder->scan_outside().ok());
    *now = t_base + 3'100;
    write_project_file(b.root, "conflict.txt", v_conflict_theirs);
    REQUIRE(b.recorder->scan_outside().ok());
    sync_stores(b.root, a.root);
    const auto conflict_applied = a.recorder->apply_shared();
    REQUIRE(conflict_applied.ok());
    REQUIRE(conflict_applied.value().new_conflicts.size() == 1);
    const std::string h_conflict_base = slash::sha256_hex(v_conflict_base);
    const std::string h_conflict_mine = slash::sha256_hex(v_conflict_mine);
    const std::string h_conflict_theirs = slash::sha256_hex(v_conflict_theirs);

    const auto h_dropped_world = a.recorder->store().put(v_dropped_world);
    REQUIRE(h_dropped_world.ok());
    json::Object dropped_line;
    dropped_line["id"] = "dddd1111";
    dropped_line["n"] = 99;
    dropped_line["time"] = "2099-01-01T00:00:00.000Z";
    dropped_line["dropped"] =
        json::Object{{"scene", "lost.scene.json"},
                     {"world", json::Object{{"$object", h_dropped_world.value()}}}};
    REQUIRE(a.recorder->store().append({"m1", "s1"}, json::Value(std::move(dropped_line))).ok());

    history::Settings off_settings = a.recorder->options().settings;
    off_settings.mode = history::Settings::Mode::Off;
    const auto off_err =
        history::compact_store(a.root, a.recorder->store(), off_settings, cutoff, false);
    CHECK_FALSE(off_err.ok());
    CHECK(off_err.error().code == slash::ErrorCode::InvalidArgument);

    write_open_session(a.root, "live-session", "claude-code", "levels/a.scene.json");
    const auto busy_err = history::compact_store(a.root, a.recorder->store(),
                                                 a.recorder->options().settings, cutoff, false);
    remove_open_session(a.root, "live-session");
    CHECK_FALSE(busy_err.ok());
    CHECK(busy_err.error().code == slash::ErrorCode::Conflict);
    CHECK(busy_err.error().message.find("live-session") != std::string::npos);

    const history::Settings compact_settings = a.recorder->options().settings;
    const history::Store compact_target = open_store(a.root + "/history");
    a.session.reset();
    a.recorder.reset();

    const auto dry = history::compact_store(a.root, compact_target, compact_settings, cutoff, true);
    REQUIRE_MESSAGE(dry.ok(), (dry.ok() ? std::string() : dry.error().message));
    CHECK(dry.value().dry_run);
    CHECK(dry.value().removed_objects >= 1);
    CHECK(dry.value().freed_bytes > 0);
    CHECK(compact_target.has(h_old_mid));

    const auto compacted =
        history::compact_store(a.root, compact_target, compact_settings, cutoff, false);
    REQUIRE_MESSAGE(compacted.ok(), (compacted.ok() ? std::string() : compacted.error().message));
    CHECK_FALSE(compacted.value().dry_run);
    CHECK(compacted.value().removed_objects == dry.value().removed_objects);
    CHECK(compacted.value().freed_bytes == dry.value().freed_bytes);
    CHECK(compacted.value().kept_objects == dry.value().kept_objects);

    CHECK_FALSE(compact_target.has(h_old_mid));
    CHECK(compact_target.has(h_start));
    CHECK(compact_target.has(h_untouched_latest));
    CHECK(compact_target.has(h_recent_before));
    CHECK(compact_target.has(h_recent_after));
    CHECK(compact_target.has(h_snap_world.value()));
    CHECK(compact_target.has(h_snap_frame.value()));
    CHECK(compact_target.has(h_dropped_world.value()));
    CHECK(compact_target.has(h_conflict_base));
    CHECK(compact_target.has(h_conflict_mine));
    CHECK(compact_target.has(h_conflict_theirs));

    a.recorder = open_shared_recorder(a.root, [now] { return *now; }, {"m1", "s1"}, "desk-a");
    command::SessionOptions show_opts;
    show_opts.project_root = a.root;
    show_opts.capture_logs = false;
    show_opts.history = a.recorder.get();
    a.session = std::make_unique<command::Session>(a.components, a.commands, show_opts);
    auto shown =
        a.call("history.show", json::write(json::Object{{"id", old_mid_id}}, json::Style::Compact));
    REQUIRE_MESSAGE(shown.ok, shown.message);
    CHECK(shown.value["entries"].as_array()[0]["files"]["untouched.txt"]["diff"] == "missing");
}

TEST_CASE("deferred teammate entry is not claimed as seen by local record") {
    const TempDir a_dir("history_shared_c1_a");
    const TempDir b_dir("history_shared_c1_b");
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    const std::string base = R"({"x":0,"y":0})";
    seed_two_machines(a_dir.path, b_dir.path, "config.json", base);

    auto a = open_shared_recorder(a_dir.path, [now] { return *now; }, {"m1", "s1"}, "desk-a");
    auto b = open_shared_recorder(b_dir.path, [now] { return *now; }, {"m2", "s2"}, "desk-b");

    *now += 1000;
    write_project_file(b_dir.path, "config.json", R"({"x":1,"y":0})");
    REQUIRE(
        b->record(make_file_entry("agent", "file.write", "config.json", base, R"({"x":1,"y":0})"))
            .ok());

    const std::string b_log_src = b_dir.path + "/history/logs/m2/s2.jsonl";
    const std::string b_log_dst = a_dir.path + "/history/logs/m2/s2.jsonl";
    std::filesystem::create_directories(std::filesystem::path(b_log_dst).parent_path());
    std::filesystem::copy_file(b_log_src, b_log_dst,
                               std::filesystem::copy_options::overwrite_existing);

    auto deferred = a->apply_shared();
    REQUIRE(deferred.ok());
    CHECK_FALSE(deferred.value().warnings.empty());
    CHECK(read_project_file(a_dir.path, "config.json") == base);

    *now += 1000;
    write_project_file(a_dir.path, "config.json", R"({"x":0,"y":1})");
    REQUIRE(
        a->record(make_file_entry("editor", "file.write", "config.json", base, R"({"x":0,"y":1})"))
            .ok());

    auto a_log = a->store().read_log({"m1", "s1"});
    REQUIRE(a_log.ok());
    REQUIRE(a_log.value().size() == 1);
    const json::Value* a_seen = a_log.value()[0].find("seen");
    const bool claimed_b =
        a_seen != nullptr && a_seen->is_object() && a_seen->find("m2/s2") != nullptr;
    CHECK_FALSE(claimed_b);

    exchange_stores(a_dir.path, b_dir.path);
    REQUIRE(a->apply_shared().ok());
    REQUIRE(b->apply_shared().ok());

    json::Value final_a = parse_json(read_project_file(a_dir.path, "config.json"));
    json::Value final_b = parse_json(read_project_file(b_dir.path, "config.json"));
    CHECK(final_a["x"].as_int() == 1);
    CHECK(final_a["y"].as_int() == 1);
    CHECK(final_b["x"].as_int() == 1);
    CHECK(final_b["y"].as_int() == 1);
}

TEST_CASE("apply_shared holds back entries whose seen references unarrived writers") {
    const TempDir a_dir("history_shared_i1_a");
    const TempDir b_dir("history_shared_i1_b");
    const TempDir c_dir("history_shared_i1_c");
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    const std::string base = R"({"x":0,"y":0,"z":0})";
    write_project_file(a_dir.path, "doc.json", base);
    write_project_file(b_dir.path, "doc.json", base);
    write_project_file(c_dir.path, "doc.json", base);

    auto a = open_shared_recorder(a_dir.path, [now] { return *now; }, {"m1", "s1"}, "desk-a");
    auto b = open_shared_recorder(b_dir.path, [now] { return *now; }, {"m2", "s2"}, "desk-b");
    auto c = open_shared_recorder(c_dir.path, [now] { return *now; }, {"m3", "s3"}, "desk-c");

    *now += 1000;
    write_project_file(c_dir.path, "doc.json", R"({"x":0,"y":0,"z":1})");
    REQUIRE(c->record(
                 make_file_entry("agent", "file.write", "doc.json", base, R"({"x":0,"y":0,"z":1})"))
                .ok());

    sync_stores(c_dir.path, b_dir.path);
    REQUIRE(b->apply_shared().ok());
    *now += 1000;
    write_project_file(b_dir.path, "doc.json", R"({"x":0,"y":1,"z":1})");
    REQUIRE(b->record(make_file_entry("agent", "file.write", "doc.json", R"({"x":0,"y":0,"z":1})",
                                      R"({"x":0,"y":1,"z":1})"))
                .ok());

    *now += 1000;
    write_project_file(a_dir.path, "doc.json", R"({"x":1,"y":0,"z":0})");
    REQUIRE(a->record(make_file_entry("editor", "file.write", "doc.json", base,
                                      R"({"x":1,"y":0,"z":0})"))
                .ok());

    const std::string b_log_src = b_dir.path + "/history/logs/m2/s2.jsonl";
    const std::string b_log_dst = a_dir.path + "/history/logs/m2/s2.jsonl";
    std::filesystem::create_directories(std::filesystem::path(b_log_dst).parent_path());
    std::filesystem::copy_file(b_log_src, b_log_dst,
                               std::filesystem::copy_options::overwrite_existing);
    std::filesystem::copy(b_dir.path + "/history/objects", a_dir.path + "/history/objects",
                          std::filesystem::copy_options::recursive |
                              std::filesystem::copy_options::skip_existing);

    auto first = a->apply_shared();
    REQUIRE(first.ok());
    CHECK_FALSE(first.value().warnings.empty());
    CHECK(first.value().applied_entries == 0);
    auto state1 = history::load_shared_state(history::shared_state_path(a_dir.path));
    REQUIRE(state1.ok());
    CHECK(state1.value().applied["m2/s2"] == 0);

    history::SharedConflict synthetic;
    synthetic.kind = "json";
    synthetic.path = "doc.json";
    synthetic.pointer = "/x";
    synthetic.at = "/x";
    synthetic.mine = json::Value(1);
    synthetic.theirs = json::Value(2);
    synthetic.mine_writer = "m1/s1";
    synthetic.mine_n = 1;
    synthetic.theirs_writer = "m2/s2";
    synthetic.theirs_n = 1;
    synthetic.theirs_view = {{"m2/s2", 1}, {"m3/s3", 1}};
    history::ResolveChoice choice;
    choice.mode = history::ResolveChoice::Mode::Mine;
    auto planned = history::plan_resolution(a_dir.path, a->store(), synthetic, choice);
    REQUIRE(planned.ok());
    CHECK_FALSE(planned.value().seen_override.contains("m3/s3"));

    sync_stores(c_dir.path, a_dir.path);
    auto second = a->apply_shared();
    REQUIRE(second.ok());
    CHECK(second.value().warnings.empty());
    json::Value final_a = parse_json(read_project_file(a_dir.path, "doc.json"));
    CHECK(final_a["x"].as_int() == 1);
    CHECK(final_a["y"].as_int() == 1);
    CHECK(final_a["z"].as_int() == 1);

    sync_stores(a_dir.path, b_dir.path);
    sync_stores(a_dir.path, c_dir.path);
    REQUIRE(b->apply_shared().ok());
    REQUIRE(c->apply_shared().ok());

    json::Value final_b = parse_json(read_project_file(b_dir.path, "doc.json"));
    json::Value final_c = parse_json(read_project_file(c_dir.path, "doc.json"));
    CHECK(final_b["x"].as_int() == 1);
    CHECK(final_b["y"].as_int() == 1);
    CHECK(final_b["z"].as_int() == 1);
    CHECK(final_c["x"].as_int() == 1);
    CHECK(final_c["y"].as_int() == 1);
    CHECK(final_c["z"].as_int() == 1);
}

TEST_CASE("ordinary edit on conflicted file preserves open conflict until history.resolve") {
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    SharedSessionRun a("history_shared_i2_open_a", {"m1", "s1"}, "desk-a", now);
    SharedSessionRun b("history_shared_i2_open_b", {"m2", "s2"}, "desk-b", now);

    const std::string base = R"({"x":0,"y":0})";
    const auto [cid_a, cid_b] =
        make_json_conflict(a, b, "doc.json", base, R"({"x":1,"y":0})", R"({"x":2,"y":0})");
    REQUIRE(cid_a == cid_b);

    *now += 1000;
    write_project_file(b.root, "doc.json", R"({"x":2,"y":9})");
    REQUIRE(b.recorder
                ->record(make_file_entry("agent", "file.write", "doc.json", R"({"x":2,"y":0})",
                                         R"({"x":2,"y":9})"))
                .ok());

    exchange_stores(a.root, b.root);
    REQUIRE(a.recorder->apply_shared().ok());
    REQUIRE(b.recorder->apply_shared().ok());

    json::Value mid_a = parse_json(read_project_file(a.root, "doc.json"));
    json::Value mid_b = parse_json(read_project_file(b.root, "doc.json"));
    CHECK(mid_a["y"].as_int() == 9);
    CHECK(mid_b["y"].as_int() == 9);
    CHECK(mid_a["x"].as_int() == 1);
    CHECK(mid_b["x"].as_int() == 2);

    auto conflicts_a = a.call("history.conflicts");
    auto conflicts_b = b.call("history.conflicts");
    REQUIRE_MESSAGE(conflicts_a.ok, conflicts_a.message);
    REQUIRE_MESSAGE(conflicts_b.ok, conflicts_b.message);
    CHECK(conflicts_a.value["conflicts"].as_array().size() == 1);
    CHECK(conflicts_b.value["conflicts"].as_array().size() == 1);

    *now += 1000;
    const auto resolved =
        a.call("history.resolve",
               json::write(json::Object{{"conflict", cid_a}, {"value", 42}}, json::Style::Compact));
    REQUIRE_MESSAGE(resolved.ok, resolved.message);

    exchange_stores(a.root, b.root);
    REQUIRE(a.recorder->apply_shared().ok());
    REQUIRE(b.recorder->apply_shared().ok());

    json::Value final_a = parse_json(read_project_file(a.root, "doc.json"));
    json::Value final_b = parse_json(read_project_file(b.root, "doc.json"));
    CHECK(final_a["x"].as_int() == 42);
    CHECK(final_a["y"].as_int() == 9);
    CHECK(final_b["x"].as_int() == 42);
    CHECK(final_b["y"].as_int() == 9);

    auto done_a = a.call("history.conflicts");
    auto done_b = b.call("history.conflicts");
    REQUIRE_MESSAGE(done_a.ok, done_a.message);
    REQUIRE_MESSAGE(done_b.ok, done_b.message);
    CHECK(done_a.value["conflicts"].as_array().empty());
    CHECK(done_b.value["conflicts"].as_array().empty());
}

TEST_CASE("apply_shared skips compacted intermediate objects overridden by a later entry") {
    const std::int64_t t_base = 1'700'000'000'000;
    auto now = std::make_shared<std::int64_t>(t_base);
    SharedSessionRun a("history_shared_i3_skip_a", {"m1", "s1"}, "desk-a", now);
    SharedSessionRun b("history_shared_i3_skip_b", {"m2", "s2"}, "desk-b", now);

    const std::string v1 = "v1\n";
    const std::string v2 = "v2\n";
    const std::string v3 = "v3\n";

    write_project_file(a.root, "notes.txt", v1);
    REQUIRE(a.recorder->scan_outside().ok());
    sync_stores(a.root, b.root);
    REQUIRE(b.recorder->apply_shared().ok());
    CHECK(read_project_file(b.root, "notes.txt") == v1);

    *now = t_base + 1'000;
    write_project_file(a.root, "notes.txt", v2);
    REQUIRE(a.recorder->record(make_file_entry("agent", "file.write", "notes.txt", v1, v2)).ok());

    *now = t_base + 2'000;
    write_project_file(a.root, "notes.txt", v3);
    REQUIRE(a.recorder->record(make_file_entry("agent", "file.write", "notes.txt", v2, v3)).ok());

    const history::Settings compact_settings = a.recorder->options().settings;
    const history::Store compact_target = open_store(a.root + "/history");
    a.session.reset();
    a.recorder.reset();
    const auto compacted =
        history::compact_store(a.root, compact_target, compact_settings, t_base + 5'000, false);
    REQUIRE_MESSAGE(compacted.ok(), (compacted.ok() ? std::string() : compacted.error().message));
    CHECK_FALSE(compact_target.has(slash::sha256_hex(v2)));

    std::filesystem::remove_all(b.root + "/history");
    std::filesystem::copy(a.root + "/history", b.root + "/history",
                          std::filesystem::copy_options::recursive);

    auto applied = b.recorder->apply_shared();
    REQUIRE_MESSAGE(applied.ok(), (applied.ok() ? std::string() : applied.error().message));
    CHECK(applied.value().warnings.empty());
    CHECK(read_project_file(b.root, "notes.txt") == v3);

    *now += 2'000;
    auto status = b.call("history.status");
    REQUIRE_MESSAGE(status.ok, status.message);
    CHECK(status.value["teammates_waiting"].as_int() == 0);
}

TEST_CASE("resolving one of two open conflicts with take mine converges on both machines") {
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    SharedSessionRun a("history_shared_n1_json_a", {"m1", "s1"}, "desk-a", now);
    SharedSessionRun b("history_shared_n1_json_b", {"m2", "s2"}, "desk-b", now);

    const std::string base = R"({"x":0,"y":0})";
    write_project_file(a.root, "doc.json", base);
    write_project_file(b.root, "doc.json", base);
    REQUIRE(a.recorder->scan_outside().ok());
    exchange_stores(a.root, b.root);
    REQUIRE(b.recorder->apply_shared().ok());

    *now += 1000;
    write_project_file(a.root, "doc.json", R"({"x":1,"y":1})");
    REQUIRE(
        a.recorder
            ->record(make_file_entry("editor", "file.write", "doc.json", base, R"({"x":1,"y":1})"))
            .ok());
    *now += 1000;
    write_project_file(b.root, "doc.json", R"({"x":2,"y":2})");
    REQUIRE(
        b.recorder
            ->record(make_file_entry("agent", "file.write", "doc.json", base, R"({"x":2,"y":2})"))
            .ok());

    exchange_stores(a.root, b.root);
    REQUIRE(a.recorder->apply_shared().ok());
    REQUIRE(b.recorder->apply_shared().ok());

    auto conflicts_b = b.call("history.conflicts");
    REQUIRE_MESSAGE(conflicts_b.ok, conflicts_b.message);
    REQUIRE(conflicts_b.value["conflicts"].as_array().size() == 2);
    std::string cid_x;
    std::string cid_y;
    for (const json::Value& item : conflicts_b.value["conflicts"].as_array()) {
        if (json::string_at(item, "at") == "/x") {
            cid_x = json::string_at(item, "id");
        } else if (json::string_at(item, "at") == "/y") {
            cid_y = json::string_at(item, "id");
        }
    }
    REQUIRE_FALSE(cid_x.empty());
    REQUIRE_FALSE(cid_y.empty());

    *now += 1000;
    auto res_x =
        b.call("history.resolve", json::write(json::Object{{"conflict", cid_x}, {"take", "mine"}},
                                              json::Style::Compact));
    REQUIRE_MESSAGE(res_x.ok, res_x.message);
    CHECK(res_x.value["remaining_conflicts"].as_int() == 1);

    exchange_stores(a.root, b.root);
    REQUIRE(a.recorder->apply_shared().ok());
    REQUIRE(b.recorder->apply_shared().ok());

    json::Value mid_a = parse_json(read_project_file(a.root, "doc.json"));
    json::Value mid_b = parse_json(read_project_file(b.root, "doc.json"));
    CHECK(mid_a["x"].as_int() == 2);
    CHECK(mid_b["x"].as_int() == 2);
    CHECK(mid_a["y"].as_int() == 1);
    CHECK(mid_b["y"].as_int() == 2);

    auto open_a = a.call("history.conflicts");
    auto open_b = b.call("history.conflicts");
    REQUIRE_MESSAGE(open_a.ok, open_a.message);
    REQUIRE_MESSAGE(open_b.ok, open_b.message);
    REQUIRE(open_a.value["conflicts"].as_array().size() == 1);
    REQUIRE(open_b.value["conflicts"].as_array().size() == 1);
    CHECK(json::string_at(open_a.value["conflicts"].as_array()[0], "id") == cid_y);
    CHECK(json::string_at(open_b.value["conflicts"].as_array()[0], "id") == cid_y);

    *now += 1000;
    auto res_y =
        b.call("history.resolve", json::write(json::Object{{"conflict", cid_y}, {"take", "theirs"}},
                                              json::Style::Compact));
    REQUIRE_MESSAGE(res_y.ok, res_y.message);
    CHECK(res_y.value["remaining_conflicts"].as_int() == 0);

    exchange_stores(a.root, b.root);
    REQUIRE(a.recorder->apply_shared().ok());
    REQUIRE(b.recorder->apply_shared().ok());

    json::Value final_a = parse_json(read_project_file(a.root, "doc.json"));
    json::Value final_b = parse_json(read_project_file(b.root, "doc.json"));
    CHECK(final_a["x"].as_int() == 2);
    CHECK(final_a["y"].as_int() == 1);
    CHECK(final_b["x"].as_int() == 2);
    CHECK(final_b["y"].as_int() == 1);

    write_project_file(a.root, "doc.json", "<<<<<<< HEAD\n{}\n=======\n{}\n>>>>>>> b\n");
    const auto rebuilt = history::resolve_file_from_history(
        a.root, a.recorder->store(), a.recorder->options().settings, "doc.json");
    REQUIRE_MESSAGE(rebuilt.ok(), (rebuilt.ok() ? std::string() : rebuilt.error().message));
    CHECK(rebuilt.value().conflicts.empty());
    json::Value rebuilt_doc = parse_json(read_project_file(a.root, "doc.json"));
    CHECK(rebuilt_doc["x"].as_int() == 2);
    CHECK(rebuilt_doc["y"].as_int() == 1);
}

TEST_CASE("resolving one of two open text hunks with take mine converges on both machines") {
    auto now = std::make_shared<std::int64_t>(1'700'000'000'000);
    SharedSessionRun a("history_shared_n1_text_a", {"m1", "s1"}, "desk-a", now);
    SharedSessionRun b("history_shared_n1_text_b", {"m2", "s2"}, "desk-b", now);

    const std::string base = "l1\nl2\nl3\nl4\nl5\nl6\n";
    const std::string a_ver = "l1\nA2\nl3\nl4\nA5\nl6\n";
    const std::string b_ver = "l1\nB2\nl3\nl4\nB5\nl6\n";
    write_project_file(a.root, "notes.txt", base);
    write_project_file(b.root, "notes.txt", base);
    REQUIRE(a.recorder->scan_outside().ok());
    exchange_stores(a.root, b.root);
    REQUIRE(b.recorder->apply_shared().ok());

    *now += 1000;
    write_project_file(a.root, "notes.txt", a_ver);
    REQUIRE(
        a.recorder->record(make_file_entry("editor", "file.write", "notes.txt", base, a_ver)).ok());
    *now += 1000;
    write_project_file(b.root, "notes.txt", b_ver);
    REQUIRE(
        b.recorder->record(make_file_entry("agent", "file.write", "notes.txt", base, b_ver)).ok());

    exchange_stores(a.root, b.root);
    REQUIRE(a.recorder->apply_shared().ok());
    REQUIRE(b.recorder->apply_shared().ok());

    auto conflicts_b = b.call("history.conflicts");
    REQUIRE_MESSAGE(conflicts_b.ok, conflicts_b.message);
    REQUIRE(conflicts_b.value["conflicts"].as_array().size() == 2);
    std::string cid_first;
    std::string cid_second;
    for (const json::Value& item : conflicts_b.value["conflicts"].as_array()) {
        if (json::string_at(item, "at") == "lines 2-2") {
            cid_first = json::string_at(item, "id");
        } else if (json::string_at(item, "at") == "lines 5-5") {
            cid_second = json::string_at(item, "id");
        }
    }
    REQUIRE_FALSE(cid_first.empty());
    REQUIRE_FALSE(cid_second.empty());

    *now += 1000;
    auto res_first = b.call(
        "history.resolve",
        json::write(json::Object{{"conflict", cid_first}, {"take", "mine"}}, json::Style::Compact));
    REQUIRE_MESSAGE(res_first.ok, res_first.message);
    CHECK(res_first.value["remaining_conflicts"].as_int() == 1);

    exchange_stores(a.root, b.root);
    REQUIRE(a.recorder->apply_shared().ok());
    REQUIRE(b.recorder->apply_shared().ok());

    CHECK(read_project_file(a.root, "notes.txt") == "l1\nB2\nl3\nl4\nA5\nl6\n");
    CHECK(read_project_file(b.root, "notes.txt") == "l1\nB2\nl3\nl4\nB5\nl6\n");

    auto open_a = a.call("history.conflicts");
    auto open_b = b.call("history.conflicts");
    REQUIRE_MESSAGE(open_a.ok, open_a.message);
    REQUIRE_MESSAGE(open_b.ok, open_b.message);
    REQUIRE(open_a.value["conflicts"].as_array().size() == 1);
    REQUIRE(open_b.value["conflicts"].as_array().size() == 1);
    CHECK(json::string_at(open_a.value["conflicts"].as_array()[0], "id") == cid_second);
    CHECK(json::string_at(open_b.value["conflicts"].as_array()[0], "id") == cid_second);
}
