#include "slash/exporter/staging.hpp"

#include "slash/core/json.hpp"
#include "slash/core/sha256.hpp"
#include "slash/platform/file.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace slash::exporter {
namespace {

namespace fs = std::filesystem;

std::atomic<std::uint64_t> g_stage_tmp_seq{1};

bool is_safe_relative(std::string_view rel) noexcept {
    if (rel.empty() || rel.front() == '/' || rel.front() == '\\') {
        return false;
    }
    if (rel.size() >= 2U && rel[1] == ':') {
        return false;
    }
    std::size_t pos = 0;
    while (pos < rel.size()) {
        const std::size_t slash = rel.find_first_of("/\\", pos);
        const std::size_t end = slash == std::string_view::npos ? rel.size() : slash;
        const std::string_view seg = rel.substr(pos, end - pos);
        if (seg.empty() || seg == "." || seg == "..") {
            return false;
        }
        if (slash == std::string_view::npos) {
            break;
        }
        pos = slash + 1U;
    }
    return true;
}

std::int64_t file_mtime_ns(const fs::path& path, std::error_code& ec) noexcept {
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
    auto text = platform::read_file(manifest_path.string());
    if (!text) {
        return out;
    }
    auto parsed = json::parse(text.value());
    if (!parsed || !parsed.value().is_object()) {
        return out;
    }
    const json::Value* files = parsed.value().find("files");
    if (files == nullptr || !files->is_object()) {
        return out;
    }
    for (const auto& [rel, entry_val] : files->as_object()) {
        if (!is_safe_relative(rel) || !entry_val.is_object()) {
            continue;
        }
        const json::Value* size = entry_val.find("size");
        const json::Value* mtime = entry_val.find("mtime_ns");
        const json::Value* hash = entry_val.find("sha256");
        if (size == nullptr || !size->is_number() || size->as_double() < 0.0 ||
            !std::isfinite(size->as_double()) || mtime == nullptr || !mtime->is_number() ||
            !std::isfinite(mtime->as_double()) || hash == nullptr || !hash->is_string()) {
            continue;
        }
        out.emplace(rel,
                    StageManifestEntry{.size_bytes = static_cast<std::uint64_t>(size->as_double()),
                                       .mtime_ns = static_cast<std::int64_t>(mtime->as_double()),
                                       .sha256 = hash->as_string()});
    }
    return out;
}

Result<void> save_stage_manifest(const fs::path& manifest_path, const ManifestMap& entries) {
    json::Value files_obj = json::Object{};
    for (const auto& [rel, entry] : entries) {
        json::Value e = json::Object{};
        e["size"] = static_cast<std::int64_t>(entry.size_bytes);
        e["mtime_ns"] = entry.mtime_ns;
        e["sha256"] = entry.sha256;
        files_obj[rel] = std::move(e);
    }
    json::Value doc = json::Object{};
    doc["version"] = static_cast<std::int64_t>(1);
    doc["files"] = std::move(files_obj);

    const std::string text = json::write(doc, json::Style::Pretty) + "\n";
    const std::uint64_t seq = g_stage_tmp_seq.fetch_add(1U, std::memory_order_relaxed);
    const fs::path tmp = manifest_path.parent_path() /
                         (manifest_path.filename().string() + ".tmp." + std::to_string(seq));
    if (auto wrote = platform::write_file(tmp.string(), text); !wrote) {
        return wrote.error();
    }
    if (auto moved = platform::rename_file(tmp.string(), manifest_path.string()); !moved) {
        std::error_code rm_ec;
        fs::remove(tmp, rm_ec);
        return moved.error();
    }
    return {};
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

    std::vector<std::string> sorted_files = relative_files;
    std::ranges::sort(sorted_files);
    sorted_files.erase(std::unique(sorted_files.begin(), sorted_files.end()), sorted_files.end());
    for (const std::string& rel : sorted_files) {
        if (!is_safe_relative(rel)) {
            return make_error(ErrorCode::InvalidArgument, "unsafe staging relative path: " + rel);
        }
    }

    const fs::path manifest_path = staging_root / std::string(kStageManifestFile);
    const ManifestMap previous = load_stage_manifest(manifest_path);

    const std::set<std::string, std::less<>> wanted(sorted_files.begin(), sorted_files.end());
    IncrementalStageStats stats;
    for (const auto& [old_rel, unused] : previous) {
        (void)unused;
        if (!wanted.contains(old_rel)) {
            std::error_code rm_ec;
            if (fs::remove(staging_root / old_rel, rm_ec)) {
                ++stats.pruned;
            }
        }
    }

    struct WorkItem {
        std::string rel;
        StageManifestEntry entry;
        bool copied = false;
        std::size_t bytes_copied = 0;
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
        const auto sz = fs::file_size(src, stat_ec);
        if (stat_ec) {
            item.error = "could not stat source file " + item.rel + ": " + stat_ec.message();
            return;
        }
        const std::int64_t mtime = file_mtime_ns(src, stat_ec);
        if (stat_ec) {
            item.error = "could not read mtime for " + item.rel + ": " + stat_ec.message();
            return;
        }

        const auto prev_it = previous.find(item.rel);
        std::error_code dst_ec;
        const bool dst_exists = fs::is_regular_file(dst, dst_ec) && !dst_ec;
        if (prev_it != previous.end() && dst_exists && prev_it->second.size_bytes == sz &&
            prev_it->second.mtime_ns == mtime) {
            const auto dst_sz = fs::file_size(dst, dst_ec);
            if (!dst_ec && dst_sz == sz) {
                item.entry = prev_it->second;
                item.copied = false;
                return;
            }
        }

        auto bytes = platform::read_file(src.string());
        if (!bytes) {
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

        if (auto wrote = platform::write_file(dst.string(), bytes.value()); !wrote) {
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

    ManifestMap next_manifest;
    for (const WorkItem& item : items) {
        if (!item.error.empty()) {
            return make_error(ErrorCode::PlatformFailure, item.error);
        }
        next_manifest.emplace(item.rel, item.entry);
        if (item.copied) {
            ++stats.copied;
            stats.bytes_copied += item.bytes_copied;
        } else {
            ++stats.skipped;
        }
    }

    if (auto saved = save_stage_manifest(manifest_path, next_manifest); !saved) {
        return saved.error();
    }
    return stats;
}

}
