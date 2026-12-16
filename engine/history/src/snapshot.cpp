#include "slash/history/snapshot.hpp"

#include "paths.hpp"

#include "slash/core/log.hpp"
#include "slash/core/sha256.hpp"
#include "slash/core/text.hpp"
#include "slash/core/time.hpp"
#include "slash/platform/file.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <set>
#include <utility>

namespace slash::history {
namespace {

using detail::join_path;

bool is_hex(std::string_view text) {
    return !text.empty() && std::ranges::all_of(text, [](char c) {
        return std::isxdigit(static_cast<unsigned char>(c)) != 0;
    });
}

// True when the manifest keeps its file list in an object: a count over what is kept inline and
// "files" as {"$object": hash}. A project file named "$object" in a small snapshot is just a file.
bool stored_file_list(const json::Value& manifest) {
    const json::Value* count = manifest.find("count");
    if (count == nullptr || !count->is_int() ||
        count->as_int() <= static_cast<std::int64_t>(kInlineSnapshotFiles)) {
        return false;
    }
    const json::Value* files = manifest.find("files");
    if (files == nullptr || !files->is_object() || files->as_object().size() != 1) {
        return false;
    }
    const json::Value* object = files->find("$object");
    return object != nullptr && object->is_string();
}

std::size_t files_count(const json::Value& manifest) {
    if (const json::Value* count = manifest.find("count"); count != nullptr && count->is_int()) {
        return static_cast<std::size_t>(std::max<std::int64_t>(0, count->as_int()));
    }
    const json::Value* files = manifest.find("files");
    return files != nullptr && files->is_object() ? files->as_object().size() : 0;
}

SnapshotInfo info_of(const json::Value& manifest) {
    SnapshotInfo info;
    info.id = json::string_at(manifest, "id");
    info.label = json::string_at(manifest, "label");
    info.time = json::string_at(manifest, "time");
    info.writer = json::string_at(manifest, "writer");
    info.client = json::string_at(manifest, "client");
    info.files = files_count(manifest);
    if (const json::Value* world = manifest.find("world"); world != nullptr && world->is_object()) {
        info.scene = json::string_at(*world, "scene");
        const json::Value* unsaved = world->find("unsaved");
        info.unsaved = unsaved != nullptr && unsaved->is_bool() && unsaved->as_bool();
    }
    const json::Value* frame = manifest.find("frame");
    info.frame = frame != nullptr && frame->is_object();
    if (const json::Value* checkpoint = manifest.find("checkpoint"); checkpoint != nullptr) {
        info.checkpoint = *checkpoint;
    }
    return info;
}

// Adds the worlds the logs say were dropped, once each (the newest).
Result<void> add_dropped_worlds(const Store& store, std::vector<SnapshotInfo>& out) {
    auto writers = store.writers();
    if (!writers) {
        return writers.error();
    }
    for (const Writer& writer : writers.value()) {
        auto lines = store.read_log(writer);
        if (!lines) {
            return lines.error();
        }
        for (const json::Value& line : lines.value()) {
            const json::Value* dropped = line.is_object() ? line.find("dropped") : nullptr;
            if (dropped == nullptr || !dropped->is_object()) {
                continue;
            }
            const json::Value* world = dropped->find("world");
            const std::string hash =
                world != nullptr && world->is_object() ? json::string_at(*world, "$object") : "";
            if (hash.empty()) {
                continue;
            }
            SnapshotInfo info;
            info.id = hash;
            info.dropped = true;
            info.time = json::string_at(line, "time");
            info.writer = writer.key();
            info.client = json::string_at(line, "client");
            info.scene = json::string_at(*dropped, "scene");
            info.unsaved = true;
            info.label = "dropped: " + (info.scene->empty() ? "unsaved world" : *info.scene);
            // The same world dropped twice is one entry, the newest.
            const auto earlier = std::ranges::find_if(
                out, [&](const SnapshotInfo& other) { return other.dropped && other.id == hash; });
            if (earlier != out.end()) {
                if (earlier->time >= info.time) {
                    continue;
                }
                *earlier = std::move(info);
            } else {
                out.push_back(std::move(info));
            }
        }
    }
    return {};
}

} // namespace

Result<std::vector<SnapshotInfo>> list_snapshots(const Store& store, bool dropped_worlds) {
    auto manifests = store.snapshots();
    if (!manifests) {
        return manifests.error();
    }
    std::vector<SnapshotInfo> out;
    for (const json::Value& manifest : manifests.value()) {
        if (manifest.is_object()) {
            out.push_back(info_of(manifest));
        }
    }
    if (dropped_worlds) {
        if (auto added = add_dropped_worlds(store, out); !added) {
            return added.error();
        }
    }
    std::ranges::sort(out, [](const SnapshotInfo& a, const SnapshotInfo& b) {
        if (a.time != b.time) {
            return a.time > b.time;
        }
        return a.id < b.id;
    });
    return out;
}

SnapshotMatch find_snapshot(const std::vector<SnapshotInfo>& snapshots, std::string_view name) {
    SnapshotMatch match;
    // IDs are lower-case hex, so hex typed in capitals finds them; labels are compared as given.
    std::string lowered(name);
    const bool hex = is_hex(name);
    if (hex) {
        std::ranges::transform(lowered, lowered.begin(), [](char c) {
            return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        });
    }
    for (const SnapshotInfo& info : snapshots) {
        if (info.id == (hex ? std::string_view(lowered) : name)) {
            match.found = &info;
            return match;
        }
    }
    if (name.size() >= 4 && name.size() <= 64 && hex) {
        std::vector<const SnapshotInfo*> matches;
        for (const SnapshotInfo& info : snapshots) {
            if (info.id.starts_with(lowered)) {
                matches.push_back(&info);
            }
        }
        if (matches.size() == 1) {
            match.found = matches.front();
            return match;
        }
        if (matches.size() > 1) {
            if (matches.size() > 5) {
                matches.resize(5);
            }
            match.candidates = std::move(matches);
            return match;
        }
    }
    // Newest first, so the first exact label is the newest.
    for (const SnapshotInfo& info : snapshots) {
        if (info.label == name) {
            match.found = &info;
            return match;
        }
    }
    std::vector<std::string_view> labels;
    labels.reserve(snapshots.size());
    for (const SnapshotInfo& info : snapshots) {
        labels.emplace_back(info.label);
    }
    match.suggestion = std::string(closest_match(name, labels));
    return match;
}

Result<json::Value> load_snapshot(const Store& store, const SnapshotInfo& info) {
    if (info.dropped) {
        json::Object world;
        world["scene"] = info.scene.value_or("");
        world["unsaved"] = true;
        world["object"] = info.id;
        json::Object manifest;
        manifest["id"] = info.id;
        manifest["label"] = info.label;
        manifest["time"] = info.time;
        manifest["client"] = info.client;
        manifest["files"] = json::Object{};
        manifest["count"] = static_cast<std::int64_t>(0);
        manifest["world"] = json::Value(std::move(world));
        manifest["frame"] = json::Value();
        manifest["dropped"] = true;
        return json::Value(std::move(manifest));
    }
    const std::string path = join_path(join_path(store.dir(), "snapshots"), info.id + ".json");
    auto text = platform::read_file(path);
    if (!text) {
        return text.error();
    }
    auto parsed = json::parse(text.value());
    if (!parsed) {
        return make_error(ErrorCode::InvalidArgument,
                          "the snapshot " + info.id + " is damaged: " + parsed.error().message);
    }
    json::Value manifest = std::move(parsed).value();
    if (stored_file_list(manifest)) {
        const std::string object = json::string_at(*manifest.find("files"), "$object");
        auto bytes = store.get(object);
        if (!bytes) {
            return make_error(ErrorCode::NotFound,
                              "the snapshot " + info.id +
                                  " lacks its file list: " + bytes.error().message);
        }
        auto list = json::parse(bytes.value());
        if (!list || !list.value().is_object()) {
            return make_error(ErrorCode::InvalidArgument,
                              "the snapshot " + info.id + " has a damaged file list");
        }
        manifest.as_object()["files"] = std::move(list).value();
    }
    return manifest;
}

std::string restore_path_problem(std::string_view path) {
    if (path.empty()) {
        return "the path is empty";
    }
    if (path.front() == '/' || path.front() == '\\' ||
        (path.size() >= 2 && path[1] == ':' &&
         std::isalpha(static_cast<unsigned char>(path[0])) != 0)) {
        return "the path is absolute; give it relative to the project";
    }
    if (path.back() == '/') {
        path.remove_suffix(1);
    }
    std::size_t start = 0;
    bool first = true;
    while (start <= path.size()) {
        std::size_t end = path.find_first_of("/\\", start);
        if (end == std::string_view::npos) {
            end = path.size();
        }
        const std::string_view segment = path.substr(start, end - start);
        if (segment == "..") {
            return "the path has a \"..\" segment; it must stay inside the project";
        }
        if (first && segment.size() == 6 &&
            std::ranges::equal(segment, std::string_view(".slash"), [](char a, char b) {
                return std::tolower(static_cast<unsigned char>(a)) == b;
            })) {
            return "the path is under .slash/, which holds the engine's own state";
        }
        // Windows drops a trailing '.' or space from a name, so ".slash./x" would reach .slash/.
        if (segment.size() > 1 && (segment.back() == '.' || segment.back() == ' ')) {
            return R"(a name in the path ends in "." or a space, which Windows drops)";
        }
        first = false;
        start = end + 1;
    }
    if (!slash::is_project_path(path)) {
        return R"(the path must be relative, with "/" between names and no empty or "." segments)";
    }
    return {};
}

Result<RestorePlan> plan_restore(
    const Store& store, const json::Value& manifest,
    const std::map<std::string, std::string, std::less<>>& now_hashes,
    const std::vector<std::string>& paths,
    const std::function<Result<std::optional<std::string>>(const std::string& path)>& read_now,
    const std::function<bool(std::string_view path)>& ignored) {
    const json::Value* files = manifest.find("files");
    if (files == nullptr || !files->is_object() || stored_file_list(manifest)) {
        return make_error(ErrorCode::InvalidArgument,
                          "the snapshot's file list is not loaded (use load_snapshot)");
    }
    // Every entry is checked before planning, so the result doesn't depend on `paths`.
    for (const auto& [path, hash] : files->as_object()) {
        if (!hash.is_string()) {
            return make_error(ErrorCode::InvalidArgument,
                              "the snapshot's entry for " + path + " is damaged");
        }
        if (const std::string problem = restore_path_problem(path); !problem.empty()) {
            std::string message = "the snapshot lists a path it can't restore: ";
            message += path;
            message += " (";
            message += problem;
            message += ')';
            return make_error(ErrorCode::InvalidArgument, message);
        }
    }
    std::vector<std::string> limits;
    for (const std::string& path : paths) {
        std::string limit = path;
        while (!limit.empty() && limit.back() == '/') {
            limit.pop_back();
        }
        limits.push_back(std::move(limit));
    }
    const auto selected = [&](const std::string& path) {
        if (limits.empty()) {
            return true;
        }
        return std::ranges::any_of(limits, [&](const std::string& limit) {
            return path == limit || (path.size() > limit.size() && path.starts_with(limit) &&
                                     path[limit.size()] == '/');
        });
    };
    std::set<std::string, std::less<>> all;
    for (const auto& [path, hash] : files->as_object()) {
        all.insert(path);
    }
    for (const auto& [path, hash] : now_hashes) {
        all.insert(path);
    }
    RestorePlan plan;
    for (const std::string& path : all) {
        if (!selected(path) || (ignored && ignored(path))) {
            continue;
        }
        const json::Value* wanted = files->find(path);
        const auto now = now_hashes.find(path);
        const bool wanted_here = wanted != nullptr;
        if (wanted_here && now != now_hashes.end() && now->second == wanted->as_string()) {
            continue;
        }
        FileEdit edit;
        edit.path = path;
        // The file as it is now, even where the recorder tracks nothing (an ignored or
        // unreadable path), so undoing the restore puts its bytes back.
        auto current = read_now(path);
        if (!current) {
            return current.error();
        }
        edit.before = std::move(current).value();
        if (wanted_here) {
            auto bytes = store.get(wanted->as_string());
            if (!bytes) {
                return make_error(ErrorCode::NotFound, "the snapshot's version of " + path +
                                                           " is missing from the history store: " +
                                                           bytes.error().message);
            }
            edit.after = std::move(bytes).value();
        }
        if (edit.before == edit.after) {
            continue;
        }
        plan.files.push_back(std::move(edit));
    }
    return plan;
}

namespace {

// The snapshot's world, frame and files as objects, counting the ones newly stored.
Result<std::string> put_counted(Store& store, std::string_view bytes, std::size_t& stored) {
    const std::string hash = sha256_hex(bytes);
    if (!store.has(hash)) {
        ++stored;
    }
    return store.put(bytes);
}

} // namespace

Result<std::map<std::string, std::string, std::less<>>>
Recorder::hashes_from(const FileIndex& index, bool store, std::size_t* stored) {
    auto files = tracked_files();
    if (!files) {
        return files.error();
    }
    std::map<std::string, std::string, std::less<>> hashes;
    std::size_t count = 0;
    for (const std::string& path : files.value()) {
        const std::string full = project_path(path);
        const auto stamp = platform::file_stamp(full);
        if (!stamp) {
            continue; // gone since it was listed
        }
        const auto indexed = index.files().find(path);
        if (indexed != index.files().end() && indexed->second.modified == stamp->modified &&
            indexed->second.size == stamp->size) {
            hashes[path] = indexed->second.hash;
            continue;
        }
        auto bytes = platform::read_file(full);
        if (!bytes) {
            return make_error(bytes.error().code, "the project history could not read " + path +
                                                      ": " + bytes.error().message);
        }
        if (store) {
            auto hash = put_counted(store_, bytes.value(), count);
            if (!hash) {
                return hash.error();
            }
            hashes[path] = std::move(hash).value();
        } else {
            hashes[path] = sha256_hex(bytes.value());
        }
    }
    if (stored != nullptr) {
        *stored += count;
    }
    return hashes;
}

Result<std::map<std::string, std::string, std::less<>>>
Recorder::tracked_hashes(bool store, std::size_t* stored) {
    auto lock = platform::lock_file(join_path(state_dir(), "index.lock"));
    if (!lock) {
        return lock.error();
    }
    auto index = load_index();
    if (!index) {
        return index.error();
    }
    return hashes_from(index.value(), store, stored);
}

Result<SnapshotResult> Recorder::snapshot(const SnapshotInput& input) {
    if (paused_) {
        return make_error(ErrorCode::InvalidArgument,
                          "snapshots wait until the game stops playing");
    }
    // The keys snapshot() writes itself; "extra" adds others, such as "checkpoint". Checked
    // before anything is written, so a refused snapshot leaves no entry, object or manifest.
    static constexpr std::array<std::string_view, 9> kReservedKeys = {
        "id", "label", "time", "writer", "client", "files", "count", "world", "frame"};
    if (!input.extra.is_null()) {
        if (!input.extra.is_object()) {
            return make_error(ErrorCode::InvalidArgument,
                              "a snapshot's extra fields must be an object");
        }
        for (const auto& [key, value] : input.extra.as_object()) {
            if (std::ranges::find(kReservedKeys, key) != kReservedKeys.end()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "a snapshot's extra fields cannot set \"" + key + "\"");
            }
        }
    }
    SnapshotResult result;
    // The index lock is held from the look for outside edits to the end, and a snapshot waits
    // for it where a command's scan doesn't, so what the snapshot keeps is explained by entries:
    // outside edits land as their own entry first (the objects it stored count as this
    // snapshot's), and no other session records or scans in between.
    last_scan_ms_ = now();
    auto lock = platform::lock_file(join_path(state_dir(), "index.lock"));
    if (!lock) {
        return lock.error();
    }
    auto loaded = load_index();
    if (!loaded) {
        return loaded.error();
    }
    FileIndex index = std::move(loaded).value();
    auto scanned = scan_locked(index, &result.stored);
    if (!scanned) {
        return scanned.error();
    }
    auto hashes = hashes_from(index, true, &result.stored);
    if (!hashes) {
        return hashes.error();
    }

