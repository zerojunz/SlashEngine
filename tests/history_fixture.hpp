#pragma once

#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/command/work.hpp"
#include "slash/core/json.hpp"
#include "slash/history/log.hpp"
#include "slash/history/recorder.hpp"
#include "slash/history/settings.hpp"
#include "slash/history/store.hpp"
#include "slash/platform/file.hpp"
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

// Sessions over a temp project with a project history recorder, shared by the history tests.
namespace history_fixture {

namespace json = slash::json;
namespace command = slash::command;
namespace history = slash::history;
namespace platform = slash::platform;
namespace work = slash::command::work;

inline json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE_MESSAGE(parsed.ok(), (parsed.ok() ? std::string() : parsed.error().message));
    return std::move(parsed).value();
}

// A session over a temp project, with a history recorder on a fixed clock unless asked not to.
struct HistorySession {
    std::string root;
    slash::world::ComponentRegistry components;
    command::Registry commands;
    std::shared_ptr<std::int64_t> now;
    std::unique_ptr<history::Recorder> recorder;
    std::unique_ptr<work::Journal> journal;
    std::unique_ptr<command::Session> session;
    history::Writer writer{"m1", "s1"};

    explicit HistorySession(std::string name, bool with_history = true, bool with_journal = false,
                            history::Settings settings = {})
        : root("history_session_" + std::move(name)) {
        std::filesystem::remove_all(root);
        REQUIRE(platform::create_directories(root).ok());
        slash::world::register_builtin_components(components);
        command::register_builtin_commands(commands);
        if (with_history) {
            now = std::make_shared<std::int64_t>(1795352703120);
            history::RecorderOptions options;
            options.project_root = root;
            options.writer = writer;
            options.settings = std::move(settings);
            options.clock = [this] { return *now; };
            auto opened = history::Recorder::open(std::move(options));
            REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
            recorder = std::move(opened).value();
        }
        if (with_journal) {
            // As the hosts run: they keep the work journal, which shares the world's diff.
            work::JournalOptions journal_options;
            journal_options.project_root = root;
            journal_options.host = "test";
            journal_options.id = "20261216-100000-test";
            journal_options.checkpoints = false;
            auto opened = work::Journal::open(std::move(journal_options));
            REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
            journal = std::move(opened).value();
        }
        command::SessionOptions options;
        options.project_root = root;
        options.capture_logs = false;
        options.journal = journal.get();
        if (recorder != nullptr) {
            options.history = recorder.get();
        }
        session = std::make_unique<command::Session>(components, commands, options);
    }

    ~HistorySession() { std::filesystem::remove_all(root); }
    HistorySession(const HistorySession&) = delete;
    HistorySession& operator=(const HistorySession&) = delete;
    HistorySession(HistorySession&&) = delete;
    HistorySession& operator=(HistorySession&&) = delete;

    command::Reply call(std::string_view name, std::string_view params = "{}") {
        return session->call(name, parse(params));
    }

    std::vector<json::Value> lines() {
        auto read = recorder->store().read_log(writer);
        REQUIRE(read.ok());
        return read.value();
    }

    std::vector<json::Value> entries() {
        std::vector<json::Value> out;
        for (json::Value& line : lines()) {
            if (line.find("command") != nullptr) {
                out.push_back(std::move(line));
            }
        }
        return out;
    }
};

// The strings an entry's field holds as an array, or an empty list when the field is absent.
inline std::vector<std::string> listed(const json::Value& entry, std::string_view key) {
    const json::Value* value = entry.find(key);
    if (value == nullptr) {
        return {};
    }
    REQUIRE(value->is_array());
    std::vector<std::string> out;
    for (const json::Value& item : value->as_array()) {
        REQUIRE(item.is_string());
        out.push_back(item.as_string());
    }
    return out;
}

// A second session on the same project, with its own recorder writer.
struct OtherSession {
    std::unique_ptr<history::Recorder> recorder;
    std::unique_ptr<command::Session> session;

    OtherSession(HistorySession& run, history::Writer writer) {
        history::RecorderOptions options;
        options.project_root = run.root;
        options.writer = std::move(writer);
        options.clock = [&run] { return *run.now; };
        auto opened = history::Recorder::open(std::move(options));
        REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
        recorder = std::move(opened).value();
        command::SessionOptions session_options;
        session_options.project_root = run.root;
        session_options.capture_logs = false;
        session_options.history = recorder.get();
        session = std::make_unique<command::Session>(run.components, run.commands, session_options);
    }
};

} // namespace history_fixture
