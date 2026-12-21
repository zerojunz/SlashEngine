#include "slash/history/recorder.hpp"

#include "paths.hpp"

#include "slash/core/log.hpp"
#include "slash/core/sha256.hpp"
#include "slash/core/time.hpp"
#include "slash/history/log.hpp"
#include "slash/platform/process.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <optional>
#include <set>
#include <string_view>
#include <utility>

namespace slash::history {
namespace {

using detail::join_path;

std::int64_t system_now() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

// Days since 1970-01-01 of a civil date, after Howard Hinnant's algorithm (public domain).
std::int64_t days_from_civil(std::int64_t year, std::int64_t month, std::int64_t day) {
    year -= month <= 2 ? 1 : 0;
    const std::int64_t era = (year >= 0 ? year : year - 399) / 400;
    const std::int64_t yoe = year - (era * 400);
    const std::int64_t doy = (((153 * (month + (month > 2 ? -3 : 9))) + 2) / 5) + day - 1;
    const std::int64_t doe = (yoe * 365) + (yoe / 4) - (yoe / 100) + doy;
    return (era * 146097) + doe - 719468;
}

std::optional<std::int64_t> parse_utc_time(std::string_view text) {
    if (text.size() != 24 || text[4] != '-' || text[7] != '-' || text[10] != 'T' ||
        text[13] != ':' || text[16] != ':' || text[19] != '.' || text[23] != 'Z') {
        return std::nullopt;
    }
    const auto number = [&](std::size_t at, std::size_t length) -> std::optional<std::int64_t> {
        std::int64_t value = 0;
        for (std::size_t i = at; i < at + length; ++i) {
            if (std::isdigit(static_cast<unsigned char>(text[i])) == 0) {
                return std::nullopt;
            }
            value = (value * 10) + (text[i] - '0');
        }
        return value;
    };
    const auto year = number(0, 4);
    const auto month = number(5, 2);
    const auto day = number(8, 2);
    const auto hour = number(11, 2);
    const auto minute = number(14, 2);
    const auto second = number(17, 2);
    const auto millis = number(20, 3);
    if (!year || !month || !day || !hour || !minute || !second || !millis || *month < 1 ||
        *month > 12 || *day < 1 || *day > 31 || *hour > 23 || *minute > 59 || *second > 60) {
        return std::nullopt;
    }
    const std::int64_t seconds =
        (days_from_civil(*year, *month, *day) * 86400) + (*hour * 3600) + (*minute * 60) + *second;
    return (seconds * 1000) + *millis;
}

std::string resolve_machine_name(const RecorderOptions& options, const std::string& state_dir) {
    if (!options.machine_name.empty()) {
        const std::string clean = sanitize_machine_name(options.machine_name);
        if (!clean.empty()) {
            return clean;
        }
    }
    if (platform::exists(join_path(state_dir, "machine.json"))) {
        auto info = machine_info(state_dir);
        if (info && info.value().id == options.writer.machine) {
            return info.value().name;
        }
    }
    const std::string home = platform::slash_home();
    if (!home.empty() && platform::exists(join_path(home, "machine.json"))) {
        auto info = machine_info(home);
        if (info && info.value().id == options.writer.machine) {
            return info.value().name;
        }
    }
    return short_machine_name(options.writer.machine);
}

}

Result<std::unique_ptr<Recorder>> Recorder::open(RecorderOptions options) {
    if (options.writer.machine.empty() || options.writer.session.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "a history writer needs a machine and a session");
    }
    if (options.settings.dir.empty()) {
        options.settings.dir =
            options.settings.mode == Settings::Mode::Shared ? "history" : ".slash/history";
    }
    auto opened = Store::open(join_path(options.project_root, options.settings.dir));
    if (!opened) {
        return opened.error();
    }
    std::unique_ptr<Recorder> recorder(new Recorder(std::move(options), std::move(opened).value()));
    recorder->machine_name_ = resolve_machine_name(recorder->options_, recorder->state_dir());
    auto lines = recorder->store_.read_log(recorder->options_.writer);
    if (!lines) {
        return lines.error();
    }
    bool has_entry = false;
    std::int64_t last_change = 0;
    std::int64_t last_entry_change = 0;
    std::string last_client;
    std::int64_t last_ms = 0;
    bool parsed_time = false;
    for (const json::Value& line : lines.value()) {
        if (!line.is_object()) {
            continue;
        }
        if (const json::Value* n = line.find("n"); n != nullptr && n->is_int()) {
            recorder->next_n_ = std::max(recorder->next_n_, n->as_int());
        }
        const json::Value* id = line.find("id");
        if (id != nullptr && id->is_string() && !id->as_string().empty()) {
            has_entry = true;
            last_client = json::string_at(line, "client");
            last_entry_change = 0;
            if (const json::Value* change = line.find("change");
                change != nullptr && change->is_int()) {
                last_change = std::max(last_change, change->as_int());
                last_entry_change = change->as_int();
                recorder->client_latest_[last_client] = change->as_int();
            }
            if (const auto parsed = parse_utc_time(json::string_at(line, "time"))) {
                last_ms = *parsed;
                parsed_time = true;
            } else {
                parsed_time = false;
            }
        }
    }
    recorder->last_change_ = last_change;
    if (has_entry && parsed_time && recorder->now() - last_ms <= kChangeIdleMs &&
        last_entry_change == last_change && last_change > 0) {
        recorder->open_change_ = last_change;
        recorder->open_client_ = std::move(last_client);
        recorder->last_entry_ms_ = last_ms;
    }

