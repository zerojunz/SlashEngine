#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/time.hpp"
#include "slash/history/log.hpp"
#include "slash/history/recorder.hpp"
#include "slash/history/settings.hpp"
#include "slash/history/store.hpp"
#include "slash/history/text_diff.hpp"
#include "slash/platform/file.hpp"
#include "slash/server/watch.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace json = slash::json;
namespace command = slash::command;
namespace history = slash::history;
namespace platform = slash::platform;

namespace {

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE_MESSAGE(parsed.ok(), (parsed.ok() ? std::string() : parsed.error().message));
    return std::move(parsed).value();
}

// 2026-11-22T13:05:00.000Z.
constexpr std::int64_t kStart = 1795352700000;

// A session over a temp project, with a history recorder on a clock the test moves, unless asked
// not to have one.
struct HistoryRun {
    std::string root;
    slash::world::ComponentRegistry components;
    command::Registry commands;
    std::shared_ptr<std::int64_t> now;
    std::unique_ptr<history::Recorder> recorder;
    std::unique_ptr<command::Session> session;
    history::Writer writer{"m1", "s1"};

    explicit HistoryRun(std::string name, bool with_history = true)
        : root("history_commands_" + std::move(name)) {
        std::filesystem::remove_all(root);
        REQUIRE(platform::create_directories(root).ok());
        slash::world::register_builtin_components(components);
        command::register_builtin_commands(commands);
        if (with_history) {
            now = std::make_shared<std::int64_t>(kStart);
            history::RecorderOptions options;
            options.project_root = root;
            options.writer = writer;
            options.clock = [this] { return *now; };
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

    ~HistoryRun() { std::filesystem::remove_all(root); }
    HistoryRun(const HistoryRun&) = delete;
    HistoryRun& operator=(const HistoryRun&) = delete;
    HistoryRun(HistoryRun&&) = delete;
    HistoryRun& operator=(HistoryRun&&) = delete;

    command::Reply call(std::string_view name, std::string_view params = "{}") {
        return session->call(name, parse(params));
    }
};

std::string utc(std::int64_t milliseconds) {
    return slash::format_utc_time(milliseconds);
}

command::Reply session_call(HistoryRun& run, std::string_view name, const json::Value& params) {
    return run.session->call(name, params);
}

json::Value make_entry(std::string id, std::int64_t n, std::int64_t time, std::int64_t change,
                       std::string client = "alice", std::string command_name = "entity.create") {
    json::Object line;
    line["id"] = std::move(id);
    line["n"] = n;
    line["time"] = utc(time);
    line["client"] = std::move(client);
    line["change"] = change;
    line["command"] = std::move(command_name);
    line["params"] = json::Object{};
    return json::Value(std::move(line));
}

} // namespace

TEST_CASE("test_history_commands history.log lists changes newest first, pages and filters") {
    HistoryRun run("log");
    run.session->set_client("alice");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})")
                .ok);
    *run.now += 1500;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 40]}}})")
                .ok);
    *run.now += 5000; // past the 3-second idle gap
    REQUIRE(run.call("entity.create", R"({"id": "lamp"})").ok);
    *run.now += 4000;
    REQUIRE(run.call("entity.destroy", R"({"id": "lamp"})").ok);
    *run.now += 4000;
    {
        history::EntryInput input;
        input.client = "editor";
        input.command = "storyboard.edit";
        input.params = json::Object{{"why", "notes"}};
        input.files.push_back({"notes.txt", std::string("one\n"), std::string("two\n")});
        REQUIRE(run.recorder->record(std::move(input)).ok());
    }
    *run.now += 4000;
    run.session->set_client("bob");
    REQUIRE(run.call("entity.create", R"({"id": "sign"})").ok);

    auto changes = history::read_changes(run.recorder->store());
    REQUIRE(changes.ok());
    REQUIRE(changes.value().size() == 5);

    const command::Reply log = run.call("history.log");
    REQUIRE_MESSAGE(log.ok, log.message);
    const json::Array& listed = log.value.find("changes")->as_array();
    REQUIRE(listed.size() == 5);
    CHECK(log.value.find("next") == nullptr);

    // Newest first: bob, editor, destroy, create lamp, create and move crate.
    CHECK(listed[0].find("client")->as_string() == "bob");
    CHECK(listed[0].find("label")->as_string() == "entity.create");
    CHECK(listed[0].find("entries")->as_int() == 1);
    CHECK(listed[0].find("entities")->as_array() == json::Array{"sign"});
    CHECK(listed[1].find("client")->as_string() == "editor");
    CHECK(listed[1].find("label")->as_string() == "storyboard.edit");
    CHECK(listed[1].find("files")->as_array() == json::Array{"notes.txt"});
    CHECK(listed[1].find("entities")->as_array().empty());
    CHECK(listed[2].find("label")->as_string() == "entity.destroy");
    CHECK(listed[2].find("removed")->as_int() == 1);
    CHECK(listed[3].find("added")->as_int() == 1);
    CHECK(listed[4].find("client")->as_string() == "alice");
    CHECK(listed[4].find("entries")->as_int() == 2);
    CHECK(listed[4].find("added")->as_int() == 1);
    CHECK(listed[4].find("removed")->as_int() == 0);
    CHECK(listed[4].find("changed")->as_int() == 1);
    CHECK(listed[4].find("entities")->as_array() == json::Array{"crate"});
    CHECK(listed[4].find("files")->as_array().empty());
    CHECK(listed[4].find("time")->as_string() == utc(kStart));
    CHECK(listed[4].find("until")->as_string() == utc(kStart + 1500));

    // IDs are short prefixes of the full change IDs.
    for (std::size_t i = 0; i < listed.size(); ++i) {
        const std::string& id = listed[i].find("id")->as_string();
        CHECK(id.size() >= 8);
        const std::string& full = changes.value()[4 - i].id();
        CHECK(full.starts_with(id));
    }

    // Paging: limit 2 gives the newest two and next is the last one returned.
    const command::Reply first_page = run.call("history.log", R"({"limit": 2})");
    REQUIRE(first_page.ok);
    REQUIRE(first_page.value.find("changes")->as_array().size() == 2);
    REQUIRE(first_page.value.find("next") != nullptr);
    const std::string cursor = first_page.value.find("next")->as_string();
    CHECK(cursor == listed[1].find("id")->as_string());
    const command::Reply second_page =
        session_call(run, "history.log", json::Object{{"limit", 2}, {"before", cursor}});
    REQUIRE(second_page.ok);
    REQUIRE(second_page.value.find("changes")->as_array().size() == 2);
    CHECK(second_page.value.find("changes")->as_array()[0].find("id")->as_string() ==
          listed[2].find("id")->as_string());
    CHECK(second_page.value.find("next")->as_string() == listed[3].find("id")->as_string());
    const command::Reply third_page = session_call(
        run, "history.log", json::Object{{"before", second_page.value.find("next")->as_string()}});
    REQUIRE(third_page.ok);
    REQUIRE(third_page.value.find("changes")->as_array().size() == 1);
    CHECK(third_page.value.find("changes")->as_array()[0].find("id")->as_string() ==
          listed[4].find("id")->as_string());
    CHECK(third_page.value.find("next") == nullptr);

    // Each filter.
    const command::Reply by_client = run.call("history.log", R"({"client": "bob"})");
    REQUIRE(by_client.ok);
    REQUIRE(by_client.value.find("changes")->as_array().size() == 1);
    CHECK(by_client.value.find("changes")->as_array()[0].find("id")->as_string() ==
          listed[0].find("id")->as_string());

    const command::Reply by_entity = run.call("history.log", R"({"entity": "lamp"})");
    REQUIRE(by_entity.ok);
    REQUIRE(by_entity.value.find("changes")->as_array().size() == 2);
    CHECK(by_entity.value.find("changes")->as_array()[0].find("id")->as_string() ==
          listed[2].find("id")->as_string());
    CHECK(by_entity.value.find("changes")->as_array()[1].find("id")->as_string() ==
          listed[3].find("id")->as_string());

    const command::Reply crate_history = run.call("history.log", R"({"entity": "crate"})");
    REQUIRE(crate_history.ok);
    REQUIRE(crate_history.value.find("changes")->as_array().size() == 1);
    CHECK(crate_history.value.find("changes")->as_array()[0].find("id")->as_string() ==
          listed[4].find("id")->as_string());

    const command::Reply by_path = run.call("history.log", R"({"path": "notes.txt"})");
    REQUIRE(by_path.ok);
    REQUIRE(by_path.value.find("changes")->as_array().size() == 1);
    CHECK(by_path.value.find("changes")->as_array()[0].find("id")->as_string() ==
          listed[1].find("id")->as_string());

    const command::Reply since_reply =
        session_call(run, "history.log", json::Object{{"since", utc(kStart + 6000)}});
    REQUIRE(since_reply.ok);
    REQUIRE(since_reply.value.find("changes")->as_array().size() == 4);
    CHECK(since_reply.value.find("changes")->as_array().back().find("id")->as_string() ==
          listed[3].find("id")->as_string());

    const command::Reply bad_since = run.call("history.log", R"({"since": "later"})");
    CHECK_FALSE(bad_since.ok);
    CHECK(bad_since.code == command::code::kInvalidParams);
    CHECK(bad_since.message.find("/since") != std::string::npos);

    const command::Reply bad_before = run.call("history.log", R"({"before": "ffffffff"})");
    CHECK_FALSE(bad_before.ok);
    CHECK(bad_before.code == command::code::kInvalidArgument);
}

