#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/platform/process.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::exporter::detail {

inline constexpr std::uint64_t kTestTicks = 60;

struct Failure {
    std::string step;
    std::string message;
    json::Value details;
};

[[nodiscard]] std::string display(const std::filesystem::path& path);

[[nodiscard]] std::string absolute_text(const std::filesystem::path& path);

[[nodiscard]] std::string environment(std::string_view name);

[[nodiscard]] std::filesystem::path slash_home_dir(std::string_view override_variable,
                                                   std::string_view folder);

[[nodiscard]] bool program_runs(const std::string& program);

[[nodiscard]] std::string find_on_path(std::string_view name);

bool step(const std::string& name, const std::vector<std::string>& args,
          const platform::ProcessOptions& process, Failure& failure);

[[nodiscard]] std::vector<std::filesystem::path>
nested_code_sign_targets(const std::filesystem::path& bundle_root,
                         bool include_direct_framework_entries = false);

[[nodiscard]] std::vector<std::filesystem::path>
nested_framework_sign_targets(const std::filesystem::path& frameworks);

bool sign_nested(const std::filesystem::path& frameworks, const std::vector<std::string>& args,
                 const platform::ProcessOptions& process, Failure& failure);

[[nodiscard]] std::vector<std::string> parse_install_names(std::string_view otool_output);

[[nodiscard]] std::optional<std::filesystem::path>
framework_binary(const std::filesystem::path& entry);

struct InstallNameTarget {
    std::filesystem::path file;
    std::string install_name;
};

[[nodiscard]] InstallNameTarget install_name_for(const std::filesystem::path& binary,
                                                 const std::filesystem::path& frameworks);

bool fix_install_names(const std::filesystem::path& frameworks,
                       const std::filesystem::path& executable,
                       const platform::ProcessOptions& process, Failure& failure);

[[nodiscard]] bool xcframework_matches_arch(const json::Value& library, std::string_view platform,
                                            std::string_view arch);

[[nodiscard]] std::optional<json::Value> find_summary(const std::string& output);

void add_summary(json::Value& test, const json::Value& summary);

[[nodiscard]] std::uint64_t folder_bytes(const std::filesystem::path& folder);

[[nodiscard]] bool skipped_folder(const std::filesystem::path& name);

[[nodiscard]] Result<void> validate_archive_entries(std::span<const std::string> entries,
                                                    std::string_view archive_label);

[[nodiscard]] Result<void> audit_extracted_symlinks(const std::filesystem::path& destination,
                                                    std::string_view archive_label);

[[nodiscard]] Result<void> safe_unpack_archive(const std::filesystem::path& archive,
                                               const std::filesystem::path& destination,
                                               const std::string& log_path = {},
                                               bool use_system_tar = false);

[[nodiscard]] inline std::string tail_of(const Result<platform::ProcessResult>& result) {
    if (!result) {
        return result.error().message;
    }
    std::string tail = result.value().tail;
    while (!tail.empty() && (tail.back() == '\n' || tail.back() == '\r')) {
        tail.pop_back();
    }
    return tail;
}

[[nodiscard]] inline std::string trimmed(std::string text) {
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) {
        text.pop_back();
    }
    return text;
}

[[nodiscard]] inline json::Value object_schema(json::Object properties,
                                               std::string_view description) {
    json::Value schema;
    schema["type"] = "object";
    schema["additionalProperties"] = false;
    schema["description"] = description;
    schema["properties"] = std::move(properties);
    return schema;
}

}
