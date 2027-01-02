#include "slash/asset/vfs.hpp"

#include "slash/core/log.hpp"
#include "slash/core/text.hpp"
#include "slash/platform/file.hpp"

#include <algorithm>
#include <utility>

namespace slash::asset {

namespace {

std::string normalize_prefix(std::string prefix) {
    while (!prefix.empty() && prefix.front() == '/') {
        prefix.erase(prefix.begin());
    }
    if (!prefix.empty() && prefix.back() != '/') {
        prefix.push_back('/');
    }
    return prefix;
}

std::string join_path(std::string_view base, std::string_view child) {
    std::string out(base);
    if (!out.empty() && out.back() != '/' && out.back() != '\\') {
        out.push_back('/');
    }
    out.append(child);
    return out;
}

}

Vfs::Vfs() : state_(std::make_shared<State>()) {}

void Vfs::mount(FileSource source, int priority, std::string name, std::string prefix) {
    const std::scoped_lock lock(state_->mutex);
    const std::uint64_t order = state_->next_order++;
    if (name.empty()) {
        name = "mount:" + std::to_string(order);
    }
    state_->mounts.push_back(MountEntry{
        .name = std::move(name),
        .prefix = normalize_prefix(std::move(prefix)),
        .priority = priority,
        .order = order,
        .source = std::move(source),
    });
}

void Vfs::mount_folder(std::string folder, int priority, std::string name, std::string prefix) {
    if (name.empty()) {
        name = folder;
    }
    mount(folder_source(std::move(folder)), priority, std::move(name), std::move(prefix));
}

Result<void> Vfs::mount_pak(std::string_view pak_path, int priority, const PakOpenOptions& options,
                            std::string prefix) {
    auto pak = PakReader::open_file(pak_path, options);
    if (!pak) {
        return pak.error();
    }
    mount_pak(std::move(pak).value(), priority, std::string(pak_path), std::move(prefix));
    return {};
}

void Vfs::mount_pak(const std::shared_ptr<const PakReader>& pak, int priority, std::string name,
                    std::string prefix) {
    mount(pak_source(pak), priority, std::move(name), std::move(prefix));
}

bool Vfs::unmount(std::string_view name) {
    const std::scoped_lock lock(state_->mutex);
    const auto before = state_->mounts.size();
    std::erase_if(state_->mounts, [&](const MountEntry& entry) { return entry.name == name; });
    return state_->mounts.size() != before;
}

void Vfs::clear() {
    const std::scoped_lock lock(state_->mutex);
    state_->mounts.clear();
}

std::vector<Vfs::MountInfo> Vfs::mounts() const {
    const auto ordered = snapshot_sorted(*state_);
    std::vector<MountInfo> out;
    out.reserve(ordered.size());
    for (const MountEntry& entry : ordered) {
        out.push_back(MountInfo{
            .name = entry.name,
            .prefix = entry.prefix,
            .priority = entry.priority,
            .order = entry.order,
            .source_bytes = entry.source.source_bytes,
        });
    }
    return out;
}

std::optional<std::string_view> Vfs::strip_prefix(std::string_view path,
                                                  std::string_view prefix) noexcept {
    if (prefix.empty()) {
        return path;
    }
    if (!path.starts_with(prefix) || path.size() == prefix.size()) {
        return std::nullopt;
    }
    return path.substr(prefix.size());
}

std::vector<Vfs::MountEntry> Vfs::snapshot_sorted(const State& state) {
    const std::scoped_lock lock(state.mutex);
    std::vector<MountEntry> copy = state.mounts;
    std::ranges::sort(copy, [](const MountEntry& a, const MountEntry& b) {
        if (a.priority != b.priority) {
            return a.priority > b.priority;
        }
        return a.order > b.order;
    });
    return copy;
}

std::optional<platform::FileStamp> Vfs::stamp_state(const State& state, std::string_view path) {
    for (const MountEntry& entry : snapshot_sorted(state)) {
        const auto rel = strip_prefix(path, entry.prefix);
        if (!rel || !entry.source.stamp) {
            continue;
        }
        if (const auto st = entry.source.stamp(*rel); st) {
            return st;
        }
    }
    return std::nullopt;
}

Result<std::string> Vfs::read_state(const State& state, std::string_view path) {
    std::optional<Error> last_error;
    for (const MountEntry& entry : snapshot_sorted(state)) {
        const auto rel = strip_prefix(path, entry.prefix);
        if (!rel || !entry.source.read) {
            continue;
        }
        if (entry.source.stamp && !entry.source.stamp(*rel).has_value()) {
            continue;
        }
        auto data = entry.source.read(*rel);
        if (data) {
            return data;
        }
        if (data.error().code != ErrorCode::NotFound) {
            return data.error();
        }
        last_error = data.error();
    }
    if (last_error) {
        return *last_error;
    }
    return make_error(ErrorCode::NotFound, "file not found in VFS: " + quoted(path));
}

Result<std::unique_ptr<platform::ReadStream>> Vfs::open_stream_state(const State& state,
                                                                     std::string_view path) {
    std::optional<Error> last_error;
    for (const MountEntry& entry : snapshot_sorted(state)) {
        const auto rel = strip_prefix(path, entry.prefix);
        if (!rel) {
            continue;
        }
        if (entry.source.stamp && !entry.source.stamp(*rel).has_value()) {
            continue;
        }
        if (entry.source.open) {
            auto stream = entry.source.open(*rel);
            if (stream) {
                return stream;
            }
            if (stream.error().code != ErrorCode::NotFound) {
                return stream.error();
            }
            last_error = stream.error();
            continue;
        }
        if (entry.source.read) {
            auto data = entry.source.read(*rel);
            if (data) {
                auto stream = platform::ReadStream::open_memory(std::move(data).value());
                if (!stream) {
                    return stream.error();
                }
                return std::make_unique<platform::ReadStream>(std::move(stream).value());
            }
            if (data.error().code != ErrorCode::NotFound) {
                return data.error();
            }
            last_error = data.error();
        }
    }
    if (last_error) {
        return *last_error;
    }
    return make_error(ErrorCode::NotFound, "file not found in VFS: " + quoted(path));
}

bool Vfs::exists(std::string_view path) const {
    return stamp(path).has_value();
}

std::optional<platform::FileStamp> Vfs::stamp(std::string_view path) const {
    return stamp_state(*state_, path);
}

Result<std::string> Vfs::read(std::string_view path) const {
    return read_state(*state_, path);
}

Result<std::unique_ptr<platform::ReadStream>> Vfs::open_stream(std::string_view path) const {
    return open_stream_state(*state_, path);
}

FileSource Vfs::file_source() const {
    const std::shared_ptr<State> state = state_;
    std::size_t total_bytes = 0;
    {
        const std::scoped_lock lock(state->mutex);
        for (const MountEntry& entry : state->mounts) {
            total_bytes += entry.source.source_bytes;
        }
    }
    return FileSource{
        .read = [state](std::string_view path) -> Result<std::string> {
            return read_state(*state, path);
        },
        .stamp = [state](std::string_view path) -> std::optional<FileStamp> {
            return stamp_state(*state, path);
        },
        .open = [state](std::string_view path) -> Result<std::unique_ptr<platform::ReadStream>> {
            return open_stream_state(*state, path);
        },
        .source_bytes = total_bytes,
    };
}

FileSource Vfs::mount_data_directory(std::string data_dir, const PakOpenOptions& options) {
    std::vector<std::string> base_paks;
    std::vector<std::string> patch_paks;

    if (const auto listing = platform::list_folder(data_dir); listing) {
        for (const auto& file : listing.value().files) {
            if (file.name.ends_with(".pak")) {
                base_paks.push_back(file.name);
            }
        }
    }
    const std::string patches_dir = join_path(data_dir, "patches");
    if (const auto listing = platform::list_folder(patches_dir); listing) {
        for (const auto& file : listing.value().files) {
            if (file.name.ends_with(".pak")) {
                patch_paks.push_back(file.name);
            }
        }
    }
    if (base_paks.empty() && patch_paks.empty()) {
        return folder_source(std::move(data_dir));
    }

    std::ranges::sort(base_paks);
    std::ranges::sort(patch_paks);

    Vfs vfs;
    for (const std::string& pak_name : base_paks) {
        const std::string full = join_path(data_dir, pak_name);
        if (const auto mounted = vfs.mount_pak(full, 10, options); !mounted) {
            log::warn("could not mount pak archive",
                      {{"path", full}, {"error", mounted.error().message}});
        }
    }
    vfs.mount_folder(data_dir, 50, "data");
    for (const std::string& pak_name : patch_paks) {
        const std::string full = join_path(patches_dir, pak_name);
        if (const auto mounted = vfs.mount_pak(full, 100, options); !mounted) {
            log::warn("could not mount patch pak archive",
                      {{"path", full}, {"error", mounted.error().message}});
        }
    }
    return vfs.file_source();
}

}