TEST_CASE("test_history_commands history.show opens changes, entries, values and file diffs") {
    HistoryRun run("show");
    run.session->set_client("alice");
    REQUIRE(run.call("entity.create",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [1, 2]}}})")
                .ok);
    json::Value params;
    params["id"] = "crate";
    std::string huge(5000, 'a');
    params["components"]["Label"]["text"] = huge;
    REQUIRE(run.session->call("component.set", params).ok);

    // A third entry in the same change, with a text file, a binary file and a file too large
    // for a line diff.
    history::EntryInput input;
    input.client = "alice";
    input.command = "notes.save";
    input.params = json::Object{};
    input.files.push_back(
        {"notes.txt", std::string("one\ntwo\nthree\n"), std::string("one\nTWO\nthree\n")});
    input.files.push_back({"image.bin", std::string("abc\0def", 7), std::string("xyz")});
    input.files.push_back({"big.txt", std::string(300 * 1024, 'a'), std::string("small")});
    REQUIRE(run.recorder->record(std::move(input)).ok());

    const command::Reply log = run.call("history.log");
    REQUIRE(log.ok);
    REQUIRE(log.value.find("changes")->as_array().size() == 1);
    const std::string change_id = log.value.find("changes")->as_array()[0].find("id")->as_string();

    const command::Reply shown = session_call(run, "history.show", json::Object{{"id", change_id}});
    REQUIRE_MESSAGE(shown.ok, shown.message);
    CHECK(shown.value.find("change")->find("id")->as_string() == change_id);
    CHECK(shown.value.find("change")->find("entries")->as_int() == 3);
    const json::Array& entries = shown.value.find("entries")->as_array();
    REQUIRE(entries.size() == 3);
    CHECK(entries[0].find("command")->as_string() == "entity.create");
    CHECK(entries[0].find("n")->as_int() == 1);
    CHECK(entries[0].find("params")->find("id")->as_string() == "crate");
    CHECK(entries[1].find("command")->as_string() == "component.set");
    const json::Value* after =
        entries[1].find("world")->find("changed")->find("crate")->find("Label")->find("")->find(
            "after");
    REQUIRE(after != nullptr);
    REQUIRE(after->is_string());
    CHECK(after->as_string().find("aaa") != std::string::npos);
    CHECK(after->as_string().find("…(") != std::string::npos);
    CHECK(after->as_string().find("bytes)") != std::string::npos);

    // File values and diffs.
    const json::Value& files = *entries[2].find("files");
    const json::Value& text_file = *files.find("notes.txt");
    CHECK(text_file.find("before")->as_string() == "one\ntwo\nthree\n");
    CHECK(text_file.find("after")->as_string() == "one\nTWO\nthree\n");
    const std::string& diff = text_file.find("diff")->as_string();
    CHECK(diff.find("--- before\n+++ after\n") == 0);
    CHECK(diff.find("@@ -1,3 +1,3 @@") != std::string::npos);
    CHECK(diff.find(" one\n-two\n+TWO\n three\n") != std::string::npos);
    const json::Value& binary_file = *files.find("image.bin");
    CHECK(binary_file.find("diff")->as_string() == "binary");
    CHECK(binary_file.find("before")->as_string() == std::string("abc\0def", 7));
    CHECK(files.find("big.txt")->find("diff")->as_string() == "too_large");

    // Showing one entry returns the same change summary and only that entry.
    const std::string entry_id = entries[1].find("id")->as_string();
    const command::Reply one = session_call(run, "history.show", json::Object{{"id", entry_id}});
    REQUIRE_MESSAGE(one.ok, one.message);
    CHECK(one.value.find("change")->find("id")->as_string() == change_id);
    CHECK(one.value.find("change")->find("entries")->as_int() == 3);
    REQUIRE(one.value.find("entries")->as_array().size() == 1);
    CHECK(one.value.find("entries")->as_array()[0].find("id")->as_string() == entry_id);
    CHECK(one.value.find("entries")->as_array()[0].find("command")->as_string() == "component.set");

    // values: false leaves object references as they are and lists file paths only.
    const command::Reply bare =
        session_call(run, "history.show", json::Object{{"id", change_id}, {"values", false}});
    REQUIRE_MESSAGE(bare.ok, bare.message);
    const json::Array& bare_entries = bare.value.find("entries")->as_array();
    REQUIRE(bare_entries.size() == 3);
    const json::Value* reference = bare_entries[1]
                                       .find("world")
                                       ->find("changed")
                                       ->find("crate")
                                       ->find("Label")
                                       ->find("")
                                       ->find("after");
    REQUIRE(reference != nullptr);
    REQUIRE(reference->is_object());
    CHECK(reference->find("$object") != nullptr);
    CHECK(reference->find("$object")->as_string().size() == 64);
    const json::Value* bare_files = bare_entries[2].find("files");
    REQUIRE(bare_files != nullptr);
    REQUIRE(bare_files->find("notes.txt") != nullptr);
    CHECK(bare_files->find("notes.txt")->find("before") == nullptr);
    CHECK(bare_files->find("notes.txt")->find("after") == nullptr);
    CHECK(bare_files->find("notes.txt")->find("diff") == nullptr);
}

