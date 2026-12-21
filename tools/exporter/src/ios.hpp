#pragma once

#include "steps.hpp"

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/exporter/presets.hpp"
#include "slash/platform/process.hpp"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace slash::exporter::detail {

struct IosSigning {
    bool device = false;
    std::string identity = std::string(kAdHocIdentity);
    std::string identity_name;
    std::filesystem::path profile;
    std::string profile_name;
    std::string profile_uuid;
    std::filesystem::path entitlements;
    std::string privacy_manifest;
};

struct IosArchiveInfo {
    std::string name;
    std::string scheme_name;
    std::string app_bundle_name;
    std::vector<std::string> architectures;
    std::string bundle_id;
    std::string short_version;
    std::string bundle_version;
    std::string signing_identity;
    std::string team_id;
    std::string creation_date_utc;
};

struct IosExportOptions {
    std::string method = "app-store-connect";
    std::string team_id;
    std::string signing_style = "manual";
    std::string signing_certificate;
    std::string bundle_id;
    std::string profile_name;
    std::string profile_uuid;
    bool upload_symbols = true;
    bool strip_swift_symbols = true;
};

[[nodiscard]] std::string ios_now_utc();

[[nodiscard]] std::string ios_build_config(bool debug, std::string_view package);

[[nodiscard]] bool ios_should_install_strip(bool debug, std::string_view package);

[[nodiscard]] std::string ios_export_profile_ref(std::string_view profile_uuid,
                                                 std::string_view profile_name);

[[nodiscard]] std::vector<std::filesystem::path>
ios_profile_search_dirs(const std::filesystem::path& home);

[[nodiscard]] Result<std::filesystem::path>
ensure_ios_profile_installed(const std::filesystem::path& source_profile,
                             std::string_view profile_uuid, const std::filesystem::path& home);

[[nodiscard]] Result<std::filesystem::path>
locate_exported_ipa(const std::filesystem::path& export_dir, std::string_view binary_name);

[[nodiscard]] std::vector<std::string>
ios_codesign_args(std::string_view identity, const std::filesystem::path& target_path,
                  const std::filesystem::path& entitlements_path = {},
                  bool generate_entitlement_der = false);

[[nodiscard]] std::vector<std::filesystem::path>
ios_dsym_targets(const std::filesystem::path& app_dir, std::string_view binary_name);

[[nodiscard]] std::string ios_dsym_bundle_name(const std::filesystem::path& binary_path,
                                               const std::filesystem::path& app_dir,
                                               std::string_view main_binary_name);

[[nodiscard]] std::vector<std::string>
ios_dsymutil_args(const std::filesystem::path& binary_path,
                  const std::filesystem::path& dsym_output_path);

[[nodiscard]] std::vector<std::string> ios_strip_args(const std::filesystem::path& binary_path);

[[nodiscard]] Result<std::string> ios_archive_info_plist(const IosArchiveInfo& info);

[[nodiscard]] Result<void> stage_ios_xcarchive(const std::filesystem::path& app_dir,
                                               const std::filesystem::path& dsyms_dir,
                                               const std::filesystem::path& archive_dir,
                                               const IosArchiveInfo& info,
                                               const std::string& log_path = {});

[[nodiscard]] Result<std::string> ios_export_options_plist(const IosExportOptions& options);

[[nodiscard]] std::vector<std::string>
ios_xcodebuild_export_args(const std::filesystem::path& archive_path,
                           const std::filesystem::path& export_dir,
                           const std::filesystem::path& export_options_plist);

[[nodiscard]] Result<std::string> ios_privacy_manifest_plist(std::string_view custom_xml = {});

[[nodiscard]] Result<std::string> merge_ios_entitlements(std::string_view base_plist,
                                                         std::string_view custom_plist);

bool prepare_ios(const IosOptions& ios, const std::string& bundle_id, bool debug,
                 const std::filesystem::path& work, IosSigning& signing, Failure& failure,
                 const std::filesystem::path& project_dir);

[[nodiscard]] std::vector<std::string> ios_configure_args(const IosOptions& ios, bool debug,
                                                          const std::string& bundle_id);

bool compile_ios_icons(const std::filesystem::path& catalog, const std::filesystem::path& app,
                       std::string_view destination, const std::filesystem::path& work,
                       const platform::ProcessOptions& process, Failure& failure);

bool sign_ios_app(const IosSigning& signing, const std::filesystem::path& app,
                  const platform::ProcessOptions& process, Failure& failure);

bool package_ipa(const std::filesystem::path& app, const std::filesystem::path& ipa,
                 const std::filesystem::path& work, const platform::ProcessOptions& process,
                 Failure& failure);

bool export_ios_archive(const std::filesystem::path& archive, const IosExportOptions& options,
                        const std::string& binary_name, const std::filesystem::path& ipa_out,
                        const std::filesystem::path& work, const platform::ProcessOptions& process,
                        Failure& failure);

[[nodiscard]] json::Value test_ios(const std::filesystem::path& app, const std::string& bundle_id,
                                   const std::filesystem::path& work,
                                   const std::filesystem::path& log_path);

}
