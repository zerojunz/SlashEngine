#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/mcp.hpp"
#include "slash/command/session.hpp"
#include "slash/command/work.hpp"
#include "slash/core/json.hpp"
#include "slash/core/text.hpp"
#include "slash/history/recorder.hpp"
#include "slash/history/snapshot.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/process.hpp"
#include "slash/render/image.hpp"
#include "slash/server/attach.hpp"
#include "slash/server/client.hpp"
#include "slash/server/server.hpp"
#include "slash/server/watch.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <SDL3/SDL_stdinc.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace json = slash::json;
namespace command = slash::command;
namespace history = slash::history;
namespace work = slash::command::work;
namespace server = slash::server;
using namespace std::chrono_literals;

namespace {

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE_MESSAGE(parsed.ok(), (parsed.ok() ? std::string() : parsed.error().message));
    return std::move(parsed).value();
}

// A project folder of its own for each test, emptied first.
std::string fresh_project(std::string_view name) {
    const std::string root = "work_test_" + std::string(name);
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    return root;
}

// 2026-11-22T13:00:00Z, plus `offset_ms`, moved on by a millisecond each time it is read, so
// lines repeat.
work::Clock test_clock(std::int64_t offset_ms = 0) {
    auto time = std::make_shared<std::int64_t>(1795352400000 + offset_ms);
    return [time] { return (*time)++; };
}

// A session keeping a journal under a fixed ID and clock, and a project history recorder whose
// writer has the journal's ID, as the hosts open them, unless asked not to: checkpoints are kept in
// the history. `clock_offset_ms` sets the recorder's clock apart, as another machine's may be.
struct Journaled {
    slash::world::ComponentRegistry components;
    command::Registry commands;
    std::unique_ptr<work::Journal> journal;
    std::unique_ptr<history::Recorder> recorder;
    std::unique_ptr<command::Session> session;

    explicit Journaled(const std::string& root,
                       std::uint64_t max_bytes = work::Settings{}.max_bytes,
                       std::string id = "20261122-130000-test", bool checkpoints = true,
                       bool with_history = true, bool capture_logs = false,
                       std::string machine = "m1", std::int64_t clock_offset_ms = 0) {
        slash::world::register_builtin_components(components);
        command::register_builtin_commands(commands);
        work::JournalOptions options;
        options.project_root = root;
        options.host = "test";
        options.id = std::move(id);
        options.max_bytes = max_bytes;
        options.checkpoints = checkpoints;
        options.clock = test_clock();
        auto opened = work::Journal::open(std::move(options));
        REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
        journal = std::move(opened).value();
        command::SessionOptions session_options;
        session_options.project_root = root;
        session_options.capture_logs = capture_logs;
        session_options.journal = journal.get();
        if (with_history) {
            history::RecorderOptions history_options;
            history_options.project_root = root;
            history_options.writer = {std::move(machine), journal->id()};
            history_options.clock = test_clock(clock_offset_ms);
            auto recording = history::Recorder::open(std::move(history_options));
            REQUIRE_MESSAGE(recording.ok(),
                            (recording.ok() ? std::string() : recording.error().message));
            recorder = std::move(recording).value();
            session_options.history = recorder.get();
        }
        session = std::make_unique<command::Session>(components, commands, session_options);
    }

    command::Reply call(std::string_view name, std::string_view params = "{}") {
        return session->call(name, parse(params));
    }

    std::vector<json::Value> lines() {
        journal->flush();
        auto read = work::read_journal(session->options().project_root, journal->id());
        REQUIRE(read.ok());
        return read.value();
    }
};

const json::Value* find_command(const std::vector<json::Value>& lines, std::string_view name) {
    for (const json::Value& line : lines) {
        if (const json::Value* command = line.find("command");
            command != nullptr && command->as_string() == name) {
            return &line;
        }
    }
    return nullptr;
}

// Sets an environment variable for a test, putting the old value back after.
class Variable {
public:
    Variable(std::string name, const std::string& value) : name_(std::move(name)) {
        if (const char* old = SDL_getenv_unsafe(name_.c_str())) {
            old_ = old;
        }
        set(value);
    }
    ~Variable() { set(old_.value_or("")); }
    Variable(const Variable&) = delete;
    Variable& operator=(const Variable&) = delete;
    Variable(Variable&&) = delete;
    Variable& operator=(Variable&&) = delete;

private:
    void set(const std::string& value) const {
        if (value.empty()) {
            SDL_unsetenv_unsafe(name_.c_str());
        } else {
            SDL_setenv_unsafe(name_.c_str(), value.c_str(), 1);
        }
    }

    std::string name_;
    std::optional<std::string> old_;
};

} // namespace

TEST_CASE("the work journal records edits with their changes, folds reads and keeps errors") {
    const std::string root = fresh_project("record");
    Journaled run(root);
    // Nothing done yet: no file.
    CHECK(work::list_journals(root).empty());

    CHECK(run.call("entity.create", R"({"id": "player", "components": {"Transform2D": {}}})").ok);
    for (int i = 0; i < 3; ++i) {
        CHECK(run.call("world.query").ok);
    }
    CHECK(run.call("entity.get", R"({"id": "player"})").ok);
    CHECK(run.call("component.set",
                   R"({"id": "player", "components": {"Transform2D": {"position": [4, 5]}}})")
              .ok);
    CHECK_FALSE(run.call("entity.get", R"({"id": "playr"})").ok);
    CHECK_FALSE(run.call("ai.complete", R"({"api_key": "sk-123", "prompt": "hi"})").ok);
    CHECK(run.call("entity.create", R"({"id": "ghost", "dry_run": true})").ok);
    CHECK(run.call("scene.save", R"({"path": "levels/one.scene.json"})").ok);

    const std::vector<json::Value> lines = run.lines();
    REQUIRE(lines.size() >= 7);
    const json::Value& first = lines.front();
    CHECK(first.find("session")->as_string() == "20261122-130000-test");
    CHECK(first.find("start")->find("host")->as_string() == "test");
    CHECK(first.find("start")->find("pid")->as_int() == slash::platform::process_id());
    CHECK(first.find("time")->as_string() == "2026-11-22T13:00:00.001Z");

    const json::Value* created = find_command(lines, "entity.create");
    REQUIRE(created != nullptr);
    CHECK(*created->find("changes")->find("added") == parse(R"(["player"])"));
    CHECK(created->find("params")->find("id")->as_string() == "player");

    // The three queries and the get are one line.
    const json::Value* reads = nullptr;
    for (const json::Value& line : lines) {
        if (line.find("reads") != nullptr && reads == nullptr) {
            reads = &line;
        }
    }
    REQUIRE(reads != nullptr);
    CHECK(reads->find("reads")->find("world.query")->as_int() == 3);
    CHECK(reads->find("reads")->find("entity.get")->as_int() == 1);

    const json::Value* set = find_command(lines, "component.set");
    REQUIRE(set != nullptr);
    CHECK(*set->find("changes")->find("changed")->find("player")->find("Transform2D") ==
          parse(R"(["position"])"));

    // A failed read is a line of its own, with its error.
    bool failed_get = false;
    for (const json::Value& line : lines) {
        if (const json::Value* command = line.find("command");
            command != nullptr && command->as_string() == "entity.get" &&
            line.find("error") != nullptr) {
            failed_get = true;
            CHECK(line.find("error")->find("code")->as_int() == command::code::kNotFound);
        }
    }
    CHECK(failed_get);

    // Secrets never reach the journal.
    const json::Value* asked = find_command(lines, "ai.complete");
    REQUIRE(asked != nullptr);
    CHECK(asked->find("params")->find("api_key")->as_string() == "[left out]");
    CHECK(asked->find("params")->find("prompt")->as_string() == "hi");
    const std::string text = slash::platform::read_file(root + "/" + run.journal->path()).value();
    CHECK(text.find("sk-123") == std::string::npos);

    // A dry run changes nothing, so it is a read.
    const json::Value* dry = nullptr;
    for (const json::Value& line : lines) {
        if (const json::Value* command = line.find("command");
            command != nullptr && command->as_string() == "entity.create" &&
            line.find("read") != nullptr) {
            dry = &line;
        }
    }
    CHECK(dry == nullptr); // folded into a run of reads

    const json::Value* saved = find_command(lines, "scene.save");
    REQUIRE(saved != nullptr);
    CHECK(*saved->find("files") == parse(R"(["levels/one.scene.json"])"));

    // Lines are numbered in order.
    for (std::size_t i = 0; i < lines.size(); ++i) {
        CHECK(lines[i].find("n")->as_int() == static_cast<std::int64_t>(i + 1));
    }

    // The session's end is the last line.
    run.session.reset();
    run.journal.reset();
    auto ended = work::read_journal(root, "20261122-130000-test");
    REQUIRE(ended.ok());
    CHECK(ended.value().back().find("end") != nullptr);
    CHECK(work::describe(ended.value().back()).find("session ended") != std::string::npos);
}

TEST_CASE("tests and checks keep their results in the journal") {
    const std::string root = fresh_project("checks");
    Journaled run(root);
    CHECK(run.call("storyboard.check").ok);
    const std::vector<json::Value> lines = run.lines();
    const json::Value* check = find_command(lines, "storyboard.check");
    REQUIRE(check != nullptr);
    CHECK(check->find("result") != nullptr);
    CHECK(check->find("read") != nullptr);
}

TEST_CASE("journals rotate past a quarter of the project's share and old ones are pruned") {
    const std::string root = fresh_project("rotate");
    {
        Journaled run(root, 8 * 1024, "20261121-090000-aaaa");
        for (int i = 0; i < 40; ++i) {
            CHECK(run.call("entity.create", R"({"components": {"Transform2D": {}}})").ok);
        }
        const std::vector<work::JournalFile> files = work::list_journals(root);
        REQUIRE(files.size() == 1);
        CHECK(files.front().paths.size() == 2);
        CHECK(files.front().paths.front().ends_with(".1.jsonl"));
        CHECK(files.front().bytes <= 4 * 1024);
        // Lines go on being numbered across the two files.
        const std::vector<json::Value> lines = run.lines();
        for (std::size_t i = 1; i < lines.size(); ++i) {
            CHECK(lines[i].find("n")->as_int() > lines[i - 1].find("n")->as_int());
        }
    }
    {
        Journaled other(root, 8 * 1024, "20261121-100000-bbbb");
        for (int i = 0; i < 40; ++i) {
            CHECK(other.call("entity.create", R"({"components": {"Transform2D": {}}})").ok);
        }
    }
    // Opening a third finds the two over half the share and drops the older.
    Journaled third(root, 8 * 1024, "20261121-110000-cccc");
    std::vector<std::string> ids;
    for (const work::JournalFile& file : work::list_journals(root)) {
        ids.push_back(file.id);
    }
    CHECK(ids == std::vector<std::string>{"20261121-100000-bbbb"});
}