TEST_CASE("test_history_commands history.show resolves prefixes and rejects ambiguous ones") {
    HistoryRun run("prefix");
    const std::string digits = "0123456789abcdef";
    for (int i = 0; i < 7; ++i) {
        const std::string id =
            std::string("abcd") + digits[static_cast<std::size_t>(i)] + std::string(59, '0');
        REQUIRE(run.recorder->store()
                    .append(run.writer, make_entry(id, i + 1, kStart + i, i + 1))
                    .ok());
    }
    const command::Reply unique = run.call("history.show", R"({"id": "abcd0"})");
    REQUIRE_MESSAGE(unique.ok, unique.message);
    CHECK(unique.value.find("entries")->as_array().size() == 1);
    CHECK(unique.value.find("entries")->as_array()[0].find("command")->as_string() ==
          "entity.create");
    CHECK(unique.value.find("change")->find("id")->as_string().starts_with("abcd0"));

    const command::Reply ambiguous = run.call("history.show", R"({"id": "abcd"})");
    CHECK_FALSE(ambiguous.ok);
    CHECK(ambiguous.code == command::code::kInvalidArgument);
    CHECK(ambiguous.message.find("abcd0") != std::string::npos);
    CHECK(ambiguous.message.find("abcd4") != std::string::npos);
    CHECK(ambiguous.message.find("abcd5") == std::string::npos);

    const command::Reply unknown = run.call("history.show", R"({"id": "ffff"})");
    CHECK_FALSE(unknown.ok);
    CHECK(unknown.code == command::code::kInvalidArgument);
    CHECK(unknown.message.find("ffff") != std::string::npos);

    const command::Reply short_prefix = run.call("history.show", R"({"id": "abc"})");
    CHECK_FALSE(short_prefix.ok);
    CHECK(short_prefix.code == command::code::kInvalidArgument);
    CHECK(short_prefix.message.find("4") != std::string::npos);
}

