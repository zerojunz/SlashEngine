#pragma once


#include "steps.hpp"

#include "slash/core/json.hpp"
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
};

bool prepare_ios(const IosOptions& ios, const std::string& bundle_id, bool debug,
                 const std::filesystem::path& work, IosSigning& signing, Failure& failure);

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