    json::Object manifest;
    manifest["label"] = input.label;
    manifest["time"] = slash::format_utc_time(now());
    manifest["writer"] = options_.writer.key();
    manifest["client"] = input.client;
    json::Object files;
    for (const auto& [path, hash] : hashes.value()) {
        files[path] = hash;
    }
    const std::size_t file_count = files.size();
    if (file_count > kInlineSnapshotFiles) {
        const std::string list = json::write(json::Value(std::move(files)), json::Style::Compact);
        auto object = put_counted(store_, list, result.stored);
        if (!object) {
            return object.error();
        }
        json::Object reference;
        reference["$object"] = std::move(object).value();
        manifest["files"] = json::Value(std::move(reference));
    } else {
        manifest["files"] = json::Value(std::move(files));
    }
    manifest["count"] = static_cast<std::int64_t>(file_count);
    if (input.world.has_value()) {
        auto object = put_counted(store_, json::write(input.world->content, json::Style::Compact),
                                  result.stored);
        if (!object) {
            return object.error();
        }
        json::Object world;
        world["scene"] = input.world->scene;
        world["unsaved"] = input.world->unsaved;
        world["object"] = std::move(object).value();
        manifest["world"] = json::Value(std::move(world));
    } else {
        manifest["world"] = json::Value();
    }
    if (input.frame.has_value()) {
        auto object = put_counted(store_, input.frame->png, result.stored);
        if (!object) {
            return object.error();
        }
        json::Object frame;
        frame["object"] = std::move(object).value();
        frame["width"] = static_cast<std::int64_t>(input.frame->width);
        frame["height"] = static_cast<std::int64_t>(input.frame->height);
        manifest["frame"] = json::Value(std::move(frame));
    } else {
        manifest["frame"] = json::Value();
    }
    if (input.extra.is_object()) {
        for (const auto& [key, value] : input.extra.as_object()) {
            manifest[key] = value;
        }
    }
    const std::string id = sha256_hex(json::write(json::Value(manifest), json::Style::Compact));
    manifest["id"] = id;
    json::Value value(std::move(manifest));
    if (auto put = store_.put_snapshot(id, value); !put) {
        return put.error();
    }
    close_change();
    result.id = id;
    result.manifest = std::move(value);
    result.files = file_count;
    return result;
}

} // namespace slash::history