    const std::string index_file = join_path(recorder->state_dir(), "index.json");
    const bool has_start = recorder->store_.has_snapshot("start");
    if (!has_start || !platform::exists(index_file)) {
        FileIndex index(recorder->state_dir());
        auto hashes = recorder->index_all(index, !has_start);
        if (!hashes) {
            return hashes.error();
        }
        auto lock = platform::lock_file(join_path(recorder->state_dir(), "index.lock"));
        if (!lock) {
            return lock.error();
        }
        if (!recorder->store_.has_snapshot("start")) {
            json::Object files;
            for (auto& [path, hash] : hashes.value()) {
                files[path] = std::move(hash);
            }
            json::Object manifest;
            manifest["id"] = "start";
            manifest["label"] = "start";
            manifest["time"] = slash::format_utc_time(recorder->now());
            manifest["writer"] = recorder->options_.writer.key();
            manifest["files"] = json::Value(std::move(files));
            manifest["world"] = json::Value();
            manifest["frame"] = json::Value();
            if (auto put = recorder->store_.put_snapshot("start", json::Value(std::move(manifest)));
                !put) {
                return put.error();
            }
        }
        if (!platform::exists(index_file)) {
            if (auto saved = index.save(); !saved) {
                return saved.error();
            }
        }
        recorder->last_scan_ms_ = recorder->now();
    }
    return recorder;
}

Recorder::~Recorder() {
    (void)platform::remove_file(open_scene_path());
}

std::string Recorder::state_dir() const {
    return join_path(options_.project_root.empty() ? std::string(".") : options_.project_root,
                     ".slash/history-state");
}

std::string Recorder::open_scene_path() const {
    return join_path(join_path(state_dir(), "open"), options_.writer.session + ".json");
}

Result<void> Recorder::set_open_scene(const std::string& scene, const std::string& client,
                                      bool unsaved) {
    if (last_open_scene_ == scene && last_open_client_ == client && last_open_unsaved_ == unsaved) {
        return {};
    }
    const std::string folder = join_path(state_dir(), "open");
    if (auto made = platform::create_directories(folder); !made) {
        return made.error();
    }
    json::Object body;
    body["client"] = client;
    body["pid"] = platform::process_id();
    body["scene"] = scene;
    body["unsaved"] = unsaved;
    const std::string text = json::write(json::Value(std::move(body)), json::Style::Compact) + "\n";
    const std::string target = open_scene_path();
    const std::string temp = join_path(folder, options_.writer.session + "." +
                                                   std::to_string(platform::process_id()) + ".tmp");
    if (auto written = platform::write_file(temp, text); !written) {
        return written.error();
    }
    if (auto renamed = platform::rename_file(temp, target); !renamed) {
        (void)platform::remove_file(temp);
        return renamed.error();
    }
    last_open_scene_ = scene;
    last_open_client_ = client;
    last_open_unsaved_ = unsaved;
    return {};
}

std::string Recorder::project_path(std::string_view path) const {
    return join_path(options_.project_root.empty() ? std::string(".") : options_.project_root,
                     path);
}

bool Recorder::ignored(std::string_view path) const {
    std::string folder(path);
    if (folder.empty() || folder.back() != '/') {
        folder += '/';
    }
    const auto under = [&](std::string_view prefix) {
        std::string normal(prefix);
        if (normal.empty()) {
            return false;
        }
        if (normal.back() != '/') {
            normal += '/';
        }
        return folder.starts_with(normal);
    };
    return std::ranges::any_of(options_.settings.ignore, under) || under(options_.settings.dir);
}

Result<std::vector<std::string>> Recorder::tracked_files() const {
    auto listed = platform::list_files(
        options_.project_root.empty() ? std::string(".") : options_.project_root,
        [this](std::string_view folder) { return !ignored(folder); });
    if (!listed) {
        return listed.error();
    }
    std::vector<std::string> out;
    out.reserve(listed.value().size());
    for (std::string& path : listed.value()) {
        if (!ignored(path)) {
            out.push_back(std::move(path));
        }
    }
    return out;
}

