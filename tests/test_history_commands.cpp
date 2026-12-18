#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/command/work.hpp"
#include "slash/core/json.hpp"
#include "slash/core/sha256.hpp"
#include "slash/core/time.hpp"
#include "slash/history/log.hpp"
#include "slash/history/recorder.hpp"
#include "slash/history/settings.hpp"
#include "slash/history/store.hpp"
#include "slash/history/text_diff.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/memory.hpp"
#include "slash/platform/process.hpp"
#include "slash/server/watch.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <SDL3/SDL_stdinc.h>
#include <doctest/doctest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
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

// Sets an environment variable for one test and puts back what it was.
struct SwappedVariable {
    std::string name;
    std::string old;
    SwappedVariable(std::string variable, const char* value)
        : name(std::move(variable)), old(platform::environment_variable(name)) {
        if (value == nullptr) {
            SDL_unsetenv_unsafe(name.c_str());
        } else {
            REQUIRE(SDL_setenv_unsafe(name.c_str(), value, 1) == 0);
        }
    }
    SwappedVariable(const SwappedVariable&) = delete;
    SwappedVariable& operator=(const SwappedVariable&) = delete;
    SwappedVariable(SwappedVariable&&) = delete;
    SwappedVariable& operator=(SwappedVariable&&) = delete;
    ~SwappedVariable() {
        if (old.empty()) {
            SDL_unsetenv_unsafe(name.c_str());
        } else {
            SDL_setenv_unsafe(name.c_str(), old.c_str(), 1);
        }
    }
};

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

    // File diffs and sizes; the raw sides stay out unless asked for.
    const json::Value& files = *entries[2].find("files");
    const json::Value& text_file = *files.find("notes.txt");
    CHECK(text_file.find("before") == nullptr);
    CHECK(text_file.find("after") == nullptr);
    CHECK(text_file.find("before_bytes")->as_int() == 14);
    CHECK(text_file.find("after_bytes")->as_int() == 14);
    const std::string& diff = text_file.find("diff")->as_string();
    CHECK(diff.find("--- before\n+++ after\n") == 0);
    CHECK(diff.find("@@ -1,3 +1,3 @@") != std::string::npos);
    CHECK(diff.find(" one\n-two\n+TWO\n three\n") != std::string::npos);
    const json::Value& binary_file = *files.find("image.bin");
    CHECK(binary_file.find("diff")->as_string() == "binary");
    CHECK(binary_file.find("before") == nullptr);
    CHECK(binary_file.find("after") == nullptr);
    CHECK(binary_file.find("before_bytes")->as_int() == 7);
    CHECK(binary_file.find("after_bytes")->as_int() == 3);
    const json::Value& big_file = *files.find("big.txt");
    CHECK(big_file.find("diff")->as_string() == "too_large");
    CHECK(big_file.find("before") == nullptr);
    CHECK(big_file.find("before_bytes")->as_int() == 300 * 1024);
    CHECK(big_file.find("after_bytes")->as_int() == 5);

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
    REQUIRE(bare_files->is_array());
    CHECK(*bare_files == json::Value(json::Array{"big.txt", "image.bin", "notes.txt"}));
}

