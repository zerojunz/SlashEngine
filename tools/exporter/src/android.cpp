#include "android.hpp"

#include "slash/core/log.hpp"
#include "slash/exporter/presets.hpp"
#include "slash/exporter/toolchains.hpp"
#include "slash/platform/file.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <iterator>
#include <optional>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

namespace slash::exporter {
namespace {

namespace fs = std::filesystem;
using detail::environment;
using detail::Failure;
using detail::find_on_path;

constexpr std::string_view kDebugKeystorePassword = "android";
constexpr std::string_view kDebugKeyAlias = "androiddebugkey";
constexpr std::string_view kDebugKeystorePasswordEnv = "SLASH_ANDROID_DEBUG_KEYSTORE_PASSWORD";
constexpr std::string_view kActivity = "org.slashengine.GameActivity";
constexpr std::string_view kLogTag = "SlashEngine";
constexpr auto kTestTimeout = std::chrono::seconds(120);
constexpr auto kLaunchGrace = std::chrono::seconds(20);

#ifdef _WIN32
constexpr std::string_view kExe = ".exe";
constexpr std::string_view kScript = ".bat";
constexpr char kPathSeparator = ';';
#else
constexpr std::string_view kExe{};
constexpr std::string_view kScript{};
constexpr char kPathSeparator = ':';
#endif

bool is_file(const fs::path& path) {
    std::error_code error;
    return fs::is_regular_file(path, error);
}

bool is_folder(const fs::path& path) {
    std::error_code error;
    return !path.empty() && fs::is_directory(path, error);
}

std::vector<int> parse_version(std::string_view text) {
    std::vector<int> parts;
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t end = text.find('.', start);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        const std::string_view part = text.substr(start, end - start);
        if (part.empty() || part.size() > 9 ||
            !std::ranges::all_of(part, [](char c) { return c >= '0' && c <= '9'; })) {
            return {};
        }
        int value = 0;
        for (const char c : part) {
            value = value * 10 + (c - '0');
        }
        parts.push_back(value);
        start = end + 1;
    }
    return parts;
}

std::optional<fs::path> newest_folder(const fs::path& parent, std::string_view prefix, int minimum,
                                      std::string_view required) {
    std::optional<fs::path> best;
    std::vector<int> best_version;
    std::error_code error;
    for (auto it = fs::directory_iterator(parent, error); !error && it != fs::directory_iterator();
         it.increment(error)) {
        const std::string name = it->path().filename().string();
        if (!name.starts_with(prefix)) {
            continue;
        }
        const std::vector<int> version =
            parse_version(std::string_view(name).substr(prefix.size()));
        if (version.empty() || version.front() < minimum ||
            (!required.empty() && !is_file(it->path() / required))) {
            continue;
        }
        if (!best || version > best_version) {
            best = it->path();
            best_version = version;
        }
    }
    return best;
}

std::string read_property(const fs::path& file, std::string_view key) {
    auto text = platform::read_file(file.string());
    if (!text) {
        return {};
    }
    std::string_view rest = text.value();
    while (!rest.empty()) {
        const std::size_t end = std::min(rest.find('\n'), rest.size());
        const std::string_view line = rest.substr(0, end);
        rest.remove_prefix(std::min(end + 1, rest.size()));
        const std::size_t equals = line.find('=');
        if (equals == std::string_view::npos) {
            continue;
        }
        std::string_view name = line.substr(0, equals);
        std::string_view value = line.substr(equals + 1);
        const auto trim = [](std::string_view& part) {
            while (!part.empty() && (part.front() == ' ' || part.front() == '"')) {
                part.remove_prefix(1);
            }
            while (!part.empty() &&
                   (part.back() == ' ' || part.back() == '"' || part.back() == '\r')) {
                part.remove_suffix(1);
            }
        };
        trim(name);
        trim(value);
        if (name == key) {
            return std::string(value);
        }
    }
    return {};
}

int major_version(std::string_view version) {
    std::vector<int> parts;
    const std::size_t end = version.find_first_not_of("0123456789.");
    parts = parse_version(version.substr(0, end == std::string_view::npos ? version.size() : end));
    if (parts.empty()) {
        return 0;
    }
    return parts.front() == 1 && parts.size() > 1 ? parts[1] : parts.front();
}

std::string home_folder() {
#ifdef _WIN32
    return environment("USERPROFILE");
#else
    return environment("HOME");
#endif
}

std::vector<fs::path> default_sdk_folders() {
    std::vector<fs::path> folders;
#if defined(__APPLE__)
    folders.push_back(fs::path(home_folder()) / "Library" / "Android" / "sdk");
#elif defined(_WIN32)
    folders.push_back(fs::path(environment("LOCALAPPDATA")) / "Android" / "Sdk");
#else
    folders.push_back(fs::path(home_folder()) / "Android" / "Sdk");
#endif
    return folders;
}

std::vector<fs::path> default_java_homes() {
    std::vector<fs::path> folders;
#if defined(__APPLE__)
    folders.emplace_back("/Applications/Android Studio.app/Contents/jbr/Contents/Home");
#elif defined(_WIN32)
    folders.emplace_back("C:/Program Files/Android/Android Studio/jbr");
#else
    folders.emplace_back("/opt/android-studio/jbr");
    folders.push_back(fs::path(home_folder()) / "android-studio" / "jbr");
#endif
    return folders;
}

bool is_jdk(const fs::path& home) {
    const fs::path bin = home / "bin";
    return is_file(bin / ("javac" + std::string(kExe))) &&
           is_file(bin / ("jar" + std::string(kExe))) &&
           is_file(bin / ("keytool" + std::string(kExe)));
}

Result<std::string> find_java(const AndroidSearch& search) {
    std::vector<fs::path> candidates;
    if (!search.java_home.empty()) {
        candidates.emplace_back(search.java_home);
    } else {
        if (const std::string home = environment("JAVA_HOME"); !home.empty()) {
            candidates.emplace_back(home);
        }
        if (const auto install = android_install()) {
            if (fs::path home = installed_android(*install, toolchains_dir()).java_home;
                !home.empty()) {
                candidates.push_back(std::move(home));
            }
        }
        for (fs::path& folder : default_java_homes()) {
            candidates.push_back(std::move(folder));
        }
        if (const std::string javac = find_on_path("javac"); !javac.empty()) {
            std::error_code error;
            const fs::path real = fs::canonical(javac, error);
            if (!error) {
                candidates.push_back(real.parent_path().parent_path());
            }
        }
    }
    std::string too_old;
    for (const fs::path& home : candidates) {
        if (!is_jdk(home)) {
            continue;
        }
        const std::string version = read_property(home / "release", "JAVA_VERSION");
        if (!version.empty() && major_version(version) < kAndroidMinJava) {
            too_old = version;
            continue;
        }
        return home.string();
    }
    std::string message = "Android exports need JDK " + std::to_string(kAndroidMinJava) +
                          " or newer with javac, jar and keytool";
    if (!too_old.empty()) {
        message += " (found Java " + too_old + ")";
    }
    message += "; install one with slash-cli toolchain install jdk, or install Android Studio or "
               "another JDK and set JAVA_HOME";
    return make_error(ErrorCode::NotFound, std::move(message));
}

Result<std::string> find_ndk(const AndroidSearch& search, const fs::path& sdk) {
    std::vector<fs::path> candidates;
    if (!search.ndk.empty()) {
        candidates.emplace_back(search.ndk);
    } else {
        for (const std::string_view name :
             {"ANDROID_NDK_HOME", "ANDROID_NDK_ROOT", "ANDROID_NDK"}) {
            if (const std::string value = environment(name); !value.empty()) {
                candidates.emplace_back(value);
            }
        }
        std::vector<std::pair<std::vector<int>, fs::path>> installed;
        std::error_code error;
        for (auto it = fs::directory_iterator(sdk / "ndk", error);
             !error && it != fs::directory_iterator(); it.increment(error)) {
            if (std::vector<int> version = parse_version(it->path().filename().string());
                !version.empty()) {
                installed.emplace_back(std::move(version), it->path());
            }
        }
        std::ranges::sort(installed,
                          [](const auto& a, const auto& b) { return a.first > b.first; });
        for (auto& [version, path] : installed) {
            candidates.push_back(std::move(path));
        }
    }
    for (const fs::path& ndk : candidates) {
        if (!is_file(ndk / "build" / "cmake" / "android.toolchain.cmake")) {
            continue;
        }
        if (major_version(read_property(ndk / "source.properties", "Pkg.Revision")) >=
            kAndroidMinNdk) {
            return ndk.string();
        }
    }
    return make_error(ErrorCode::NotFound,
                      "Android exports need NDK r" + std::to_string(kAndroidMinNdk) +
                          " or newer; install it with sdkmanager \"ndk;27.3.13750724\" or set "
                          "ANDROID_NDK_HOME");
}

std::string tool(const AndroidTools& tools, std::string_view name, std::string_view suffix) {
    return (fs::path(tools.build_tools) / (std::string(name) + std::string(suffix))).string();
}

std::string java_tool(const AndroidTools& tools, std::string_view name) {
    return (fs::path(tools.java_home) / "bin" / (std::string(name) + std::string(kExe))).string();
}

std::string adb_path(const AndroidTools& tools) {
    return (fs::path(tools.sdk) / "platform-tools" / ("adb" + std::string(kExe))).string();
}

bool ends_with_jar(std::string_view path) {
    if (path.size() < 4) {
        return false;
    }
    const std::string_view tail = path.substr(path.size() - 4);
    if (tail[0] != '.') {
        return false;
    }
    const auto lower = [](char ch) {
        return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
    };
    return lower(tail[1]) == 'j' && lower(tail[2]) == 'a' && lower(tail[3]) == 'r';
}

std::vector<std::string> bundletool_invocation(const std::string& java_exe,
                                               const std::string& bundletool_path) {
    if (ends_with_jar(bundletool_path)) {
        return {java_exe, "-jar", bundletool_path};
    }
    return {bundletool_path};
}

std::string java_sources(const fs::path& folder);

bool ensure_debug_keystore(const AndroidTools& tools, const detail::AndroidKey& key,
                           const platform::ProcessOptions& process, Failure& failure) {
    if (key.release || is_file(key.keystore)) {
        return true;
    }
    std::error_code error;
    fs::create_directories(fs::path(key.keystore).parent_path(), error);
    return detail::step("sign",
                        {java_tool(tools, "keytool"), "-genkeypair", "-noprompt", "-keystore",
                         key.keystore, "-storepass", std::string(kDebugKeystorePassword), "-alias",
                         std::string(kDebugKeyAlias), "-keypass",
                         std::string(kDebugKeystorePassword), "-keyalg", "RSA", "-keysize", "2048",
                         "-validity", "10000", "-dname", "CN=Android Debug,O=Android,C=US"},
                        process, failure);
}

bool compile_android_resources(const AndroidTools& tools, const fs::path& tree,
                               const AndroidResources& resources, const fs::path& compiled,
                               const fs::path& gen, std::vector<std::string>& link,
                               const platform::ProcessOptions& process, Failure& failure) {
    std::error_code error;
    if (const fs::path res = tree / "res"; fs::is_directory(res, error)) {
        const std::string flat = (compiled / "game.zip").string();
        if (!detail::step("package",
                          {tool(tools, "aapt2", kExe), "compile", "--dir",
                           fs::absolute(res, error).string(), "-o", flat},
                          process, failure)) {
            return false;
        }
        link.push_back(flat);
    }
    error.clear();
    for (std::size_t i = resources.folders.size(); i-- > 0;) {
        const std::string flat = (compiled / (std::to_string(i) + ".zip")).string();
        if (!detail::step("package",
                          {tool(tools, "aapt2", kExe), "compile", "--dir",
                           fs::absolute(resources.folders[i], error).string(), "-o", flat},
                          process, failure)) {
            return false;
        }
        link.insert(link.end(), {"-R", flat});
    }
    if (!resources.folders.empty()) {
        link.emplace_back("--auto-add-overlay");
    }
    if (!resources.packages.empty()) {
        std::string packages;
        for (const std::string& package : resources.packages) {
            packages += (packages.empty() ? "" : ":") + package;
        }
        link.insert(link.end(), {"--java", gen.string(), "--extra-packages", packages});
    }
    return true;
}

bool compile_android_java_and_dex(const AndroidTools& tools, const detail::ApkInfo& info,
                                  const fs::path& tree, const AndroidResources& resources,
                                  const std::string& android_jar, const fs::path& stage_work,
                                  const fs::path& classes, const fs::path& dex, const fs::path& gen,
                                  const fs::path& aapt_proguard, const fs::path& mapping_file,
                                  const platform::ProcessOptions& process, Failure& failure) {
    std::error_code error;
    std::vector<std::string> jars;
    for (const fs::directory_entry& entry : fs::directory_iterator(tree / "jars", error)) {
        if (entry.path().extension() == ".jar") {
            jars.push_back(fs::absolute(entry.path(), error).string());
        }
    }
    error.clear();
    std::ranges::sort(jars);
    std::string classpath = android_jar;
    for (const std::string& jar : jars) {
        classpath += kPathSeparator;
        classpath += jar;
    }

    const fs::path sources = stage_work / "sources.txt";
    const std::string classes_jar = (stage_work / "classes.jar").string();
    std::vector<std::string> proguard_files;
    std::string mapping_path;
    if (info.minify) {
        auto d8_jar = detail::android_r8_jar(tools);
        if (!d8_jar) {
            failure = {"package", d8_jar.error().message, {}};
            return false;
        }
        const fs::path keep_file = stage_work / "engine-keep.pro";
        if (!platform::write_file(keep_file.string(), detail::android_baseline_keep_rules())) {
            failure = {"package", "could not write " + detail::display(keep_file), {}};
            return false;
        }
        proguard_files.push_back(keep_file.string());
        if (is_file(aapt_proguard)) {
            proguard_files.push_back(aapt_proguard.string());
        }
        for (const std::string& file : resources.proguard_files) {
            proguard_files.push_back(file);
        }
        if (!info.proguard_rules.empty()) {
            proguard_files.push_back(info.proguard_rules);
        }
        mapping_path = mapping_file.string();
    }
    const std::vector<std::string> dex_cmd = detail::android_dex_args(
        tools, info, android_jar, dex, classes_jar, jars, proguard_files, mapping_path);

    if (!platform::write_file(sources.string(), java_sources(tree / "java") + java_sources(gen))) {
        failure = {"package", "could not write " + detail::display(sources), {}};
        return false;
    }
    return detail::step("package",
                        {java_tool(tools, "javac"), "-encoding", "UTF-8", "-source", "11",
                         "-target", "11", "-Xlint:-options", "-nowarn", "-classpath", classpath,
                         "-d", classes.string(), "@" + sources.string()},
                        process, failure) &&
           detail::step("package",
                        {java_tool(tools, "jar"), "--create", "--file", classes_jar, "-C",
                         classes.string(), "."},
                        process, failure) &&
           detail::step("package", dex_cmd, process, failure);
}

void copy_proguard_mapping(const fs::path& mapping_file, const fs::path& artifact_path) {
    std::error_code error;
    if (!is_file(mapping_file)) {
        return;
    }
    fs::create_directories(artifact_path.parent_path(), error);
    fs::copy_file(mapping_file, artifact_path.parent_path() / "mapping.txt",
                  fs::copy_options::overwrite_existing, error);
}

std::string find_bundletool_jar_in(const fs::path& folder) {
    const fs::path plain = folder / "bundletool.jar";
    if (is_file(plain)) {
        return plain.string();
    }
    std::vector<fs::path> matches;
    std::error_code error;
    for (auto it = fs::directory_iterator(folder, error); !error && it != fs::directory_iterator();
         it.increment(error)) {
        const std::string name = it->path().filename().string();
        if (name.starts_with("bundletool-all") && ends_with_jar(name) && is_file(it->path())) {
            matches.push_back(it->path());
        }
    }
    if (matches.empty()) {
        return {};
    }
    std::ranges::sort(matches);
    return matches.back().string();
}

std::string android_user_home() {
    if (std::string home = environment("ANDROID_USER_HOME"); !home.empty()) {
        return home;
    }
    return (fs::path(home_folder()) / ".android").string();
}

std::string java_sources(const fs::path& folder) {
    std::vector<std::string> files;
    std::error_code error;
    for (auto it = fs::recursive_directory_iterator(folder, error);
         !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
        if (it->path().extension() == ".java") {
            files.push_back(fs::absolute(it->path(), error).generic_string());
        }
    }
    std::ranges::sort(files);
    std::string text;
    for (const std::string& file : files) {
        text += '"' + file + "\"\n";
    }
    return text;
}

std::optional<std::string> adb(const AndroidTools& tools, const std::string& serial,
                               std::vector<std::string> args, int tail_lines = 40,
                               std::size_t max_line_length = 300) {
    std::vector<std::string> command{adb_path(tools)};
    if (!serial.empty()) {
        command.insert(command.end(), {"-s", serial});
    }
    command.insert(command.end(), std::make_move_iterator(args.begin()),
                   std::make_move_iterator(args.end()));
    platform::ProcessOptions process;
    process.tail_lines = tail_lines;
    process.max_line_length = max_line_length;
    auto result = platform::run_process(command, process);
    if (!result || result.value().exit_code != 0) {
        return std::nullopt;
    }
    return std::move(result).value().tail;
}

std::string find_device(const AndroidTools& tools) {
    if (std::string serial = environment("ANDROID_SERIAL"); !serial.empty()) {
        return serial;
    }
    const std::optional<std::string> devices = adb(tools, {}, {"devices"});
    if (!devices) {
        return {};
    }
    std::string_view rest = *devices;
    while (!rest.empty()) {
        const std::size_t end = std::min(rest.find('\n'), rest.size());
        std::string_view line = rest.substr(0, end);
        rest.remove_prefix(std::min(end + 1, rest.size()));
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        const std::size_t tab = line.find('\t');
        if (tab != std::string_view::npos && line.substr(tab + 1) == "device") {
            return std::string(line.substr(0, tab));
        }
    }
    return {};
}

}