Result<std::map<std::string, std::string>> Recorder::index_all(FileIndex& index,
                                                               bool start_snapshot) {
    auto files = tracked_files();
    if (!files) {
        return files.error();
    }
    if (start_snapshot && files.value().size() > kAnnouncedFiles) {
        log::info("history: storing files for the start snapshot",
                  {{"files", files.value().size()}});
    }
    index = FileIndex(state_dir());
    const auto clock = index.clock();
    std::map<std::string, std::string> hashes;
    for (const std::string& path : files.value()) {
        const std::string full = project_path(path);
        const auto stamp = platform::file_stamp(full);
        if (!stamp) {
            continue;
        }
        auto bytes = platform::read_file(full);
        if (!bytes) {
            log::warn("the project history could not read a file", {{"path", path}});
            continue;
        }
        auto hash = store_.put(bytes.value());
        if (!hash) {
            return hash.error();
        }
        index.set(path, *stamp, hash.value(), clock);
        hashes[path] = std::move(hash).value();
    }
    return hashes;
}

std::int64_t Recorder::now() const {
    return options_.clock ? options_.clock() : system_now();
}

Result<json::Value> Recorder::take_seen(bool applied_only) {
    (void)applied_only;
    if (options_.settings.mode == Settings::Mode::Shared) {
        refresh_shared_state_cache();
        auto writers = store_.writers();
        if (!writers) {
            return writers.error();
        }
        json::Object seen;
        const std::string self_key = options_.writer.key();
        for (const Writer& writer : writers.value()) {
            const std::string key = writer.key();
            if (key == self_key) {
                continue;
            }
            if (writer.machine != options_.writer.machine) {
                const auto applied = shared_applied_cache_.find(key);
                if (applied != shared_applied_cache_.end() && applied->second > 0) {
                    seen[key] = applied->second;
                }
                continue;
            }
            auto last = store_.last_n(writer);
            if (!last) {
                return last.error();
            }
            if (const auto& last_n = last.value(); last_n.has_value()) {
                seen[key] = *last_n;
            }
        }
        return json::Value(std::move(seen));
    }
    const std::int64_t time = now();
    if (seen_checked_ && time >= seen_checked_ms_ && time - seen_checked_ms_ < kSeenRefreshMs) {
        return seen_;
    }
    auto writers = store_.writers();
    if (!writers) {
        return writers.error();
    }
    json::Object seen;
    std::map<std::string, SeenCache, std::less<>> listed;
    for (const Writer& writer : writers.value()) {
        const std::string key = writer.key();
        if (key == options_.writer.key()) {
            continue;
        }
        if (auto cached = seen_cache_.find(key); cached != seen_cache_.end()) {
            listed.emplace(key, cached->second);
        }
        const std::string path =
            join_path(join_path(store_.dir(), "logs/" + writer.machine), writer.session + ".jsonl");
        const auto stamp = platform::file_stamp(path);
        SeenCache& cache = listed[key];
        if (!stamp) {
            cache.stamp.reset();
            cache.n.reset();
            continue;
        }
        if (!cache.stamp.has_value() || !(*cache.stamp == *stamp)) {
            auto last = store_.last_n(writer);
            if (!last) {
                return last.error();
            }
            cache.stamp = stamp;
            cache.n = last.value();
        }
        if (cache.n.has_value()) {
            seen[key] = *cache.n;
        }
    }
    seen_cache_ = std::move(listed);
    seen_ = json::Value(std::move(seen));
    seen_checked_ = true;
    seen_checked_ms_ = time;
    return seen_;
}

Result<void> Recorder::inline_world(json::Value& root) {
    const auto inline_value = [this](json::Value& value) -> Result<void> {
        const std::string compact = json::write(value, json::Style::Compact);
        if (compact.size() <= kInlineValueBytes) {
            return {};
        }
        auto hash = store_.put(compact);
        if (!hash) {
            return hash.error();
        }
        json::Object reference;
        reference["$object"] = hash.value();
        value = json::Value(std::move(reference));
        return {};
    };

    if (json::Value* changed = root.find("changed"); changed != nullptr && changed->is_object()) {
        for (auto& [entity_id, entity] : changed->as_object()) {
            if (!entity.is_object()) {
                continue;
            }
            for (auto& [component, component_object] : entity.as_object()) {
                if (!component_object.is_object()) {
                    continue;
                }
                for (auto& [pointer, entry] : component_object.as_object()) {
                    if (!entry.is_object()) {
                        continue;
                    }
                    for (const char* side : {"before", "after"}) {
                        json::Value* value = entry.find(side);
                        if (value != nullptr) {
                            if (auto result = inline_value(*value); !result) {
                                return result.error();
                            }
                        }
                    }
                }
            }
        }
    }
    for (const char* part : {"added", "removed"}) {
        json::Value* section = root.find(part);
        if (section == nullptr || !section->is_object()) {
            continue;
        }
        for (auto& [entity_id, entity] : section->as_object()) {
            if (auto result = inline_value(entity); !result) {
                return result.error();
            }
        }
    }
    return {};
}

