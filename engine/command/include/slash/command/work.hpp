#pragma once

#include "slash/command/command.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/history/store.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::world {
class ComponentRegistry;
}

namespace slash::command::work {

inline constexpr std::string_view kFolder = ".slash/work";
inline constexpr std::string_view kSessionsFile = ".slash/work/sessions.json";
inline constexpr std::string_view kCheckpointsFolder = ".slash/work/checkpoints";
inline constexpr std::string_view kReportsFolder = ".slash/work/reports";

struct Settings {
    bool journal = true;
    bool serve = true;
    bool checkpoints = true;
    std::uint64_t max_bytes = std::uint64_t{64} << 20U;
};

[[nodiscard]] Settings read_settings(std::string_view project_root);

[[nodiscard]] json::Value short_params(const json::Value& params);

using Clock = std::function<std::int64_t()>;

struct JournalOptions {
    std::string project_root = ".";
    std::string host;
    std::uint64_t max_bytes = Settings{}.max_bytes;
    bool checkpoints = Settings{}.checkpoints;
    std::string id;
    Clock clock;
};

struct Call {
    std::string_view command;
    const json::Value& params;
    const Reply& reply;
    bool read = false;
    json::Value changes;
    std::vector<std::string> files;
    double milliseconds = 0.0;
    std::string_view client;
};

using EntryCounts = std::map<std::string, std::int64_t, std::less<>>;

struct Checkpoint {
    std::int64_t n = 0;
    std::string time;
    std::string reason;
    std::string label;
    std::int64_t line = 0;
    std::vector<std::string> files;
    std::vector<std::string> removed;
    bool frame = false;
    std::string snapshot;
    EntryCounts entries;

    [[nodiscard]] json::Value to_json() const;
    [[nodiscard]] static std::optional<Checkpoint> from_json(const json::Value& value);
};

class Journal {
public:
    [[nodiscard]] static Result<std::unique_ptr<Journal>> open(JournalOptions options);
    ~Journal();
    Journal(const Journal&) = delete;
    Journal& operator=(const Journal&) = delete;
    Journal(Journal&&) = delete;
    Journal& operator=(Journal&&) = delete;

    [[nodiscard]] const std::string& id() const noexcept { return id_; }
    [[nodiscard]] std::string path() const;

    void record(const Call& call);
    void record_event(std::string_view what, const json::Value& changes);
    void idle();
    void flush();
    void steer(json::Value line);

    void note_checkpoint(const Checkpoint& checkpoint);
    struct LastCheckpoint {
        std::int64_t n = 0;
        EntryCounts entries;
    };
    [[nodiscard]] const std::optional<LastCheckpoint>& last_checkpoint() const noexcept {
        return last_checkpoint_;
    }
    void forget_last_checkpoint() noexcept { last_checkpoint_.reset(); }
    [[nodiscard]] std::int64_t line() const noexcept;
    [[nodiscard]] bool keeps_checkpoints() const noexcept { return options_.checkpoints; }

private:
    explicit Journal(JournalOptions options);
    void write(json::Value line);
    [[nodiscard]] std::int64_t now() const;

    JournalOptions options_;
    std::string id_;
    std::string full_path_;
    std::uint64_t bytes_ = 0;
    std::uint64_t sequence_ = 0;
    bool started_ = false;
    json::Object reads_;
    std::size_t read_count_ = 0;
    std::int64_t reads_from_ = 0;
    std::int64_t reads_until_ = 0;
    std::string reads_client_;
    std::optional<LastCheckpoint> last_checkpoint_;
};

struct JournalFile {
    std::string id;
    std::vector<std::string> paths;
    std::uint64_t bytes = 0;
};

[[nodiscard]] std::vector<JournalFile> list_journals(std::string_view project_root);

[[nodiscard]] Result<std::vector<json::Value>> read_journal(std::string_view project_root,
                                                            std::string_view id);

struct SessionEntry {
    std::string id;
    std::string host;
    std::int64_t pid = 0;
    std::string url;
    std::string token;
    std::string edit_token;
    std::string journal;
    std::string started;

    [[nodiscard]] json::Value to_json() const;
    [[nodiscard]] static std::optional<SessionEntry> from_json(const json::Value& value);
};

[[nodiscard]] std::vector<SessionEntry> live_sessions(std::string_view project_root);
[[nodiscard]] Result<void> add_session(std::string_view project_root, const SessionEntry& entry);
[[nodiscard]] Result<void> remove_session(std::string_view project_root, std::string_view id);

[[nodiscard]] std::string pick_session(std::string_view project_root, std::string_view id = {});

[[nodiscard]] std::string describe(const json::Value& line);
[[nodiscard]] std::string plan_gist(const json::Value& plan);

[[nodiscard]] Result<std::int64_t> parse_duration(std::string_view text);
[[nodiscard]] Result<std::int64_t> parse_since(std::string_view text);
[[nodiscard]] std::optional<std::int64_t> line_time(const json::Value& line);
[[nodiscard]] std::string make_session_id(std::int64_t unix_milliseconds);
[[nodiscard]] std::string format_time(std::int64_t unix_milliseconds);

[[nodiscard]] json::Value digest(std::string_view project_root, std::int64_t since,
                                 std::string_view session = {});

struct RunningSession {
    std::string session;
    std::string client;
    std::string host;
    std::string scene;
};

[[nodiscard]] std::vector<RunningSession> running_sessions(std::string_view project_root,
                                                           std::string_view except_session = {});

inline constexpr std::string_view kHistoryOffMessage =
    "project history is off; checkpoints are kept in it";

struct CheckpointSet {
    std::vector<Checkpoint> list;
    const history::Store* store = nullptr;
    bool off = false;
    std::unique_ptr<history::Store> owned;
};
[[nodiscard]] Result<CheckpointSet> read_checkpoints(const Session& session,
                                                     std::string_view journal_session);
[[nodiscard]] Result<CheckpointSet> read_checkpoints(std::string_view project_root,
                                                     std::string_view journal_session);
[[nodiscard]] std::vector<Checkpoint> list_checkpoints(std::string_view project_root,
                                                       std::string_view session);
[[nodiscard]] Result<std::string> checkpoint_frame(const CheckpointSet& kept, std::int64_t n);
[[nodiscard]] Result<json::Value> compare_checkpoints(const CheckpointSet& kept, std::int64_t from,
                                                      std::int64_t to,
                                                      const world::ComponentRegistry& components);
[[nodiscard]] Result<json::Value>
restore_checkpoint(Session& session, std::string_view journal_session, std::int64_t n);
[[nodiscard]] Result<Checkpoint> take_checkpoint(Session& session, std::string_view reason,
                                                 std::string_view label);

using Forwarder = std::function<Result<Reply>(const SessionEntry& entry, std::string_view command,
                                              const json::Value& params)>;
void set_forwarder(Forwarder forwarder);

[[nodiscard]] Result<std::string> timeline_strip(const CheckpointSet& kept,
                                                 const std::vector<Checkpoint>& checkpoints,
                                                 std::uint32_t width, std::uint32_t columns);
[[nodiscard]] Result<std::string> write_report(std::string_view project_root,
                                               std::string_view session, std::int64_t since,
                                               const world::ComponentRegistry& components);

void register_work_commands(Registry& registry);

}