TEST_CASE("test_history_commands history.show full adds a file side only when it is text") {
    HistoryRun run("show_full");
    run.session->set_client("alice");
    history::EntryInput input;
    input.client = "alice";
    input.command = "notes.save";
    input.files.push_back({"notes.txt", std::string("one\ntwo\n"), std::string("one\nTWO\n")});
    input.files.push_back({"made.txt", std::nullopt, std::string("new\n")});
    input.files.push_back({"image.bin", std::string("\xFF\0\x01", 3), std::string("ok\n")});
    input.files.push_back({"big.txt", std::string(300 * 1024, 'a'), std::string("small\n")});
    REQUIRE(run.recorder->record(std::move(input)).ok());
    const std::string id =
        run.call("history.log").value.find("changes")->as_array()[0].find("id")->as_string();

    // By default no side is in the reply, binary or not.
    const command::Reply plain = session_call(run, "history.show", json::Object{{"id", id}});
    REQUIRE_MESSAGE(plain.ok, plain.message);
    const json::Value& plain_files = *plain.value.find("entries")->as_array()[0].find("files");
    for (const char* path : {"notes.txt", "made.txt", "image.bin", "big.txt"}) {
        CHECK(plain_files.find(path)->find("before") == nullptr);
        CHECK(plain_files.find(path)->find("after") == nullptr);
    }
    CHECK(plain_files.find("made.txt")->find("before_bytes")->is_null());
    CHECK(plain_files.find("made.txt")->find("after_bytes")->as_int() == 4);
    CHECK(plain_files.find("image.bin")->find("before_bytes")->as_int() == 3);

    const command::Reply full =
        session_call(run, "history.show", json::Object{{"id", id}, {"full", true}});
    REQUIRE_MESSAGE(full.ok, full.message);
    const json::Value& full_files = *full.value.find("entries")->as_array()[0].find("files");
    CHECK(full_files.find("notes.txt")->find("before")->as_string() == "one\ntwo\n");
    CHECK(full_files.find("notes.txt")->find("after")->as_string() == "one\nTWO\n");
    // A side that doesn't exist has no text and null bytes; a file made has only its after.
    CHECK(full_files.find("made.txt")->find("before") == nullptr);
    CHECK(full_files.find("made.txt")->find("after")->as_string() == "new\n");
    // Binary and over-large sides never come back, but a small text side next to one does.
    CHECK(full_files.find("image.bin")->find("before") == nullptr);
    CHECK(full_files.find("image.bin")->find("after")->as_string() == "ok\n");
    CHECK(full_files.find("big.txt")->find("before") == nullptr);
    CHECK(full_files.find("big.txt")->find("after")->as_string() == "small\n");
    CHECK(full_files.find("big.txt")->find("diff")->as_string() == "too_large");
    // The reply is valid UTF-8 through and through: no raw 0xFF byte in it.
    const std::string written = json::write(full.value, json::Style::Compact);
    CHECK(written.find('\xFF') == std::string::npos);
}

TEST_CASE("test_history_commands history.show names a missing object and shows the rest") {
    HistoryRun run("show_missing");
    run.session->set_client("alice");
    json::Value params;
    params["id"] = "crate";
    params["components"]["Label"]["text"] = std::string(5000, 'a');
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    REQUIRE(run.session->call("component.set", params).ok);
    history::EntryInput input;
    input.client = "alice";
    input.command = "notes.save";
    input.files.push_back({"gone.txt", std::string("was\n"), std::string("is\n")});
    input.files.push_back({"kept.txt", std::string("a\n"), std::string("b\n")});
    REQUIRE(run.recorder->record(std::move(input)).ok());

    const std::string id =
        run.call("history.log").value.find("changes")->as_array()[0].find("id")->as_string();
    const auto object_path = [&](std::string_view hash) {
        return run.recorder->store().dir() + "/objects/" + std::string(hash.substr(0, 2)) + "/" +
               std::string(hash.substr(2));
    };
    REQUIRE(std::filesystem::remove(object_path(slash::sha256_hex("was\n"))));
    // Find the hash of the big world value in the plain (unresolved) reply.
    const command::Reply bare =
        session_call(run, "history.show", json::Object{{"id", id}, {"values", false}});
    REQUIRE(bare.ok);
    const std::string object = bare.value.find("entries")
                                   ->as_array()[1]
                                   .find("world")
                                   ->find("changed")
                                   ->find("crate")
                                   ->find("Label")
                                   ->find("")
                                   ->find("after")
                                   ->find("$object")
                                   ->as_string();
    REQUIRE(std::filesystem::remove(object_path(object)));

    const command::Reply shown = session_call(run, "history.show", json::Object{{"id", id}});
    REQUIRE_MESSAGE(shown.ok, shown.message);
    const json::Array& entries = shown.value.find("entries")->as_array();
    REQUIRE(entries.size() == 3);
    const json::Value* world_after =
        entries[1].find("world")->find("changed")->find("crate")->find("Label")->find("")->find(
            "after");
    REQUIRE(world_after != nullptr);
    REQUIRE(world_after->is_object());
    CHECK(world_after->find("missing")->as_string() == object);
    const json::Value& gone = *entries[2].find("files")->find("gone.txt");
    CHECK(gone.find("diff")->as_string() == "missing");
    CHECK(gone.find("before_bytes")->is_null());
    CHECK(gone.find("after_bytes")->as_int() == 3);
    const json::Value& kept = *entries[2].find("files")->find("kept.txt");
    CHECK(kept.find("diff")->as_string().find("-a\n+b\n") != std::string::npos);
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
    // A closed change can still be labeled: the label names the client's latest change.
    const command::Reply after_close =
        session_call(run, "history.label", json::Object{{"text", "closed but mine"}});
    REQUIRE_MESSAGE(after_close.ok, after_close.message);
    CHECK(after_close.value.find("change")->as_string() == change_id);

    HistoryRun fresh("status_empty");
    const command::Reply never =
        session_call(fresh, "history.label", json::Object{{"text", "nothing yet"}});
    CHECK_FALSE(never.ok);
    CHECK(never.code == command::code::kInvalidArgument);
    CHECK(never.message.find("agent") != std::string::npos);
    const command::Reply empty_status = fresh.call("history.status");
    REQUIRE(empty_status.ok);
    REQUIRE(empty_status.value.find("open_change") != nullptr);
    CHECK(empty_status.value.find("open_change")->is_null());
    CHECK(empty_status.value.find("changes")->as_int() == 0);
    CHECK(empty_status.value.find("entries")->as_int() == 0);
}

