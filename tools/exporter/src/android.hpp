#pragma once

#include "steps.hpp"

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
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
    std::string key_alias;
    std::string storepass_env;
    std::string keypass_env;
    std::vector<std::string> signer_args;
};

bool prepare_android_key(bool debug, AndroidKey& key, Failure& failure);

[[nodiscard]] Result<std::string> find_jarsigner(const AndroidTools& tools);

[[nodiscard]] Result<std::string> find_bundletool(const std::filesystem::path& toolchains = {});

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
android_aapt2_link_args(const AndroidTools& tools, const ApkInfo& info,
                        const std::string& output_apk, const std::filesystem::path& tree,
                        const std::string& android_jar, bool proto_format,
                        const std::string& aapt_proguard_path = {});

[[nodiscard]] Result<std::string> android_r8_jar(const AndroidTools& tools);

[[nodiscard]] std::vector<std::string>
android_dex_args(const AndroidTools& tools, const ApkInfo& info, const std::string& android_jar,
                 const std::filesystem::path& dex_dir, const std::string& classes_jar,
                 const std::vector<std::string>& jars,
                 const std::vector<std::string>& proguard_files,
                 const std::string& mapping_path = {});

[[nodiscard]] Result<void>
stage_aab_base_module(const std::filesystem::path& proto_apk, const std::filesystem::path& dex_dir,
                      const std::filesystem::path& lib_dir, const std::filesystem::path& work_dir,
                      const std::filesystem::path& base_zip_out, const std::string& log_path = {});

[[nodiscard]] std::vector<std::string>
android_bundletool_build_args(const std::string& java_exe, const std::string& bundletool_path,
                              const std::string& base_zip, const std::string& output_aab);

[[nodiscard]] std::vector<std::string>
android_bundletool_validate_args(const std::string& java_exe, const std::string& bundletool_path,
                                 const std::string& aab_path);

[[nodiscard]] std::vector<std::string>
android_jarsigner_args(const std::string& jarsigner_exe, const std::string& keystore_path,
                       const std::string& key_alias, const std::string& storepass_env,
                       const std::string& keypass_env, const std::string& aab_path);

bool package_apk(const AndroidTools& tools, const AndroidKey& key, const ApkInfo& info,
                 const std::filesystem::path& tree, const AndroidResources& resources,
                 const std::filesystem::path& work, const std::filesystem::path& apk,
                 const platform::ProcessOptions& process, Failure& failure);

bool package_aab(const AndroidTools& tools, const AndroidKey& key, const ApkInfo& info,
                 const std::string& bundletool_path, const std::string& jarsigner_exe,
                 const std::filesystem::path& tree, const AndroidResources& resources,
                 const std::filesystem::path& work, const std::filesystem::path& aab,
                 const platform::ProcessOptions& process, Failure& failure);

[[nodiscard]] json::Value test_apk(const AndroidTools& tools, const std::filesystem::path& apk,
                                   const std::string& package, const std::vector<std::string>& abis,
                                   const std::filesystem::path& log_path);

}
