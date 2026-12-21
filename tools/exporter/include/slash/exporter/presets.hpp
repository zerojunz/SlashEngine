#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::exporter {

inline constexpr std::string_view kPresetsFile = "export_presets.json";
inline constexpr std::int64_t kPresetsFormat = 1;

inline const std::vector<std::string_view> kPlatforms{"macos", "windows", "linux",
                                                      "web",   "android", "ios"};

inline const std::vector<std::string_view> kAndroidAbis{"arm64-v8a", "armeabi-v7a", "x86_64",
                                                        "x86"};
inline const std::vector<std::string> kDefaultAndroidAbis{"arm64-v8a", "x86_64"};

inline constexpr std::string_view kAppleApiKeyPath = "SLASH_APPLE_API_KEY_PATH";
inline constexpr std::string_view kAppleApiKeyId = "SLASH_APPLE_API_KEY_ID";
inline constexpr std::string_view kAppleApiIssuer = "SLASH_APPLE_API_ISSUER";
inline constexpr std::string_view kWindowsCertificatePath = "SLASH_WINDOWS_CERTIFICATE_PATH";
inline constexpr std::string_view kWindowsCertificatePassword =
    "SLASH_WINDOWS_CERTIFICATE_PASSWORD";
inline constexpr std::string_view kWindowsCertificateThumbprint =
    "SLASH_WINDOWS_CERTIFICATE_THUMBPRINT";
inline constexpr std::string_view kOsslsigncodePath = "SLASH_OSSLSIGNCODE_PATH";
inline constexpr std::string_view kAppimagetoolPath = "SLASH_APPIMAGETOOL_PATH";
inline constexpr std::string_view kAndroidKeystorePath = "SLASH_ANDROID_KEYSTORE_PATH";
inline constexpr std::string_view kAndroidKeystorePassword = "SLASH_ANDROID_KEYSTORE_PASSWORD";
inline constexpr std::string_view kAndroidKeyAlias = "SLASH_ANDROID_KEY_ALIAS";
inline constexpr std::string_view kAndroidKeyPassword = "SLASH_ANDROID_KEY_PASSWORD";
inline constexpr std::string_view kBundletoolPath = "SLASH_BUNDLETOOL_PATH";
inline constexpr std::string_view kIosProvisioningProfile = "SLASH_IOS_PROVISIONING_PROFILE";

inline constexpr std::string_view kAndroidFormatApk = "apk";
inline constexpr std::string_view kAndroidFormatAab = "aab";
inline constexpr std::string_view kAndroidFormatBoth = "both";

inline constexpr std::string_view kIosDevice = "device";
inline constexpr std::string_view kIosSimulator = "simulator";
inline constexpr std::string_view kIosPackageIpa = "ipa";
inline constexpr std::string_view kIosPackageXcarchive = "xcarchive";
inline constexpr std::string_view kIosPackageAppStore = "app-store";

inline constexpr std::string_view kAdHocIdentity = "-";
inline constexpr std::string_view kDefaultTimestampUrl = "http://timestamp.digicert.com";

inline constexpr std::string_view kMacosPackageApp = "app";
inline constexpr std::string_view kMacosPackageDmg = "dmg";
inline constexpr std::string_view kMacosPackagePkg = "pkg";

inline constexpr std::string_view kWindowsPackageFolder = "folder";
inline constexpr std::string_view kWindowsPackageMsix = "msix";

inline constexpr std::string_view kLinuxPackageFolder = "folder";
inline constexpr std::string_view kLinuxPackageAppImage = "appimage";

struct MacosOptions {
    std::string codesign_identity = std::string(kAdHocIdentity);
    std::string entitlements;
    bool notarize = false;
    std::string package = std::string(kMacosPackageApp);
    std::string installer_identity;
};

struct WindowsOptions {
    bool sign = false;
    bool sign_dlls = true;
    std::string timestamp_url = std::string(kDefaultTimestampUrl);
    std::string package = std::string(kWindowsPackageFolder);
    std::string publisher;
};

inline constexpr std::string_view kLinuxX86_64 = "x86_64";
inline constexpr std::string_view kLinuxArm64 = "arm64";

struct LinuxOptions {
    std::string arch = std::string(kLinuxX86_64);
    std::string package = std::string(kLinuxPackageFolder);
};

struct AndroidOptions {
    std::vector<std::string> abis = kDefaultAndroidAbis;
    std::string format = std::string(kAndroidFormatApk);
    std::string package;
    std::int64_t version_code = 0;
    std::string icon_foreground;
    std::string icon_background = "#ffffff";
    std::map<std::string, std::string> manifest_placeholders;
    bool minify = false;
    std::string proguard_rules;
};

struct IosOptions {
    std::string team_id;
    std::string destination = std::string(kIosSimulator);
    std::string package = std::string(kIosPackageIpa);
    std::string bundle_id;
    std::string codesign_identity;
    std::string entitlements;
    std::string privacy_manifest;
    bool uses_non_exempt_encryption = false;
    std::int64_t build_number = 0;
    std::string icon_background = "#ffffff";
};

struct Preset {
    std::string name;
    std::string platform;
    std::string output;
    bool debug = false;
    std::string icon;
    std::string model_quality;
    std::optional<std::vector<std::string>> sdks;
    bool dedicated_server = false;
    MacosOptions macos;
    WindowsOptions windows;
    AndroidOptions android;
    LinuxOptions linux_options;
    IosOptions ios;
};

using Presets = std::map<std::string, Preset, std::less<>>;

[[nodiscard]] json::Value presets_schema();

[[nodiscard]] std::vector<json::ValidationError> validate_presets(const json::Value& presets);

[[nodiscard]] Result<Presets> parse_presets(const json::Value& presets);

[[nodiscard]] Result<Presets> load_presets(std::string_view folder);

[[nodiscard]] std::string android_package_problem(std::string_view name);

[[nodiscard]] std::string ios_bundle_id_problem(std::string_view id);

[[nodiscard]] Result<std::int64_t> android_version_code(std::string_view version);

[[nodiscard]] Result<Preset> find_preset(const Presets& presets, std::string_view target);

}