Result<std::string> Recorder::record_entry(const EntryInput& input,
                                           std::map<std::string, std::string>* after_hashes,
                                           bool applied_seen_only, bool* rolled_over) {
    const std::int64_t now_ms = now();
    const bool held = held_client_.has_value() && input.client == *held_client_;
    std::int64_t change_no = 0;
    bool starts_new = false;
    if (held) {
        change_no = held_change_.has_value() ? *held_change_ : last_change_ + 1;
    } else {
        starts_new = !open_change_.has_value() || input.client != open_client_ ||
                     (now_ms - last_entry_ms_ > kChangeIdleMs);
        change_no = starts_new ? last_change_ + 1 : *open_change_;
    }
    const bool did_roll_over = !held && open_change_.has_value() && starts_new;
    const std::int64_t n = next_n_ + 1;

    json::Object body;
    const std::string time_text = slash::format_utc_time(now_ms);
    body["n"] = n;
    body["time"] = time_text;
    body["client"] = input.client;
    body["change"] = change_no;
    body["command"] = input.command;
    body["params"] = input.params;
    auto seen = take_seen(applied_seen_only);
    if (!seen) {
        return seen.error();
    }
    json::Object moved;
    for (const auto& [key, last] : seen.value().as_object()) {
        const auto written = seen_written_.find(key);
        if (written == seen_written_.end() || last.as_int() > written->second) {
            moved[key] = last;
        }
    }
    const std::string self_key = options_.writer.key();
    for (const auto& [key, seq] : input.seen_override) {
        if (key == self_key || seq <= 0) {
            continue;
        }
        std::int64_t merged = seq;
        if (const json::Value* existing = seen.value().find(key);
            existing != nullptr && existing->is_int()) {
            merged = std::max(merged, existing->as_int());
        }
        if (const auto written = seen_written_.find(key); written != seen_written_.end()) {
            merged = std::max(merged, written->second);
        }
        moved[key] = merged;
    }
    if (!moved.empty()) {
        body["seen"] = json::Value(moved);
    }
    if (n == 1 && !machine_name_.empty() &&
        machine_name_ != short_machine_name(options_.writer.machine)) {
        body["machine_name"] = machine_name_;
    }
    if (!input.resolves.empty()) {
        json::Array resolves;
        resolves.reserve(input.resolves.size());
        for (const std::string& id : input.resolves) {
            resolves.emplace_back(id);
        }
        body["resolves"] = json::Value(std::move(resolves));
    }
    if (!input.world.empty()) {
        json::Value world = input.world.to_json();
        if (auto inlined = inline_world(world); !inlined) {
            return inlined.error();
        }
        body["world"] = std::move(world);
    }
    json::Object files;
    for (const FileEdit& edit : input.files) {
        if (ignored(edit.path)) {
            continue;
        }
        json::Array pair;
        if (edit.before.has_value()) {
            auto hash = store_.put(edit.before.value());
            if (!hash) {
                return hash.error();
            }
            pair.emplace_back(hash.value());
        } else {
            pair.emplace_back(nullptr);
        }
        if (edit.after.has_value()) {
            auto hash = store_.put(edit.after.value());
            if (!hash) {
                return hash.error();
            }
            if (after_hashes != nullptr) {
                (*after_hashes)[edit.path] = hash.value();
            }
            pair.emplace_back(hash.value());
        } else {
            pair.emplace_back(nullptr);
        }
        files[edit.path] = json::Value(std::move(pair));
    }
    if (!files.empty()) {
        body["files"] = json::Value(std::move(files));
    }
    if (input.draft) {
        body["draft"] = true;
    }
    if (!input.extra.is_null()) {
        if (!input.extra.is_object()) {
            return make_error(ErrorCode::InvalidArgument,
                              "an entry's extra fields must be an object");
        }
        for (const auto& [key, value] : input.extra.as_object()) {
            if (key == "id") {
                return make_error(ErrorCode::InvalidArgument,
                                  "an entry's extra fields cannot set \"id\"");
            }
            body[key] = value;
        }
    }
    json::Value body_value(std::move(body));
    const std::string digest = sha256_hex(json::write(body_value, json::Style::Compact));
    json::Object line = body_value.as_object();
    line["id"] = digest;
    auto appended = store_.append(options_.writer, json::Value(std::move(line)));
    if (!appended) {
        return appended.error();
    }
    for (const auto& [key, last] : moved) {
        const auto written = seen_written_.find(key);
        if (written == seen_written_.end() || last.as_int() > written->second) {
            seen_written_[key] = last.as_int();
        }
    }
    next_n_ = n;
    last_change_ = std::max(last_change_, change_no);
    if (held) {
        held_change_ = change_no;
    }
    open_change_ = change_no;
    open_client_ = input.client;
    client_latest_[input.client] = change_no;
    last_entry_ms_ = now_ms;
    RecordedEntry recorded;
    recorded.id = digest;
    recorded.n = n;
    recorded.time = time_text;
    for (const auto& [key, seq] : seen_written_) {
        recorded.view[key] = seq;
    }
    recorded.view[self_key] = n;
    last_recorded_ = std::move(recorded);
    if (rolled_over != nullptr) {
        *rolled_over = did_roll_over;
    }
    return digest;
}