TEST_CASE("sessions.json lists running sessions and drops ended ones") {
    const std::string root = fresh_project("sessions");
    work::SessionEntry mine;
    mine.id = "20261122-120000-0001";
    mine.host = "slash-mcp";
    mine.pid = slash::platform::process_id();
    mine.url = "http://127.0.0.1:1";
    mine.token = "t";
    REQUIRE(work::add_session(root, mine).ok());
    work::SessionEntry gone = mine;
    gone.id = "20261122-130000-0002";
    gone.pid = 0x7FFFFFF0; // no such process
    REQUIRE(work::add_session(root, gone).ok());

    const std::vector<work::SessionEntry> live = work::live_sessions(root);
    REQUIRE(live.size() == 1);
    CHECK(live.front().id == mine.id);
    CHECK(live.front().host == "slash-mcp");
    CHECK(work::pick_session(root) == mine.id);
    CHECK(work::pick_session(root, "named") == "named");
#if !defined(_WIN32)
    const auto permissions =
        std::filesystem::status(root + "/" + std::string(work::kSessionsFile)).permissions();
    CHECK((permissions & (std::filesystem::perms::group_all |
                          std::filesystem::perms::others_all)) == std::filesystem::perms::none);
#endif
    REQUIRE(work::remove_session(root, mine.id).ok());
    CHECK(work::live_sessions(root).empty());
    CHECK(work::pick_session(root).empty());
}

TEST_CASE("a watch server serves reads and refuses edits") {
    const std::string root = fresh_project("watch");
    Journaled run(root);
    CHECK(run.call("entity.create", R"({"id": "player"})").ok);
    auto started =
        server::Watched::start(*run.session, run.journal->id(), "test", run.journal->path());
    REQUIRE(started.ok());
    const std::unique_ptr<server::Watched>& watched = started.value();
    const std::vector<work::SessionEntry> live = work::live_sessions(root);
    REQUIRE(live.size() == 1);
    CHECK(live.front().journal == run.journal->path());

    server::Endpoint endpoint;
    endpoint.host = "127.0.0.1";
    endpoint.token = live.front().token;
    const std::string& url = live.front().url;
    endpoint.port = std::stoi(url.substr(url.rfind(':') + 1));
    const auto send = [&](std::string_view path, std::string_view body) {
        server::HttpRequest request;
        request.path = path;
        request.body = body;
        auto future =
            std::async(std::launch::async, [&] { return server::send(endpoint, request); });
        while (future.wait_for(0ms) != std::future_status::ready) {
            watched->poll(5ms);
        }
        auto response = future.get();
        REQUIRE(response.ok());
        return response.value();
    };
    const auto read = send("/v1/commands/world.query", "");
    CHECK(read.status == 200);
    CHECK(*parse(read.body).find("entities") == parse(R"(["player"])"));
    const auto edit = send("/v1/commands/entity.create", R"({"id": "intruder"})");
    CHECK(edit.status == 403);
    CHECK(run.session->world().size() == 1);
    CHECK_FALSE(run.session->watching());

    // Watchers aren't in the journal.
    for (const json::Value& line : run.lines()) {
        CHECK(line.find("reads") == nullptr);
    }
    started.value().reset();
    CHECK(work::live_sessions(root).empty());
}

TEST_CASE("a follower reads a session's new journal lines and its world as it changes") {
    const std::string root = fresh_project("follow");
    Journaled run(root);
    CHECK(run.call("entity.create", R"({"id": "crate"})").ok);
    auto started =
        server::Watched::start(*run.session, run.journal->id(), "test", run.journal->path());
    REQUIRE(started.ok());
    server::Follower follower(root, run.journal->id());
    // Polls the follower while the session answers watchers between commands, as a host does,
    // until the world comes.
    const auto follow = [&] {
        server::Follower::Update all;
        for (int i = 0; i < 400 && !all.scene; ++i) {
            run.journal->flush();
            server::Follower::Update update = follower.poll(0ms);
            for (json::Value& line : update.lines) {
                all.lines.push_back(std::move(line));
            }
            if (update.scene) {
                all.scene = std::move(update.scene);
            }
            all.ended = update.ended;
            started.value()->poll(5ms);
        }
        return all;
    };
    server::Follower::Update first = follow();
    // The session's start, then the edit.
    REQUIRE(first.lines.size() == 2);
    CHECK(first.lines.front().find("start") != nullptr);
    CHECK(first.lines.back().find("command")->as_string() == "entity.create");
    REQUIRE(first.scene.has_value());
    CHECK(first.scene->find("entities")->find("crate") != nullptr);
    CHECK_FALSE(first.ended);
    REQUIRE(follower.entry().has_value());

    // Nothing written, nothing asked for; the next edit brings its line and the new world.
    const server::Follower::Update quiet = follower.poll(0ms);
    CHECK(quiet.lines.empty());
    CHECK_FALSE(quiet.scene.has_value());
    CHECK(run.call("component.set",
                   R"({"id": "crate", "components": {"Transform2D": {"position": [5, 6]}}})")
              .ok);
    server::Follower::Update second = follow();
    REQUIRE(second.lines.size() == 1);
    CHECK(second.lines.front().find("command")->as_string() == "component.set");
    REQUIRE(second.scene.has_value());
    CHECK(*second.scene->find("entities")->find("crate")->find("components") ==
          parse(R"({"Transform2D": {"position": [5.0, 6.0]}})"));

    // The session ends: its last line comes and the follower stops.
    started.value().reset();
    run.session.reset();
    run.journal.reset();
    server::Follower::Update last = follower.poll(0ms);
    CHECK(last.ended);
    REQUIRE(last.lines.size() == 1);
    CHECK(last.lines.front().find("end") != nullptr);
}

TEST_CASE("work.feed pages through a journal and work.digest sums it up") {
    const std::string root = fresh_project("feed");
    Journaled run(root);
    CHECK(run.call("entity.create", R"({"id": "a"})").ok);
    CHECK(run.call("entity.create", R"({"id": "b"})").ok);
    CHECK(run.call("entity.destroy", R"({"id": "a"})").ok);
    CHECK_FALSE(run.call("entity.destroy", R"({"id": "zzz"})").ok);
    CHECK(run.call("scene.save", R"({"path": "main.scene.json"})").ok);

    command::Reply page = run.call("work.feed", R"({"after": 0, "limit": 2})");
    REQUIRE(page.ok);
    CHECK(page.value.find("session")->as_string() == run.journal->id());
    CHECK(page.value.find("lines")->as_array().size() == 2);
    CHECK(page.value.find("more")->as_bool());
    const std::int64_t next = page.value.find("next")->as_int();
    CHECK(next == 2);
    page = run.call("work.feed", R"({"after": 2, "text": true})");
    REQUIRE(page.ok);
    const json::Array& text = page.value.find("lines")->as_array();
    REQUIRE_FALSE(text.empty());
    CHECK(text.front().as_string().find("entity.create") != std::string::npos);
    CHECK(text.front().as_string().find("+b") != std::string::npos);

    command::Reply summed = run.call("work.digest", R"({"since": "2026-11-22T12:00:00Z"})");
    REQUIRE(summed.ok);
    const json::Value& digest = summed.value;
    CHECK(digest.find("commands")->as_int() == 5);
    CHECK(digest.find("failed")->as_int() == 1);
    CHECK(digest.find("entities")->find("added")->as_int() == 2);
    CHECK(digest.find("entities")->find("removed")->as_int() == 1);
    CHECK(*digest.find("scenes") == parse(R"(["main.scene.json"])"));
    CHECK(digest.find("last_failure")->find("command")->as_string() == "entity.destroy");
    CHECK(digest.find("lines")->as_array().size() >= 2);

    CHECK_FALSE(run.call("work.digest", R"({"since": "yesterday"})").ok);
    CHECK_FALSE(run.call("work.feed", R"({"session": "nope"})").ok);
}

TEST_CASE("journal times read and write as UTC") {
    CHECK(work::format_time(1795352400000) == "2026-11-22T13:00:00.000Z");
    CHECK(work::format_time(1795352703120) == "2026-11-22T13:05:03.120Z");
    CHECK(work::parse_duration("45s").value() == 45000);
    CHECK(work::parse_duration("90m").value() == 90 * 60000);
    CHECK(work::parse_duration("3h").value() == 3 * 3600000);
    CHECK(work::parse_duration("2d").value() == 2 * 86400000);
    CHECK_FALSE(work::parse_duration("3").ok());
    CHECK_FALSE(work::parse_duration("h").ok());
    CHECK(work::parse_since("2026-11-22T13:05:03.120Z").value() == 1795352703120);
    CHECK(work::parse_since("2026-11-22T13:05Z").value() == 1795352700000);
    CHECK_FALSE(work::parse_since("2026-13-40T00:00Z").ok());
    CHECK(work::line_time(parse(R"({"time": "2026-11-22T13:00:00.000Z"})")) == 1795352400000);
    CHECK_FALSE(work::line_time(parse(R"({"n": 1})")).has_value());
}

namespace {

// Whether `text` is 64 lowercase hex digits, as a snapshot's ID is.
bool is_snapshot_id(const std::string& text) {
    return text.size() == 64 && std::ranges::all_of(text, [](char c) {
               return std::isxdigit(static_cast<unsigned char>(c)) != 0;
           });
}

} // namespace