TEST_CASE("test_history_commands history.status counts the store and history.label names the open "
          "change") {
    HistoryRun run("status");
    run.session->set_client("alice");
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    *run.now += 500;
    REQUIRE(run.call("component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [5, 6]}}})")
                .ok);
    // A second writer's entry.
    REQUIRE(run.recorder->store()
                .append({"m2", "s2"}, make_entry(std::string(64, 'f'), 1, kStart + 100, 1, "bob"))
                .ok());

    const command::Reply status = run.call("history.status");
    REQUIRE_MESSAGE(status.ok, status.message);
    CHECK(status.value.find("mode")->as_string() == "local");
    CHECK(status.value.find("dir")->as_string() == ".slash/history");
    CHECK(status.value.find("writers")->as_int() == 2);
    CHECK(status.value.find("changes")->as_int() == 2);
    CHECK(status.value.find("entries")->as_int() == 3);
    CHECK(status.value.find("snapshots")->as_int() == 1);
    CHECK(status.value.find("bytes")->as_int() ==
          static_cast<std::int64_t>(run.recorder->store().bytes()));
    CHECK(status.value.find("bytes")->as_int() > 0);
    const json::Value* open = status.value.find("open_change");
    REQUIRE(open != nullptr);
    REQUIRE(open->is_object());
    const std::string change_id = run.call("history.log", R"({"client": "alice"})")
                                      .value.find("changes")
                                      ->as_array()[0]
                                      .find("id")
                                      ->as_string();
    CHECK(open->find("id")->as_string() == change_id);
    CHECK(open->find("label")->as_string() == "entity.create");
    CHECK(open->find("entries")->as_int() == 2);

    const command::Reply labeled =
        session_call(run, "history.label", json::Object{{"text", "crate placed"}});
    REQUIRE_MESSAGE(labeled.ok, labeled.message);
    CHECK(labeled.value.find("change")->as_string() == change_id);
    CHECK(labeled.value.find("label")->as_string() == "crate placed");
    const command::Reply shown = session_call(run, "history.show", json::Object{{"id", change_id}});
    REQUIRE(shown.ok);
    CHECK(shown.value.find("change")->find("label")->as_string() == "crate placed");
    const command::Reply relabeled =
        session_call(run, "history.label", json::Object{{"text", "crate on the shelf"}});
    REQUIRE(relabeled.ok);
    CHECK(relabeled.value.find("label")->as_string() == "crate on the shelf");
    const command::Reply renamed =
        session_call(run, "history.show", json::Object{{"id", change_id}});
    REQUIRE(renamed.ok);
    CHECK(renamed.value.find("change")->find("label")->as_string() == "crate on the shelf");

    // Bad text is refused by the schema.
    CHECK(run.call("history.label", R"({"text": ""})").code == command::code::kInvalidParams);
    CHECK(run.call("history.label", R"({"text": ")" + std::string(201, 'x') + R"("})").code ==
          command::code::kInvalidParams);

    run.recorder->close_change();
    const command::Reply closed = run.call("history.status");
    REQUIRE(closed.ok);
    REQUIRE(closed.value.find("open_change") != nullptr);
    CHECK(closed.value.find("open_change")->is_null());
    const command::Reply no_open =
        session_call(run, "history.label", json::Object{{"text", "too late"}});
    CHECK_FALSE(no_open.ok);
    CHECK(no_open.code == command::code::kInvalidArgument);
    CHECK(no_open.message.find("open") != std::string::npos);

    HistoryRun fresh("status_empty");
    const command::Reply never =
        session_call(fresh, "history.label", json::Object{{"text", "nothing yet"}});
    CHECK_FALSE(never.ok);
    CHECK(never.code == command::code::kInvalidArgument);
    const command::Reply empty_status = fresh.call("history.status");
    REQUIRE(empty_status.ok);
    REQUIRE(empty_status.value.find("open_change") != nullptr);
    CHECK(empty_status.value.find("open_change")->is_null());
    CHECK(empty_status.value.find("changes")->as_int() == 0);
    CHECK(empty_status.value.find("entries")->as_int() == 0);
}

