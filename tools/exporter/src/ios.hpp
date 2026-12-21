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
    std::filesystem::path entitlements;
    std::string privacy_manifest;
};

[[nodiscard]] std::vector<std::string>
ios_codesign_args(std::string_view identity, const std::filesystem::path& target_path,
                  const std::filesystem::path& entitlements_path = {},
                  bool generate_entitlement_der = false);

[[nodiscard]] Result<std::string> ios_privacy_manifest_plist(std::string_view custom_xml = {});

[[nodiscard]] Result<std::string> merge_ios_entitlements(std::string_view base_plist,
                                                         std::string_view custom_plist);

bool prepare_ios(const IosOptions& ios, const std::string& bundle_id, bool debug,
                 const std::filesystem::path& work, IosSigning& signing, Failure& failure,
                 const std::filesystem::path& project_dir = {});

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

[[nodiscard]] json::Value test_ios(const std::filesystem::path& app, const std::string& bundle_id,
                                   const std::filesystem::path& work,
                                   const std::filesystem::path& log_path);

}
