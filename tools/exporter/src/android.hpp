#pragma once

#include "steps.hpp"

#include "slash/core/json.hpp"
#include "slash/exporter/android.hpp"
#include "slash/exporter/android_library.hpp"
#include "slash/platform/process.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace slash::exporter::detail {

struct AndroidKey {
    bool release = false;
    std::string keystore;
    std::vector<std::string> signer_args;
};

bool prepare_android_key(bool debug, AndroidKey& key, Failure& failure);

[[nodiscard]] platform::ProcessOptions android_process(const AndroidTools& tools,
                                                       platform::ProcessOptions process);

[[nodiscard]] std::string android_ninja(const AndroidTools& tools);

[[nodiscard]] std::vector<std::string> android_configure_args(const AndroidTools& tools,
                                                              const std::string& abi,
                                                              const std::string& package);

struct ApkInfo {
    std::string package;
    std::int64_t version_code = 1;
    std::string version_name;
    bool debug = false;
    bool minify = false;
    std::string proguard_rules;
};

[[nodiscard]] std::string android_baseline_keep_rules();

[[nodiscard]] std::vector<std::string>
android_dex_args(const AndroidTools& tools, const ApkInfo& info, const std::string& android_jar,
                 const std::filesystem::path& dex_dir, const std::string& classes_jar,
                 const std::vector<std::string>& jars,
                 const std::vector<std::string>& proguard_files);

bool package_apk(const AndroidTools& tools, const AndroidKey& key, const ApkInfo& info,
                 const std::filesystem::path& tree, const AndroidResources& resources,
                 const std::filesystem::path& work, const std::filesystem::path& apk,
                 const platform::ProcessOptions& process, Failure& failure);

[[nodiscard]] json::Value test_apk(const AndroidTools& tools, const std::filesystem::path& apk,
                                   const std::string& package, const std::vector<std::string>& abis,
                                   const std::filesystem::path& log_path);

}