Result<std::string> Recorder::record(const EntryInput& input) {
    if (paused_) {
        return std::string{};
    }
    const bool any_file = std::ranges::any_of(
        input.files, [this](const FileEdit& edit) { return !ignored(edit.path); });
    if (!any_file && !input.files.empty() && input.world.empty()) {
        return std::string{};
    }
    bool rolled_over = false;
    if (!any_file) {
        auto recorded = record_entry(input, nullptr, false, &rolled_over);
        if (recorded && rolled_over) {
            push_remote_background();
        }
        return recorded;
    }
    Result<std::string> recorded = std::string{};
    {
        auto lock = platform::lock_file(join_path(state_dir(), "index.lock"));
        if (!lock) {
            return lock.error();
        }
        std::map<std::string, std::string> after_hashes;
        recorded = record_entry(input, &after_hashes, false, &rolled_over);
        if (recorded) {
            update_index(input.files, after_hashes);
        }
    }
    if (recorded && rolled_over) {
        push_remote_background();
    }
    return recorded;
}

Result<FileIndex> Recorder::load_index() {
    std::string problem = "the file index is missing";
    if (platform::exists(join_path(state_dir(), "index.json"))) {
        auto loaded = FileIndex::load(state_dir());
        if (loaded) {
            return loaded;
        }
        problem = loaded.error().message;
    }
    log::warn("the project history's file index was unreadable and is made again; edits made "
              "outside the engine since the last look are not recorded",
              {{"detail", problem}});
    FileIndex index(state_dir());
    auto hashes = index_all(index);
    if (!hashes) {
        return hashes.error();
    }
    if (auto saved = index.save(); !saved) {
        return saved.error();
    }
    return index;
}

void Recorder::update_index(const std::vector<FileEdit>& edits,
                            const std::map<std::string, std::string>& after_hashes) {
    auto index = load_index();
    if (!index) {
        log::warn("the project history could not update its file index",
                  {{"detail", index.error().message}});
        return;
    }
    const auto clock = index.value().clock();
    for (const FileEdit& edit : edits) {
        if (ignored(edit.path)) {
            continue;
        }
        const auto hash = after_hashes.find(edit.path);
        if (!edit.after.has_value() || hash == after_hashes.end()) {
            index.value().files().erase(edit.path);
            continue;
        }
        const auto stamp = platform::file_stamp(project_path(edit.path));
        if (!stamp) {
            index.value().files().erase(edit.path);
            continue;
        }
        bool same = stamp->size == edit.after->size();
        if (same) {
            auto bytes = platform::read_file(project_path(edit.path));
            same = bytes && sha256_hex(bytes.value()) == hash->second;
        }
        index.value().set(edit.path, *stamp, hash->second, same ? clock : std::nullopt);
    }
    if (auto saved = index.value().save(); !saved) {
        log::warn("the project history could not save its file index",
                  {{"detail", saved.error().message}});
    }
}

Result<std::vector<std::string>> Recorder::scan_outside() {
    last_scan_ms_ = now();
    if (paused_) {
        return std::vector<std::string>{};
    }
    bool rolled_over = false;
    Result<std::vector<std::string>> result = std::vector<std::string>{};
    {
        auto tried = platform::try_lock_file(join_path(state_dir(), "index.lock"));
        if (!tried) {
            return tried.error();
        }
        if (!tried.value().has_value()) {
            return std::vector<std::string>{};
        }
        auto loaded = load_index();
        if (!loaded) {
            return loaded.error();
        }
        FileIndex index = std::move(loaded).value();
        result = scan_locked(index, nullptr, &rolled_over);
    }
    if (result && rolled_over) {
        push_remote_background();
    }
    return result;
}