namespace {

// The changes in the store whose client is "outside".
std::size_t outside_changes(HistoryRun& run) {
    auto changes = history::read_changes(run.recorder->store());
    REQUIRE(changes.ok());
    std::size_t count = 0;
    for (const history::Change& change : changes.value()) {
        if (!change.entries.empty() &&
            json::string_at(change.entries.front().line, "client") == "outside") {
            ++count;
        }
    }
    return count;
}

} // namespace

TEST_CASE("test_history_commands show, status and label record a pending outside edit first") {
    for (const std::string_view name : {"history.show", "history.status", "history.label"}) {
        HistoryRun run("outside_" + std::string(name).substr(8));
        run.session->set_client("alice");
        REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
        const std::string id =
            run.call("history.log").value.find("changes")->as_array()[0].find("id")->as_string();
        REQUIRE(platform::write_file(run.root + "/notes.txt", "outside\n").ok());
        *run.now += 1100;
        REQUIRE(outside_changes(run) == 0);
        command::Reply reply;
        if (name == "history.show") {
            reply = session_call(run, name, json::Object{{"id", id}});
        } else if (name == "history.label") {
            reply = session_call(run, name, json::Object{{"text", "mine"}});
        } else {
            reply = run.call(name);
        }
        CHECK_MESSAGE(reply.ok, reply.message);
        CHECK_MESSAGE(outside_changes(run) == 1, name);
    }
}

TEST_CASE("test_history_commands history.label names the calling client's change, not an outside "
          "edit's") {
    HistoryRun run("label_client");
    run.session->set_client("alice");
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    const std::string mine =
        run.call("history.log").value.find("changes")->as_array()[0].find("id")->as_string();
    REQUIRE(platform::write_file(run.root + "/notes.txt", "outside\n").ok());
    *run.now += 1100;

    const command::Reply labeled =
        session_call(run, "history.label", json::Object{{"text", "crate placed"}});
    REQUIRE_MESSAGE(labeled.ok, labeled.message);
    CHECK(labeled.value.find("change")->as_string() == mine);
    CHECK(labeled.value.find("label")->as_string() == "crate placed");
    CHECK(outside_changes(run) == 1);

    const command::Reply log = run.call("history.log");
    REQUIRE(log.ok);
    const json::Array& listed = log.value.find("changes")->as_array();
    REQUIRE(listed.size() == 2);
    CHECK(listed[0].find("client")->as_string() == "outside");
    CHECK(listed[0].find("label")->as_string() == "outside");
    CHECK(listed[1].find("id")->as_string() == mine);
    CHECK(listed[1].find("label")->as_string() == "crate placed");

    // A client that has recorded nothing in this session has nothing to label.
    run.session->set_client("bob");
    const command::Reply none = session_call(run, "history.label", json::Object{{"text", "x"}});
    CHECK_FALSE(none.ok);
    CHECK(none.code == command::code::kInvalidArgument);
    CHECK(none.message.find("bob") != std::string::npos);
}

