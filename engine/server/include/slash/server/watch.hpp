#pragma once

#include "slash/command/command.hpp"
#include "slash/command/work.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/server/server.hpp"

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace slash::command {
class Session;
}

namespace slash::history {
class Recorder;
}

namespace slash::server {

class Watched {
public:
    [[nodiscard]] static Result<std::unique_ptr<Watched>>
    start(command::Session& session, std::string id, std::string host, std::string journal = {});
    ~Watched();
    Watched(const Watched&) = delete;
    Watched& operator=(const Watched&) = delete;
    Watched(Watched&&) = delete;
    Watched& operator=(Watched&&) = delete;

    [[nodiscard]] const command::work::SessionEntry& entry() const noexcept { return entry_; }
    void poll(std::chrono::milliseconds wait = std::chrono::milliseconds(0));

private:
    Watched(std::string project_root, std::unique_ptr<Server> server,
            command::work::SessionEntry entry);

    std::string project_root_;
    std::unique_ptr<Server> server_;
    command::work::SessionEntry entry_;
};

[[nodiscard]] Result<command::Reply> call_watched(const command::work::SessionEntry& entry,
                                                  std::string_view command,
                                                  const json::Value& params);

[[nodiscard]] Result<command::Reply> call_session(const Endpoint& endpoint, const std::string& id,
                                                  std::string_view command,
                                                  const json::Value& params);

[[nodiscard]] std::optional<Endpoint> endpoint_of(const command::work::SessionEntry& entry);

void install_work_forwarder();

enum class HistoryWriter : std::uint8_t {
    Own,
    Call,
};

inline constexpr std::size_t kCallWriterMaxBytes = std::size_t{1} << 20;

[[nodiscard]] Result<std::unique_ptr<history::Recorder>>
open_history_recorder(std::string_view project_root, std::string_view session = {},
                      HistoryWriter writer = HistoryWriter::Own);

class Work {
public:
    Work(std::string project_root, std::string host);
    ~Work();
    Work(const Work&) = delete;
    Work& operator=(const Work&) = delete;
    Work(Work&&) = delete;
    Work& operator=(Work&&) = delete;

    [[nodiscard]] command::work::Journal* journal() const noexcept { return journal_.get(); }
    [[nodiscard]] history::Recorder* history() const noexcept;
    void watch(command::Session& session);
    void poll();

    void add_editor_command(command::Registry& registry);

private:
    std::string project_root_;
    std::string host_;
    std::int64_t editor_ = 0;
    command::work::Settings settings_;
    std::unique_ptr<command::work::Journal> journal_;
    std::unique_ptr<history::Recorder> history_;
    std::unique_ptr<Watched> watched_;
};

class Follower {
public:
    Follower(std::string project_root, std::string id, bool world = true);
    ~Follower();
    Follower(const Follower&) = delete;
    Follower& operator=(const Follower&) = delete;
    Follower(Follower&&) = delete;
    Follower& operator=(Follower&&) = delete;

    struct Update {
        std::vector<json::Value> lines;
        std::optional<json::Value> scene;
        bool ended = false;
    };
    [[nodiscard]] Update poll(std::chrono::milliseconds refresh = std::chrono::seconds(1));

    [[nodiscard]] const std::string& id() const noexcept { return id_; }
    [[nodiscard]] const std::optional<command::work::SessionEntry>& entry() const noexcept {
        return entry_;
    }

private:
    std::string project_root_;
    std::string id_;
    bool world_ = true;
    std::optional<command::work::SessionEntry> entry_;
    std::int64_t seen_ = 0;
    std::uint64_t bytes_ = 0;
    bool read_once_ = false;
    bool ended_ = false;
    std::string scene_text_;
    std::chrono::steady_clock::time_point fetched_;
    bool wanted_ = false;
    struct Fetch {
        std::mutex mutex;
        bool done = false;
        std::optional<std::string> body;
    };
    std::shared_ptr<Fetch> fetch_;
    std::thread fetcher_;
};

class StdinLines {
public:
    StdinLines();
    ~StdinLines();
    StdinLines(const StdinLines&) = delete;
    StdinLines& operator=(const StdinLines&) = delete;
    StdinLines(StdinLines&&) = delete;
    StdinLines& operator=(StdinLines&&) = delete;

    [[nodiscard]] std::optional<std::string> next(std::chrono::milliseconds wait);
    [[nodiscard]] bool ended() const;

private:
    struct Shared {
        mutable std::mutex mutex;
        std::condition_variable arrived;
        std::deque<std::string> lines;
        bool ended = false;
    };
    std::shared_ptr<Shared> shared_;
    std::thread reader_;
};

}
