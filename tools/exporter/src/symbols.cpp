#include "slash/exporter/symbols.hpp"

#include "fs_utils.hpp"

#include "slash/core/json.hpp"
#include "slash/core/sha256.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/process.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace slash::exporter {
namespace {

namespace fs = std::filesystem;

bool is_safe_build_id(std::string_view id) noexcept {
    if (id.empty()) {
        return false;
    }
    for (const char c : id) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
        if (!ok) {
            return false;
        }
    }
    return id != "." && id != "..";
}

Result<std::string> hash_path_recursive(const fs::path& path) {
    std::error_code ec;
    const fs::file_status root_st = fs::symlink_status(path, ec);
    if (ec || !fs::exists(root_st)) {
        return make_error(ErrorCode::NotFound, "symbol path does not exist: " + path.string());
    }
    if (fs::is_regular_file(root_st)) {
        const auto bytes = platform::read_file(path.string());
        if (!bytes) {
            return bytes.error();
        }
        return sha256_hex(bytes.value());
    }
    if (!fs::is_directory(root_st)) {
        return make_error(ErrorCode::InvalidArgument,
                          "symbol path is neither a regular file nor directory: " + path.string());
    }
    std::vector<fs::path> files;
    ec.clear();
    auto it = fs::recursive_directory_iterator(path, ec);
    for (; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        std::error_code entry_ec;
        const fs::file_status st = it->symlink_status(entry_ec);
        if (!entry_ec && !fs::is_symlink(st) && fs::is_regular_file(st)) {
            files.push_back(it->path());
        }
    }
    if (ec) {
        return make_error(ErrorCode::PlatformFailure, "failed to enumerate symbol directory " +
                                                          path.string() + ": " + ec.message());
    }
    std::ranges::sort(files);
    std::string combined;
    for (const fs::path& file : files) {
        const auto bytes = platform::read_file(file.string());
        if (!bytes) {
            return bytes.error();
        }
        const std::string rel = file.lexically_relative(path).generic_string();
        combined.append(rel);
        combined.push_back('\0');
        combined.append(sha256_hex(bytes.value()));
        combined.push_back('\n');
    }
    return sha256_hex(combined);
}

Result<void> copy_tree(const fs::path& src, const fs::path& dst) {
    std::error_code ec;
    fs::remove_all(dst, ec);
    ec.clear();
    fs::create_directories(dst.parent_path(), ec);
    if (ec) {
        return make_error(ErrorCode::PlatformFailure,
                          "failed to create symbol archive directory: " + ec.message());
    }
    fs::copy(src, dst,
             fs::copy_options::recursive | fs::copy_options::overwrite_existing |
                 fs::copy_options::copy_symlinks,
             ec);
    if (ec) {
        return make_error(ErrorCode::PlatformFailure,
                          "failed to copy symbol payload: " + ec.message());
    }
    return {};
}

Result<void> write_manifest_atomic(const fs::path& manifest_path, const json::Value& doc) {
    const std::string text = json::write(doc, json::Style::Pretty) + "\n";
    return detail::atomic_write_bytes(manifest_path, text);
}

}

std::string_view symbol_kind_name(SymbolKind kind) noexcept {
    switch (kind) {
    case SymbolKind::Unknown:
        return "unknown";
    case SymbolKind::Dsym:
        return "dsym";
    case SymbolKind::Pdb:
        return "pdb";
    case SymbolKind::SplitDwarf:
        return "split_dwarf";
    }
    return "unknown";
}