Result<std::vector<std::string>> Recorder::scan_locked(FileIndex& index, std::size_t* new_objects,
                                                       bool* rolled_over) {
    auto listed = tracked_files();
    if (!listed) {
        return listed.error();
    }
    const std::set<std::string, std::less<>> present(listed.value().begin(), listed.value().end());
    const auto clock = index.clock();
    std::vector<FileEdit> edits;
    bool dirty = false;
    const auto stored = [&](const std::string& hash) -> std::optional<std::string> {
        auto bytes = store_.get(hash);
        if (!bytes) {
            log::warn("the project history lacks an earlier version of a file",
                      {{"hash", hash}, {"detail", bytes.error().message}});
            return std::nullopt;
        }
        return std::move(bytes).value();
    };
    for (const std::string& path : listed.value()) {
        const std::string full = project_path(path);
        const auto stamp = platform::file_stamp(full);
        if (!stamp) {
            continue;
        }
        const auto indexed = index.files().find(path);
        if (indexed != index.files().end() && indexed->second.modified == stamp->modified &&
            indexed->second.size == stamp->size) {
            continue;
        }
        auto bytes = platform::read_file(full);
        if (!bytes) {
            log::warn("the project history could not read a file", {{"path", path}});
            continue;
        }
        const std::string hash = sha256_hex(bytes.value());
        if (indexed != index.files().end() && indexed->second.hash == hash) {
            dirty = index.set(path, *stamp, hash, clock) || dirty;
            continue;
        }
        std::optional<std::string> before;
        if (indexed != index.files().end()) {
            before = stored(indexed->second.hash);
        }
        edits.push_back({path, std::move(before), std::move(bytes).value()});
        index.set(path, *stamp, hash, clock);
        dirty = true;
    }
    for (auto it = index.files().begin(); it != index.files().end();) {
        if (present.contains(it->first)) {
            ++it;
            continue;
        }
        if (!ignored(it->first)) {
            edits.push_back({it->first, stored(it->second.hash), std::nullopt});
        }
        it = index.files().erase(it);
        dirty = true;
    }
    std::vector<std::string> paths;
    if (!edits.empty()) {
        EntryInput input;
        input.client = "outside";
        input.command = "outside";
        input.files = std::move(edits);
        if (new_objects != nullptr) {
            std::set<std::string, std::less<>> fresh;
            for (const FileEdit& edit : input.files) {
                if (edit.after.has_value()) {
                    const std::string hash = sha256_hex(*edit.after);
                    if (!store_.has(hash)) {
                        fresh.insert(hash);
                    }
                }
            }
            *new_objects += fresh.size();
        }
        auto recorded = record_entry(input, nullptr, true, rolled_over);
        if (!recorded) {
            return recorded.error();
        }
        for (const FileEdit& edit : input.files) {
            paths.push_back(edit.path);
        }
    }
    if (dirty) {
        if (auto saved = index.save(); !saved) {
            return saved.error();
        }
    }
    return paths;
}

Result<std::vector<std::string>> Recorder::maybe_scan() {
    const std::int64_t time = now();
    if (last_scan_ms_.has_value() && time >= *last_scan_ms_ &&
        time - *last_scan_ms_ < kScanIntervalMs) {
        return std::vector<std::string>{};
    }
    return scan_outside();
}

void Recorder::close_change() noexcept {
    const bool had_open = open_change_.has_value();
    open_change_.reset();
    open_client_.clear();
    last_entry_ms_ = 0;
    if (had_open && has_remote() && !paused_) {
        push_remote_background();
    }
}

namespace {

json::Value label_line(std::int64_t change, const std::string& text, std::int64_t now_ms,
                       const std::string& client) {
    json::Object label_object;
    label_object["change"] = change;
    label_object["text"] = text;
    json::Object line;
    line["label"] = json::Value(std::move(label_object));
    line["time"] = slash::format_utc_time(now_ms);
    line["client"] = client;
    return {std::move(line)};
}

}

Result<std::int64_t> Recorder::label_client(const std::string& text, std::string_view client) {
    const auto found = client_latest_.find(client);
    if (found == client_latest_.end()) {
        return make_error(ErrorCode::InvalidArgument,
                          "no history change of " + std::string(client) + " to label");
    }
    const std::int64_t change = found->second;
    if (paused_) {
        return change;
    }
    auto appended =
        store_.append(options_.writer, label_line(change, text, now(), std::string(client)));
    if (!appended) {
        return appended.error();
    }
    return change;
}

void Recorder::hold(std::string client) {
    held_client_ = std::move(client);
    held_change_.reset();
}

void Recorder::release() noexcept {
    held_client_.reset();
    held_change_.reset();
}

void Recorder::keep_lock(platform::FileLock lock) {
    kept_locks_.push_back(std::move(lock));
}

void Recorder::invalidate_seen_cache() noexcept {
    seen_checked_ = false;
    seen_checked_ms_ = 0;
    seen_cache_.clear();
    shared_state_checked_ = false;
}

void Recorder::invalidate_shared_state_cache() noexcept {
    shared_state_checked_ = false;
}

Result<ApplyReport> Recorder::apply_shared(bool blocking_lock) {
    last_shared_sync_ms_ = now();
    if (paused_ || options_.settings.mode != Settings::Mode::Shared) {
        return ApplyReport{};
    }
    ApplyOptions apply_options;
    apply_options.blocking_lock = blocking_lock;
    apply_options.own_writer = options_.writer.key();
    apply_options.local_machine = options_.writer.machine;
    apply_options.ignore_prefixes = options_.settings.ignore;
    apply_options.store_dir_rel = options_.settings.dir;
    auto applied =
        history::apply_shared(options_.project_root, store_, options_.settings, apply_options);
    if (applied && !applied.value().lock_busy) {
        shared_state_checked_ = false;
        if (applied.value().applied_entries > 0) {
            invalidate_seen_cache();
        }
    }
    return applied;
}