TEST_CASE("checkpoints keep the files and world, compare them and put the files back") {
    const std::string root = fresh_project("checkpoints");
    // Files the agent will write over, as they were before.
    REQUIRE(slash::platform::write_file(root + "/level.scene.json", "{}\n").ok());
    REQUIRE(slash::platform::write_file(root + "/notes.scene.json", "ORIGINAL\n").ok());
    const std::string id = "20261122-130000-test";
    {
        Journaled run(root);
        CHECK(
            run.call("entity.create", R"({"id": "floor", "components": {"Transform2D": {}}})").ok);
        CHECK(run.call("scene.save", R"({"path": "level.scene.json"})").ok); // 1
        CHECK(
            run.call("entity.create", R"({"id": "crate", "components": {"Transform2D": {}}})").ok);
        const command::Reply marked = run.call("work.checkpoint", R"({"label": "crate placed"})");
        REQUIRE(marked.ok); // 2
        CHECK(marked.value.find("n")->as_int() == 2);
        CHECK(marked.value.find("files")->as_array().empty());
        CHECK(is_snapshot_id(marked.value.find("snapshot")->as_string()));
        CHECK(marked.value.find("session")->as_string() == id);
        CHECK(run.call("scene.save", R"({"path": "notes.scene.json"})").ok); // 3
        CHECK(run.call("scene.save", R"({"path": "new.scene.json"})").ok);   // 4
        // A failing test.run takes none; the journal says when each was taken.
        bool described = false;
        for (const json::Value& line : run.lines()) {
            if (line.find("checkpoint") != nullptr && line.find("label") != nullptr) {
                CHECK(work::describe(line).ends_with("checkpoint 2: crate placed"));
                described = true;
            }
        }
        CHECK(described);

        // Each is a snapshot in the store that names the session, and nothing is kept in the old
        // folder.
        const auto snapshots = history::list_snapshots(run.recorder->store());
        REQUIRE(snapshots.ok());
        std::vector<std::int64_t> kept;
        for (const history::SnapshotInfo& info : snapshots.value()) {
            if (info.checkpoint.is_object()) {
                CHECK(json::string_at(info.checkpoint, "session") == id);
                CHECK(info.frame);
                kept.push_back(info.checkpoint.find("n")->as_int());
            }
        }
        std::ranges::sort(kept);
        CHECK(kept == std::vector<std::int64_t>{1, 2, 3, 4});
        CHECK_FALSE(slash::platform::exists(root + "/.slash/work/checkpoints"));

        const command::Reply listed = run.call("work.checkpoints", R"({"after": 2})");
        REQUIRE(listed.ok);
        REQUIRE(listed.value.find("checkpoints")->as_array().size() == 2);
        for (const json::Value& entry : listed.value.find("checkpoints")->as_array()) {
            CHECK(is_snapshot_id(entry.find("snapshot")->as_string()));
        }
        const command::Reply compared = run.call("work.compare", R"({"from": 1, "to": 4})");
        REQUIRE(compared.ok);
        const json::Value* files = compared.value.find("files");
        REQUIRE(files != nullptr);
        CHECK(*files->find("added") == parse(R"(["new.scene.json"])"));
        CHECK(*files->find("removed") == parse("[]"));
        CHECK(*files->find("changed") ==
              parse(R"([{"path": "notes.scene.json", "lines": "+15 -1"}])"));
        CHECK(*compared.value.find("entities")->find("added") == parse(R"(["crate"])"));
        CHECK(compared.value.find("from")->find("n")->as_int() == 1);
        CHECK(run.call("work.compare", R"({"image": true})").value.find("to")->find("png") !=
              nullptr);

        // Nothing is restored while another session runs.
        work::SessionEntry entry;
        entry.id = "20261122-150000-peer";
        entry.host = "slash-cli rpc";
        entry.pid = slash::platform::process_id();
        REQUIRE(work::add_session(root, entry).ok());
        const auto refused = work::restore_checkpoint(*run.session, id, 1);
        REQUIRE_FALSE(refused.ok());
        CHECK(refused.error().code == slash::ErrorCode::Conflict);
        CHECK(refused.error().message.find(entry.id) != std::string::npos);
        REQUIRE(work::remove_session(root, entry.id).ok());
    }
    const std::vector<work::Checkpoint> list = work::list_checkpoints(root, id);
    REQUIRE(list.size() == 4);
    CHECK(list[0].reason == "scene.save");
    CHECK(list[0].files == std::vector<std::string>{"level.scene.json"});
    CHECK(list[1].label == "crate placed");
    CHECK(list[1].files.empty());
    CHECK(list[2].files == std::vector<std::string>{"notes.scene.json"});
    CHECK(list[0].frame);
    CHECK(is_snapshot_id(list[0].snapshot));

    // Back to the first, from a session of its own: notes as it was before the session, the new
    // file gone, the level with the floor alone; what was there is kept as checkpoint 5.
    Journaled restorer(root, work::Settings{}.max_bytes, "20261122-140000-peer");
    const auto level_now = slash::platform::read_file(root + "/level.scene.json").value();
    auto restored = work::restore_checkpoint(*restorer.session, id, 1);
    REQUIRE_MESSAGE(restored.ok(), (restored.ok() ? std::string() : restored.error().message));
    CHECK(restored.value().find("kept")->as_int() == 5);
    CHECK(restored.value().find("restored")->as_int() == 1);
    CHECK(restored.value().find("snapshot")->as_string().size() >= 8);
    CHECK(*restored.value().find("files")->find("paths") ==
          parse(R"(["new.scene.json", "notes.scene.json"])"));
    CHECK(restored.value().find("files")->find("written")->as_int() == 1);
    CHECK(restored.value().find("files")->find("removed")->as_int() == 1);
    CHECK(restored.value().find("overwritten") == nullptr);
    CHECK(slash::platform::read_file(root + "/notes.scene.json").value() == "ORIGINAL\n");
    CHECK_FALSE(slash::platform::exists(root + "/new.scene.json"));
    CHECK(slash::platform::read_file(root + "/level.scene.json").value() == level_now);
    // And back again.
    REQUIRE(work::restore_checkpoint(*restorer.session, id, 5).ok());
    CHECK(slash::platform::exists(root + "/new.scene.json"));
    CHECK(slash::platform::read_file(root + "/notes.scene.json").value() != "ORIGINAL\n");
    CHECK_FALSE(work::restore_checkpoint(*restorer.session, id, 9).ok());

    // Turned off, there are none.
    const std::string off = fresh_project("checkpoints_off");
    Journaled quiet(off, work::Settings{}.max_bytes, "20261122-130000-off", false);
    CHECK(quiet.call("scene.save", R"({"path": "a.scene.json"})").ok);
    CHECK_FALSE(quiet.call("work.checkpoint").ok);
    CHECK(work::list_checkpoints(off, "20261122-130000-off").empty());
}

TEST_CASE("restore_checkpoint restores the session's files from the store and keeps a checkpoint "
          "first") {
    const std::string root = fresh_project("restore_checkpoint");
    const std::string agent = "20261122-130000-aaaa";
    const std::string other = "20261122-131000-bbbb";
    const std::string reviewer = "20261122-140000-cccc";
    const auto read_agent_file = [&] {
        return slash::platform::read_file(root + "/a.scene.json").value();
    };
    std::string first_text;
    std::string second_text;
    {
        Journaled a(root, work::Settings{}.max_bytes, agent);
        REQUIRE(a.call("entity.create",
                       R"({"id": "crate", "components": {"Transform2D": {"position": [1, 0]}}})")
                    .ok);
        REQUIRE(a.call("scene.save", R"({"path": "a.scene.json"})").ok); // 1
        first_text = read_agent_file();
        {
            // Another writer saves a file of its own and ends.
            Journaled b(root, work::Settings{}.max_bytes, other);
            REQUIRE(
                b.call("entity.create", R"({"id": "sky", "components": {"Transform2D": {}}})").ok);
            REQUIRE(b.call("scene.save", R"({"path": "other.scene.json"})").ok);
        }
        REQUIRE(a.call("component.set",
                       R"({"id": "crate", "components": {"Transform2D": {"position": [9, 0]}}})")
                    .ok);
        REQUIRE(a.call("scene.save", R"({"path": "a.scene.json"})").ok); // 2
        second_text = read_agent_file();
        REQUIRE(first_text != second_text);

        // While it runs, the session is named and nothing is restored.
        const std::vector<work::RunningSession> running = work::running_sessions(root, reviewer);
        REQUIRE(running.size() == 1);
        CHECK(running[0].session == agent);
        CHECK(running[0].scene == "a.scene.json");
        CHECK(work::running_sessions(root, agent).empty());
        Journaled c(root, work::Settings{}.max_bytes, reviewer);
        const auto refused = work::restore_checkpoint(*c.session, agent, 1);
        REQUIRE_FALSE(refused.ok());
        CHECK(refused.error().code == slash::ErrorCode::Conflict);
        CHECK(refused.error().message.find(agent) != std::string::npos);
        CHECK(read_agent_file() == second_text);
    }

    Journaled c(root, work::Settings{}.max_bytes, reviewer);
    // Only the reviewer, which is the one restoring, is left.
    CHECK(work::running_sessions(root, reviewer).empty());
    const auto other_before = slash::platform::read_file(root + "/other.scene.json").value();
    auto restored = work::restore_checkpoint(*c.session, agent, 1);
    REQUIRE_MESSAGE(restored.ok(), (restored.ok() ? std::string() : restored.error().message));
    // Its own file is back; the other writer's is left alone.
    CHECK(*restored.value().find("files")->find("paths") == parse(R"(["a.scene.json"])"));
    CHECK(read_agent_file() == first_text);
    CHECK(slash::platform::read_file(root + "/other.scene.json").value() == other_before);

    // What it replaced is the session's next checkpoint, a "restore" one holding the files alone.
    const std::int64_t kept = restored.value().find("kept")->as_int();
    CHECK(kept == 3);
    const std::vector<work::Checkpoint> list = work::list_checkpoints(root, agent);
    REQUIRE(list.size() == 3);
    CHECK(list[2].n == kept);
    CHECK(list[2].reason == "restore");
    CHECK(list[2].label == "before restoring checkpoint 1");
    CHECK_FALSE(list[2].frame);
    CHECK(list[2].files.empty()); // the session wrote nothing since its last checkpoint
    const auto snapshots = history::list_snapshots(c.recorder->store());
    REQUIRE(snapshots.ok());
    const auto kept_info =
        std::ranges::find(snapshots.value(), list[2].snapshot, &history::SnapshotInfo::id);
    REQUIRE(kept_info != snapshots.value().end());
    CHECK(json::string_at(kept_info->checkpoint, "reason") == "restore");
    CHECK_FALSE(kept_info->scene.has_value());

    // Restoring it puts the files back as they were before.
    auto again = work::restore_checkpoint(*c.session, agent, kept);
    REQUIRE_MESSAGE(again.ok(), (again.ok() ? std::string() : again.error().message));
    CHECK(read_agent_file() == second_text);
    CHECK(again.value().find("kept")->as_int() == 4);
    // The files differ from the session's last write, but only by the first restore, which is no
    // one's edit.
    CHECK(again.value().find("overwritten") == nullptr);
    CHECK(slash::platform::read_file(root + "/other.scene.json").value() == other_before);
}

