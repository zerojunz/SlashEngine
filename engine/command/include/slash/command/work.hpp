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

// The work journal: what every session's commands did, written as they run, so a person can see
// what an agent is doing and has done, whichever vendor's agent it is.
//
// Each session that keeps one (slash-mcp, slash-cli rpc, serve and run) appends a line of JSON
// per command to .slash/work/<session>.jsonl in the project: the time, the command, a short form
// of its params, the entities and files it changed, its error, and the client that sent it. Runs
// of reads are folded into one line, and the results of tests and checks are kept, since they say
// whether the work is good. Sessions also list themselves in .slash/work/sessions.json with the
// read-only server watchers attach to (slash/server/watch.hpp). project.json's "work" block turns
// either off.
namespace slash::world {
class ComponentRegistry;
}

namespace slash::command::work {

inline constexpr std::string_view kFolder = ".slash/work";
inline constexpr std::string_view kSessionsFile = ".slash/work/sessions.json";
// Where checkpoints were kept before they became history snapshots: a folder per session. They are
// no longer read or counted, and pruning a journal still removes its session's folder.
inline constexpr std::string_view kCheckpointsFolder = ".slash/work/checkpoints";
// Each session's report (work.report).
inline constexpr std::string_view kReportsFolder = ".slash/work/reports";

// project.json's "work" block.
struct Settings {
    // Whether sessions keep a journal.
    bool journal = true;
    // Whether sessions serve themselves read-only on the loopback interface for watchers.
    bool serve = true;
    // Whether sessions take checkpoints (scene.save, a passing test.run, work.checkpoint). They
    // are kept in the project history, so they need it on.
    bool checkpoints = true;
    // The most the project's journals hold together; the oldest sessions' go first.
    std::uint64_t max_bytes = std::uint64_t{64} << 20U;
};

// Reads project.json's "work" block in a project folder: the defaults where there is no
// project.json or no block, or where a value is wrong (project validate reports those).
[[nodiscard]] Settings read_settings(std::string_view project_root);

// A short form of a command's params, as journal lines and history entries write them: long
// strings, arrays and objects cut, deep parts elided, and secret-named params "[left out]".
[[nodiscard]] json::Value short_params(const json::Value& params);

// Unix time in milliseconds.
using Clock = std::function<std::int64_t()>;

struct JournalOptions {
    std::string project_root = ".";
    // The program keeping the session, such as "slash-mcp".
    std::string host;
    std::uint64_t max_bytes = Settings{}.max_bytes;
    bool checkpoints = Settings{}.checkpoints;
    // The session's ID; "" makes one from the time and a random number, which sorts by age.
    std::string id;
    // The system clock when empty. Tests and examples pass their own, so lines repeat.
    Clock clock;
};

// What one outermost command did, as a session hands it to its journal.
struct Call {
    std::string_view command;
    const json::Value& params;
    const Reply& reply;
    // A command that changes nothing: a Read command or a dry run.
    bool read = false;
    // world::diff_scenes of the world before and after it, or null.
    json::Value changes;
    // Project paths it wrote or removed.
    std::vector<std::string> files;
    double milliseconds = 0.0;
    // Who sent it: the MCP client's name, or "".
    std::string_view client;
};

// A moment of a session's work to look back at and go back to: a project history snapshot (every
// tracked file, the world and a frame) whose manifest has a "checkpoint" block naming the session,
// its number and the files the session's history writer wrote since the checkpoint before. Taken
// at each scene.save, each test.run that passes and each work.checkpoint.
// How many lines of each machine's log (by machine ID) a count covers.
using EntryCounts = std::map<std::string, std::int64_t, std::less<>>;

struct Checkpoint {
    std::int64_t n = 0;
    std::string time;
    // "scene.save", "test.run", "work.checkpoint" or "restore".
    std::string reason;
    std::string label;
    // The journal line it follows.
    std::int64_t line = 0;
    // Project paths the session's history writer wrote since the checkpoint before; the ones it
    // removed are in `removed`.
    std::vector<std::string> files;
    std::vector<std::string> removed;
    // Whether it holds a frame.
    bool frame = false;
    // The snapshot that holds it: 64 hex digits.
    std::string snapshot;
    // The number of each machine's last log line of the session's writes when it was taken: where
    // the next checkpoint's files begin. Kept in the manifest's block, not in to_json.
    EntryCounts entries;

    [[nodiscard]] json::Value to_json() const;
    [[nodiscard]] static std::optional<Checkpoint> from_json(const json::Value& value);
};

class Journal {
public:
    // Starts a session's journal, written from its first line on, removing the oldest sessions'
    // journals, past any live session's, until the project's take less than half of max_bytes.
    [[nodiscard]] static Result<std::unique_ptr<Journal>> open(JournalOptions options);
    // Writes what is pending and an "end" line.
    ~Journal();
    Journal(const Journal&) = delete;
    Journal& operator=(const Journal&) = delete;
    Journal(Journal&&) = delete;
    Journal& operator=(Journal&&) = delete;

