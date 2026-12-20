#include "slash/core/json.hpp"
#include "slash/core/sha256.hpp"
#include "slash/history/recorder.hpp"
#include "slash/history/shared.hpp"
#include "slash/history/store.hpp"
#include "slash/platform/file.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <memory>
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
}
