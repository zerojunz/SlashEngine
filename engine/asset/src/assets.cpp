#include "slash/asset/assets.hpp"

#include "slash/core/json.hpp"
#include "slash/core/text.hpp"

#include <algorithm>
#include <entt/entity/registry.hpp>
#include <utility>

namespace slash::asset {
bool is_made_path(std::string_view path) noexcept {
    if (!path.starts_with(kMadePrefix) || path.size() == kMadePrefix.size()) {
        return false;
    }
    return std::ranges::all_of(path.substr(kMadePrefix.size()), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '_' || c == '-' || c == '.' || c == '/';
    });
}

FileSource folder_source(std::string folder) {
    if (!folder.empty() && folder.back() != '/' && folder.back() != '\\') {
        folder += '/';
    }
    const std::size_t folder_bytes = folder.capacity() + sizeof(std::string);
    return {
        .read =
            [folder](std::string_view path) {
                return platform::read_file(folder + std::string(path));
            },
        .stamp =
            [folder](std::string_view path) {
                return platform::file_stamp(folder + std::string(path));
            },
        .open = [folder](std::string_view path) -> Result<std::unique_ptr<platform::ReadStream>> {
            if (!is_project_path(path)) {
                return make_error(ErrorCode::InvalidArgument,
                                  "asset paths are relative to the project folder and separated by "
                                  "'/', with no \".\" or \"..\" parts; got " +
                                      quoted(path));
            }
            if (!platform::reserved_device_name(path).empty()) {
                return platform::reserved_device_error(path);
            }
            auto stream = platform::ReadStream::open(folder + std::string(path));
            if (!stream) {
                return stream.error();
            }
            return std::make_unique<platform::ReadStream>(std::move(stream).value());
        },
        .source_bytes = folder_bytes,
    };
}

Assets::Assets(FileSource source) : source_(std::move(source)) {
    add_type<json::Value>(
        "json", {".json"},
        [](std::string_view text, std::string_view /*path*/) { return json::parse(text); },
        [](const json::Value& value) { return sizeof(json::Value) + json::heap_bytes(value); });
    add_type<std::string>(
        "text", {".txt", ".csv"},
        [](std::string_view text, std::string_view /*path*/) -> Result<std::string> {
            return std::string(text);
        },
        [](const std::string& text) { return sizeof(std::string) + json::heap_bytes(text); });
}

void Assets::add_loader(std::string name, entt::id_type id, std::vector<std::string> suffixes,
                        detail::Loader load, detail::StreamLoader load_stream) {
    Type type{std::move(name), id, std::move(suffixes), std::move(load), std::move(load_stream)};
    const auto same = std::ranges::find(types_, type.name, &Type::name);
    if (same != types_.end()) {
        *same = std::move(type);
    } else {
        types_.push_back(std::move(type));
    }
}

const Assets::Type* Assets::type_for(std::string_view path, entt::id_type id) const {
    const Type* best = nullptr;
    std::size_t best_length = 0;
    bool best_asked = false;
    for (const Type& type : types_) {
        for (const std::string& suffix : type.suffixes) {
            if (!path.ends_with(suffix) || path.size() <= suffix.size()) {
                continue;
            }
            const bool asked = type.id == id;
            if (suffix.size() > best_length ||
                (suffix.size() == best_length && asked && !best_asked)) {
                best = &type;
                best_length = suffix.size();
                best_asked = asked;
            }
        }
    }
    return best;
}

const Assets::Type* Assets::type_named(std::string_view name) const {
    const auto found = std::ranges::find(types_, name, &Type::name);
    return found == types_.end() ? nullptr : &*found;
}

namespace {

std::string loaded_key(std::string_view path, std::string_view type) {
    std::string key(path);
    key += '\n';
    key += type;
    return key;
}

}

Result<detail::Loaded> Assets::run_loader(const Type& type, std::string_view text,
                                          std::string_view path) {
    loading_.emplace_back(path);
    auto loaded = type.load(text, path);
    loading_.pop_back();
    return loaded;
}

