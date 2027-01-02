#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::exporter {

inline constexpr std::string_view kTemplateManifestFile = "template.json";
inline constexpr int kTemplateSchemaVersion = 1;

struct TemplateArchiveEntry {
    std::string relative_path;
    std::uint64_t size_bytes = 0;
    std::string sha256;
    bool operator==(const TemplateArchiveEntry&) const = default;
};

struct ExportTemplateManifest {
    int schema_version = kTemplateSchemaVersion;
    std::string engine_version;
    std::string target_triple;
    std::string config;
    std::string abi_hash;
    std::vector<TemplateArchiveEntry> archives;
    std::vector<std::string> include_dirs;
    std::vector<std::string> compile_definitions;
    std::vector<std::string> link_flags;
    bool operator==(const ExportTemplateManifest&) const = default;
};

struct InstalledTemplate {
    std::filesystem::path directory;
    ExportTemplateManifest manifest;
    bool valid = false;
    std::string error;
};

[[nodiscard]] json::Value template_manifest_to_json(const ExportTemplateManifest& manifest);
[[nodiscard]] Result<ExportTemplateManifest> parse_template_manifest(const json::Value& doc);

[[nodiscard]] Result<ExportTemplateManifest>
package_export_template(const std::filesystem::path& template_dir,
                        const std::string& engine_version, const std::string& target_triple,
                        const std::string& config, const std::string& abi_hash,
                        const std::vector<std::string>& archive_relative_paths,
                        const std::vector<std::string>& include_dirs = {},
                        const std::vector<std::string>& compile_definitions = {},
                        const std::vector<std::string>& link_flags = {});

[[nodiscard]] Result<ExportTemplateManifest>
validate_export_template(const std::filesystem::path& template_dir);

[[nodiscard]] std::vector<InstalledTemplate>
list_export_templates(const std::filesystem::path& cache_root);

[[nodiscard]] std::optional<InstalledTemplate>
find_matching_export_template(const std::filesystem::path& cache_root,
                              std::string_view target_triple, std::string_view config,
                              std::string_view engine_version, std::string_view abi_hash = {});

}
