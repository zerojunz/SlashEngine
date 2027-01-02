#include "slash/exporter/staging.hpp"

#include "fs_utils.hpp"

#include "slash/core/json.hpp"
#include "slash/core/sha256.hpp"
#include "slash/platform/file.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace slash::exporter {
namespace {

namespace fs = std::filesystem;

constexpr std::string_view kStageLockFile = ".stage.lock";

std::int64_t file_mtime_ns(const fs::path& path, std::error_code& ec) noexcept {
    ec.clear();
    const auto ftime = fs::last_write_time(path, ec);
    if (ec) {
        return 0;
    }
    const auto dur = std::chrono::duration_cast<std::chrono::nanoseconds>(ftime.time_since_epoch());
    return static_cast<std::int64_t>(dur.count());
}

using ManifestMap = std::map<std::string, StageManifestEntry, std::less<>>;

ManifestMap load_stage_manifest(const fs::path& manifest_path) {
    ManifestMap out;
    const auto text = platform::read_file(manifest_path.string());
    if (!text) {
        return out;
    }
    const auto parsed = json::parse(text.value());
    if (!parsed || !parsed.value().is_object()) {
        return out;
    }
    const json::Value* files = parsed.value().find("files");
    if (files == nullptr || !files->is_object()) {
        return out;
    }
    for (const auto& [rel, entry_val] : files->as_object()) {
        if (!detail::is_safe_relative_path(rel) || !entry_val.is_object()) {
            continue;
        }
        const std::optional<std::uint64_t> size = detail::read_json_u64(entry_val.find("size"));
        const std::optional<std::int64_t> mtime = detail::read_json_i64(entry_val.find("mtime_ns"));
        const json::Value* hash = entry_val.find("sha256");
        if (!size.has_value() || !mtime.has_value() || hash == nullptr || !hash->is_string() ||
            !detail::is_valid_sha256_hex(hash->as_string())) {
            continue;
        }
        out.emplace(rel, StageManifestEntry{
                             .size_bytes = *size, .mtime_ns = *mtime, .sha256 = hash->as_string()});
    }
    return out;
}

Result<void> save_stage_manifest(const fs::path& manifest_path, const ManifestMap& entries) {
    json::Value files_obj = json::Object{};
    for (const auto& [rel, entry] : entries) {
        json::Value e = json::Object{};
        e["size"] = entry.size_bytes;
        e["mtime_ns"] = entry.mtime_ns;
        e["sha256"] = entry.sha256;
        files_obj[rel] = std::move(e);
    }
    json::Value doc = json::Object{};
    doc["version"] = static_cast<std::int64_t>(1);
    doc["files"] = std::move(files_obj);

    const std::string text = json::write(doc, json::Style::Pretty) + "\n";
    return detail::atomic_write_bytes(manifest_path, text);
}

void remove_empty_parents(const fs::path& staging_root, fs::path dir) noexcept {
    while (!dir.empty() && dir != staging_root) {
        std::error_code ec;
        if (!fs::is_empty(dir, ec) || ec) {
            break;
        }
        fs::remove(dir, ec);
        if (ec) {
            break;
        }
        dir = dir.parent_path();
    }
}

}