    [[nodiscard]] const std::string& id() const noexcept { return id_; }
    // The journal's project path, .slash/work/<id>.jsonl.
    [[nodiscard]] std::string path() const;

    void record(const Call& call);
    // Something that changed the world outside a command, such as a hot reload.
    void record_event(std::string_view what, const json::Value& changes);
    // Writes the run of reads since the last line if the last read was over a second ago; hosts
    // call it while they wait, so a watcher sees reads soon.
    void idle();
    // Writes the run of reads since the last line.
    void flush();
    // A line of steering: {"paused": {"why"}}, {"resumed": true}, {"note": "<text>"} from the
    // people watching, or {"plan": {...}} from the agent.
    void steer(json::Value line);

    // Writes a checkpoint's journal line, which says its number, why, its label and its files,
    // and remembers its number and entries, so the next one lists nothing.
    void note_checkpoint(const Checkpoint& checkpoint);
    // The last checkpoint this journal kept, with the entries it covered; none until it keeps one.
    struct LastCheckpoint {
        std::int64_t n = 0;
        EntryCounts entries;
    };
    [[nodiscard]] const std::optional<LastCheckpoint>& last_checkpoint() const noexcept {
        return last_checkpoint_;
    }
    // Forgets it, after a checkpoint was kept for the session some other way.
    void forget_last_checkpoint() noexcept { last_checkpoint_.reset(); }
    // The number of the journal's last line.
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
    // Whether the first line, which says who started the session, is written.
    bool started_ = false;
    // The run of reads not yet written: each command's count, the failures among them.
    json::Object reads_;
    std::size_t read_count_ = 0;
    std::int64_t reads_from_ = 0;
    std::int64_t reads_until_ = 0;
    std::string reads_client_;
    std::optional<LastCheckpoint> last_checkpoint_;
};

// A session's journal as it is in the project.
struct JournalFile {
    std::string id;
    // Project paths: the rotated part first, if there is one, then the live file.
    std::vector<std::string> paths;
    std::uint64_t bytes = 0;
};

// Every journal in the project, oldest first.
[[nodiscard]] std::vector<JournalFile> list_journals(std::string_view project_root);

// The lines of a session's journal, oldest first; lines that aren't JSON are skipped.
[[nodiscard]] Result<std::vector<json::Value>> read_journal(std::string_view project_root,
                                                            std::string_view id);

// A session listed in sessions.json.
struct SessionEntry {
    std::string id;
    std::string host;
    std::int64_t pid = 0;
    // The read-only server's URL and token, or "" when it doesn't serve.
    std::string url;
    std::string token;
    // The token that lets the person's editor (slash-cli edit --attach) edit through the same
    // server, or "" when the session takes no edits from it.
    std::string edit_token;
    // The journal's project path, or "" when it keeps none.
    std::string journal;
    std::string started;