TEST_CASE("test_history_commands every history command says when history is off") {
    HistoryRun run("off", false);
    for (const auto& [name, params] : std::vector<std::pair<std::string_view, std::string_view>>{
             {"history.log", "{}"},
             {"history.show", R"({"id": "abcd1234"})"},
             {"history.status", "{}"},
             {"history.label", R"({"text": "name"})"},
         }) {
        const command::Reply reply = run.call(name, params);
        CHECK_FALSE(reply.ok);
        CHECK(reply.message.find("history is off for this session") != std::string::npos);
    }
}

TEST_CASE("test_history_commands line_diff unifies lines with three lines of context") {
    using history::line_diff;
    CHECK(line_diff("a\n", "a\n").empty());
    CHECK(line_diff("", "a\nb\n") == "--- before\n+++ after\n@@ -0,0 +1,2 @@\n+a\n+b\n");
    CHECK(line_diff("a\n", "") == "--- before\n+++ after\n@@ -1 +0,0 @@\n-a\n");

    const std::string before = "1\n2\n3\n4\n5\n6\n7\n8\n9\n10\n";
    const std::string after = "1\n2\n3\n4\n5\nsix\n7\n8\n9\n10\n";
    CHECK(line_diff(before, after) ==
          "--- before\n+++ after\n@@ -3,7 +3,7 @@\n 3\n 4\n 5\n-6\n+six\n 7\n 8\n 9\n");

    // Changes far apart are separate hunks; close ones share a hunk.
    const std::string many =
        "1\n2\n3\n4\n5\n6\n7\n8\n9\n10\n11\n12\n13\n14\n15\n16\n17\n18\n19\n20\n";
    std::string changed = many;
    changed.replace(changed.find("\n3\n"), 3, "\nthree\n");
    changed.replace(changed.find("\n18\n"), 4, "\neighteen\n");
    const std::string separate = line_diff(many, changed);
    CHECK(separate.find("@@ -1,6 +1,6 @@") != std::string::npos);
    CHECK(separate.find("@@ -15,6 +15,6 @@") != std::string::npos);
    std::string close = many;
    close.replace(close.find("\n3\n"), 3, "\nthree\n");
    close.replace(close.find("\n5\n"), 3, "\nfive\n");
    const std::string merged = line_diff(many, close);
    CHECK(merged.find("@@ -1,8 +1,8 @@") != std::string::npos);
    const std::size_t first_hunk = merged.find("@@ -");
    CHECK(merged.find("@@ -", first_hunk + 2) == std::string::npos);

    CHECK(line_diff("a", "b") ==
          "--- before\n+++ after\n@@ -1 +1 @@\n-a\n\\ No newline at end of file\n+b\n"
          "\\ No newline at end of file\n");
    CHECK(line_diff(std::string("\xff", 1), "a") == "binary");
    CHECK(line_diff(std::string("a\0b", 3), "a") == "binary");
    CHECK(line_diff(std::string(256 * 1024 + 1, 'a'), "a") == "too_large");
    CHECK(line_diff("a", std::string(256 * 1024 + 1, 'a')) == "too_large");
    CHECK(line_diff("caf\xC3\xA9\n", "caf\xC3\xA8\n").find("-caf\xC3\xA9") != std::string::npos);
}

