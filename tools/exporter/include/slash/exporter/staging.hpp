#pragma once

#include "slash/core/jobs.hpp"
#include "slash/core/result.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace slash::exporter {

inline constexpr std::string_view kStageManifestFile = ".stage-manifest.json";

struct StageManifestEntry {
    std::uint64_t size_bytes = 0;
    std::int64_t mtime_ns = 0;
    std::string sha256;
    bool operator==(const StageManifestEntry&) const = default;
};

struct IncrementalStageStats {
    std::size_t copied = 0;
    std::size_t skipped = 0;
    std::size_t pruned = 0;
    std::size_t bytes_copied = 0;
    bool operator==(const IncrementalStageStats&) const = default;
};

[[nodiscard]] Result<IncrementalStageStats>
stage_files_incremental(const std::filesystem::path& source_root,
                        const std::filesystem::path& staging_root,
                        const std::vector<std::string>& relative_files, jobs::Pool* pool = nullptr);

}