    [[nodiscard]] json::Value to_json() const;
    [[nodiscard]] static std::optional<SessionEntry> from_json(const json::Value& value);
};

// The sessions in sessions.json whose process is still running, oldest first.
[[nodiscard]] std::vector<SessionEntry> live_sessions(std::string_view project_root);
// Adds a session to sessions.json, dropping those whose process ended. Only the owner may read
// the file, since it holds tokens.
[[nodiscard]] Result<void> add_session(std::string_view project_root, const SessionEntry& entry);
[[nodiscard]] Result<void> remove_session(std::string_view project_root, std::string_view id);

// The session a watcher means: the one named, else the newest live one, else the newest
// journal. "" when there is none.
[[nodiscard]] std::string pick_session(std::string_view project_root, std::string_view id = {});

// A journal line in plain words, one line, for slash-cli watch --text and work.feed.
[[nodiscard]] std::string describe(const json::Value& line);
// A plan (work.plan) in a few words: its task, how many steps are done, its status and the next
// step.
[[nodiscard]] std::string plan_gist(const json::Value& plan);

// Reads "45s", "90m", "3h" or "2d" as milliseconds.
[[nodiscard]] Result<std::int64_t> parse_duration(std::string_view text);
// A digest's start: now less a duration, or a UTC time as a journal writes one (seconds and
// milliseconds may be left out).
[[nodiscard]] Result<std::int64_t> parse_since(std::string_view text);
// Unix milliseconds of a journal line's "time", or nullopt.
[[nodiscard]] std::optional<std::int64_t> line_time(const json::Value& line);
// A new session ID for the given Unix time in milliseconds: "yyyymmdd-hhmmss-xxxx" (UTC and four
// random hex digits), so IDs sort by age. The work journal and the project history share it.
[[nodiscard]] std::string make_session_id(std::int64_t unix_milliseconds);
// A time as a journal writes it: "2026-11-22T13:05:03.120Z".
[[nodiscard]] std::string format_time(std::int64_t unix_milliseconds);

// What the project's sessions did since a time (or one session's, when named): sessions and
// clients, commands, reads and failures, scenes and files changed, entities added, removed and
// changed, the last result of each test command, and each check's state, with "lines", the same
// in a dozen plain lines.
[[nodiscard]] json::Value digest(std::string_view project_root, std::int64_t since,
                                 std::string_view session = {});

// A session running in the project: one of sessions.json's live ones and each session with a
// scene open in the history's open-scene files, one item per session ID.
struct RunningSession {
    std::string session;
    // Who is using it (the open scene's client), or "".
    std::string client;
    // The program keeping it, such as "slash-mcp", or "".
    std::string host;
    // The scene it has open: a project path, "" for an unsaved world or none.
    std::string scene;
};

// The sessions running in the project, sorted by ID, leaving out `except_session`.
[[nodiscard]] std::vector<RunningSession> running_sessions(std::string_view project_root,
                                                           std::string_view except_session = {});

// The message every command that needs checkpoints fails with when project history is off.
inline constexpr std::string_view kHistoryOffMessage =
    "project history is off; checkpoints are kept in it";

// A session's checkpoints, oldest first: the project history's snapshots whose "checkpoint" block
// names the session, listed once from the snapshots' manifests (no logs are read), with the store
// that holds them. Commands list once and pass this to checkpoint_frame and compare_checkpoints.
struct CheckpointSet {
    std::vector<Checkpoint> list;
    // The store they are in: the session's recorder's, or the project's own when read from a
    // path. Null when there is none to read.
    const history::Store* store = nullptr;
    // True when project.json turns the history off.
    bool off = false;
    std::unique_ptr<history::Store> owned;
};
// Reads from the session's recorder's store, else the project's. Fails when the store can't be
// listed.
[[nodiscard]] Result<CheckpointSet> read_checkpoints(const Session& session,
                                                     std::string_view journal_session);
// Reads from the project's store as project.json names it: no store (history off, or no folder
// yet) is an empty set.
[[nodiscard]] Result<CheckpointSet> read_checkpoints(std::string_view project_root,
                                                     std::string_view journal_session);
// The checkpoints in the project's store, or none when it is off or can't be read.
[[nodiscard]] std::vector<Checkpoint> list_checkpoints(std::string_view project_root,
                                                       std::string_view session);
// A checkpoint's frame as PNG bytes.
[[nodiscard]] Result<std::string> checkpoint_frame(const CheckpointSet& kept, std::int64_t n);
// What changed from one checkpoint to another: "files" added, removed and changed (with lines
// added and removed), and "entities" as history.diff gives them.
[[nodiscard]] Result<json::Value> compare_checkpoints(const CheckpointSet& kept, std::int64_t from,
                                                      std::int64_t to,
                                                      const world::ComponentRegistry& components);
// Puts back, as they were at checkpoint n, the files `journal_session` wrote (through history
// writers on any machine), with history.restore, after keeping the project as it is as a
// "restore" checkpoint of that session. Refuses (-32005) while another session runs and fails
// (-32001) when the session wrote nothing in the history. Returns {"restored": n, "snapshot": the
// checkpoint's snapshot, short, "kept": the new checkpoint's number, "files": history.restore's
// {"written", "removed", "paths": the first 50}, "overwritten": {"count", "paths"} (up to 50
// paths changed by someone else since the session wrote them; left out when none)}. Fails when
// the session's history is off.
[[nodiscard]] Result<json::Value>
restore_checkpoint(Session& session, std::string_view journal_session, std::int64_t n);
// Takes a checkpoint of the session as a project history snapshot, with its world and a frame of
// it drawn on the CPU, and writes its journal line. Fails when the session keeps no journal, is
// serving a watcher, is inside a batch or has no project history to keep it in
// (kHistoryOffMessage).
[[nodiscard]] Result<Checkpoint> take_checkpoint(Session& session, std::string_view reason,
                                                 std::string_view label);

// Runs a command in another live session through its watch server, as a person watching would.
// slash-cli and slash-mcp install server::call_watched with set_forwarder; engine/command can't
// reach the server module itself.
using Forwarder = std::function<Result<Reply>(const SessionEntry& entry, std::string_view command,
                                              const json::Value& params)>;
void set_forwarder(Forwarder forwarder);

// The checkpoints' frames side by side, a row of `columns` at a time, each `width` pixels wide,
// as PNG bytes, oldest first.
[[nodiscard]] Result<std::string> timeline_strip(const CheckpointSet& kept,
                                                 const std::vector<Checkpoint>& checkpoints,
                                                 std::uint32_t width, std::uint32_t columns);
// Writes one self-contained HTML page of a session's work since a time (0 for all of it): the
// plan, the digest, the tests and checks, each checkpoint's frame and what changed since the one
// before, and the feed. Returns its project path, .slash/work/reports/<session>.html.
[[nodiscard]] Result<std::string> write_report(std::string_view project_root,
                                               std::string_view session, std::int64_t since,
                                               const world::ComponentRegistry& components);

// work.feed, work.digest, work.checkpoint, work.checkpoints, work.compare, steering (work.pause,
// work.resume, work.note, work.plan) and remote viewing (work.view, work.timeline, work.report).
void register_work_commands(Registry& registry);

} // namespace slash::command::work