TEST_CASE("test_history_commands a host's Work opens a recorder unless history is off") {
    const std::string root = "history_commands_host";
    std::filesystem::remove_all(root);
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(platform::write_file(root + "/project.json", R"({"history": {"mode": "off"}})").ok());
    {
        slash::server::Work work(root, "test");
        CHECK(work.history() == nullptr);
    }
    REQUIRE(platform::write_file(root + "/project.json", R"({"history": {"mode": "local"}})").ok());
    {
        slash::server::Work work(root, "test");
        REQUIRE(work.history() != nullptr);
        CHECK_FALSE(work.history()->writer().machine.empty());
        CHECK_FALSE(work.history()->writer().session.empty());
        if (work.journal() != nullptr) {
            CHECK(work.history()->writer().session == work.journal()->id());
        }
        slash::world::ComponentRegistry components;
        slash::world::register_builtin_components(components);
        command::Registry commands;
        command::register_builtin_commands(commands);
        command::SessionOptions options;
        options.project_root = root;
        options.capture_logs = false;
        options.journal = work.journal();
        options.history = work.history();
        command::Session session(components, commands, options);
        REQUIRE(session.call("entity.create", parse(R"({"id": "crate"})")).ok);
        const command::Reply status = session.call("history.status", json::Object{});
        REQUIRE_MESSAGE(status.ok, status.message);
        CHECK(status.value.find("mode")->as_string() == "local");
        CHECK(status.value.find("entries")->as_int() == 1);
    }
    std::filesystem::remove_all(root);
}