TEST_CASE("test_history_commands a cut value ends on a character boundary") {
    HistoryRun run("cut_utf8");
    run.session->set_client("alice");
    // "é" is two bytes, so with a leading "a" or none, the 4,096th byte of the value's JSON
    // falls between the two bytes of one on one of the two passes.
    for (int shift = 0; shift < 2; ++shift) {
        const std::string entity = "crate" + std::to_string(shift);
        REQUIRE(session_call(run, "entity.create", json::Object{{"id", entity}}).ok);
        json::Value params;
        params["id"] = entity;
        std::string text(static_cast<std::size_t>(shift), 'a');
        for (int i = 0; i < 3000; ++i) {
            text += "\xC3\xA9";
        }
        params["components"]["Label"]["text"] = text;
        REQUIRE(run.session->call("component.set", params).ok);
        const std::string id =
            run.call("history.log").value.find("changes")->as_array()[0].find("id")->as_string();
        const command::Reply shown = session_call(run, "history.show", json::Object{{"id", id}});
        REQUIRE_MESSAGE(shown.ok, shown.message);
        const json::Value& entries = *shown.value.find("entries");
        const json::Value* after = entries.as_array()
                                       .back()
                                       .find("world")
                                       ->find("changed")
                                       ->find(entity)
                                       ->find("Label")
                                       ->find("")
                                       ->find("after");
        REQUIRE(after != nullptr);
        REQUIRE(after->is_string());
        const std::string& cut = after->as_string();
        const std::size_t suffix = cut.find("\xE2\x80\xA6(");
        REQUIRE(suffix != std::string::npos);
        // Every byte before the suffix belongs to a whole character: no lone continuation byte
        // at the end, and "é" pairs are intact.
        const std::string kept = cut.substr(0, suffix);
        REQUIRE_FALSE(kept.empty());
        CHECK(kept.size() <= history::kInlineValueBytes);
        CHECK(kept.size() >= history::kInlineValueBytes - 3);
        CHECK(history::line_diff("", kept) != "binary");
        CHECK(cut.ends_with(" bytes)"));
        *run.now += 4000;
    }
}

TEST_CASE("test_history_commands history.log takes a duration for since and bounds limit") {
    HistoryRun run("log_since");
    run.session->set_client("alice");
    // A duration counts back from the real clock, so the test's clock starts ten minutes ago.
    *run.now = std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::system_clock::now().time_since_epoch())
                   .count() -
               600000;
    REQUIRE(run.call("entity.create", R"({"id": "old"})").ok);
    *run.now += 4000;
    REQUIRE(run.call("entity.create", R"({"id": "new"})").ok);
    const command::Reply wide = run.call("history.log", R"({"since": "20m"})");
    REQUIRE_MESSAGE(wide.ok, wide.message);
    CHECK(wide.value.find("changes")->as_array().size() == 2);
    const command::Reply narrow = run.call("history.log", R"({"since": "5m"})");
    REQUIRE_MESSAGE(narrow.ok, narrow.message);
    CHECK(narrow.value.find("changes")->as_array().empty());

    const command::Reply zero = run.call("history.log", R"({"limit": 0})");
    CHECK_FALSE(zero.ok);
    CHECK(zero.code == command::code::kInvalidParams);
    CHECK(zero.message.find("/limit") != std::string::npos);
    const command::Reply over = run.call("history.log", R"({"limit": 201})");
    CHECK_FALSE(over.ok);
    CHECK(over.code == command::code::kInvalidParams);
    const command::Reply top = run.call("history.log", R"({"limit": 200})");
    CHECK(top.ok);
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