Result<IncrementalStageStats>
stage_files_incremental(const fs::path& source_root, const fs::path& staging_root,
                        const std::vector<std::string>& relative_files, jobs::Pool* pool) {
    std::error_code ec;
    fs::create_directories(staging_root, ec);
    if (ec) {
        return make_error(ErrorCode::PlatformFailure, "failed to create staging root " +
                                                          staging_root.string() + ": " +
                                                          ec.message());
    }

    auto lock = platform::lock_file((staging_root / std::string(kStageLockFile)).string());
    if (!lock) {
        return lock.error();
    }

    std::vector<std::string> sorted_files = relative_files;
    std::ranges::sort(sorted_files);
    sorted_files.erase(std::unique(sorted_files.begin(), sorted_files.end()), sorted_files.end());
    for (const std::string& rel : sorted_files) {
        if (!detail::is_contained_without_symlinks(source_root, rel) ||
            !detail::is_contained_without_symlinks(staging_root, rel)) {
            return make_error(ErrorCode::InvalidArgument,
                              "unsafe or symlinked staging relative path: " + rel);
        }
    }

    const fs::path manifest_path = staging_root / std::string(kStageManifestFile);
    const ManifestMap previous = load_stage_manifest(manifest_path);

    struct WorkItem {
        std::string rel;
        StageManifestEntry entry;
        bool copied = false;
        std::size_t bytes_copied = 0;
        ErrorCode error_code = ErrorCode::Unknown;
        std::string error;
    };

    std::vector<WorkItem> items(sorted_files.size());
    std::set<fs::path> parent_dirs;
    for (std::size_t i = 0; i < sorted_files.size(); ++i) {
        items[i].rel = sorted_files[i];
        const fs::path parent = (staging_root / sorted_files[i]).parent_path();
        if (!parent.empty()) {
            parent_dirs.insert(parent);
        }
    }
    for (const fs::path& dir : parent_dirs) {
        std::error_code dir_ec;
        fs::create_directories(dir, dir_ec);
        if (dir_ec) {
            return make_error(ErrorCode::PlatformFailure, "failed to create staging directory " +
                                                              dir.string() + ": " +
                                                              dir_ec.message());
        }
    }

    auto process_one = [&](std::size_t idx) {
        WorkItem& item = items[idx];
        const fs::path src = source_root / item.rel;
        const fs::path dst = staging_root / item.rel;

        std::error_code stat_ec;
        const fs::file_status src_st = fs::symlink_status(src, stat_ec);
        if (stat_ec || !fs::exists(src_st)) {
            item.error_code = ErrorCode::NotFound;
            item.error = "source file not found " + item.rel;
            return;
        }
        if (fs::is_symlink(src_st) || !fs::is_regular_file(src_st)) {
            item.error_code = ErrorCode::InvalidArgument;
            item.error = "source path is not a regular file " + item.rel;
            return;
        }
        const auto sz = fs::file_size(src, stat_ec);
        if (stat_ec) {
            item.error_code = ErrorCode::PlatformFailure;
            item.error = "could not stat source file " + item.rel + ": " + stat_ec.message();
            return;
        }
        const std::int64_t mtime = file_mtime_ns(src, stat_ec);
        if (stat_ec) {
            item.error_code = ErrorCode::PlatformFailure;
            item.error = "could not read mtime for " + item.rel + ": " + stat_ec.message();
            return;
        }

        const auto prev_it = previous.find(item.rel);
        std::error_code dst_ec;
        const fs::file_status dst_st = fs::symlink_status(dst, dst_ec);
        const bool dst_exists = !dst_ec && !fs::is_symlink(dst_st) && fs::is_regular_file(dst_st);
        if (prev_it != previous.end() && dst_exists && prev_it->second.size_bytes == sz &&
            prev_it->second.mtime_ns == mtime) {
            const auto dst_sz = fs::file_size(dst, dst_ec);
            if (!dst_ec && dst_sz == sz) {
                item.entry = prev_it->second;
                item.copied = false;
                return;
            }
        }

        const auto bytes = platform::read_file(src.string());
        if (!bytes) {
            item.error_code = bytes.error().code;
            item.error = "could not read source file " + item.rel + ": " + bytes.error().message;
            return;
        }
        const std::string digest = sha256_hex(bytes.value());
        if (prev_it != previous.end() && dst_exists && prev_it->second.sha256 == digest) {
            const auto dst_sz = fs::file_size(dst, dst_ec);
            if (!dst_ec && dst_sz == sz) {
                item.entry = {.size_bytes = sz, .mtime_ns = mtime, .sha256 = digest};
                item.copied = false;
                return;
            }
        }

        if (const auto wrote = detail::atomic_write_bytes(dst, bytes.value()); !wrote) {
            item.error_code = wrote.error().code;
            item.error = "could not write staged file " + item.rel + ": " + wrote.error().message;
            return;
        }
        item.entry = {.size_bytes = sz, .mtime_ns = mtime, .sha256 = digest};
        item.copied = true;
        item.bytes_copied = bytes.value().size();
    };

    if (pool != nullptr && pool->thread_count() > 0 && items.size() > 1U) {
        pool->parallel_for(items.size(), process_one);
    } else {
        for (std::size_t i = 0; i < items.size(); ++i) {
            process_one(i);
        }
    }

    IncrementalStageStats stats;
    ManifestMap next_manifest;
    for (const WorkItem& item : items) {
        if (!item.error.empty()) {
            return make_error(item.error_code, item.error);
        }
        next_manifest.emplace(item.rel, item.entry);
        if (item.copied) {
            ++stats.copied;
            stats.bytes_copied += item.bytes_copied;
        } else {
            ++stats.skipped;
        }
    }

    const std::set<std::string, std::less<>> wanted(sorted_files.begin(), sorted_files.end());
    for (const auto& [old_rel, unused] : previous) {
        (void)unused;
        if (!wanted.contains(old_rel) &&
            detail::is_contained_without_symlinks(staging_root, old_rel)) {
            const fs::path stale = staging_root / old_rel;
            std::error_code rm_ec;
            if (fs::remove(stale, rm_ec) && !rm_ec) {
                ++stats.pruned;
                remove_empty_parents(staging_root, stale.parent_path());
            }
        }
    }

    if (const auto saved = save_stage_manifest(manifest_path, next_manifest); !saved) {
        return saved.error();
    }
    return stats;
}

}