TEST_CASE("a restore reads the session's writes from every machine's log") {
    const std::string root = fresh_project("restore_machines");
    const std::string agent = "20261122-130000-aaaa";
    const std::string reviewer = "20261122-140000-cccc";
    {
        Journaled first(root, work::Settings{}.max_bytes, agent, true, true, false, "m1");
        REQUIRE(first.call("entity.create", R"({"id": "crate", "components": {"Transform2D": {}}})")
                    .ok);
        REQUIRE(first.call("scene.save", R"({"path": "x.scene.json"})").ok); // 1
    }
    {
        // The same session goes on from another machine (another SLASH_HOME).
        Journaled second(root, work::Settings{}.max_bytes, agent, true, true, false, "m2");
        REQUIRE(
            second.call("entity.create", R"({"id": "sky", "components": {"Transform2D": {}}})").ok);
        REQUIRE(second.call("scene.save", R"({"path": "y.scene.json"})").ok); // 2
    }
    const auto listed = work::read_checkpoints(root, agent);
    REQUIRE(listed.ok());
    REQUIRE(listed.value().list.size() == 2);
    const work::Checkpoint& first_kept = listed.value().list[0];
    const work::Checkpoint& second_kept = listed.value().list[1];
    CHECK(first_kept.files == std::vector<std::string>{"x.scene.json"});
    CHECK(first_kept.entries.count("m1") == 1);
    CHECK(first_kept.entries.count("m2") == 0);
    // The second counts only what the machines wrote since the first.
    CHECK(second_kept.files == std::vector<std::string>{"y.scene.json"});
    CHECK(second_kept.entries.count("m1") == 1);
    CHECK(second_kept.entries.count("m2") == 1);
    CHECK(second_kept.entries.at("m1") == first_kept.entries.at("m1"));

    // A recorder on a third machine puts back what the session wrote on the other two.
    Journaled c(root, work::Settings{}.max_bytes, reviewer, true, true, false, "m3");
    auto restored = work::restore_checkpoint(*c.session, agent, 1);
    REQUIRE_MESSAGE(restored.ok(), (restored.ok() ? std::string() : restored.error().message));
    CHECK(restored.value().find("kept")->as_int() == 3);
    CHECK(restored.value().find("files")->find("removed")->as_int() == 1);
    CHECK(slash::platform::exists(root + "/x.scene.json"));
    CHECK_FALSE(slash::platform::exists(root + "/y.scene.json"));
    const auto after = work::read_checkpoints(root, agent);
    REQUIRE(after.ok());
    REQUIRE(after.value().list.size() == 3);
    const work::Checkpoint& kept_now = after.value().list[2];
    CHECK(kept_now.reason == "restore");
    CHECK(kept_now.entries == second_kept.entries);
}

TEST_CASE("a restore puts back files the session removed and leaves ones it created and "
          "removed") {
    const std::string root = fresh_project("restore_removed");
    const std::string agent = "20261122-130000-aaaa";
    const std::string reviewer = "20261122-140000-cccc";
    {
        Journaled a(root, work::Settings{}.max_bytes, agent);
        REQUIRE(
            a.call("entity.create", R"({"id": "crate", "components": {"Transform2D": {}}})").ok);
        REQUIRE(a.call("scene.save", R"({"path": "back.scene.json"})").ok); // 1
        REQUIRE(a.call("scene.save", R"({"path": "temp.scene.json"})").ok); // 2
        // The session takes both away again: one it created and removed, one it removed after
        // checkpoint 1 kept it.
        REQUIRE(
            a.call("history.restore", R"({"snapshot": "start", "paths": ["temp.scene.json"]})").ok);
        REQUIRE(
            a.call("history.restore", R"({"snapshot": "start", "paths": ["back.scene.json"]})").ok);
        CHECK_FALSE(slash::platform::exists(root + "/back.scene.json"));
        CHECK_FALSE(slash::platform::exists(root + "/temp.scene.json"));
        const command::Reply third = a.call("work.checkpoint");
        REQUIRE(third.ok); // 3
        CHECK(third.value.find("files")->as_array().empty());
        CHECK(*third.value.find("removed") == parse(R"(["back.scene.json", "temp.scene.json"])"));
    }
    Journaled c(root, work::Settings{}.max_bytes, reviewer);
    auto restored = work::restore_checkpoint(*c.session, agent, 1);
    REQUIRE_MESSAGE(restored.ok(), (restored.ok() ? std::string() : restored.error().message));
    // Back as checkpoint 1 had it; the one made and removed since stays gone.
    CHECK(slash::platform::exists(root + "/back.scene.json"));
    CHECK_FALSE(slash::platform::exists(root + "/temp.scene.json"));
    CHECK(restored.value().find("files")->find("written")->as_int() == 1);
    CHECK(restored.value().find("overwritten") == nullptr);
}

TEST_CASE("a checkpoint's snapshot label is cut to 200 characters, so it names the snapshot") {
    const std::string root = fresh_project("checkpoint_long_label");
    const std::string agent = "20261122-130000-aaaa";
    Journaled a(root, work::Settings{}.max_bytes, agent);
    const std::string label(200, 'x');
    REQUIRE(a.call("work.checkpoint", "{\"label\": \"" + label + "\"}").ok);
    const auto snapshots = history::list_snapshots(a.recorder->store());
    REQUIRE(snapshots.ok());
    const auto named =
        std::ranges::find_if(snapshots.value(), [](const history::SnapshotInfo& info) {
            return info.checkpoint.is_object();
        });
    REQUIRE(named != snapshots.value().end());
    const std::string prefix = "checkpoint 1 of " + agent + ": ";
    CHECK(named->label == prefix + label.substr(0, 200 - prefix.size()));
    // The label names it for history.restore.
    json::Value params;
    params["snapshot"] = named->label;
    params["dry_run"] = true;
    const command::Reply named_restore = a.session->call("history.restore", params);
    CHECK_MESSAGE(named_restore.ok, named_restore.message);
}

TEST_CASE("a restore says what someone else changed and fails for a session that wrote nothing") {
    const std::string root = fresh_project("restore_overwritten");
    const std::string agent = "20261122-130000-aaaa";
    const std::string quiet = "20261122-131000-qqqq";
    const std::string reviewer = "20261122-140000-cccc";
    std::string written;
    {
        Journaled a(root, work::Settings{}.max_bytes, agent);
        REQUIRE(
            a.call("entity.create", R"({"id": "crate", "components": {"Transform2D": {}}})").ok);
        REQUIRE(a.call("scene.save", R"({"path": "a.scene.json"})").ok); // 1
        written = slash::platform::read_file(root + "/a.scene.json").value();
        // Snapshots name their session, with its whole ID.
        const auto snapshots = history::list_snapshots(a.recorder->store());
        REQUIRE(snapshots.ok());
        const auto named =
            std::ranges::find_if(snapshots.value(), [](const history::SnapshotInfo& info) {
                return info.checkpoint.is_object();
            });
        REQUIRE(named != snapshots.value().end());
        CHECK(named->label == "checkpoint 1 of 20261122-130000-aaaa: scene.save");
    }
    {
        Journaled q(root, work::Settings{}.max_bytes, quiet);
        REQUIRE(q.call("work.checkpoint").ok);
    }
    // Someone else changes the file after the session wrote it.
    REQUIRE(slash::platform::write_file(root + "/a.scene.json", "{\"format\": 1}\n").ok());
    Journaled c(root, work::Settings{}.max_bytes, reviewer);
    const auto none = work::restore_checkpoint(*c.session, quiet, 1);
    REQUIRE_FALSE(none.ok());
    CHECK(none.error().code == slash::ErrorCode::NotFound);
    CHECK(none.error().message == "session " + quiet + " wrote no files in the project history");

    auto restored = work::restore_checkpoint(*c.session, agent, 1);
    REQUIRE_MESSAGE(restored.ok(), (restored.ok() ? std::string() : restored.error().message));
    CHECK(slash::platform::read_file(root + "/a.scene.json").value() == written);
    const json::Value* overwritten = restored.value().find("overwritten");
    REQUIRE(overwritten != nullptr);
    CHECK(overwritten->find("count")->as_int() == 1);
    CHECK(*overwritten->find("paths") == parse(R"(["a.scene.json"])"));
}

TEST_CASE("a restore leaves out files that already are the checkpoint's version") {
    const std::string root = fresh_project("restore_same_bytes");
    const std::string agent = "20261122-130000-aaaa";
    const std::string reviewer = "20261122-140000-cccc";
    std::string first_text;
    {
        Journaled a(root, work::Settings{}.max_bytes, agent);
        REQUIRE(a.call("entity.create",
                       R"({"id": "crate", "components": {"Transform2D": {"position": [1, 0]}}})")
                    .ok);
        REQUIRE(a.call("scene.save", R"({"path": "a.scene.json"})").ok); // 1
        first_text = slash::platform::read_file(root + "/a.scene.json").value();
        REQUIRE(a.call("component.set",
                       R"({"id": "crate", "components": {"Transform2D": {"position": [9, 0]}}})")
                    .ok);
        REQUIRE(a.call("scene.save", R"({"path": "a.scene.json"})").ok); // 2
    }
    // Someone else puts the file back to what checkpoint 1 holds: the restore writes nothing there.
    REQUIRE(slash::platform::write_file(root + "/a.scene.json", first_text).ok());
    Journaled c(root, work::Settings{}.max_bytes, reviewer);
    auto restored = work::restore_checkpoint(*c.session, agent, 1);
    REQUIRE_MESSAGE(restored.ok(), (restored.ok() ? std::string() : restored.error().message));
    CHECK(slash::platform::read_file(root + "/a.scene.json").value() == first_text);
    CHECK(restored.value().find("overwritten") == nullptr);
}

TEST_CASE("edits of one path from two machines are taken in the order they were made") {
    const std::string root = fresh_project("restore_same_path");
    const std::string agent = "20261122-130000-aaaa";
    {
        // No automatic checkpoints, so one checkpoint holds both machines' edits.
        Journaled first(root, work::Settings{}.max_bytes, agent, false, true, false, "m1");
        REQUIRE(first.call("entity.create", R"({"id": "crate", "components": {"Transform2D": {}}})")
                    .ok);
        REQUIRE(first.call("scene.save", R"({"path": "x.scene.json"})").ok);
    }
    {
        // The session goes on from another machine, whose clock is two seconds behind the
        // first's, so its removal is stamped before the first machine's write. It had seen that
        // write, which its first line, an edit of the world alone, says; the removal's line says
        // nothing of it, as nothing moved since.
        Journaled second(root, work::Settings{}.max_bytes, agent, true, true, false, "m2", -2000);
        REQUIRE(
            second.call("entity.create", R"({"id": "sky", "components": {"Transform2D": {}}})").ok);
        REQUIRE(
            second.call("history.restore", R"({"snapshot": "start", "paths": ["x.scene.json"]})")
                .ok);
        CHECK_FALSE(slash::platform::exists(root + "/x.scene.json"));
        const command::Reply marked = second.call("work.checkpoint");
        REQUIRE_MESSAGE(marked.ok, marked.message);
        // The last edit of the path is the removal, whatever the clocks say.
        const json::Value* written = marked.value.find("files");
        const json::Value* removed = marked.value.find("removed");
        REQUIRE(written != nullptr);
        CHECK(written->as_array().empty());
        REQUIRE(removed != nullptr);
        CHECK(*removed == parse(R"(["x.scene.json"])"));
    }
}