namespace {

// A unified diff applied to `before`: each hunk's context and deleted lines must match, and the
// result is what the diff says the text became. Fails the test when a hunk doesn't fit.
std::string apply_diff(const std::string& before, const std::string& diff) {
    // Lines with their newline, as the diff counts them.
    std::vector<std::string> old_lines;
    for (std::size_t start = 0; start < before.size();) {
        const std::size_t nl = before.find('\n', start);
        const std::size_t end = nl == std::string::npos ? before.size() : nl + 1;
        old_lines.push_back(before.substr(start, end - start));
        start = end;
    }
    std::vector<std::string> diff_lines;
    for (std::size_t start = 0; start < diff.size();) {
        const std::size_t nl = diff.find('\n', start);
        diff_lines.push_back(diff.substr(start, nl - start));
        start = nl + 1;
    }
    REQUIRE(diff_lines.size() >= 2);
    REQUIRE(diff_lines[0] == "--- before");
    REQUIRE(diff_lines[1] == "+++ after");
    std::string out;
    std::size_t next_old = 0; // index of the next old line not yet copied
    std::size_t i = 2;
    while (i < diff_lines.size()) {
        const std::string& header = diff_lines[i];
        REQUIRE(header.starts_with("@@ -"));
        // "@@ -a[,b] +c[,d] @@"
        const std::size_t old_start_at = 4;
        const std::size_t comma_or_space = header.find_first_of(", ", old_start_at);
        const std::size_t old_start = std::stoul(header.substr(old_start_at));
        std::size_t old_count = 1;
        if (header[comma_or_space] == ',') {
            old_count = std::stoul(header.substr(comma_or_space + 1));
        }
        // With no old lines the start names the line before; otherwise the first line.
        const std::size_t first = old_count == 0 ? old_start : old_start - 1;
        REQUIRE(first >= next_old);
        while (next_old < first) {
            out += old_lines[next_old++];
        }
        ++i;
        while (i < diff_lines.size() && !diff_lines[i].starts_with("@@ -")) {
            const std::string& line = diff_lines[i];
            REQUIRE_FALSE(line.empty());
            const char kind = line[0];
            std::string text = line.substr(1);
            const bool no_newline =
                i + 1 < diff_lines.size() && diff_lines[i + 1] == "\\ No newline at end of file";
            if (!no_newline) {
                text += "\n";
            }
            if (kind == ' ' || kind == '-') {
                REQUIRE(next_old < old_lines.size());
                REQUIRE(old_lines[next_old] == text);
                ++next_old;
                if (kind == ' ') {
                    out += text;
                }
            } else {
                REQUIRE(kind == '+');
                out += text;
            }
            i += no_newline ? 2 : 1;
        }
    }
    while (next_old < old_lines.size()) {
        out += old_lines[next_old++];
    }
    return out;
}

} // namespace

TEST_CASE("test_history_commands line_diff keeps CRLF, final newlines and bad UTF-8 straight") {
    using history::line_diff;
    // The \r is part of a line: turning CRLF into LF changes every line.
    const std::string crlf = "a\r\nb\r\n";
    const std::string lf = "a\nb\n";
    const std::string crlf_diff = line_diff(crlf, lf);
    CHECK(crlf_diff == "--- before\n+++ after\n@@ -1,2 +1,2 @@\n-a\r\n-b\r\n+a\n+b\n");
    CHECK(apply_diff(crlf, crlf_diff) == lf);
    CHECK(line_diff(crlf, crlf).empty());

    // Two texts that differ only in the final newline are different.
    const std::string with_newline = line_diff("a\nb\n", "a\nb");
    CHECK_FALSE(with_newline.empty());
    CHECK(with_newline.find("\\ No newline at end of file") != std::string::npos);
    CHECK(apply_diff("a\nb\n", with_newline) == "a\nb");
    CHECK(apply_diff("a\nb", line_diff("a\nb", "a\nb\n")) == "a\nb\n");

    // Malformed UTF-8 is "binary" on either side: overlong, surrogate, past U+10FFFF, truncated.
    for (const std::string& bad :
         {std::string("\xC0\x80", 2), std::string("\xE0\x80\x80", 3),
          std::string("\xED\xA0\x80", 3), std::string("\xF4\x90\x80\x80", 4),
          std::string("\xF8\x88\x80\x80\x80", 5), std::string("ab\xC3", 3),
          std::string("ab\xE2\x82", 4), std::string("\x80", 1)}) {
        CHECK_MESSAGE(line_diff(bad, "a") == "binary", bad.size());
        CHECK_MESSAGE(line_diff("a", bad) == "binary", bad.size());
    }
    // Well-formed ones of every length are text.
    CHECK(line_diff("", "\xC3\xA9\xE2\x82\xAC\xF0\x9F\x99\x82\n") != "binary");
}

TEST_CASE("test_history_commands line_diff past the edit limit still turns before into after") {
    std::string before;
    std::string after;
    for (int i = 0; i < 3000; ++i) {
        before += "old " + std::to_string(i) + "\n";
        after += "new " + std::to_string(i) + "\n";
    }
    const std::string diff = history::line_diff(before, after);
    REQUIRE_FALSE(diff.empty());
    REQUIRE(diff != "binary");
    REQUIRE(diff != "too_large");
    CHECK(apply_diff(before, diff) == after);
    // Some common lines are kept, so the fallback is still only a block: shared head and tail.
    const std::string head = "same head\n";
    const std::string tail = "same tail\n";
    const std::string diff_with_shared =
        history::line_diff(head + before + tail, head + after + tail);
    CHECK(apply_diff(head + before + tail, diff_with_shared) == head + after + tail);
}

