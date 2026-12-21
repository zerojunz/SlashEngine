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

[[nodiscard]] Result<std::vector<std::filesystem::path>>
windows_sign_targets(const std::filesystem::path& package_dir, std::string_view binary_name,
                     bool sign_dlls);

[[nodiscard]] std::vector<std::string>
windows_signtool_args(std::string_view signtool, std::string_view thumbprint,
                      std::string_view timestamp_url,
                      const std::vector<std::filesystem::path>& files);

[[nodiscard]] std::string windows_pfx_import_powershell_script(bool has_password);

[[nodiscard]] std::vector<std::string> windows_pfx_import_command(bool has_password);

struct WindowsPfxImportResult {
    std::string signing_thumbprint;
    std::vector<std::string> imported_with_key;
    std::vector<std::string> imported_without_key;
};

[[nodiscard]] Result<WindowsPfxImportResult>
parse_windows_pfx_import_output(std::string_view output);

[[nodiscard]] std::vector<std::string> windows_pfx_cleanup_command(std::string_view thumbprint,
                                                                   bool delete_key);

[[nodiscard]] std::vector<std::string>
windows_authenticode_check_args(std::string_view signtool, const std::filesystem::path& file);

[[nodiscard]] std::vector<std::string> osslsigncode_verify_args(std::string_view tool,
                                                                const std::filesystem::path& file);

[[nodiscard]] std::vector<std::string>
osslsigncode_args(std::string_view tool, const std::filesystem::path& cert_path,
                  const std::filesystem::path& passfile_path, std::string_view timestamp_url,
                  const std::filesystem::path& in_file, const std::filesystem::path& out_file);

[[nodiscard]] std::string find_osslsigncode();

[[nodiscard]] std::vector<std::string> macos_dmg_args(std::string_view volname,
                                                      const std::filesystem::path& staging_dir,
                                                      const std::filesystem::path& output_dmg);

[[nodiscard]] std::vector<std::string> macos_pkg_args(const std::filesystem::path& app_path,
                                                      const std::filesystem::path& output_pkg,
                                                      std::string_view installer_identity = {});

struct WindowsAppxManifestInfo {
    std::string identity_name;
    std::string publisher;
    std::string version;
    std::string display_name;
    std::string publisher_display_name;
    std::string executable;
    std::string application_id;
    std::string processor_architecture = "x64";
};

[[nodiscard]] Result<std::string> windows_appx_manifest_xml(const WindowsAppxManifestInfo& info);

[[nodiscard]] std::vector<std::string>
windows_makeappx_args(const std::filesystem::path& staging_dir,
                      const std::filesystem::path& output_msix,
                      std::string_view tool = "makeappx.exe");

[[nodiscard]] std::string linux_appdir_desktop_file(std::string_view name, std::string_view binary,
                                                    std::string_view icon_name = {});

[[nodiscard]] std::string linux_appdir_apprun_script(std::string_view binary);

[[nodiscard]] Result<void> stage_linux_appdir(const std::filesystem::path& folder,
                                              std::string_view binary, std::string_view name,
                                              const std::filesystem::path& appdir);

[[nodiscard]] std::vector<std::string>
linux_appimagetool_args(std::string_view tool, const std::filesystem::path& appdir,
                        const std::filesystem::path& output_appimage);

[[nodiscard]] Result<void> check_linux_appimage_host(std::string_view host);

[[nodiscard]] std::string find_appimagetool();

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