Result<AndroidTools> find_android_tools(const AndroidSearch& search) {
    AndroidTools tools;
    std::vector<fs::path> sdks;
    if (!search.sdk.empty()) {
        sdks.emplace_back(search.sdk);
    } else {
        for (const std::string_view name : {"ANDROID_HOME", "ANDROID_SDK_ROOT"}) {
            if (const std::string value = environment(name); !value.empty()) {
                sdks.emplace_back(value);
            }
        }
        sdks.push_back(toolchains_dir() / kAndroidSdk);
        for (fs::path& folder : default_sdk_folders()) {
            sdks.push_back(std::move(folder));
        }
    }
    const auto sdk = std::ranges::find_if(sdks, [](const fs::path& folder) {
        return is_folder(folder / "build-tools") || is_folder(folder / "platforms");
    });
    if (sdk == sdks.end()) {
        return make_error(ErrorCode::NotFound,
                          "Android exports need the Android SDK; install it with slash-cli "
                          "toolchain install android --accept-android-sdk-license, which accepts "
                          "Google's Android SDK License Agreement (" +
                              std::string(kAndroidSdkLicense) +
                              "), or install Android Studio and set ANDROID_HOME");
    }
    tools.sdk = sdk->string();

    const std::optional<fs::path> build_tools =
        newest_folder(*sdk / "build-tools", "", kAndroidMinBuildTools, "aapt2" + std::string(kExe));
    if (!build_tools) {
        return make_error(ErrorCode::NotFound,
                          "Android exports need build tools " +
                              std::to_string(kAndroidMinBuildTools) +
                              " or newer; install them with sdkmanager \"build-tools;36.0.0\"");
    }
    tools.build_tools = build_tools->string();

    const std::optional<fs::path> platform =
        newest_folder(*sdk / "platforms", "android-", kAndroidTargetSdk, "android.jar");
    if (!platform) {
        return make_error(
            ErrorCode::NotFound,
            "Android exports need the Android " + std::to_string(kAndroidTargetSdk) +
                " platform or newer; install it with sdkmanager \"platforms;android-" +
                std::to_string(kAndroidTargetSdk) + "\"");
    }
    tools.platform = platform->string();

    auto ndk = find_ndk(search, *sdk);
    if (!ndk) {
        return ndk.error();
    }
    tools.ndk = std::move(ndk).value();

    auto java = find_java(search);
    if (!java) {
        return java.error();
    }
    tools.java_home = std::move(java).value();
    return tools;
}