Result<detail::Loaded> Assets::run_stream_loader(const Type& type, std::string_view path) {
    loading_.emplace_back(path);
    auto loaded = type.load_stream(path, source_.open);
    if (loaded && loaded.value().retains_opener) {
        loaded.value().bytes += source_.source_bytes;
    }
    loading_.pop_back();
    return loaded;
}

std::string Assets::type_name(entt::id_type id) const {
    for (const Type& type : types_) {
        if (type.id == id) {
            return type.name;
        }
    }
    return "made";
}

Result<void> Assets::put_record(std::string_view path, entt::id_type id, detail::Value value,
                                std::size_t bytes) {
    if (!is_made_path(path)) {
        return make_error(ErrorCode::InvalidArgument,
                          "made assets are named \"made:\" and a name of letters, digits and "
                          "\"_-./\"; got " +
                              quoted(path));
    }
    auto it = made_.find(path);
    if (it != made_.end() && it->second.id == id) {
        it->second.record->value = std::move(value);
        it->second.record->bytes = bytes;
        ++it->second.record->version;
        bump_revision();
        return {};
    }
    const std::uint64_t version = it != made_.end() ? it->second.record->version + 1 : 1;
    auto record = std::make_shared<detail::Record>(detail::Record{
        .path = std::string(path),
        .type = type_name(id),
        .value = std::move(value),
        .version = version,
        .stamp = std::nullopt,
        .bytes = bytes,
    });
    made_.insert_or_assign(std::string(path), Made{std::move(record), id});
    bump_revision();
    return {};
}

bool Assets::drop(std::string_view path) {
    const auto it = made_.find(path);
    if (it == made_.end()) {
        return false;
    }
    made_.erase(it);
    bump_revision();
    return true;
}

Result<std::shared_ptr<detail::Record>> Assets::load_record(std::string_view path,
                                                            entt::id_type id) {
    if (path.starts_with(kMadePrefix)) {
        const auto it = made_.find(path);
        if (it == made_.end()) {
            return make_error(ErrorCode::NotFound,
                              std::string(kNotMadeYet) + quoted(path) +
                                  " yet: gameplay code makes it while the game runs");
        }
        if (it->second.id != id) {
            return make_error(ErrorCode::InvalidArgument, quoted(path) + " is a " +
                                                              it->second.record->type +
                                                              " asset, not the type asked for");
        }
        return it->second.record;
    }
    const std::string_view file = file_of(path);
    if (!is_project_path(file)) {
        return make_error(ErrorCode::InvalidArgument,
                          "asset paths are relative to the project folder and separated by '/', "
                          "with no \".\" or \"..\" parts; got " +
                              quoted(path));
    }
    if (file.size() != path.size() && subresource_of(path).empty()) {
        return make_error(ErrorCode::InvalidArgument, quoted(path) + " names nothing after \"::\"");
    }
    const Type* type = type_for(file, id);
    if (type == nullptr) {
        std::string known;
        for (const Type& candidate : types_) {
            for (const std::string& suffix : candidate.suffixes) {
                known += (known.empty() ? "" : ", ") + suffix;
            }
        }
        return make_error(ErrorCode::InvalidArgument,
                          "no asset type loads " + quoted(path) + "; known suffixes: " + known);
    }
    if (type->id != id) {
        return make_error(ErrorCode::InvalidArgument,
                          quoted(path) + " is a " + type->name + " asset, not the type asked for");
    }
    const std::string key = loaded_key(path, type->name);
    if (const auto it = loaded_.find(key); it != loaded_.end()) {
        if (auto record = it->second.record.lock(); record != nullptr) {
            return record;
        }
    }
    const std::optional<FileStamp> stamp = source_.stamp(file);
    if (const auto seen = seen_stamps_.find(file); seen != seen_stamps_.end()) {
        if (seen->second != stamp) {
            seen->second = stamp;
            bump_revision();
        }
    } else {
        seen_stamps_.emplace(std::string(file), stamp);
    }
    std::optional<Result<detail::Loaded>> loaded;
    if (type->load_stream && source_.open) {
        loaded = run_stream_loader(*type, path);
        if (!*loaded) {
            if (loaded->error().code == ErrorCode::NotFound && !stamp) {
                return make_error(ErrorCode::NotFound,
                                  "asset " + quoted(path) + " could not be read: no such file");
            }
            return make_error(loaded->error().code, "asset " + quoted(path) + " did not load: " +
                                                        loaded->error().message);
        }
    } else {
        auto text = source_.read(file);
        if (!text) {
            return make_error(ErrorCode::NotFound,
                              "asset " + quoted(path) +
                                  " could not be read: " + text.error().message);
        }
        loaded = run_loader(*type, text.value(), path);
        if (!*loaded) {
            return make_error(loaded->error().code, "asset " + quoted(path) + " did not load: " +
                                                        loaded->error().message);
        }
    }
    auto record = std::make_shared<detail::Record>(detail::Record{
        .path = std::string(path),
        .type = type->name,
        .value = std::move((*loaded).value().value),
        .version = 1,
        .stamp = stamp,
        .bytes = (*loaded).value().bytes,
    });
    if (const auto it = loaded_.find(key); it != loaded_.end()) {
        if (it->second.retained_after_error) {
            bump_revision();
        }
        it->second = LoadedEntry{.record = record};
    } else {
        loaded_.emplace(key, LoadedEntry{.record = record});
    }
    return record;
}