TEST_CASE("an edit after a restore that leaves the bytes the restore left is still an edit") {
    const std::string root = fresh_project("restore_same_bytes_later");
    const std::string agent = "20261122-130000-aaaa";
    const std::string reviewer = "20261122-140000-cccc";
    const std::string editor = "20261122-150000-dddd";
    const auto read_file = [&] {
        return slash::platform::read_file(root + "/a.scene.json").value();
    };
    std::string first_text;
    {
        Journaled a(root, work::Settings{}.max_bytes, agent);
        REQUIRE(a.call("entity.create",
                       R"({"id": "crate", "components": {"Transform2D": {"position": [1, 0]}}})")
                    .ok);
        REQUIRE(a.call("scene.save", R"({"path": "a.scene.json"})").ok); // 1
        first_text = read_file();
        REQUIRE(a.call("component.set",
                       R"({"id": "crate", "components": {"Transform2D": {"position": [9, 0]}}})")
                    .ok);
        REQUIRE(a.call("scene.save", R"({"path": "a.scene.json"})").ok); // 2
    }
    {
        Journaled c(root, work::Settings{}.max_bytes, reviewer);
        REQUIRE(work::restore_checkpoint(*c.session, agent, 1).ok());
        REQUIRE(read_file() == first_text);
    }
    {
        // Someone else changes the file, then puts the restore's bytes back.
        Journaled d(root, work::Settings{}.max_bytes, editor);
        REQUIRE(d.call("scene.open", R"({"path": "a.scene.json"})").ok);
        REQUIRE(d.call("component.set",
                       R"({"id": "crate", "components": {"Transform2D": {"position": [5, 0]}}})")
                    .ok);
        REQUIRE(d.call("scene.save", R"({"path": "a.scene.json"})").ok);
        REQUIRE(d.call("component.set",
                       R"({"id": "crate", "components": {"Transform2D": {"position": [1, 0]}}})")
                    .ok);
        REQUIRE(d.call("scene.save", R"({"path": "a.scene.json"})").ok);
        REQUIRE(read_file() == first_text);
    }
    Journaled c(root, work::Settings{}.max_bytes, reviewer);
    auto restored = work::restore_checkpoint(*c.session, agent, 2);
    REQUIRE_MESSAGE(restored.ok(), (restored.ok() ? std::string() : restored.error().message));
    // The bytes are the restore's, but the last edit was the editor's.
    const json::Value* overwritten = restored.value().find("overwritten");
    REQUIRE(overwritten != nullptr);
    CHECK(*overwritten->find("paths") == parse(R"(["a.scene.json"])"));
}

TEST_CASE("a restore whose dry run fails keeps no checkpoint") {
    const std::string root = fresh_project("restore_dry_run");
    const std::string agent = "20261122-130000-aaaa";
    const std::string reviewer = "20261122-140000-cccc";
    {
        Journaled a(root, work::Settings{}.max_bytes, agent);
        REQUIRE(a.call("entity.create",
                       R"({"id": "crate", "components": {"Transform2D": {"position": [1, 0]}}})")
                    .ok);
        REQUIRE(a.call("scene.save", R"({"path": "a.scene.json"})").ok); // 1
        REQUIRE(a.call("component.set",
                       R"({"id": "crate", "components": {"Transform2D": {"position": [9, 0]}}})")
                    .ok);
        REQUIRE(a.call("scene.save", R"({"path": "a.scene.json"})").ok); // 2
    }
    // Checkpoint 1's bytes of the file are gone from the store.
    const auto kept = work::read_checkpoints(root, agent);
    REQUIRE(kept.ok());
    REQUIRE(kept.value().list.size() == 2);
    history::SnapshotInfo info;
    info.id = kept.value().list[0].snapshot;
    const auto store = history::Store::open(root + "/.slash/history");
    REQUIRE(store.ok());
    const auto manifest = history::load_snapshot(store.value(), info);
    REQUIRE(manifest.ok());
    const std::string hash = json::string_at(*manifest.value().find("files"), "a.scene.json");
    REQUIRE(hash.size() == 64);
    REQUIRE(std::filesystem::remove(root + "/.slash/history/objects/" + hash.substr(0, 2) + "/" +
                                    hash.substr(2)));
    const std::string before = slash::platform::read_file(root + "/a.scene.json").value();

    Journaled c(root, work::Settings{}.max_bytes, reviewer);
    const auto failed = work::restore_checkpoint(*c.session, agent, 1);
    REQUIRE_FALSE(failed.ok());
    CHECK(failed.error().code != slash::ErrorCode::Conflict);
    CHECK(slash::platform::read_file(root + "/a.scene.json").value() == before);
    // The dry run failed first, so no "restore" checkpoint was kept.
    const auto after = work::read_checkpoints(root, agent);
    REQUIRE(after.ok());
    CHECK(after.value().list.size() == 2);
}

#ifndef _WIN32
TEST_CASE("a store that can't be listed fails checkpoint commands and only warns for automatic "
          "ones") {
    const std::string root = fresh_project("checkpoint_list_errors");
    const std::string id = "20261122-130000-aaaa";
    Journaled run(root, work::Settings{}.max_bytes, id, true, true, true);
    // The project's first snapshot, "start", can't be read.
    const std::string manifest = root + "/.slash/history/snapshots/start.json";
    REQUIRE(slash::platform::exists(manifest));
    // Gives the file its permissions back however the test ends.
    struct Readable {
        std::string path;
        ~Readable() {
            std::error_code ignored;
            std::filesystem::permissions(
                path, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
                ignored);
        }
    };
    const Readable readable{manifest};
    std::filesystem::permissions(manifest, std::filesystem::perms::none);
    const bool unreadable = !std::ifstream(manifest).good();
    if (unreadable) {
        REQUIRE(
            run.call("entity.create", R"({"id": "crate", "components": {"Transform2D": {}}})").ok);
        // The automatic checkpoint after a save can't list the store: the save still succeeds
        // and the warning says why there is no checkpoint.
        const command::Reply saved = run.call("scene.save", R"({"path": "a.scene.json"})");
        CHECK_MESSAGE(saved.ok, saved.message);
        const command::Reply logs = run.call("log.tail", R"({"level": "warn", "lines": 100})");
        REQUIRE(logs.ok);
        const std::string text = json::write(logs.value, json::Style::Compact);
        CHECK(text.find("no checkpoint was taken") != std::string::npos);
        // The commands that ask for checkpoints fail with that error.
        const command::Reply refused = run.call("work.checkpoint");
        CHECK_FALSE(refused.ok);
        CHECK(refused.message.find("start.json") != std::string::npos);
        CHECK_FALSE(run.call("work.checkpoints").ok);
        CHECK_FALSE(work::read_checkpoints(root, id).ok());
    } else {
        MESSAGE("permissions don't stop this user from reading, as root's don't");
    }
}
#endif

TEST_CASE("work.checkpoint is refused inside a batch and keeps no snapshot") {
    const std::string root = fresh_project("checkpoint_batch");
    Journaled run(root);
    const command::Reply refused =
        run.call("batch",
                 R"({"commands": [{"command": "entity.create", "params": {"id": "a"}},
                         {"command": "work.checkpoint", "params": {}}]})");
    REQUIRE_FALSE(refused.ok);
    CHECK(refused.message.find("inside a batch") != std::string::npos);
    const auto snapshots = history::list_snapshots(run.recorder->store());
    REQUIRE(snapshots.ok());
    CHECK(std::ranges::none_of(snapshots.value(), [](const history::SnapshotInfo& info) {
        return info.checkpoint.is_object();
    }));
    // Outside a batch it is fine.
    CHECK(run.call("work.checkpoint").ok);
}

TEST_CASE("with history off in project.json, a store on disk takes no checkpoints") {
    const std::string root = fresh_project("history_off_store");
    REQUIRE(slash::platform::write_file(root + "/project.json", R"({"history": {"mode": "off"}})")
                .ok());
    REQUIRE(history::Store::open(root + "/.slash/history").ok());
    const std::string id = "20261122-130000-test";
    // A host opens its recorder the way the hosts do: with history off, there is none, and the
    // store on disk gains no writer.
    const auto opened = server::open_history_recorder(root, id);
    REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
    CHECK(opened.value() == nullptr);
    CHECK(std::ranges::none_of(
        std::filesystem::recursive_directory_iterator(root + "/.slash/history/logs"),
        [](const std::filesystem::directory_entry& entry) { return entry.is_regular_file(); }));
    Journaled run(root, work::Settings{}.max_bytes, id, true, false);
    REQUIRE(run.call("scene.save", R"({"path": "a.scene.json"})").ok);
    for (const char* name :
         {"work.checkpoint", "work.checkpoints", "work.compare", "work.timeline"}) {
        const command::Reply refused = run.call(name);
        INFO(name);
        CHECK_FALSE(refused.ok);
        CHECK(refused.message.find(std::string(work::kHistoryOffMessage)) != std::string::npos);
    }
    auto store = history::Store::open(root + "/.slash/history");
    REQUIRE(store.ok());
    const auto snapshots = history::list_snapshots(store.value());
    REQUIRE(snapshots.ok());
    CHECK(std::ranges::none_of(snapshots.value(), [](const history::SnapshotInfo& info) {
        return info.checkpoint.is_object();
    }));
}

