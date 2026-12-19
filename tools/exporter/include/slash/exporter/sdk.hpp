#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"
#include "slash/exporter/maven.hpp"
#include "slash/exporter/presets.hpp"

#include <array>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

//       "vendor": {"url": "https://example.com/hello-2.1.0.zip", "sha256": "...",
namespace slash::exporter {

inline constexpr std::string_view kSdkFile = "sdk.json";
inline constexpr std::string_view kSdkLockFile = "sdk.lock.json";
inline constexpr std::int64_t kSdkFormat = 1;
inline constexpr std::string_view kSdksDirVariable = "SLASH_SDKS_DIR";

struct SdkDownload {
    std::string id;
    std::string url;
    std::string sha256;
    std::string folder;
    bool unpack = true;
    std::string path;
};

struct SdkKey {
    std::string name;
    std::string description;
    bool optional = false;
};

struct SdkBackends {
    std::string ads;
    std::vector<std::string> analytics;
    std::string purchases;
    std::string games;

    [[nodiscard]] bool empty() const {
        return ads.empty() && analytics.empty() && purchases.empty() && games.empty();
    }
};

struct SdkTarget {
    std::vector<std::string> include;
    std::vector<std::string> defines;
    std::vector<std::string> libraries;
    std::vector<std::string> frameworks;
    std::vector<std::string> system_libraries;
    std::vector<std::string> system_frameworks;
    std::vector<std::string> link_options;
    std::vector<std::string> files;
    json::Value plist;
    json::Value entitlements;
    std::vector<std::string> permissions;
    std::vector<std::string> manifest;
    std::vector<std::string> application;
    std::vector<std::string> jars;
    std::vector<std::string> aars;
    std::vector<std::string> maven;
    std::vector<std::string> maven_repositories;
    std::vector<std::string> sources;
    std::vector<std::string> java;
    SdkBackends backends;
};

struct Sdk {
    std::filesystem::path folder;
    std::string location;
    std::string name;
    std::string version;
    std::string vendor;
    std::string description;
    std::string license;
    std::string license_file;
    std::vector<SdkDownload> downloads;
    std::string build;
    std::map<std::string, std::string> build_options;
    std::vector<SdkKey> keys;
    std::map<std::string, SdkTarget, std::less<>> platforms;
    std::string register_function;

    [[nodiscard]] std::string define() const;
};

struct SdkProblem {
    std::string sdk;
    std::string path;
    std::string message;
};

[[nodiscard]] json::Value sdk_schema();

[[nodiscard]] std::vector<json::ValidationError> validate_sdk(const json::Value& sdk);

[[nodiscard]] Result<Sdk> load_sdk(const std::filesystem::path& folder);

[[nodiscard]] std::vector<Sdk> load_project_sdks(const std::filesystem::path& project_dir,
                                                 const std::vector<std::string>& locations,
                                                 std::vector<SdkProblem>& problems);

[[nodiscard]] std::vector<const Sdk*> sdks_for_preset(const std::vector<Sdk>& sdks,
                                                      const Preset& preset,
                                                      std::vector<SdkProblem>& problems);

[[nodiscard]] std::vector<std::string> sdk_archs(const Preset& preset);

[[nodiscard]] std::filesystem::path sdks_dir();

[[nodiscard]] std::filesystem::path download_location(const SdkDownload& download,
                                                      const std::filesystem::path& sdk_folder,
                                                      const std::filesystem::path& dir);

[[nodiscard]] Result<std::filesystem::path> fetch_download(const SdkDownload& download,
                                                           const std::filesystem::path& sdk_folder,
                                                           const std::filesystem::path& dir,
                                                           const std::string& log_path = {});

struct ResolvedSdk {
    const Sdk* sdk = nullptr;
    std::string platform;
    std::string arch;
    std::vector<std::string> include;
    std::vector<std::string> defines;
    std::vector<std::string> libraries;
    std::vector<std::string> frameworks;
    std::vector<std::string> system_libraries;
    std::vector<std::string> system_frameworks;
    std::vector<std::string> link_options;
    std::vector<std::string> files;
    json::Value plist;
    json::Value entitlements;
    std::vector<std::string> permissions;
    std::vector<std::string> manifest;
    std::vector<std::string> application;
    std::vector<std::string> jars;
    std::vector<std::string> aars;
    std::vector<std::string> sources;
    std::vector<std::string> java;
    SdkBackends backends;
    std::string register_function;
    std::string license_file;
};

struct SdkPlaces {
    std::map<std::string, std::filesystem::path> downloads;
    std::filesystem::path build;
    std::map<std::string, std::string> keys;
};

[[nodiscard]] ResolvedSdk resolve_sdk(const Sdk& sdk, std::string_view platform,
                                      std::string_view arch, const SdkPlaces& places,
                                      bool check_paths, std::vector<SdkProblem>& problems);

[[nodiscard]] std::map<std::string, std::string> sdk_keys(const Sdk& sdk,
                                                          std::vector<SdkProblem>& problems);

[[nodiscard]] json::Value merge_sdk_entries(const std::vector<ResolvedSdk>& sdks,
                                            std::string_view field,
                                            std::vector<SdkProblem>& problems);

[[nodiscard]] std::string sdk_cmake(const std::vector<ResolvedSdk>& sdks, const json::Value& plist,
                                    const std::string& register_file = {});

[[nodiscard]] std::string sdk_register_source(const std::vector<ResolvedSdk>& sdks,
                                              std::vector<SdkProblem>& problems);

[[nodiscard]] std::string plist_entries(const json::Value& entries);

[[nodiscard]] std::string plist_document(const json::Value& entries);

[[nodiscard]] Result<json::Value> read_plist(const std::filesystem::path& path);

[[nodiscard]] json::Value check_sdks(const std::filesystem::path& project,
                                     std::string_view platform, bool fetch, bool keys = true,
                                     const std::string& log_path = {});

inline constexpr std::array<std::string_view, 5> kBuiltinSdks = {"storekit", "play-billing",
                                                                 "steamworks", "eos", "galaxy"};

[[nodiscard]] std::optional<std::filesystem::path> builtin_sdk(std::string_view name);

struct AddSdkOptions {
    std::filesystem::path project;
    std::string source;
    std::string name;
    std::string ref;
    std::string sha256;
    bool dry_run = false;
};

[[nodiscard]] Result<json::Value> add_sdk(const AddSdkOptions& options);

[[nodiscard]] std::filesystem::path maven_cache();

[[nodiscard]] Result<MavenLock> load_maven_lock(const Sdk& sdk);

struct LockSdksOptions {
    std::filesystem::path project;
    std::string name;
    bool dry_run = false;
    std::string log_path;
};

[[nodiscard]] Result<json::Value> lock_sdks(const LockSdksOptions& options);

[[nodiscard]] bool is_shared_library(const std::filesystem::path& path);

}