Result<SymbolArchiveResult> archive_crash_symbols(const SymbolArchiveOptions& options) {
    if (options.binary_path.empty() || options.symbols_root.empty()) {
        return make_error(ErrorCode::InvalidArgument, "binary_path and symbols_root are required");
    }
    std::error_code ec;
    const fs::path abs_binary = fs::absolute(options.binary_path, ec).lexically_normal();
    if (ec || !fs::is_regular_file(abs_binary, ec) || ec) {
        return make_error(ErrorCode::NotFound,
                          "binary not found for symbol archival: " + options.binary_path.string());
    }
    const auto binary_bytes = platform::read_file(abs_binary.string());
    if (!binary_bytes) {
        return binary_bytes.error();
    }
    const std::string unstripped_hash = sha256_hex(binary_bytes.value());
    const std::string build_id =
        options.build_id.empty() ? unstripped_hash.substr(0U, 16U) : options.build_id;
    if (!is_safe_build_id(build_id)) {
        return make_error(ErrorCode::InvalidArgument,
                          "invalid symbol archive build_id: " + build_id);
    }

    ec.clear();
    const fs::path abs_root = fs::absolute(options.symbols_root, ec).lexically_normal();
    if (ec) {
        return make_error(ErrorCode::PlatformFailure,
                          "failed to resolve symbols_root: " + ec.message());
    }
    const fs::path archive_dir = abs_root / build_id;
    ec.clear();
    fs::create_directories(archive_dir, ec);
    if (ec) {
        return make_error(ErrorCode::PlatformFailure,
                          "failed to create symbol archive folder: " + ec.message());
    }

    const fs::path dsym_companion = fs::path(abs_binary.string() + ".dSYM");
    fs::path pdb_companion = abs_binary;
    if (abs_binary.extension() == ".exe" || abs_binary.extension() == ".dll") {
        pdb_companion.replace_extension(".pdb");
    } else {
        pdb_companion = fs::path(abs_binary.string() + ".pdb");
    }
    const fs::path debug_companion = fs::path(abs_binary.string() + ".debug");

    SymbolKind kind = SymbolKind::Unknown;
    fs::path archived;
    std::string tool_diag;

    ec.clear();
    const bool has_dsym = (options.target_platform.empty() || options.target_platform == "macos" ||
                           options.target_platform == "ios") &&
                          fs::exists(dsym_companion, ec) && !ec;
    ec.clear();
    const bool has_pdb =
        (options.target_platform.empty() || options.target_platform == "windows") &&
        fs::is_regular_file(pdb_companion, ec) && !ec;
    ec.clear();
    const bool has_debug = (options.target_platform.empty() || options.target_platform == "linux" ||
                            options.target_platform == "android") &&
                           fs::is_regular_file(debug_companion, ec) && !ec;

    if (has_dsym) {
        kind = SymbolKind::Dsym;
        archived = archive_dir / dsym_companion.filename();
        if (const auto cp = copy_tree(dsym_companion, archived); !cp) {
            return cp.error();
        }
    } else if (has_pdb) {
        kind = SymbolKind::Pdb;
        archived = archive_dir / pdb_companion.filename();
        if (const auto cp = copy_tree(pdb_companion, archived); !cp) {
            return cp.error();
        }
    } else if (has_debug) {
        kind = SymbolKind::SplitDwarf;
        archived = archive_dir / debug_companion.filename();
        if (const auto cp = copy_tree(debug_companion, archived); !cp) {
            return cp.error();
        }
    } else if (options.run_external_tools) {
        if (options.target_platform == "macos" || options.target_platform == "ios") {
            const fs::path out_dsym = archive_dir / (abs_binary.filename().string() + ".dSYM");
            const auto res =
                platform::run_process({"dsymutil", abs_binary.string(), "-o", out_dsym.string()});
            ec.clear();
            if (res && res.value().exit_code == 0 && fs::exists(out_dsym, ec) && !ec) {
                kind = SymbolKind::Dsym;
                archived = out_dsym;
            } else if (!res) {
                tool_diag = res.error().message;
            } else {
                tool_diag = "dsymutil exited with " + std::to_string(res.value().exit_code);
            }
        } else if (options.target_platform == "linux") {
            const fs::path out_dbg = archive_dir / (abs_binary.filename().string() + ".debug");
            const auto res = platform::run_process(
                {"objcopy", "--only-keep-debug", abs_binary.string(), out_dbg.string()});
            ec.clear();
            if (res && res.value().exit_code == 0 && fs::is_regular_file(out_dbg, ec) && !ec) {
                kind = SymbolKind::SplitDwarf;
                archived = out_dbg;
            } else if (!res) {
                tool_diag = res.error().message;
            } else {
                tool_diag = "objcopy exited with " + std::to_string(res.value().exit_code);
            }
        }
    }

    if (kind == SymbolKind::Unknown || archived.empty()) {
        std::string msg = "no debug symbols found or extracted for " + abs_binary.string();
        if (!tool_diag.empty()) {
            msg += " (" + tool_diag + ")";
        }
        return make_error(ErrorCode::NotFound, std::move(msg));
    }

    const auto sym_hash = hash_path_recursive(archived);
    if (!sym_hash) {
        return sym_hash.error();
    }

    bool stripped = false;
    std::string shipped_hash = unstripped_hash;
    if (options.strip_binary && options.run_external_tools &&
        (options.target_platform == "macos" || options.target_platform == "linux")) {
        const std::vector<std::string> strip_args =
            options.target_platform == "macos"
                ? std::vector<std::string>{"strip", "-x", abs_binary.string()}
                : std::vector<std::string>{"strip", "--strip-debug", abs_binary.string()};
        const auto st = platform::run_process(strip_args);
        if (st && st.value().exit_code == 0) {
            stripped = true;
            if (const auto after = platform::read_file(abs_binary.string()); after) {
                shipped_hash = sha256_hex(after.value());
            }
        }
    }

    const fs::path manifest_path = archive_dir / "symbols-manifest.json";
    json::Value manifest = json::Object{};
    manifest["schema_version"] = static_cast<std::int64_t>(1);
    manifest["build_id"] = build_id;
    manifest["platform"] = options.target_platform;
    manifest["kind"] = std::string(symbol_kind_name(kind));
    manifest["binary"] = abs_binary.filename().string();
    manifest["binary_sha256"] = shipped_hash;
    manifest["unstripped_binary_sha256"] = unstripped_hash;
    manifest["symbol_file"] = archived.filename().string();
    manifest["symbol_sha256"] = sym_hash.value();
    manifest["stripped"] = stripped;

    if (const auto wrote = write_manifest_atomic(manifest_path, manifest); !wrote) {
        return wrote.error();
    }

    return SymbolArchiveResult{.kind = kind,
                               .archived_symbol_path = archived,
                               .manifest_path = manifest_path,
                               .binary_sha256 = shipped_hash,
                               .symbol_sha256 = sym_hash.value(),
                               .stripped = stripped};
}

}