Result<ApplyReport> Recorder::maybe_apply_shared(bool blocking_lock, bool force,
                                                 bool allow_network) {
    if (paused_ || options_.settings.mode != Settings::Mode::Shared) {
        return ApplyReport{};
    }
    const std::int64_t time = now();
    if (!force && last_shared_sync_ms_.has_value() && time >= *last_shared_sync_ms_ &&
        time - *last_shared_sync_ms_ < kScanIntervalMs) {
        return ApplyReport{};
    }
    if (has_remote()) {
        pull_remote_background(allow_network);
    }
    auto change_log = read_change_log(store_);
    if (!change_log) {
        return change_log.error();
    }
    refresh_shared_state_cache();
    if (!has_remote_waiting(*change_log.value())) {
        last_shared_sync_ms_ = time;
        return ApplyReport{};
    }
    return apply_shared(blocking_lock);
}

namespace {

bool is_http_remote(std::string_view server) noexcept {
    return server.starts_with("http://") || server.starts_with("https://");
}

std::int64_t remote_failure_cooldown_ms(int streak) noexcept {
    if (streak <= 0) {
        return 0;
    }
    if (streak == 1) {
        return 15'000;
    }
    if (streak == 2) {
        return 30'000;
    }
    return 60'000;
}

}

bool Recorder::has_remote() const noexcept {
    return options_.settings.mode == Settings::Mode::Shared && !options_.settings.server.empty();
}

RemoteStatus Recorder::remote_status() const {
    return RemoteStatus{
        .remote = has_remote() ? options_.settings.server : std::string{},
        .error = last_remote_error_,
        .last_sync = last_sync_time_,
    };
}

bool Recorder::remote_in_cooldown() const noexcept {
    if (remote_failure_streak_ <= 0) {
        return false;
    }
    const std::int64_t time = now();
    const std::int64_t cooldown_ms = remote_failure_cooldown_ms(remote_failure_streak_);
    return time >= last_remote_failure_ms_ && time - last_remote_failure_ms_ < cooldown_ms;
}

void Recorder::note_remote_failure() noexcept {
    if (remote_failure_streak_ < 3) {
        ++remote_failure_streak_;
    }
    last_remote_failure_ms_ = now();
}

Result<SyncReport> Recorder::sync_remote(bool push, bool pull, bool allow_network,
                                         int timeout_seconds, int max_retries) {
    if (!has_remote()) {
        return make_error(ErrorCode::InvalidArgument, "no remote history server is configured");
    }
    RemoteOptions opts = options_.remote_options;
    opts.project_root = options_.project_root;
    opts.local_store_dir = store_.dir();
    opts.allow_network = allow_network;
    opts.timeout_seconds = timeout_seconds > 0 ? timeout_seconds : 30;
    if (max_retries >= 0) {
        opts.max_retries = max_retries;
    }
    auto remote = open_remote(options_.settings, opts);
    if (!remote) {
        if (allow_network || !is_http_remote(options_.settings.server)) {
            last_remote_error_ = remote.error().message;
            note_remote_failure();
        }
        return remote.error();
    }
    if (remote.value() == nullptr) {
        return make_error(ErrorCode::InvalidArgument, "no remote history server is configured");
    }
    const SyncOptions sync_opts{
        .push = push,
        .pull = pull,
        .own_writer = options_.writer,
        .pull_lock_path = join_path(state_dir(), "remote.lock"),
    };
    auto report = sync_with_remote(store_, *remote.value(), sync_opts);
    if (!report) {
        last_remote_error_ = report.error().message;
        note_remote_failure();
        return report.error();
    }
    remote_failure_streak_ = 0;
    last_remote_failure_ms_ = 0;
    last_remote_error_.clear();
    last_sync_time_ = slash::format_utc_time(now());
    if (report.value().pulled_lines > 0) {
        invalidate_seen_cache();
    }
    return report;
}

void Recorder::push_remote_background() noexcept {
    if (!has_remote() || paused_) {
        return;
    }
    if (is_http_remote(options_.settings.server) && !options_.remote_options.allow_network) {
        return;
    }
    if (remote_in_cooldown()) {
        return;
    }
    const int bg_timeout = options_.remote_options.timeout_seconds > 0
                               ? std::min(options_.remote_options.timeout_seconds, 3)
                               : 3;
    const std::string previous_error = last_remote_error_;
    auto res = sync_remote(true, false, options_.remote_options.allow_network, bg_timeout, 0);
    if (!res && res.error().message != previous_error) {
        log::warn("the project history could not push to the remote server",
                  {{"remote", options_.settings.server}, {"detail", res.error().message}});
    }
}

