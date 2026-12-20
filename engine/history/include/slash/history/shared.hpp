#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/history/merge.hpp"
#include "slash/history/settings.hpp"
#include "slash/history/store.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::history {

using CausalView = std::map<std::string, std::int64_t>;

struct LastSet {
    std::string id;
    std::string writer;
    std::int64_t n = 0;
    std::string time;
    CausalView view;
    bool deleted = false;
    std::string object;

    bool operator==(const LastSet&) const = default;
};

struct SharedConflict {
    std::string id;
    std::string kind;
    std::string path;
    std::string scene;
    std::string entity;
    std::string component;
    std::string pointer;
    std::string at;
    json::Value base;
    json::Value mine;
    json::Value theirs;
    std::string base_object;
    std::string mine_object;
    std::string theirs_object;
    std::string mine_entry;
    std::string theirs_entry;
    std::string mine_writer;
    std::string theirs_writer;
    std::int64_t mine_n = 0;
    std::int64_t theirs_n = 0;
    std::string mine_client;
    std::string theirs_client;
    std::string mine_machine;
    std::string theirs_machine;
    CausalView mine_view;
    CausalView theirs_view;

    bool operator==(const SharedConflict&) const = default;
};

struct SupersededResolution {
    std::string conflict;
    std::string winner_entry;
    std::string winner_writer;
    std::string winner_time;
    std::string loser_entry;
    std::string loser_writer;
    std::string loser_time;

    bool operator==(const SupersededResolution&) const = default;
};

struct SharedState {
    std::map<std::string, std::int64_t> applied;
    std::map<std::string, LastSet> last_set;
    std::map<std::string, LastSet> resolved;
    std::vector<SharedConflict> conflicts;
    std::vector<SupersededResolution> superseded;

    bool operator==(const SharedState&) const = default;
};

struct ApplyOptions {
    bool blocking_lock = true;
    std::string own_writer;
    std::string local_machine;
    std::vector<std::string> ignore_prefixes;
    std::string store_dir_rel;
};

struct AppliedSceneEdit {
    std::string path;
    std::string before_bytes;
    std::string after_bytes;
    bool existed_before = false;
    bool deleted = false;
    std::string entry_id;
    std::string entry_writer;
    std::int64_t entry_n = 0;
    std::string entry_client;
    std::string entry_machine;
    CausalView entry_view;
};

struct ApplyReport {
    int applied_entries = 0;
    bool lock_busy = false;
    std::vector<std::string> files_changed;
    std::vector<AppliedSceneEdit> scenes_changed;
    std::vector<SharedConflict> new_conflicts;
    std::vector<SupersededResolution> superseded;
    std::vector<std::string> warnings;
};

struct CausalEntry {
    Writer writer;
    std::int64_t n = 0;
    std::string id;
    std::string time;
    std::string client;
    std::string machine_name;
    CausalView view;
    json::Value body;
};

[[nodiscard]] std::string shared_state_path(const std::string& project_root);
[[nodiscard]] Result<SharedState> load_shared_state(const std::string& path,
                                                    bool* recovered = nullptr);
[[nodiscard]] Result<void> save_shared_state(const std::string& path, const SharedState& state);

[[nodiscard]] std::string conflict_id(std::string_view kind, std::string_view path,
                                      std::string_view scene, std::string_view entity,
                                      std::string_view component, std::string_view pointer,
                                      std::string_view at, std::string_view side_a_entry,
                                      std::string_view side_b_entry);

[[nodiscard]] Result<std::vector<CausalEntry>> causal_entries(const Store& store);
[[nodiscard]] std::vector<CausalEntry> causal_entries(const Store::Logs& logs);

[[nodiscard]] bool covers(const CausalView& view, const std::string& writer_key, std::int64_t n);
[[nodiscard]] bool covers(const CausalView& view, const LastSet& last);

struct ConflictMatch {
    const SharedConflict* found = nullptr;
    std::vector<const SharedConflict*> matches;
    bool ambiguous = false;
    std::string message;
};

struct ResolveChoice {
    enum class Mode : std::uint8_t { Mine, Theirs, Value };
    Mode mode = Mode::Mine;
    json::Value value;
    std::string error_path = "/take";
};

struct ResolvePlan {
    std::string path;
    bool remove_file = false;
    std::string content_bytes;
    std::optional<std::string> before_bytes;
    std::optional<std::string> after_hash;
    CausalView seen_override;
    std::vector<std::string> resolves_ids;
};

[[nodiscard]] ConflictMatch find_conflict(const SharedState& state, std::string_view query);
[[nodiscard]] Result<json::Value> apply_resolution_to_json(const json::Value& scene_doc,
                                                           const SharedConflict& conflict,
                                                           const ResolveChoice& choice,
                                                           const Store& store);
[[nodiscard]] Result<ResolvePlan> plan_resolution(const std::string& project_root,
                                                  const Store& store,
                                                  const SharedConflict& conflict,
                                                  const ResolveChoice& choice);
[[nodiscard]] Result<void> finish_resolution(const std::string& project_root,
                                             const Settings& settings,
                                             const SharedConflict& conflict,
                                             const LastSet& resolution_last_set,
                                             const std::optional<std::string>& before_bytes,
                                             const std::optional<std::string>& after_bytes);

struct OpenSceneConflictInput {
    std::string scene_path;
    AppliedSceneEdit edit;
    std::string local_bytes;
    std::vector<MergeConflict> conflicts;
    std::string mine_entry;
    std::string mine_writer;
    std::int64_t mine_n = 0;
    std::string mine_client;
    std::string mine_machine;
    CausalView mine_view;
};

[[nodiscard]] Result<std::vector<SharedConflict>>
record_open_scene_conflicts(const std::string& project_root, const Settings& settings,
                            const OpenSceneConflictInput& input);

[[nodiscard]] Result<ApplyReport> apply_shared(const std::string& project_root, const Store& store,
                                               const Settings& settings,
                                               const ApplyOptions& options = {});

struct FileRebuildResult {
    std::string path;
    bool deleted = false;
    bool dry_run = false;
    std::size_t bytes = 0;
    std::string hash;
    std::vector<SharedConflict> conflicts;
};

[[nodiscard]] Result<FileRebuildResult> resolve_file_from_history(const std::string& project_root,
                                                                  const Store& store,
                                                                  const Settings& settings,
                                                                  std::string_view rel_path,
                                                                  bool dry_run = false);

struct CompactResult {
    std::int64_t removed_objects = 0;
    std::int64_t freed_bytes = 0;
    std::int64_t kept_objects = 0;
    bool dry_run = false;
};

[[nodiscard]] Result<CompactResult> compact_store(const std::string& project_root,
                                                  const Store& store, const Settings& settings,
                                                  std::int64_t before_epoch_ms,
                                                  bool dry_run = false);

}
