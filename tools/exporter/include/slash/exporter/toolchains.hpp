#pragma once

#include "slash/core/result.hpp"
#include "slash/exporter/presets.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::exporter {

inline constexpr std::string_view kToolchainsDirVariable = "SLASH_TOOLCHAINS_DIR";

struct Toolchain {
    std::string name;
    std::string version;
    std::string description;
    std::string url;
    std::string sha256;
    std::string folder;
};

[[nodiscard]] std::vector<Toolchain> host_toolchains();

inline constexpr std::string_view kEmscripten = "emscripten";
inline constexpr std::string_view kNode = "node";
inline constexpr std::string_view kPython = "python";

struct WebTools {
    std::filesystem::path toolchain_file;
    std::filesystem::path node;
    std::filesystem::path python;
    std::string config;
};
[[nodiscard]] WebTools web_tools(const std::vector<std::filesystem::path>& folders);

inline constexpr std::string_view kJdk = "jdk";
inline constexpr std::string_view kAndroidCommandLineTools = "android-cmdline-tools";
inline constexpr std::string_view kAndroidSdk = "android-sdk";
inline constexpr std::string_view kAndroidSdkLicense = "https://developer.android.com/studio/terms";

struct AndroidInstall {
    Toolchain jdk;
    Toolchain command_line_tools;
    std::vector<std::string> packages;
};
[[nodiscard]] std::optional<AndroidInstall> android_install();

struct AndroidFolders {
    std::filesystem::path sdk;
    std::filesystem::path java_home;
};
[[nodiscard]] AndroidFolders installed_android(const AndroidInstall& install,
                                               const std::filesystem::path& dir);

[[nodiscard]] Result<AndroidFolders> install_android(const AndroidInstall& install,
                                                     const std::filesystem::path& dir,
                                                     bool accept_license,
                                                     const std::string& log_path = {});

inline constexpr std::string_view kAssetRipper = "assetripper";
[[nodiscard]] std::optional<Toolchain> assetripper();
[[nodiscard]] std::string_view assetripper_program();

inline constexpr std::string_view kBundletool = "bundletool";
[[nodiscard]] Toolchain bundletool();
[[nodiscard]] std::string_view bundletool_jar();

inline constexpr std::string_view kWaylandScanner = "wayland-scanner";
[[nodiscard]] bool has_wayland_scanner();
int run_wayland_scanner(int argc, char** argv);

[[nodiscard]] std::vector<std::string> toolchains_for(std::string_view platform,
                                                      std::string_view arch = kLinuxX86_64);

[[nodiscard]] std::filesystem::path toolchains_dir();

[[nodiscard]] std::optional<std::filesystem::path>
installed_toolchain(const Toolchain& toolchain, const std::filesystem::path& dir);

[[nodiscard]] Result<std::filesystem::path> install_toolchain(const Toolchain& toolchain,
                                                              const std::filesystem::path& dir,
                                                              const std::string& log_path = {});

[[nodiscard]] std::string sha256_hex(std::string_view data);
[[nodiscard]] Result<std::string> sha256_file(const std::filesystem::path& file);

}