void Recorder::pull_remote_background(bool allow_network) noexcept {
    if (!has_remote() || paused_) {
        return;
    }
    const bool net_allowed = allow_network && options_.remote_options.allow_network;
    if (is_http_remote(options_.settings.server) && !net_allowed) {
        return;
    }
    if (remote_in_cooldown()) {
        return;
    }
    const int bg_timeout = options_.remote_options.timeout_seconds > 0
                               ? std::min(options_.remote_options.timeout_seconds, 3)
                               : 3;
    const std::string previous_error = last_remote_error_;
    auto res = sync_remote(false, true, net_allowed, bg_timeout, 0);
    if (!res && res.error().message != previous_error) {
        log::warn("the project history could not pull from the remote server",
                  {{"remote", options_.settings.server}, {"detail", res.error().message}});
    }
}

void Recorder::refresh_shared_state_cache() const {
    const std::string state_file = shared_state_path(options_.project_root);
    const std::optional<platform::FileStamp> stamp = platform::file_stamp(state_file);
    if (!shared_state_checked_ || !(stamp == shared_state_stamp_)) {
        if (stamp.has_value()) {
            auto loaded = load_shared_state(state_file);
            if (loaded) {
                shared_applied_cache_ = std::move(loaded.value().applied);
                shared_open_conflicts_cache_ =
                    static_cast<std::int64_t>(loaded.value().conflicts.size());
            } else {
                shared_applied_cache_.clear();
                shared_open_conflicts_cache_ = 0;
            }
        } else {
            shared_applied_cache_.clear();
            shared_open_conflicts_cache_ = 0;
        }
        shared_state_stamp_ = stamp;
        shared_state_checked_ = true;
    }
}

bool Recorder::has_remote_waiting(const ChangeLog& change_log) const {
    const std::string self_key = options_.writer.key();
    return std::ranges::any_of(change_log.last_n, [&](const auto& item) {
        const auto& [writer_key, max_n] = item;
        if (writer_key == self_key) {
            return false;
        }
        const std::size_t slash = writer_key.find('/');
        const std::string_view machine = slash == std::string::npos
                                             ? std::string_view(writer_key)
                                             : std::string_view(writer_key).substr(0, slash);
        if (machine == options_.writer.machine) {
            return false;
        }
        const auto found = shared_applied_cache_.find(writer_key);
        const std::int64_t applied_n = found == shared_applied_cache_.end() ? 0 : found->second;
        return max_n > applied_n;
    });
}

SharedStatus Recorder::shared_status(const ChangeLog& change_log) const {
    SharedStatus out;
    if (options_.settings.mode != Settings::Mode::Shared) {
        return out;
    }
    refresh_shared_state_cache();
    out.open_conflicts = shared_open_conflicts_cache_;

    const std::string self_key = options_.writer.key();
    std::map<std::string, std::int64_t> waiting_writers;
    for (const auto& [writer_key, max_n] : change_log.last_n) {
        if (writer_key == self_key) {
            continue;
        }
        const std::size_t slash = writer_key.find('/');
        const std::string_view machine = slash == std::string::npos
                                             ? std::string_view(writer_key)
                                             : std::string_view(writer_key).substr(0, slash);
        if (machine == options_.writer.machine) {
            continue;
        }
        const auto found = shared_applied_cache_.find(writer_key);
        const std::int64_t applied_n = found == shared_applied_cache_.end() ? 0 : found->second;
        if (max_n > applied_n) {
            waiting_writers.emplace(writer_key, applied_n);
        }
    }
    if (!waiting_writers.empty()) {
        for (const Change& change : change_log.changes) {
            const auto found = waiting_writers.find(change.writer.key());
            if (found == waiting_writers.end()) {
                continue;
            }
            for (const Entry& entry : change.entries) {
                const json::Value* n = entry.line.find("n");
                if (n != nullptr && n->is_int() && n->as_int() > found->second) {
                    ++out.teammates_waiting;
                }
            }
        }
    }
    return out;
}

void Recorder::pause() noexcept {
    paused_ = true;
}

void Recorder::resume() noexcept {
    paused_ = false;
}

Result<void> Recorder::dropped(const std::string& scene, const json::Value& world,
                               const std::string& client) {
    if (paused_) {
        return {};
    }
    const std::string compact = json::write(world, json::Style::Compact);
    auto hash = store_.put(compact);
    if (!hash) {
        return hash.error();
    }
    json::Object reference;
    reference["$object"] = hash.value();
    json::Object dropped_object;
    dropped_object["scene"] = scene;
    dropped_object["world"] = json::Value(std::move(reference));
    json::Object line;
    line["dropped"] = json::Value(std::move(dropped_object));
    line["time"] = slash::format_utc_time(now());
    line["client"] = client;
    return store_.append(options_.writer, json::Value(std::move(line)));
}

Store& Recorder::store() noexcept {
    return store_;
}

const Writer& Recorder::writer() const noexcept {
    return options_.writer;
}

const RecorderOptions& Recorder::options() const noexcept {
    return options_;
}

std::optional<std::int64_t> Recorder::open_change() const noexcept {
    return open_change_;
}

}