std::optional<FileStamp> Assets::stamp(std::string_view path) const {
    if (!source_.stamp || !is_project_path(path)) {
        return std::nullopt;
    }
    return source_.stamp(path);
}

Result<std::unique_ptr<platform::ReadStream>> Assets::open_stream(std::string_view path) const {
    const std::string_view file = file_of(path);
    if (!is_project_path(file)) {
        return make_error(ErrorCode::InvalidArgument,
                          "asset paths are relative to the project folder and separated by '/', "
                          "with no \".\" or \"..\" parts; got " +
                              quoted(path));
    }
    if (!source_.open) {
        return make_error(ErrorCode::NotFound,
                          "this asset source does not support streaming " + quoted(path));
    }
    return source_.open(file);
}

Result<std::string> Assets::read(std::string_view path, std::string_view type) {
    if (!is_project_path(path)) {
        return make_error(ErrorCode::InvalidArgument,
                          "file paths are relative to the project folder and separated by '/', "
                          "with no \".\" or \"..\" parts; got " +
                              quoted(path));
    }
    const std::optional<FileStamp> stamp = source_.stamp(path);
    if (const auto seen = seen_stamps_.find(path); seen != seen_stamps_.end()) {
        if (seen->second != stamp) {
            seen->second = stamp;
            bump_revision();
        }
    } else {
        seen_stamps_.emplace(std::string(path), stamp);
    }
    auto text = source_.read(path);
    if (!text) {
        return text;
    }
    auto it = watched_.find(path);
    if (it == watched_.end()) {
        Watched watched;
        watched.type = std::string(type);
        watched.stamp = stamp;
        it = watched_.emplace(std::string(path), std::move(watched)).first;
    }
    if (!loading_.empty() && loading_.back() != path) {
        it->second.readers.insert(loading_.back());
    }
    return text;
}