TEST_CASE("with history off there are no checkpoints and no warnings") {
    const std::string root = fresh_project("history_off");
    REQUIRE(slash::platform::create_directories(root + "/tests").ok());
    REQUIRE(slash::platform::write_file(
                root + "/project.json",
                R"({"format": 1, "name": "Tests", "main_scene": "main.scene.json",
                    "version": "1.0.0", "window": {"width": 320, "height": 180}})")
                .ok());
    REQUIRE(slash::platform::write_file(root + "/main.scene.json",
                                        R"({"format": 1, "entities": {"a": {}}})")
                .ok());
    REQUIRE(slash::platform::write_file(root + "/tests/ok.test.json",
                                        R"({"scene": "main.scene.json", "tests": {
        "steps": {"steps": [{"command": "step", "params": {"ticks": 2}}]}}})")
                .ok());
    const std::string id = "20261122-130000-test";
    Journaled run(root, work::Settings{}.max_bytes, id, true, false, true);
    REQUIRE(run.recorder == nullptr);
    REQUIRE(run.call("entity.create", R"({"id": "crate", "components": {"Transform2D": {}}})").ok);
    REQUIRE(run.call("scene.save", R"({"path": "yard.scene.json"})").ok);
    const command::Reply tested = run.call("test.run", R"({"paths": ["tests/ok.test.json"]})");
    REQUIRE_MESSAGE(tested.ok, tested.message);
    CHECK(tested.value.find("failed")->as_array().empty());

    CHECK(work::list_checkpoints(root, id).empty());
    const command::Reply logs = run.call("log.tail", R"({"level": "warn", "lines": 100})");
    REQUIRE(logs.ok);
    CHECK(logs.value.find("lines")->as_array().empty());
    const command::Reply refused = run.call("work.checkpoint");
    CHECK_FALSE(refused.ok);
    CHECK(refused.message.find("history is off") != std::string::npos);
    CHECK_FALSE(slash::platform::exists(root + "/.slash/history"));
    CHECK_FALSE(slash::platform::exists(root + "/.slash/work/checkpoints"));
    // The journal itself goes on.
    CHECK(find_command(run.lines(), "scene.save") != nullptr);
}

TEST_CASE("old checkpoint folders are ignored and still pruned with their journal") {
    const std::string root = fresh_project("old_checkpoints");
    const std::string old_id = "20261121-090000-aaaa";
    {
        Journaled run(root, work::Settings{}.max_bytes, old_id);
        REQUIRE(
            run.call("entity.create", R"({"id": "crate", "components": {"Transform2D": {}}})").ok);
    }
    // A folder the way earlier versions kept checkpoints, with a big file in it.
    const std::string folder = root + "/.slash/work/checkpoints/" + old_id + "/1";
    REQUIRE(slash::platform::create_directories(folder).ok());
    REQUIRE(slash::platform::write_file(
                folder + "/checkpoint.json",
                R"({"n": 1, "time": "2026-11-21T09:00:00.000Z", "reason": "scene.save",
                    "files": ["level.scene.json"], "frame": false,
                    "stored": {"level.scene.json": "f0"}})")
                .ok());
    REQUIRE(slash::platform::write_file(folder + "/f0", std::string(256 * 1024, 'x')).ok());

    CHECK(work::list_checkpoints(root, old_id).empty());
    const std::vector<work::JournalFile> journals = work::list_journals(root);
    REQUIRE(journals.size() == 1);
    CHECK(journals[0].id == old_id);
    CHECK(journals[0].bytes < 64 * 1024); // the journal alone

    // The next session finds the project over its share and removes the oldest journal, with the
    // folder.
    Journaled next(root, 1, "20261122-130000-bbbb");
    CHECK(work::list_journals(root).empty());
    CHECK_FALSE(slash::platform::exists(root + "/.slash/work/checkpoints/" + old_id));
}

TEST_CASE("project.json's work block turns the journal and watch server off") {
    const std::string root = fresh_project("settings");
    CHECK(work::read_settings(root).journal);
    REQUIRE(
        slash::platform::write_file(root + "/project.json",
                                    R"({"work": {"journal": false, "serve": false, "max_mb": 2}})")
            .ok());
    const work::Settings settings = work::read_settings(root);
    CHECK_FALSE(settings.journal);
    CHECK_FALSE(settings.serve);
    CHECK(settings.max_bytes == 2U << 20U);
    server::Work host(root, "test");
    CHECK(host.journal() == nullptr);
}

TEST_CASE("people watching pause a session's edits, leave notes and resume it") {
    const std::string root = fresh_project("steer");
    Journaled run(root);
    CHECK(run.call("entity.create", R"({"id": "crate"})").ok);

    // The agent can't pause or resume itself.
    const command::Reply self = run.call("work.resume");
    CHECK(self.code == command::code::kPermissionDenied);
    CHECK(self.message.find("slash-cli work resume") != std::string::npos);

    // A person watching pauses it, through the session's watch server.
    auto started =
        server::Watched::start(*run.session, run.journal->id(), "test", run.journal->path());
    REQUIRE(started.ok());
    const std::unique_ptr<server::Watched>& watched = started.value();
    const work::SessionEntry entry = watched->entry();
    const auto watch = [&](std::string_view name, std::string_view params) {
        auto future = std::async(std::launch::async,
                                 [&] { return server::call_watched(entry, name, parse(params)); });
        while (future.wait_for(0ms) != std::future_status::ready) {
            watched->poll(5ms);
        }
        auto reply = future.get();
        REQUIRE_MESSAGE(reply.ok(), (reply.ok() ? std::string() : reply.error().message));
        return reply.value();
    };
    const command::Reply paused = watch("work.pause", R"({"why": "Wrong level: use level_2"})");
    REQUIRE(paused.ok);
    CHECK(paused.value == parse(R"({"paused": {"why": "Wrong level: use level_2"}})"));

    // Edits fail with the person's words; reads still work.
    const command::Reply edit = run.call("entity.create", R"({"id": "lamp"})");
    CHECK(edit.code == command::code::kPaused);
    CHECK(edit.message.find("Wrong level: use level_2") != std::string::npos);
    CHECK(edit.data == parse(R"({"paused": {"why": "Wrong level: use level_2"}})"));
    CHECK(run.session->world().size() == 1);
    CHECK(run.call("entity.get", R"({"id": "crate"})").ok);
    CHECK(run.call("work.plan", R"({"status": "blocked"})").ok);

    // A note rides on the agent's next reply, once.
    CHECK(watch("work.note", R"({"text": "The crate goes left of the door"})").value ==
          parse(R"({"waiting": 1})"));
    const command::Reply noted = run.call("world.query");
    REQUIRE(noted.ok);
    CHECK(*noted.value.find("notes") == parse(R"([{"text": "The crate goes left of the door"}])"));
    CHECK(run.call("world.query").value.find("notes") == nullptr);

    CHECK(watch("work.resume", "{}").value == parse(R"({"resumed": true})"));
    CHECK(watch("work.resume", "{}").value == parse(R"({"resumed": false})"));
    CHECK(run.call("entity.create", R"({"id": "lamp"})").ok);

    // The journal says so, in plain words too, and the digest sums it up.
    std::vector<std::string> said;
    for (const json::Value& line : run.lines()) {
        said.push_back(work::describe(line).substr(10));
    }
    CHECK(std::ranges::find(said, "paused by a person watching: Wrong level: use level_2") !=
          said.end());
    CHECK(std::ranges::find(said, "note from a person watching: The crate goes left of the door") !=
          said.end());
    CHECK(std::ranges::find(said, "resumed by a person watching") != said.end());
    CHECK(std::ranges::find(said, "plan: 0 of 0 steps done (blocked)") != said.end());
    started.value().reset();
}

TEST_CASE("work.plan keeps the agent's plan and closes the storyboard tasks its steps finish") {
    const std::string root = fresh_project("plan");
    REQUIRE(slash::platform::create_directories(root + "/storyboard").ok());
    REQUIRE(
        slash::platform::write_file(
            root + "/storyboard/work.json",
            R"({"entries": {"task/boss_room": {"name": "Boss room", "summary": "Build the boss room.",
                    "status": "open"}},
                    "format": 1})")
            .ok());
    Journaled run(root);
    CHECK(run.call("work.plan").value ==
          parse(R"({"session": "20261122-130000-test", "steps": []})"));

    const command::Reply set =
        run.call("work.plan", R"({"task": "Build the boss room", "steps": ["Lay out the floor",
                        {"text": "Place the boss", "story": "task/boss_room"}, "Run the tests"]})");
    REQUIRE(set.ok);
    CHECK(set.value == parse(R"({"status": "working", "task": "Build the boss room", "steps": [
        {"done": false, "text": "Lay out the floor"},
        {"done": false, "story": "task/boss_room", "text": "Place the boss"},
        {"done": false, "text": "Run the tests"}]})"));

    // Ticking the step that finishes a task hands back the edit that closes it.
    const command::Reply ticked = run.call("work.plan", R"({"done": [1, 2]})");
    REQUIRE(ticked.ok);
    const json::Value* edits = ticked.value.find("story_edits");
    REQUIRE(edits != nullptr);
    REQUIRE(edits->as_array().size() == 1);
    CHECK(*edits->as_array()[0].find("id") == json::Value("task/boss_room"));
    CHECK(*edits->as_array()[0].find("set") == parse(R"({"status": "done"})"));
    CHECK(edits->as_array()[0].find("version")->as_string().size() == 8);
    json::Value close;
    close["edits"] = *edits;
    const command::Reply closed = run.session->call("storyboard.edit", close);
    CHECK_MESSAGE(closed.ok, closed.message);
    // Again, nothing more to close.
    CHECK(run.call("work.plan", R"({"done": [2]})").value.find("story_edits") == nullptr);

    // Mistakes say where.
    const command::Reply far = run.call("work.plan", R"({"done": [4]})");
    CHECK(far.code == command::code::kInvalidArgument);
    CHECK(far.message == "/done/0: the plan has 3 steps, so no step 4");
    const command::Reply typo =
        run.call("work.plan", R"({"steps": [{"text": "Fight", "story": "task/boss_rom"}]})");
    CHECK(typo.code == command::code::kNotFound);
    CHECK(*typo.data.find("path") == json::Value("/steps/0/story"));
    CHECK(typo.message.find("task/boss_room") != std::string::npos);

    // Watchers read it but can't set it; plans are their own journal lines.
    run.session->set_watching(true);
    CHECK(run.call("work.plan").value.find("task")->as_string() == "Build the boss room");
    CHECK(run.call("work.plan", R"({"done": [3]})").code == command::code::kPermissionDenied);
    run.session->set_watching(false);
    // Only the failed calls are command lines; the last plan line is the plan as it stands.
    const std::vector<json::Value> lines = run.lines();
    const json::Value* last_plan = nullptr;
    for (const json::Value& line : lines) {
        if (const json::Value* command = line.find("command");
            command != nullptr && command->as_string() == "work.plan") {
            CHECK(line.find("error") != nullptr);
        }
        if (line.find("plan") != nullptr) {
            last_plan = &line;
        }
    }
    REQUIRE(last_plan != nullptr);
    CHECK(work::describe(*last_plan).substr(10) ==
          "plan: Build the boss room, 2 of 3 steps done; next: Run the tests");

    const json::Value digest = work::digest(root, 0, "");
    const std::string gist = "Plan: Build the boss room, 2 of 3 steps done; next: Run the tests.";
    bool found = false;
    for (const json::Value& line : digest.find("lines")->as_array()) {
        found = found || line.as_string() == gist;
    }
    CHECK(found);
}