TEST_CASE("test_history_commands applying line_diff's hunks to before always gives after") {
    // A small linear congruential generator, so a failure repeats.
    std::uint64_t state = 0x9E3779B97F4A7C15ULL;
    const auto next = [&state](std::uint32_t below) {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        return static_cast<std::uint32_t>((state >> 33U) % below);
    };
    const std::vector<std::string> alphabet = {"a", "b", "c", "d", "e", ""};
    const auto make_text = [&] {
        std::string text;
        const std::uint32_t count = next(14);
        for (std::uint32_t i = 0; i < count; ++i) {
            text += alphabet[next(static_cast<std::uint32_t>(alphabet.size()))];
            if (i + 1 < count || next(4) != 0) {
                text += "\n";
            }
        }
        return text;
    };
    for (int round = 0; round < 250; ++round) {
        const std::string before = make_text();
        std::string after = make_text();
        if (round % 2 == 1) {
            // Edits that overlap: change a few lines of before in place.
            after = before;
            for (int edits = 0; edits < 3 && !after.empty(); ++edits) {
                const std::size_t at = next(static_cast<std::uint32_t>(after.size()));
                switch (next(3)) {
                case 0:
                    after.erase(at, 1);
                    break;
                case 1:
                    after.insert(at, "x\n");
                    break;
                default:
                    after[at] = 'z';
                    break;
                }
            }
        }
        const std::string diff = history::line_diff(before, after);
        INFO("round " << round << " before=" << before << " after=" << after);
        if (before == after) {
            CHECK(diff.empty());
            continue;
        }
        REQUIRE_FALSE(diff.empty());
        CHECK(apply_diff(before, diff) == after);
    }
}

TEST_CASE(
    "test_history_commands a host's Work opens no recorder in a folder that isn't a project") {
    const std::string root = "history_commands_not_a_project";
    std::filesystem::remove_all(root);
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(platform::write_file(root + "/notes.txt", "hello\n").ok());
    {
        slash::server::Work work(root, "test");
        CHECK(work.history() == nullptr);
        auto direct = slash::server::open_history_recorder(root);
        REQUIRE(direct.ok());
        CHECK(direct.value() == nullptr);
    }
    CHECK_FALSE(std::filesystem::exists(root + "/.slash/history"));
    std::filesystem::remove_all(root);
}

TEST_CASE("test_history_commands a session ID has the work journal's format") {
    const std::string id = command::work::make_session_id(kStart);
    // yyyymmdd-hhmmss-xxxx, sorting by age.
    REQUIRE(id.size() == 20);
    CHECK(id.substr(0, 16) == "20261122-130500-");
    for (const char c : id.substr(16)) {
        CHECK(std::string("0123456789abcdef").find(c) != std::string::npos);
    }
}