namespace detail {

bool prepare_android_key(bool debug, AndroidKey& key, Failure& failure) {
    const std::string keystore = environment(kAndroidKeystorePath);
    if (!debug && !keystore.empty()) {
        if (!is_file(keystore)) {
            failure = {"options",
                       std::string(kAndroidKeystorePath) + " names " + keystore +
                           ", which does not exist",
                       {}};
            return false;
        }
        if (environment(kAndroidKeystorePassword).empty()) {
            failure = {"options",
                       "signing with the keystore in " + std::string(kAndroidKeystorePath) +
                           " needs its password in " + std::string(kAndroidKeystorePassword),
                       {}};
            return false;
        }
        key.release = true;
        key.keystore = keystore;
        key.key_alias = environment(kAndroidKeyAlias);
        key.storepass_env = std::string(kAndroidKeystorePassword);
        key.keypass_env = environment(kAndroidKeyPassword).empty()
                              ? std::string(kAndroidKeystorePassword)
                              : std::string(kAndroidKeyPassword);
        key.signer_args = {"--ks", keystore, "--ks-pass", "env:" + key.storepass_env};
        if (!key.key_alias.empty()) {
            key.signer_args.insert(key.signer_args.end(), {"--ks-key-alias", key.key_alias});
        }
        key.signer_args.insert(key.signer_args.end(), {"--key-pass", "env:" + key.keypass_env});
        return true;
    }
    key.release = false;
    key.keystore = (fs::path(android_user_home()) / "debug.keystore").string();
    key.key_alias = std::string(kDebugKeyAlias);
    key.storepass_env = std::string(kDebugKeystorePasswordEnv);
    key.keypass_env = std::string(kDebugKeystorePasswordEnv);
    const std::string password = "pass:" + std::string(kDebugKeystorePassword);
    key.signer_args = {"--ks",           key.keystore,  "--ks-pass",  password,
                       "--ks-key-alias", key.key_alias, "--key-pass", password};
    return true;
}

Result<std::string> find_jarsigner(const AndroidTools& tools) {
    const std::string path = java_tool(tools, "jarsigner");
    if (is_file(path)) {
        return path;
    }
    return make_error(ErrorCode::NotFound,
                      "Android App Bundle (.aab) exports need jarsigner from JDK " +
                          std::to_string(kAndroidMinJava) + " or newer (missing " + path + ")");
}

Result<std::string> find_bundletool(const fs::path& toolchains) {
    if (const std::string override_path = environment(kBundletoolPath); !override_path.empty()) {
        if (is_file(override_path)) {
            return override_path;
        }
        return make_error(ErrorCode::NotFound, std::string(kBundletoolPath) + " names " +
                                                   override_path + ", which does not exist");
    }
    const fs::path dir = toolchains.empty() ? toolchains_dir() : toolchains;
    const Toolchain pinned = bundletool();
    if (const auto installed = installed_toolchain(pinned, dir)) {
        const fs::path jar = *installed / bundletool_jar();
        if (is_file(jar)) {
            return jar.string();
        }
    }
    if (const std::string found = find_bundletool_jar_in(dir / "bundletool"); !found.empty()) {
        return found;
    }
    if (const std::string found = find_bundletool_jar_in(dir); !found.empty()) {
        return found;
    }
    if (const std::string on_path = find_on_path("bundletool"); !on_path.empty()) {
        return on_path;
    }
    return make_error(
        ErrorCode::NotFound,
        "Android App Bundle (.aab) exports need bundletool; install it with slash-cli toolchain "
        "install bundletool, set " +
            std::string(kBundletoolPath) + ", or put bundletool on PATH");
}

platform::ProcessOptions android_process(const AndroidTools& tools,
                                         platform::ProcessOptions process) {
    process.environment.emplace_back("JAVA_HOME", tools.java_home);
    process.environment.emplace_back("PATH", (fs::path(tools.java_home) / "bin").string() +
                                                 kPathSeparator + environment("PATH"));
    return process;
}

std::string android_ninja(const AndroidTools& tools) {
    if (std::string ninja = find_on_path("ninja"); !ninja.empty()) {
        return ninja;
    }
    const std::optional<fs::path> cmake =
        newest_folder(fs::path(tools.sdk) / "cmake", "", 3, "bin/ninja" + std::string(kExe));
    return cmake ? (*cmake / "bin" / ("ninja" + std::string(kExe))).string() : std::string();
}

std::vector<std::string> android_configure_args(const AndroidTools& tools, const std::string& abi,
                                                const std::string& package) {
    return {
        "-DCMAKE_TOOLCHAIN_FILE=" +
            (fs::path(tools.ndk) / "build" / "cmake" / "android.toolchain.cmake").generic_string(),
        "-DANDROID_ABI=" + abi,
        "-DANDROID_PLATFORM=android-" + std::to_string(kAndroidMinSdk),
        "-DSLASH_ANDROID_PACKAGE=" + package,
    };
}

std::string android_baseline_keep_rules() {
    return "-keepattributes Signature,InnerClasses,EnclosingMethod,*Annotation*,SourceFile,"
           "LineNumberTable\n"
           "-keepclasseswithmembernames class * {\n"
           "    native <methods>;\n"
           "}\n"
           "-keep class org.libsdl.app.** { *; }\n"
           "-keep class org.slashengine.** { *; }\n"
           "-keep class com.slashengine.** { *; }\n"
           "-keepclassmembers enum * {\n"
           "    public static **[] values();\n"
           "    public static ** valueOf(java.lang.String);\n"
           "}\n"
           "-dontwarn android.os.**\n";
}

std::vector<std::string> android_aapt2_link_args(const AndroidTools& tools, const ApkInfo& info,
                                                 const std::string& output_apk,
                                                 const fs::path& tree,
                                                 const std::string& android_jar, bool proto_format,
                                                 const std::string& aapt_proguard_path) {
    std::vector<std::string> link{tool(tools, "aapt2", kExe),
                                  "link",
                                  "-o",
                                  output_apk,
                                  "--manifest",
                                  (tree / "AndroidManifest.xml").string(),
                                  "-I",
                                  android_jar,
                                  "-A",
                                  (tree / "assets").string(),
                                  "--min-sdk-version",
                                  std::to_string(kAndroidMinSdk),
                                  "--target-sdk-version",
                                  std::to_string(kAndroidTargetSdk),
                                  "--version-code",
                                  std::to_string(info.version_code),
                                  "--version-name",
                                  info.version_name};
    if (proto_format) {
        link.emplace_back("--proto-format");
    }
    if (info.debug) {
        link.emplace_back("--debug-mode");
    }
    if (!aapt_proguard_path.empty()) {
        link.insert(link.end(), {"--proguard", aapt_proguard_path});
    }
    return link;
}

Result<std::string> android_r8_jar(const AndroidTools& tools) {
    const fs::path d8_jar = fs::path(tools.build_tools) / "lib" / "d8.jar";
    if (!is_file(d8_jar)) {
        return make_error(ErrorCode::NotFound, "R8 minification needs " + detail::display(d8_jar) +
                                                   ", which is missing");
    }
    return d8_jar.string();
}

std::vector<std::string> android_dex_args(const AndroidTools& tools, const ApkInfo& info,
                                          const std::string& android_jar, const fs::path& dex_dir,
                                          const std::string& classes_jar,
                                          const std::vector<std::string>& jars,
                                          const std::vector<std::string>& proguard_files,
                                          const std::string& mapping_path) {
    if (!info.minify) {
        std::vector<std::string> d8{tool(tools, "d8", kScript),
                                    info.debug ? "--debug" : "--release",
                                    "--min-api",
                                    std::to_string(kAndroidMinSdk),
                                    "--lib",
                                    android_jar,
                                    "--output",
                                    dex_dir.string(),
                                    classes_jar};
        d8.insert(d8.end(), jars.begin(), jars.end());
        return d8;
    }
    const std::string d8_jar = (fs::path(tools.build_tools) / "lib" / "d8.jar").string();
    std::vector<std::string> r8{java_tool(tools, "java"),
                                "-cp",
                                d8_jar,
                                "com.android.tools.r8.R8",
                                "--release",
                                "--min-api",
                                std::to_string(kAndroidMinSdk),
                                "--lib",
                                android_jar,
                                "--output",
                                dex_dir.string()};
    for (const std::string& rules_file : proguard_files) {
        if (!rules_file.empty()) {
            r8.insert(r8.end(), {"--pg-conf", rules_file});
        }
    }
    if (!mapping_path.empty()) {
        r8.insert(r8.end(), {"--pg-map-output", mapping_path});
    }
    r8.push_back(classes_jar);
    r8.insert(r8.end(), jars.begin(), jars.end());
    return r8;
}

Result<void> stage_aab_base_module(const fs::path& proto_apk, const fs::path& dex_dir,
                                   const fs::path& lib_dir, const fs::path& work_dir,
                                   const fs::path& base_zip_out, const std::string& log_path) {
    std::error_code error;
    const fs::path abs_work = fs::absolute(work_dir, error);
    const fs::path unpacked = abs_work / "proto";
    const fs::path staging = abs_work / "base";
    fs::remove_all(unpacked, error);
    fs::remove_all(staging, error);
    error.clear();

    if (auto ok = detail::safe_unpack_archive(proto_apk, unpacked, log_path); !ok) {
        return ok.error();
    }
    const fs::path manifest_src = unpacked / "AndroidManifest.xml";
    if (!is_file(manifest_src)) {
        return make_error(ErrorCode::InvalidArgument,
                          display(proto_apk) + ": proto APK has no AndroidManifest.xml");
    }
    fs::create_directories(staging / "manifest", error);
    if (error) {
        return make_error(ErrorCode::PlatformFailure, "could not create " +
                                                          display(staging / "manifest") + ": " +
                                                          error.message());
    }
    fs::copy_file(manifest_src, staging / "manifest" / "AndroidManifest.xml",
                  fs::copy_options::overwrite_existing, error);
    if (error) {
        return make_error(ErrorCode::PlatformFailure,
                          "could not copy AndroidManifest.xml: " + error.message());
    }
    if (const fs::path resources_pb = unpacked / "resources.pb"; is_file(resources_pb)) {
        fs::copy_file(resources_pb, staging / "resources.pb", fs::copy_options::overwrite_existing,
                      error);
        if (error) {
            return make_error(ErrorCode::PlatformFailure,
                              "could not copy resources.pb: " + error.message());
        }
    }
    for (const char* name : {"res", "assets"}) {
        const fs::path src = unpacked / name;
        if (is_folder(src)) {
            fs::copy(src, staging / name,
                     fs::copy_options::recursive | fs::copy_options::overwrite_existing, error);
            if (error) {
                return make_error(ErrorCode::PlatformFailure,
                                  "could not copy " + std::string(name) + ": " + error.message());
            }
        }
    }
    if (is_folder(dex_dir)) {
        for (auto it = fs::directory_iterator(dex_dir, error);
             !error && it != fs::directory_iterator(); it.increment(error)) {
            const std::string name = it->path().filename().string();
            if (is_file(it->path()) && name.starts_with("classes") &&
                it->path().extension() == ".dex") {
                fs::create_directories(staging / "dex", error);
                fs::copy_file(it->path(), staging / "dex" / name,
                              fs::copy_options::overwrite_existing, error);
                if (error) {
                    return make_error(ErrorCode::PlatformFailure,
                                      "could not copy " + name + ": " + error.message());
                }
            }
        }
        error.clear();
    }
    if (is_folder(lib_dir)) {
        for (auto abi_it = fs::directory_iterator(lib_dir, error);
             !error && abi_it != fs::directory_iterator(); abi_it.increment(error)) {
            if (!is_folder(abi_it->path())) {
                continue;
            }
            const std::string abi = abi_it->path().filename().string();
            for (auto file_it = fs::directory_iterator(abi_it->path(), error);
                 !error && file_it != fs::directory_iterator(); file_it.increment(error)) {
                if (is_file(file_it->path()) && file_it->path().extension() == ".so") {
                    fs::create_directories(staging / "lib" / abi, error);
                    fs::copy_file(file_it->path(),
                                  staging / "lib" / abi / file_it->path().filename(),
                                  fs::copy_options::overwrite_existing, error);
                    if (error) {
                        return make_error(ErrorCode::PlatformFailure,
                                          "could not copy native library " +
                                              file_it->path().filename().string() + ": " +
                                              error.message());
                    }
                }
            }
        }
        error.clear();
    }

    std::vector<std::string> top_entries;
    for (auto it = fs::directory_iterator(staging, error); !error && it != fs::directory_iterator();
         it.increment(error)) {
        top_entries.push_back(it->path().filename().string());
    }
    if (error || top_entries.empty()) {
        return make_error(ErrorCode::PlatformFailure,
                          "AAB base module staging folder is empty or unreadable");
    }
    std::ranges::sort(top_entries);

    const fs::path abs_zip = fs::absolute(base_zip_out, error);
    fs::create_directories(abs_zip.parent_path(), error);
    fs::remove(abs_zip, error);
    error.clear();

    std::vector<std::string> command{"cmake",          "-E",           "tar", "cf",
                                     abs_zip.string(), "--format=zip", "--"};
    command.insert(command.end(), top_entries.begin(), top_entries.end());
    platform::ProcessOptions zip_process;
    zip_process.working_directory = staging.string();
    zip_process.log_path = log_path;
    zip_process.tail_lines = 10;
    auto zipped = platform::run_process(command, zip_process);
    if (!zipped || zipped.value().exit_code != 0) {
        return make_error(ErrorCode::PlatformFailure,
                          "could not pack base.zip: " + tail_of(zipped));
    }
    return {};
}

std::vector<std::string> android_bundletool_build_args(const std::string& java_exe,
                                                       const std::string& bundletool_path,
                                                       const std::string& base_zip,
                                                       const std::string& output_aab) {
    std::vector<std::string> cmd = bundletool_invocation(java_exe, bundletool_path);
    cmd.insert(cmd.end(), {"build-bundle", "--modules=" + base_zip, "--output=" + output_aab});
    return cmd;
}

std::vector<std::string> android_bundletool_validate_args(const std::string& java_exe,
                                                          const std::string& bundletool_path,
                                                          const std::string& aab_path) {
    std::vector<std::string> cmd = bundletool_invocation(java_exe, bundletool_path);
    cmd.insert(cmd.end(), {"validate", "--bundle=" + aab_path});
    return cmd;
}

std::vector<std::string>
android_jarsigner_args(const std::string& jarsigner_exe, const std::string& keystore_path,
                       const std::string& key_alias, const std::string& storepass_env,
                       const std::string& keypass_env, const std::string& aab_path) {
    return {jarsigner_exe, "-keystore",    keystore_path, "-storepass:env",
            storepass_env, "-keypass:env", keypass_env,   "-digestalg",
            "SHA-256",     aab_path,       key_alias};
}

bool package_apk(const AndroidTools& tools, const AndroidKey& key, const ApkInfo& info,
                 const fs::path& tree, const AndroidResources& resources, const fs::path& work,
                 const fs::path& apk, const platform::ProcessOptions& process, Failure& failure) {
    std::error_code error;
    const fs::path apk_work = fs::absolute(work / "apk", error);
    fs::remove_all(apk_work, error);
    const fs::path classes = apk_work / "classes";
    const fs::path dex = apk_work / "dex";
    const fs::path compiled = apk_work / "res";
    const fs::path gen = apk_work / "gen";
    for (const fs::path& folder : {classes, dex, compiled, gen}) {
        if (fs::create_directories(folder, error); error) {
            break;
        }
    }
    if (error) {
        failure = {"package", "could not create " + display(apk_work) + ": " + error.message(), {}};
        return false;
    }
    const std::string android_jar = (fs::path(tools.platform) / "android.jar").string();
    const std::string unaligned = (apk_work / "unaligned.apk").string();
    const std::string aligned = (apk_work / "aligned.apk").string();
    const std::string signed_apk = (apk_work / "signed.apk").string();
    const fs::path aapt_proguard = apk_work / "aapt_rules.pro";
    const fs::path mapping_file = apk_work / "mapping.txt";

    std::vector<std::string> link =
        android_aapt2_link_args(tools, info, unaligned, tree, android_jar, false,
                                info.minify ? aapt_proguard.string() : std::string());
    if (!compile_android_resources(tools, tree, resources, compiled, gen, link, process, failure) ||
        !detail::step("package", link, process, failure) ||
        !compile_android_java_and_dex(tools, info, tree, resources, android_jar, apk_work, classes,
                                      dex, gen, aapt_proguard, mapping_file, process, failure) ||
        !detail::step("package",
                      {java_tool(tools, "jar"), "--update", "--no-compress", "--no-manifest",
                       "--file", unaligned, "-C", fs::absolute(tree, error).string(), "lib", "-C",
                       dex.string(), "."},
                      process, failure) ||
        !detail::step("package",
                      {tool(tools, "zipalign", kExe), "-f", "-P", "16", "4", unaligned, aligned},
                      process, failure)) {
        return false;
    }
    if (!ensure_debug_keystore(tools, key, process, failure)) {
        return false;
    }
    std::vector<std::string> sign{tool(tools, "apksigner", kScript), "sign",
                                  "--alignment-preserved"};
    sign.insert(sign.end(), key.signer_args.begin(), key.signer_args.end());
    sign.insert(sign.end(), {"--out", signed_apk, aligned});
    if (!detail::step("sign", sign, process, failure)) {
        return false;
    }
    fs::create_directories(apk.parent_path(), error);
    fs::copy_file(signed_apk, apk, fs::copy_options::overwrite_existing, error);
    if (error) {
        failure = {"package", "could not write " + display(apk) + ": " + error.message(), {}};
        return false;
    }
    if (info.minify) {
        copy_proguard_mapping(mapping_file, apk);
    }
    return true;
}

bool package_aab(const AndroidTools& tools, const AndroidKey& key, const ApkInfo& info,
                 const std::string& bundletool_path, const std::string& jarsigner_exe,
                 const fs::path& tree, const AndroidResources& resources, const fs::path& work,
                 const fs::path& aab, const platform::ProcessOptions& process, Failure& failure) {
    if (key.release && key.key_alias.empty()) {
        failure = {"sign",
                   "signing an Android App Bundle (.aab) with a release keystore needs " +
                       std::string(kAndroidKeyAlias),
                   {}};
        return false;
    }
    std::error_code error;
    const fs::path aab_work = fs::absolute(work / "aab", error);
    fs::remove_all(aab_work, error);
    const fs::path classes = aab_work / "classes";
    const fs::path dex = aab_work / "dex";
    const fs::path compiled = aab_work / "res";
    const fs::path gen = aab_work / "gen";
    for (const fs::path& folder : {classes, dex, compiled, gen}) {
        if (fs::create_directories(folder, error); error) {
            break;
        }
    }
    if (error) {
        failure = {"package", "could not create " + display(aab_work) + ": " + error.message(), {}};
        return false;
    }
    const std::string android_jar = (fs::path(tools.platform) / "android.jar").string();
    const std::string proto_apk = (aab_work / "base-proto.apk").string();
    const std::string base_zip = (aab_work / "base.zip").string();
    const std::string unsigned_aab = (aab_work / "unsigned.aab").string();
    const std::string signed_aab = (aab_work / "signed.aab").string();
    const fs::path aapt_proguard = aab_work / "aapt_rules.pro";
    const fs::path mapping_file = aab_work / "mapping.txt";

    std::vector<std::string> link =
        android_aapt2_link_args(tools, info, proto_apk, tree, android_jar, true,
                                info.minify ? aapt_proguard.string() : std::string());
    if (!compile_android_resources(tools, tree, resources, compiled, gen, link, process, failure) ||
        !detail::step("package", link, process, failure) ||
        !compile_android_java_and_dex(tools, info, tree, resources, android_jar, aab_work, classes,
                                      dex, gen, aapt_proguard, mapping_file, process, failure)) {
        return false;
    }
    if (auto staged = stage_aab_base_module(proto_apk, dex, tree / "lib", aab_work / "module",
                                            base_zip, process.log_path);
        !staged) {
        failure = {"package", staged.error().message, {}};
        return false;
    }
    const std::string java_exe = java_tool(tools, "java");
    if (!detail::step(
            "package",
            android_bundletool_build_args(java_exe, bundletool_path, base_zip, unsigned_aab),
            process, failure)) {
        return false;
    }
    if (!ensure_debug_keystore(tools, key, process, failure)) {
        return false;
    }
    fs::copy_file(unsigned_aab, signed_aab, fs::copy_options::overwrite_existing, error);
    if (error) {
        failure = {"sign", "could not prepare " + display(signed_aab) + ": " + error.message(), {}};
        return false;
    }
    platform::ProcessOptions sign_process = process;
    if (!key.release) {
        sign_process.environment.emplace_back(std::string(kDebugKeystorePasswordEnv),
                                              std::string(kDebugKeystorePassword));
    }
    if (!detail::step("sign",
                      android_jarsigner_args(jarsigner_exe, key.keystore, key.key_alias,
                                             key.storepass_env, key.keypass_env, signed_aab),
                      sign_process, failure) ||
        !detail::step("package",
                      android_bundletool_validate_args(java_exe, bundletool_path, signed_aab),
                      process, failure)) {
        return false;
    }
    fs::create_directories(aab.parent_path(), error);
    fs::copy_file(signed_aab, aab, fs::copy_options::overwrite_existing, error);
    if (error) {
        failure = {"package", "could not write " + display(aab) + ": " + error.message(), {}};
        return false;
    }
    if (info.minify) {
        copy_proguard_mapping(mapping_file, aab);
    }
    return true;
}

json::Value test_apk(const AndroidTools& tools, const fs::path& apk, const std::string& package,
                     const std::vector<std::string>& abis, const fs::path& log_path) {
    json::Value test;
    if (!is_file(adb_path(tools))) {
        test["skipped"] = "adb is not installed; install it with sdkmanager \"platform-tools\"";
        return test;
    }
    const std::string serial = find_device(tools);
    if (serial.empty()) {
        test["skipped"] = "no Android device or emulator is connected (adb devices)";
        return test;
    }
    test["device"] = serial;
    const std::string device_abis =
        trimmed(adb(tools, serial, {"shell", "getprop", "ro.product.cpu.abilist"}).value_or(""));
    const auto runs = std::ranges::find_if(abis, [&](const std::string& abi) {
        std::string_view rest = device_abis;
        while (!rest.empty()) {
            const std::size_t end = std::min(rest.find(','), rest.size());
            if (rest.substr(0, end) == abi) {
                return true;
            }
            rest.remove_prefix(std::min(end + 1, rest.size()));
        }
        return false;
    });
    if (runs == abis.end()) {
        test["skipped"] = "the device runs " + device_abis + ", which this APK doesn't include";
        return test;
    }

    log::info("export step", {{"step", "test"}});
    platform::ProcessOptions process;
    process.log_path = log_path.string();
    process.tail_lines = 20;
    const std::vector<std::string> device{adb_path(tools), "-s", serial};
    const auto run = [&](std::vector<std::string> args) {
        std::vector<std::string> command = device;
        command.insert(command.end(), args.begin(), args.end());
        return platform::run_process(command, process);
    };
    auto installed = run({"install", "-r", fs::absolute(apk).string()});
    if (!installed || installed.value().exit_code != 0) {
        test["passed"] = false;
        test["message"] = "adb install failed; an APK signed with another key must be "
                          "uninstalled first (adb uninstall " +
                          package + ")";
        if (installed) {
            test["tail"] = installed.value().tail;
        }
        return test;
    }
    (void)run({"logcat", "-c"});
    auto started =
        run({"shell", "am", "start", "-S", "-n", package + "/" + std::string(kActivity), "--esa",
             "args", "--headless,--ticks," + std::to_string(detail::kTestTicks)});
    if (!started || started.value().exit_code != 0) {
        test["passed"] = false;
        test["message"] = "could not start the game's activity";
        if (started) {
            test["tail"] = started.value().tail;
        }
        return test;
    }

    const auto launched = std::chrono::steady_clock::now();
    std::optional<json::Value> summary;
    const auto read_summary = [&] {
        const std::optional<std::string> lines =
            adb(tools, serial, {"logcat", "-d", "-v", "raw", "-s", std::string(kLogTag) + ":I"},
                200, 0);
        return lines ? detail::find_summary(*lines) : std::optional<json::Value>();
    };
    bool seen_running = false;
    while (std::chrono::steady_clock::now() < launched + kTestTimeout) {
        summary = read_summary();
        if (summary) {
            break;
        }
        const bool running = adb(tools, serial, {"shell", "pidof", package}).has_value();
        seen_running = seen_running || running;
        if (!running &&
            (seen_running || std::chrono::steady_clock::now() > launched + kLaunchGrace)) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }
    if (!summary) {
        summary = read_summary();
    }
    const bool passed =
        summary.has_value() && summary->find("ticks")->is_int() &&
        summary->find("ticks")->as_int() == static_cast<std::int64_t>(detail::kTestTicks);
    test["passed"] = passed;
    if (summary) {
        detail::add_summary(test, *summary);
    }
    if (!passed) {
        test["message"] = summary ? "the game stopped early"
                                  : "the game exited or timed out "
                                    "without printing its summary";
        test["tail"] = adb(tools, serial,
                           {"logcat", "-d", "-v", "brief", "-s", std::string(kLogTag),
                            "AndroidRuntime", "DEBUG", "libc"},
                           30)
                           .value_or("");
    }
    return test;
}

}
}
