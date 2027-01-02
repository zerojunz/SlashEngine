#include "slash/exporter/symbols.hpp"

#include "slash/core/json.hpp"
#include "slash/core/sha256.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/process.hpp"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace slash::exporter {
namespace {

namespace fs = std::filesystem;

std::atomic<std::uint64_t> g_sym_tmp_seq{1};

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
    if (fs::is_regular_file(path, ec)) {
        auto bytes = platform::read_file(path.string());
        if (!bytes) {
            return bytes.error();
        }
        return sha256_hex(bytes.value());
    }
    if (!fs::is_directory(path, ec)) {
        return make_error(ErrorCode::NotFound, "symbol path does not exist: " + path.string());
    }
    std::vector<fs::path> files;
    for (const auto& entry : fs::recursive_directory_iterator(path, ec)) {
        if (entry.is_regular_file(ec)) {
            files.push_back(entry.path());
        }
    }
    std::ranges::sort(files);
    std::string combined;
    for (const fs::path& file : files) {
        auto bytes = platform::read_file(file.string());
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
    fs::copy(src, dst, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
    if (ec) {
        return make_error(ErrorCode::PlatformFailure,
                          "failed to copy symbol payload: " + ec.message());
    }
    return {};
}

Result<void> write_manifest_atomic(const fs::path& manifest_path, const json::Value& doc) {
    const std::string text = json::write(doc, json::Style::Pretty) + "\n";
    const std::uint64_t seq = g_sym_tmp_seq.fetch_add(1U, std::memory_order_relaxed);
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
    if (!fs::is_regular_file(options.binary_path, ec)) {
        return make_error(ErrorCode::NotFound,
                          "binary not found for symbol archival: " + options.binary_path.string());
    }
    auto binary_bytes = platform::read_file(options.binary_path.string());
    if (!binary_bytes) {
        return binary_bytes.error();
    }
    const std::string binary_hash = sha256_hex(binary_bytes.value());
    const std::string build_id =
        options.build_id.empty() ? binary_hash.substr(0U, 16U) : options.build_id;
    if (!is_safe_build_id(build_id)) {
        return make_error(ErrorCode::InvalidArgument,
                          "invalid symbol archive build_id: " + build_id);
    }

    const fs::path archive_dir = options.symbols_root / build_id;
    fs::create_directories(archive_dir, ec);
    if (ec) {
        return make_error(ErrorCode::PlatformFailure,
                          "failed to create symbol archive folder: " + ec.message());
    }

    const fs::path dsym_companion = fs::path(options.binary_path.string() + ".dSYM");
    fs::path pdb_companion = options.binary_path;
    pdb_companion.replace_extension(".pdb");
    const fs::path debug_companion = fs::path(options.binary_path.string() + ".debug");

    SymbolKind kind = SymbolKind::Unknown;
    fs::path archived;

    if (fs::exists(dsym_companion, ec)) {
        kind = SymbolKind::Dsym;
        archived = archive_dir / dsym_companion.filename();
        if (auto cp = copy_tree(dsym_companion, archived); !cp) {
            return cp.error();
        }
    } else if (fs::is_regular_file(pdb_companion, ec)) {
        kind = SymbolKind::Pdb;
        archived = archive_dir / pdb_companion.filename();
        if (auto cp = copy_tree(pdb_companion, archived); !cp) {
            return cp.error();
        }
    } else if (fs::is_regular_file(debug_companion, ec)) {
        kind = SymbolKind::SplitDwarf;
        archived = archive_dir / debug_companion.filename();
        if (auto cp = copy_tree(debug_companion, archived); !cp) {
            return cp.error();
        }
    } else if (options.run_external_tools) {
        if (options.target_platform == "macos" || options.target_platform == "ios") {
            const fs::path out_dsym =
                archive_dir / (options.binary_path.filename().string() + ".dSYM");
            auto res = platform::run_process(
                {"dsymutil", options.binary_path.string(), "-o", out_dsym.string()});
            if (res && res.value().exit_code == 0 && fs::exists(out_dsym, ec)) {
                kind = SymbolKind::Dsym;
                archived = out_dsym;
            }
        } else if (options.target_platform == "linux") {
            const fs::path out_dbg =
                archive_dir / (options.binary_path.filename().string() + ".debug");
            auto res = platform::run_process(
                {"objcopy", "--only-keep-debug", options.binary_path.string(), out_dbg.string()});
            if (res && res.value().exit_code == 0 && fs::is_regular_file(out_dbg, ec)) {
                kind = SymbolKind::SplitDwarf;
                archived = out_dbg;
            }
        }
    }

    if (kind == SymbolKind::Unknown || archived.empty()) {
        return make_error(ErrorCode::NotFound, "no debug symbols found or extracted for " +
                                                   options.binary_path.string());
    }

    auto sym_hash = hash_path_recursive(archived);
    if (!sym_hash) {
        return sym_hash.error();
    }

    bool stripped = false;
    if (options.strip_binary && options.run_external_tools &&
        (options.target_platform == "macos" || options.target_platform == "linux")) {
        const std::vector<std::string> strip_args =
            options.target_platform == "macos"
                ? std::vector<std::string>{"strip", "-x", options.binary_path.string()}
                : std::vector<std::string>{"strip", "--strip-debug", options.binary_path.string()};
        auto st = platform::run_process(strip_args);
        stripped = st && st.value().exit_code == 0;
    }

    const fs::path manifest_path = archive_dir / "symbols-manifest.json";
    json::Value manifest = json::Object{};
    manifest["schema_version"] = static_cast<std::int64_t>(1);
    manifest["build_id"] = build_id;
    manifest["platform"] = options.target_platform;
    manifest["kind"] = std::string(symbol_kind_name(kind));
    manifest["binary"] = options.binary_path.filename().string();
    manifest["binary_sha256"] = binary_hash;
    manifest["symbol_file"] = archived.filename().string();
    manifest["symbol_sha256"] = sym_hash.value();
    manifest["stripped"] = stripped;

    if (auto wrote = write_manifest_atomic(manifest_path, manifest); !wrote) {
        return wrote.error();
    }

    return SymbolArchiveResult{.kind = kind,
                               .archived_symbol_path = std::move(archived),
                               .manifest_path = manifest_path,
                               .binary_sha256 = binary_hash,
                               .symbol_sha256 = std::move(sym_hash).value(),
                               .stripped = stripped};
}

}
