#pragma once

#include "slash/core/result.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace slash::exporter {

enum class SymbolKind : std::uint8_t { Unknown, Dsym, Pdb, SplitDwarf };

[[nodiscard]] std::string_view symbol_kind_name(SymbolKind kind) noexcept;

struct SymbolArchiveOptions {
    std::filesystem::path binary_path;
    std::filesystem::path symbols_root;
    std::string build_id;
    std::string target_platform;
    bool run_external_tools = true;
    bool strip_binary = false;
};

struct SymbolArchiveResult {
    SymbolKind kind = SymbolKind::Unknown;
    std::filesystem::path archived_symbol_path;
    std::filesystem::path manifest_path;
    std::string binary_sha256;
    std::string symbol_sha256;
    bool stripped = false;
};

[[nodiscard]] Result<SymbolArchiveResult>
archive_crash_symbols(const SymbolArchiveOptions& options);

}