TEST_CASE("test_history_commands a home folder that can't be written keeps the machine ID in the "
          "project") {
#if !defined(_WIN32)
    const std::string root = "history_commands_no_home";
    const std::filesystem::path home = std::filesystem::absolute("history_commands_no_home_folder");
    std::filesystem::remove_all(root);
    std::filesystem::remove_all(home);
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(platform::write_file(root + "/project.json", "{}").ok());
    REQUIRE(platform::create_directories(home.string()).ok());
    struct Cleanup {
        std::string root;
        std::filesystem::path home;
        ~Cleanup() {
            std::filesystem::permissions(home, std::filesystem::perms::owner_all,
                                         std::filesystem::perm_options::replace);
            std::filesystem::remove_all(home);
            std::filesystem::remove_all(root);
        }
    } const cleanup{root, home};
    std::filesystem::permissions(
        home, std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec,
        std::filesystem::perm_options::replace);
    // Where permissions don't hold (a root user), there is nothing to test.
    if (platform::write_file((home / "probe").string(), "x").ok()) {
        return;
    }
    const SwappedVariable slash_home("SLASH_HOME", (home / ".slash").string().c_str());
    const SwappedVariable home_variable("HOME", home.string().c_str());
    auto opened = slash::server::open_history_recorder(root);
    REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
    REQUIRE(opened.value() != nullptr);
    const std::string machine = opened.value()->writer().machine;
    CHECK(machine.size() == 16);
    auto kept = platform::read_file(root + "/.slash/history-state/machine.json");
    REQUIRE(kept.ok());
    CHECK(parse(kept.value())["machine"] == machine);
    CHECK_FALSE(std::filesystem::exists(home / ".slash"));
#endif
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

namespace {

history::EntryInput call_entry(std::string command) {
    history::EntryInput input;
    input.client = "agent";
    input.command = std::move(command);
    input.params = json::Object{};
    return input;
}

std::unique_ptr<history::Recorder> open_call_recorder(const std::string& root) {
    auto opened =
        slash::server::open_history_recorder(root, {}, slash::server::HistoryWriter::Call);
    REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
    REQUIRE(opened.value() != nullptr);
    return std::move(opened).value();
}

} // namespace

TEST_CASE("test_history_commands slash-cli call's recorders share one writer and number on") {
    const std::string root = "history_commands_call_writer";
    std::filesystem::remove_all(root);
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(platform::write_file(root + "/project.json", "{}").ok());
    std::string session;
    {
        auto first = open_call_recorder(root);
        session = first->writer().session;
        CHECK(session.size() == 20); // The journal's format.
        REQUIRE(first->record(call_entry("entity.create")).ok());
    }
    auto kept = platform::read_file(root + "/.slash/history-state/call-writer.json");
    REQUIRE(kept.ok());
    CHECK(json::string_at(parse(kept.value()), "session") == session);
    {
        auto second = open_call_recorder(root);
        CHECK(second->writer().session == session);
        REQUIRE(second->record(call_entry("component.set")).ok());
        auto lines = second->store().read_log(second->writer());
        REQUIRE(lines.ok());
        REQUIRE(lines.value().size() == 2);
        CHECK(lines.value()[0].find("n")->as_int() == 1);
        CHECK(lines.value()[1].find("n")->as_int() == 2);
    }
    std::filesystem::remove_all(root);
}

TEST_CASE("test_history_commands a call while another holds the call writer gets a writer of its "
          "own") {
    const std::string root = "history_commands_call_writer_held";
    std::filesystem::remove_all(root);
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(platform::write_file(root + "/project.json", "{}").ok());
    {
        auto first = open_call_recorder(root);
        auto second = open_call_recorder(root);
        CHECK(second->writer().session != first->writer().session);
        REQUIRE(first->record(call_entry("entity.create")).ok());
        REQUIRE(second->record(call_entry("entity.create")).ok());
        CHECK(first->store().read_log(first->writer()).value().size() == 1);
        CHECK(second->store().read_log(second->writer()).value().size() == 1);
    }
    {
        // The first call's writer is free again once it is done.
        auto kept = platform::read_file(root + "/.slash/history-state/call-writer.json");
        REQUIRE(kept.ok());
        auto third = open_call_recorder(root);
        CHECK(third->writer().session == json::string_at(parse(kept.value()), "session"));
    }
    std::filesystem::remove_all(root);
}

TEST_CASE("test_history_commands a call writer whose log grew large is replaced") {
    const std::string root = "history_commands_call_writer_large";
    std::filesystem::remove_all(root);
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(platform::write_file(root + "/project.json", "{}").ok());
    std::string session;
    std::string log;
    {
        auto first = open_call_recorder(root);
        session = first->writer().session;
        REQUIRE(first->record(call_entry("entity.create")).ok());
        log = root + "/.slash/history/logs/" + first->writer().machine + "/" + session + ".jsonl";
    }
    // Opening a writer reads its whole log, so a call writer's log is kept short.
    std::string padding;
    const std::string line = R"({"label":"x","change":1})" + std::string("\n");
    while (padding.size() < slash::server::kCallWriterMaxBytes) {
        padding += line;
    }
    REQUIRE(platform::append_file(log, padding).ok());
    auto second = open_call_recorder(root);
    CHECK(second->writer().session != session);
    auto kept = platform::read_file(root + "/.slash/history-state/call-writer.json");
    REQUIRE(kept.ok());
    CHECK(json::string_at(parse(kept.value()), "session") == second->writer().session);
    std::filesystem::remove_all(root);
}

TEST_CASE("test_history_commands history.log and history.label stay quick over 5,000 entries") {
    HistoryRun run("cost");
    // Another writer's 5,000 one-entry changes, written as one file.
    std::string log;
    for (std::int64_t i = 1; i <= 5000; ++i) {
        json::Value line = make_entry(slash::sha256_hex("entry " + std::to_string(i)), i,
                                      kStart - 10'000'000 + (i * 1000), i, "codex");
        json::Object world;
        world["scene"] = "";
        world["changed"] = json::Object{{"e" + std::to_string(i % 50), json::Object{}}};
        line.as_object()["world"] = json::Value(std::move(world));
        log += json::write(line, json::Style::Compact) + "\n";
    }
    const std::string folder = run.root + "/.slash/history/logs/m2";
    REQUIRE(platform::create_directories(folder).ok());
    REQUIRE(platform::write_file(folder + "/s2.jsonl", log).ok());
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);

    // The cost is checked by how much each reply carries and how much the store reads, never by
    // the wall clock: a regression that summed up all 5,000 changes, or sent them back, would grow
    // a reply with the history.
    const auto timed = [&run](std::string_view name, std::string_view params) {
        const auto start = std::chrono::steady_clock::now();
        command::Reply reply = run.call(name, params);
        const auto took = std::chrono::steady_clock::now() - start;
        REQUIRE_MESSAGE(reply.ok, reply.message);
        return std::pair{std::chrono::duration<double>(took).count(), std::move(reply)};
    };
    const auto [log_seconds, log_reply] = timed("history.log", "{}");
    const auto [page_seconds, page_reply] = timed("history.log", R"({"entity": "e7", "limit": 5})");
    const auto [label_seconds, label_reply] = timed("history.label", R"({"text": "crate placed"})");
    const auto [show_seconds, show_reply] =
        timed("history.show",
              R"json({"id": ")json" + slash::sha256_hex("entry 42").substr(0, 8) + R"json("})json");
    MESSAGE("history.log " << log_seconds << " s, filtered " << page_seconds << " s, label "
                           << label_seconds << " s, show " << show_seconds << " s");
    const auto bytes = [](const command::Reply& reply) {
        return json::write(reply.value, json::Style::Compact).size();
    };
    const json::Array& page = log_reply.value.find("changes")->as_array();
    CHECK(page.size() == 20);
    CHECK(log_reply.value.find("next") != nullptr);
    CHECK(bytes(log_reply) < 20 * 2000);
    const json::Array& filtered = page_reply.value.find("changes")->as_array();
    CHECK(filtered.size() == 5);
    CHECK(page_reply.value.find("next") != nullptr);
    CHECK(bytes(page_reply) < 5 * 2000);
    CHECK(bytes(label_reply) < 2000);
    CHECK(bytes(show_reply) < 4000);

    // The History tab asks history.status and history.log again and again: with nothing new
    // written, the second ask parses no line, reads no log bytes, stats each log once and lists no
    // folder (with no margin, as the store's folders haven't changed since they were listed).
    run.recorder->store().set_cache_margin(0);
    const double status_first = timed("history.status", "{}").first;
    const double limit_first = timed("history.log", R"({"limit": 50})").first;
    const slash::history::Store::Stats before = run.recorder->store().stats();
    const double status_second = timed("history.status", "{}").first;
    const slash::history::Store::Stats between = run.recorder->store().stats();
    const double limit_second = timed("history.log", R"({"limit": 50})").first;
    const slash::history::Store::Stats after = run.recorder->store().stats();
    MESSAGE("history.status " << status_first << " s then " << status_second
                              << " s, history.log limit 50 " << limit_first << " s then "
                              << limit_second << " s");
    MESSAGE("history.status with nothing new: "
            << between.files_stated - before.files_stated << " files stat'd, "
            << between.folders_stated - before.folders_stated << " folders' times read, "
            << between.folders_listed - before.folders_listed << " folders listed; resident memory "
            << slash::platform::process_memory().resident / 1'000'000 << " MB");
    CHECK(after.lines_parsed == before.lines_parsed);
    CHECK(after.bytes_read == before.bytes_read);
    CHECK(after.manifests_parsed == before.manifests_parsed);
    const command::Reply status = run.call("history.status", "{}");
    REQUIRE(status.ok);
    const auto logs = static_cast<std::uint64_t>(status.value.find("writers")->as_int());
    CHECK(logs == 2);
    CHECK(between.files_stated - before.files_stated == logs);
    CHECK(after.files_stated - between.files_stated == logs);
    CHECK(after.folders_listed == before.folders_listed);

    // After one more change, they read just what was written.
    REQUIRE(run.call("entity.create", R"({"id": "barrel"})").ok);
    const slash::history::Store::Stats written = run.recorder->store().stats();
    REQUIRE(run.call("history.status", "{}").ok);
    REQUIRE(run.call("history.log", R"({"limit": 50})").ok);
    const slash::history::Store::Stats read = run.recorder->store().stats();
    CHECK(read.lines_parsed - written.lines_parsed <= 2);
}