namespace {

// The image a reply's base64 "png" holds.
slash::render::Image reply_image(const json::Value& value) {
    const json::Value* png = value.find("png");
    REQUIRE(png != nullptr);
    const std::optional<std::string> bytes = slash::base64_decode(png->as_string());
    REQUIRE(bytes.has_value());
    auto image = slash::render::decode_image(*bytes);
    REQUIRE(image.ok());
    return std::move(image).value();
}

// A session that laid out a title screen: three checkpoints, a plan and a label to escape.
void lay_out_title(Journaled& run) {
    REQUIRE(
        run.call("work.plan",
                 R"({"task": "Lay out the title screen", "steps": ["Backdrop", "Start button"]})")
            .ok);
    REQUIRE(run.call("entity.create", R"({"id": "sky", "components": {
        "Widget": {"anchor_right": 1, "anchor_bottom": 1},
        "ColorFill": {"color": [0.25, 0.45, 0.8, 1]}}})")
                .ok);
    REQUIRE(run.call("scene.save", R"({"path": "title.scene.json"})").ok);
    REQUIRE(run.call("work.plan", R"({"done": [1]})").ok);
    REQUIRE(run.call("entity.create", R"({"id": "start", "components": {
        "Widget": {"offset_left": 540, "offset_top": 420, "offset_right": 740,
                    "offset_bottom": 480},
        "ColorFill": {"color": [0.95, 0.7, 0.2, 1]}}})")
                .ok);
    REQUIRE(run.call("work.checkpoint", R"({"label": "start <button>"})").ok);
    REQUIRE(
        run.call("component.set",
                 R"({"id": "start", "components": {"ColorFill": {"color": [0.3, 0.85, 0.4, 1]}}})")
            .ok);
    REQUIRE(run.call("scene.save", R"({"path": "title.scene.json"})").ok);
}

} // namespace

TEST_CASE("work.view, work.timeline and work.report show a session to someone far away") {
    const std::string root = fresh_project("view");
    const std::string id = "20261122-130000-test";
    {
        Journaled run(root);
        lay_out_title(run);

        // The moment: the world as an image no wider than asked, the plan and the last lines.
        const command::Reply view = run.call("work.view", R"({"width": 320, "lines": 3})");
        REQUIRE(view.ok);
        const slash::render::Image frame = reply_image(view.value);
        CHECK(frame.width == 320);
        CHECK(*view.value.find("frame") ==
              parse(R"({"width": 320, "height": )" + std::to_string(frame.height) + "}"));
        CHECK(view.value.find("plan")->find("task")->as_string() == "Lay out the title screen");
        REQUIRE(view.value.find("recent")->as_array().size() == 3);
        CHECK(view.value.find("recent")->as_array()[2].as_string().substr(10) ==
              "checkpoint 3 (scene.save)");
        CHECK(*view.value.find("live") == json::Value(true));
        const command::Reply plain = run.call("work.view", R"({"image": false, "lines": 0})");
        CHECK(plain.value.find("png") == nullptr);
        CHECK(plain.value.find("recent")->as_array().empty());

        // The way there: the checkpoints' frames in rows of two, oldest first.
        const command::Reply strip = run.call("work.timeline", R"({"columns": 2, "width": 100})");
        REQUIRE(strip.ok);
        const slash::render::Image sheet = reply_image(strip.value);
        CHECK(sheet.width == (2 * 100) + (3 * 4));
        const std::uint32_t tile = (sheet.height - (3 * 4)) / 2;
        CHECK(tile == 100 * frame.height / frame.width);
        std::vector<std::int64_t> numbers;
        for (const json::Value& entry : strip.value.find("checkpoints")->as_array()) {
            numbers.push_back(entry.find("n")->as_int());
        }
        CHECK(numbers == std::vector<std::int64_t>{1, 2, 3});
        CHECK(strip.value.find("checkpoints")->as_array()[1].find("label")->as_string() ==
              "start <button>");
        const command::Reply page = run.call("work.timeline", R"({"after": 1, "limit": 1})");
        CHECK(page.value.find("checkpoints")->as_array().size() == 1);
        CHECK(*page.value.find("next") == json::Value(2));
        CHECK(*page.value.find("more") == json::Value(true));
        CHECK(run.call("work.timeline", R"({"after": 3})").code == command::code::kNotFound);

        // A page of it all to hand on.
        const command::Reply report = run.call("work.report");
        REQUIRE(report.ok);
        CHECK(report.value.find("path")->as_string() == ".slash/work/reports/" + id + ".html");
        auto html = slash::platform::read_file(root + "/" + report.value.find("path")->as_string());
        REQUIRE(html.ok());
        CHECK(report.value.find("bytes")->as_int() ==
              static_cast<std::int64_t>(html.value().size()));
        CHECK(html.value().starts_with("<!doctype html>"));
        CHECK(html.value().find("Lay out the title screen, 1 of 2 steps done") !=
              std::string::npos);
        CHECK(html.value().find("2. work.checkpoint: start &lt;button&gt;") != std::string::npos);
        CHECK(html.value().find("start <button>") == std::string::npos);
        CHECK(html.value().find("Files changed: title.scene.json") != std::string::npos);
        std::size_t images = 0;
        for (std::size_t at = html.value().find("data:image/png;base64,"); at != std::string::npos;
             at = html.value().find("data:image/png;base64,", at + 1)) {
            ++images;
        }
        CHECK(images == 3);
        // The frames come from the history's store, not from a folder of their own.
        const auto listed = work::read_checkpoints(root, id);
        REQUIRE(listed.ok());
        for (const std::int64_t n : {1, 2, 3}) {
            const auto png = work::checkpoint_frame(listed.value(), n);
            REQUIRE(png.ok());
            CHECK(png.value().starts_with("\x89PNG"));
        }
        CHECK_FALSE(work::checkpoint_frame(listed.value(), 9).ok());
        CHECK_FALSE(slash::platform::exists(root + "/.slash/work/checkpoints"));
        CHECK(run.call("work.report", R"({"since": "soon"})").code ==
              command::code::kInvalidParams);
    }

    // Once the session ends, another one sees it as its last checkpoint left it.
    Journaled other(root, work::Settings{}.max_bytes, "20261122-140000-peer");
    const command::Reply ended = other.call("work.view", R"({"session": ")" + id + R"("})");
    REQUIRE(ended.ok);
    CHECK(*ended.value.find("live") == json::Value(false));
    CHECK(*ended.value.find("frame")->find("checkpoint") == json::Value(3));
    CHECK(reply_image(ended.value).width > 0);
    CHECK(ended.value.find("plan")->find("task")->as_string() == "Lay out the title screen");
    CHECK(other.call("work.view", R"({"session": "20261122-000000-none"})").code ==
          command::code::kNotFound);
}

TEST_CASE("an agent in another session views and steers a session through its watch server") {
    const std::string root = fresh_project("remote");
    Journaled working(root);
    REQUIRE(working.call("work.plan", R"({"task": "Build a yard", "steps": ["Floor"]})").ok);
    REQUIRE(working.call("entity.create", R"({"id": "crate"})").ok);
    auto started = server::Watched::start(*working.session, working.journal->id(), "test",
                                          working.journal->path());
    REQUIRE(started.ok());
    const std::unique_ptr<server::Watched>& watched = started.value();
    REQUIRE(work::add_session(root, watched->entry()).ok());
    server::install_work_forwarder();

    // The second agent's session asks; the working one answers between its own commands.
    Journaled asking(root, work::Settings{}.max_bytes, "20261122-140000-peer");
    const std::string target = R"("session": ")" + working.journal->id() + "\"";
    const auto ask = [&](std::string_view name, const std::string& params) {
        auto future = std::async(std::launch::async, [&] { return asking.call(name, params); });
        while (future.wait_for(0ms) != std::future_status::ready) {
            watched->poll(5ms);
        }
        return future.get();
    };
    const command::Reply view = ask("work.view", "{" + target + R"(, "image": false})");
    REQUIRE_MESSAGE(view.ok, view.message);
    CHECK(*view.value.find("live") == json::Value(true));
    CHECK(view.value.find("plan")->find("task")->as_string() == "Build a yard");
    CHECK(view.value.find("session")->as_string() == working.journal->id());

    const command::Reply paused = ask("work.pause", "{" + target + R"(, "why": "Wrong yard"})");
    REQUIRE_MESSAGE(paused.ok, paused.message);
    CHECK(working.call("entity.create", R"({"id": "lamp"})").code == command::code::kPaused);
    CHECK(ask("work.note", "{" + target + R"(, "text": "Use the cave"})").ok);
    CHECK(*ask("work.resume", "{" + target + "}").value.find("resumed") == json::Value(true));
    const command::Reply edited = working.call("entity.create", R"({"id": "lamp"})");
    REQUIRE(edited.ok);
    CHECK(*edited.value.find("notes") == parse(R"([{"text": "Use the cave"}])"));

    // Its own session it can't steer, and a session that isn't running says which are.
    CHECK(asking.call("work.pause", R"({"why": "x"})").code == command::code::kPermissionDenied);
    const command::Reply missing =
        asking.call("work.pause", R"({"session": "20261122-130000-tset", "why": "x"})");
    CHECK(missing.code == command::code::kNotFound);
    CHECK(*missing.data.find("path") == json::Value("/session"));
    CHECK(missing.message.find("did you mean \"20261122-130000-test\"?") != std::string::npos);
    REQUIRE(work::remove_session(root, working.journal->id()).ok());
}

