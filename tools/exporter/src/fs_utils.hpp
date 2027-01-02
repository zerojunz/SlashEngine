#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/platform/file.hpp"

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace slash::exporter::detail {

inline std::uint64_t current_pid() noexcept {
#if defined(_WIN32)
    return static_cast<std::uint64_t>(_getpid());
#else
    return static_cast<std::uint64_t>(getpid());
#endif
}

inline std::atomic<std::uint64_t>& temp_file_seq() noexcept {
    static std::atomic<std::uint64_t> seq{1};
    return seq;
}

inline bool is_safe_relative_path(std::string_view rel) noexcept {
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

inline bool is_valid_sha256_hex(std::string_view hex) noexcept {
    if (hex.size() != 64U) {
        return false;
    }
    for (const char c : hex) {
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        if (!ok) {
            return false;
        }
    }
    return true;
}

inline bool is_contained_without_symlinks(const std::filesystem::path& root,
                                          std::string_view rel) noexcept {
    if (!is_safe_relative_path(rel)) {
        return false;
    }
    namespace fs = std::filesystem;
    std::filesystem::path current = root;
    std::size_t pos = 0;
    while (pos < rel.size()) {
        const std::size_t slash = rel.find_first_of("/\\", pos);
        const std::size_t end = slash == std::string_view::npos ? rel.size() : slash;
        const std::string_view seg = rel.substr(pos, end - pos);
        current /= std::string(seg);
        std::error_code ec;
        const fs::file_status st = fs::symlink_status(current, ec);
        if (ec) {
            if (ec != std::errc::no_such_file_or_directory) {
                return false;
            }
        } else if (fs::is_symlink(st)) {
            return false;
        }
        if (slash == std::string_view::npos) {
            break;
        }
        pos = slash + 1U;
    }
    return true;
}

inline Result<void> atomic_write_bytes(const std::filesystem::path& target,
                                       std::string_view content) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!target.parent_path().empty()) {
        fs::create_directories(target.parent_path(), ec);
        if (ec) {
            return make_error(ErrorCode::PlatformFailure, "failed to create directory for " +
                                                              target.string() + ": " +
                                                              ec.message());
        }
    }
    const std::uint64_t pid = current_pid();
    const std::uint64_t seq = temp_file_seq().fetch_add(1U, std::memory_order_relaxed);
    const fs::path tmp = target.parent_path() / (target.filename().string() + ".tmp." +
                                                 std::to_string(pid) + "." + std::to_string(seq));
    if (const auto wrote = platform::write_file(tmp.string(), content); !wrote) {
        std::error_code rm_ec;
        fs::remove(tmp, rm_ec);
        return wrote.error();
    }
    if (const auto moved = platform::rename_file(tmp.string(), target.string()); !moved) {
        std::error_code rm_ec;
        fs::remove(tmp, rm_ec);
        return moved.error();
    }
    return {};
}

inline std::optional<std::uint64_t> read_json_u64(const json::Value* v) noexcept {
    if (v == nullptr || !v->is_number()) {
        return std::nullopt;
    }
    if (v->is_int()) {
        const std::int64_t raw = v->as_int();
        return raw >= 0 ? std::optional<std::uint64_t>(static_cast<std::uint64_t>(raw))
                        : std::nullopt;
    }
    const double d = v->as_double();
    if (!std::isfinite(d) || d < 0.0 || d > 9007199254740992.0 || std::trunc(d) != d) {
        return std::nullopt;
    }
    return static_cast<std::uint64_t>(d);
}

inline std::optional<std::int64_t> read_json_i64(const json::Value* v) noexcept {
    if (v == nullptr || !v->is_number()) {
        return std::nullopt;
    }
    if (v->is_int()) {
        return v->as_int();
    }
    const double d = v->as_double();
    if (!std::isfinite(d) || std::abs(d) > 9007199254740992.0 || std::trunc(d) != d) {
        return std::nullopt;
    }
    return static_cast<std::int64_t>(d);
}

}