std::vector<Assets::Change> Assets::poll() {
    std::vector<Change> changes;
    bool bumped = false;
    for (auto& [path, prev_stamp] : seen_stamps_) {
        const std::optional<FileStamp> current = source_.stamp(path);
        if (current != prev_stamp) {
            prev_stamp = current;
            bumped = true;
        }
    }
    for (auto& [path, watched] : watched_) {
        const std::optional<FileStamp> stamp = source_.stamp(path);
        if (stamp == watched.stamp && !watched.changed) {
            continue;
        }
        watched.stamp = stamp;
        watched.changed = false;
        bumped = true;
        for (const std::string& reader : watched.readers) {
            mark_changed(reader);
        }
        changes.push_back({path, watched.type, ++watched.version,
                           stamp ? std::string() : std::string("the file is missing")});
    }
    for (auto it = loaded_.begin(); it != loaded_.end();) {
        LoadedEntry& entry = it->second;
        const std::shared_ptr<detail::Record> record = entry.record.lock();
        if (record == nullptr) {
            if (entry.retained_after_error) {
                bumped = true;
            }
            it = loaded_.erase(it);
            continue;
        }
        ++it;
        const std::string_view file = file_of(record->path);
        const std::optional<FileStamp> stamp = source_.stamp(file);
        if (stamp == record->stamp && !record->changed) {
            continue;
        }
        record->stamp = stamp;
        record->changed = false;
        bumped = true;
        Change change{record->path, record->type, record->version, {}};
        if (!stamp) {
            change.error = "the file is missing";
            entry.retained_after_error = true;
        } else if (const Type* type = type_named(record->type); type == nullptr) {
            change.error = "no asset type " + record->type + " loads it any more";
            entry.retained_after_error = true;
        } else if (type->load_stream && source_.open) {
            if (auto loaded = run_stream_loader(*type, record->path); !loaded) {
                change.error = loaded.error().message;
                entry.retained_after_error = true;
            } else {
                record->value = std::move(loaded.value().value);
                record->bytes = loaded.value().bytes;
                change.version = ++record->version;
                entry.retained_after_error = false;
            }
        } else if (auto text = source_.read(file); !text) {
            change.error = text.error().message;
            entry.retained_after_error = true;
        } else if (auto loaded = run_loader(*type, text.value(), record->path); !loaded) {
            change.error = loaded.error().message;
            entry.retained_after_error = true;
        } else {
            record->value = std::move(loaded.value().value);
            record->bytes = loaded.value().bytes;
            change.version = ++record->version;
            entry.retained_after_error = false;
        }
        changes.push_back(std::move(change));
    }
    if (bumped) {
        bump_revision();
    }
    std::ranges::sort(changes, {}, &Change::path);
    return changes;
}

void Assets::mark_changed(std::string_view path) {
    bool hit = false;
    for (const auto& [key, entry] : loaded_) {
        const std::shared_ptr<detail::Record> record = entry.record.lock();
        if (record != nullptr && (record->path == path || file_of(record->path) == path)) {
            record->changed = true;
            hit = true;
        }
    }
    if (const auto it = watched_.find(path); it != watched_.end()) {
        it->second.changed = true;
        hit = true;
    }
    if (seen_stamps_.contains(path)) {
        hit = true;
    }
    if (hit) {
        bump_revision();
    }
}

std::vector<Assets::Info> Assets::list() const {
    std::vector<Info> infos;
    for (const auto& [key, entry] : loaded_) {
        if (const std::shared_ptr<detail::Record> record = entry.record.lock(); record != nullptr) {
            infos.push_back({record->path, record->type,
                             static_cast<std::size_t>(record.use_count() - 1), record->version,
                             record->bytes});
        }
    }
    for (const auto& [path, watched] : watched_) {
        infos.push_back({path, watched.type, 0, watched.version, 0});
    }
    for (const auto& [path, made] : made_) {
        infos.push_back({path, made.record->type,
                         static_cast<std::size_t>(made.record.use_count() - 1),
                         made.record->version, made.record->bytes});
    }
    std::ranges::sort(infos, {}, &Info::path);
    return infos;
}

namespace {

struct AttachedAssets {
    Assets* assets = nullptr;
};

}

void attach(entt::registry& registry, Assets& assets) {
    registry.ctx().insert_or_assign(AttachedAssets{&assets});
}

Assets* assets_of(const entt::registry& registry) {
    const auto* attached = registry.ctx().find<AttachedAssets>();
    return attached != nullptr ? attached->assets : nullptr;
}

}