TEST_CASE("an attached editor mirrors a session's world and sends it the person's edits") {
    const std::string root = fresh_project("attach");
    Journaled agent(root);
    command::register_run_commands(agent.commands);
    REQUIRE(agent.call("entity.create", R"({"id": "crate"})").ok);
    auto started =
        server::Watched::start(*agent.session, agent.journal->id(), "test", agent.journal->path());
    REQUIRE(started.ok());
    const std::unique_ptr<server::Watched>& watched = started.value();
    // A serving session takes an editor, with a token of its own.
    CHECK_FALSE(watched->entry().edit_token.empty());
    CHECK(watched->entry().edit_token != watched->entry().token);

    // Unnamed, the newest session of another program is found: this one is skipped.
    const auto unnamed = server::Attached::find(root);
    REQUIRE_FALSE(unnamed.ok());
    CHECK(unnamed.error().code == slash::ErrorCode::NotFound);
    CHECK_FALSE(server::Attached::find(root, "20261122-130000-none").ok());
    auto found = server::Attached::find(root, agent.journal->id());
    REQUIRE_MESSAGE(found.ok(), (found.ok() ? std::string() : found.error().message));
    std::unique_ptr<server::Attached> attached = std::move(found).value();

    // The editor's own session, which mirrors the agent's.
    slash::world::ComponentRegistry components;
    slash::world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::register_run_commands(commands);
    command::SessionOptions options;
    options.project_root = root;
    options.capture_logs = false;
    command::Session local(components, commands, options);
    attached->install(local);
    // Polls as slash-cli edit does, while the agent's host answers between its commands.
    const auto mirror = [&] {
        bool mirrored = false;
        for (int i = 0; i < 400 && !mirrored; ++i) {
            agent.journal->flush();
            const server::Attached::Update update = attached->poll(local, 0ms);
            CHECK(update.error.empty());
            mirrored = update.mirrored;
            watched->poll(5ms);
        }
        return mirrored;
    };
    // A command the editor sends, answered by the agent's session.
    const auto send = [&](std::string_view name, std::string_view params) {
        auto future =
            std::async(std::launch::async, [&] { return local.call(name, parse(params)); });
        while (future.wait_for(0ms) != std::future_status::ready) {
            watched->poll(5ms);
        }
        return future.get();
    };
    REQUIRE(mirror());
    CHECK((local.world().find("crate") != entt::null));

    // The person's edit lands in the agent's world, journaled as the editor's.
    const command::Reply made = send("entity.create", R"({"id": "lamp"})");
    REQUIRE_MESSAGE(made.ok, made.message);
    CHECK((agent.session->world().find("lamp") != entt::null));
    const std::vector<json::Value> lines = agent.lines();
    const auto edited = std::ranges::find_if(lines, [](const json::Value& line) {
        const json::Value* name = line.find("command");
        const json::Value* client = line.find("client");
        return name != nullptr && name->as_string() == "entity.create" && client != nullptr &&
               client->as_string() == "editor";
    });
    CHECK(edited != lines.end());
    // The mirror shows it once the world comes back; reads run on the mirror, with no wait.
    REQUIRE(mirror());
    const command::Reply listed = local.call("world.query", json::Object{});
    REQUIRE(listed.ok);
    CHECK(*listed.value.find("entities") == parse(R"(["crate", "lamp"])"));

    // A person watching pauses the agent and leaves it a note: the person's editor still edits,
    // and the note waits for the agent.
    const work::SessionEntry entry = watched->entry();
    const auto watch = [&](std::string_view name, std::string_view params) {
        auto future = std::async(std::launch::async,
                                 [&] { return server::call_watched(entry, name, parse(params)); });
        while (future.wait_for(0ms) != std::future_status::ready) {
            watched->poll(5ms);
        }
        auto reply = future.get();
        REQUIRE(reply.ok());
        return reply.value();
    };
    REQUIRE(watch("work.pause", R"({"why": "Hold on"})").ok);
    REQUIRE(watch("work.note", R"({"text": "Use the cave"})").ok);
    const command::Reply torch = send("entity.create", R"({"id": "torch"})");
    REQUIRE_MESSAGE(torch.ok, torch.message);
    CHECK(torch.value.find("notes") == nullptr);
    const command::Reply stray = agent.call("entity.create", R"({"id": "stray"})");
    CHECK(stray.code == command::code::kPaused);
    REQUIRE(stray.data.find("notes") != nullptr);
    CHECK(*stray.data.find("notes") == parse(R"([{"text": "Use the cave"}])"));
    REQUIRE(watch("work.resume", "{}").ok);
    REQUIRE(agent.call("entity.destroy", R"({"id": "torch"})").ok);

    // The editor's own compound commands send each step; a dry run of one sends nothing.
    json::Value open;
    open["type"] = "object";
    commands.add({
        .name = "editor.make",
        .description = "Stands in for an editor command that runs others, as editor.place does.",
        .capabilities = {command::Capability::Read, command::Capability::Edit},
        .effect = command::Effect::Compound,
        .params = open,
        .handler =
            [](command::Session& session, const json::Value& /*params*/) {
                return session.call("entity.create", parse(R"({"id": "made"})"));
            },
    });
    CHECK_FALSE(local.call("editor.make", parse(R"({"dry_run": true})")).ok);
    CHECK((agent.session->world().find("made") == entt::null));
    REQUIRE(send("editor.make", "{}").ok);
    CHECK((agent.session->world().find("made") != entt::null));
    REQUIRE(agent.call("entity.destroy", R"({"id": "made"})").ok);

    // The agent's edits come into the editor too.
    REQUIRE(agent.call("entity.destroy", R"({"id": "crate"})").ok);
    REQUIRE(mirror());
    CHECK((local.world().find("crate") == entt::null));

    // Undo and play are the session's.
    REQUIRE(send("undo", "{}").ok);
    CHECK((agent.session->world().find("crate") != entt::null));
    REQUIRE(send("play", "{}").ok);
    CHECK(agent.session->playing());
    CHECK(attached->playing());
    REQUIRE(send("pause", "{}").ok);
    CHECK_FALSE(attached->playing());

    // Detached, the editor edits its own world again.
    attached.reset();
    REQUIRE(local.call("entity.create", parse(R"({"id": "sketch"})")).ok);
    CHECK((agent.session->world().find("sketch") == entt::null));
    started.value().reset();
}

TEST_CASE("editor.open opens the editor on the session from Headless Mode, once") {
    const std::string root = fresh_project("editor_open");
    const std::string log = std::filesystem::absolute(root + "/editor.log").string();
    const Variable cli("SLASH_CLI", SLASH_FAKE_EDITOR);
    const Variable logged("FAKE_EDITOR_LOG", log);
    slash::world::ComponentRegistry components;
    slash::world::register_builtin_components(components);
    {
        // Without a watch server there is nothing to attach to.
        const std::string quiet = fresh_project("editor_open_quiet");
        REQUIRE(slash::platform::write_file(quiet + "/project.json",
                                            R"({"name": "Quiet", "work": {"serve": false}})")
                    .ok());
        server::Work work(quiet, "test");
        command::Registry commands;
        command::register_builtin_commands(commands);
        work.add_editor_command(commands);
        command::SessionOptions options;
        options.project_root = quiet;
        options.capture_logs = false;
        command::Session session(components, commands, options);
        work.watch(session);
        const command::Reply refused = session.call("editor.open", json::Object{});
        CHECK(refused.code == command::code::kInvalidArgument);
        CHECK(refused.message.find("work.serve") != std::string::npos);
    }
    server::Work work(root, "test");
    command::Registry commands;
    command::register_builtin_commands(commands);
    work.add_editor_command(commands);
    command::SessionOptions options;
    options.project_root = root;
    options.capture_logs = false;
    options.journal = work.journal();
    command::Session session(components, commands, options);
    work.watch(session);
    const command::Reply opened = session.call("editor.open", json::Object{});
    REQUIRE_MESSAGE(opened.ok, opened.message);
    const std::string id = opened.value.find("session")->as_string();
    CHECK(*opened.value.find("already_open") == json::Value(false));
    CHECK(work::live_sessions(root).front().id == id);
    // A second ask while it is open opens no other window.
    const command::Reply again = session.call("editor.open", json::Object{});
    REQUIRE(again.ok);
    CHECK(*again.value.find("already_open") == json::Value(true));
    // slash-cli edit --attach <session> ran.
    std::string said;
    for (int i = 0; i < 400 && said.empty(); ++i) {
        std::ifstream in(log);
        std::getline(in, said);
        std::this_thread::sleep_for(5ms);
    }
    CHECK(said == "edit --attach " + id);
    std::filesystem::remove(log); // the stand-in closes
}

TEST_CASE("slash-mcp --watch offers only the work tools a watcher may use") {
    slash::world::ComponentRegistry components;
    slash::world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::SessionOptions options;
    options.capabilities = {command::Capability::Read};
    options.capture_logs = false;
    command::Session session(components, commands, options);
    command::mcp::Server server(session, command::mcp::Tools::Watch);
    const command::Reply listed = server.dispatch("tools/list", json::Value());
    REQUIRE(listed.ok);
    std::vector<std::string> names;
    for (const json::Value& tool : listed.value.find("tools")->as_array()) {
        names.push_back(tool.find("name")->as_string());
        CHECK(*tool.find("annotations")->find("readOnlyHint") == json::Value(true));
    }
    std::vector<std::string> expected;
    for (const std::string_view name : command::mcp::watch_commands()) {
        expected.push_back(command::mcp::tool_name(name));
    }
    std::ranges::sort(expected);
    CHECK(names == expected);
    CHECK(std::ranges::find(names, "work_view") != names.end());
    CHECK(std::ranges::find(names, "tools_load") == names.end());
    const command::Reply started = server.dispatch("initialize", json::Object{});
    CHECK(started.value.find("instructions")->as_string().find("look in on another agent") !=
          std::string::npos);
    CHECK(*started.value.find("capabilities")->find("tools")->find("listChanged") ==
          json::Value(false));
}

TEST_CASE("test.run's private sessions leave their own commands out of the host's journal") {
    const std::string root = fresh_project("private_sessions");
    REQUIRE(slash::platform::create_directories(root + "/tests").ok());
    REQUIRE(slash::platform::write_file(
                root + "/project.json",
                R"({"format": 1, "name": "Tests", "main_scene": "main.scene.json",
                    "version": "1.0.0", "window": {"width": 320, "height": 180}})")
                .ok());
    REQUIRE(slash::platform::write_file(root + "/main.scene.json",
                                        R"({"format": 1, "entities": {"a": {}}})")
                .ok());
    REQUIRE(slash::platform::write_file(root + "/tests/inner.test.json",
                                        R"({"scene": "main.scene.json", "tests": {
        "makes_and_steps": {"steps": [
            {"command": "entity.create", "params": {"id": "b"}},
            {"command": "step", "params": {"ticks": 2}}]},
        "fails_on_purpose": {"steps": [
            {"command": "entity.destroy", "params": {"id": "ghost"}}]}}})")
                .ok());

    Journaled run(root);
    const command::Reply tested = run.call("test.run", R"({"paths": ["tests/inner.test.json"]})");
    REQUIRE_MESSAGE(tested.ok, tested.message);
    CHECK(tested.value.find("tests")->as_int() == 2);
    CHECK(tested.value.find("passed")->as_int() == 1);

    const std::vector<json::Value> lines = run.lines();
    CHECK(find_command(lines, "test.run") != nullptr);
    CHECK(find_command(lines, "scene.open") == nullptr);
    CHECK(find_command(lines, "entity.create") == nullptr);
    CHECK(find_command(lines, "entity.destroy") == nullptr);
    CHECK(find_command(lines, "step") == nullptr);
}
