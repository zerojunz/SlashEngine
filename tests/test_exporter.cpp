#include "../tools/exporter/src/android.hpp"
#include "../tools/exporter/src/ios.hpp"
#include "../tools/exporter/src/steps.hpp"
#include "gltf.hpp"
#include "jpeg.hpp"

#include "slash/audio/audio.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/log.hpp"
#include "slash/exporter/android.hpp"
#include "slash/exporter/commands.hpp"
#include "slash/exporter/data.hpp"
#include "slash/exporter/export.hpp"
#include "slash/exporter/ios.hpp"
#include "slash/exporter/presets.hpp"
#include "slash/exporter/toolchains.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/process.hpp"
#include "slash/render/image.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/standard_head.hpp"
#include "slash/text/text.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <SDL3/SDL_stdinc.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace json = slash::json;
namespace command = slash::command;
namespace exporter = slash::exporter;

namespace {

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE_MESSAGE(parsed.ok(), (parsed.ok() ? std::string() : parsed.error().message));
    return std::move(parsed).value();
}

std::string error_at(std::string_view presets, std::string_view path) {
    for (const auto& error : exporter::validate_presets(parse(presets))) {
        if (error.path == path) {
            return error.message;
        }
    }
    return {};
}

bool contains(std::string_view text, std::string_view part) {
    return text.find(part) != std::string_view::npos;
}

class ScopedVariable {
public:
    ScopedVariable(std::string name, const std::string& value) : name_(std::move(name)) {
        if (const char* old = SDL_getenv_unsafe(name_.c_str())) {
            old_ = old;
        }
        if (value.empty()) {
            SDL_unsetenv_unsafe(name_.c_str());
        } else {
            SDL_setenv_unsafe(name_.c_str(), value.c_str(), 1);
        }
    }
    ~ScopedVariable() {
        if (old_) {
            SDL_setenv_unsafe(name_.c_str(), old_->c_str(), 1);
        } else {
            SDL_unsetenv_unsafe(name_.c_str());
        }
    }
    ScopedVariable(const ScopedVariable&) = delete;
    ScopedVariable& operator=(const ScopedVariable&) = delete;
    ScopedVariable(ScopedVariable&&) = delete;
    ScopedVariable& operator=(ScopedVariable&&) = delete;

private:
    std::string name_;
    std::optional<std::string> old_;
};

struct Engine {
    slash::world::ComponentRegistry components;
    command::Registry commands;
    std::unique_ptr<command::Session> session;

    explicit Engine(command::SessionOptions options) {
        slash::world::register_builtin_components(components);
        command::register_builtin_commands(commands);
        exporter::register_export_commands(commands);
        options.capture_logs = false;
        session = std::make_unique<command::Session>(components, commands, std::move(options));
    }
};

}

TEST_CASE("export presets parse with defaults") {
    auto presets = exporter::parse_presets(parse(R"({
        "format": 1,
        "presets": {
            "mac": {"platform": "macos"},
            "win": {"platform": "windows", "output": "dist/win", "debug": true,
                    "windows": {"sign": true, "timestamp_url": ""}}
        }
    })"));
    REQUIRE(presets.ok());
    const exporter::Preset& mac = presets.value().at("mac");
    CHECK(mac.platform == "macos");
    CHECK(mac.output.empty());
    CHECK_FALSE(mac.debug);
    CHECK(mac.macos.codesign_identity == "-");
    CHECK_FALSE(mac.macos.notarize);
    const exporter::Preset& win = presets.value().at("win");
    CHECK(win.output == "dist/win");
    CHECK(win.debug);
    CHECK(win.windows.sign);
    CHECK(win.windows.timestamp_url.empty());
}

TEST_CASE("export presets report every error with its path") {
    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "macso"}}})",
                            "/presets/a/platform"),
                   "did you mean \"macos\""));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"w": {"platform": "windows",
                                "windows": {"sign": true, "password": "hunter2"}}}})",
                            "/presets/w/windows/password"),
                   "environment variables"));
    CHECK(
        contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "web", "outptu": "x"}}})",
                          "/presets/a/outptu"),
                 "did you mean \"output\""));
    CHECK(contains(error_at(R"({"presets": {}})", ""), "\"format\""));

    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "linux",
                                "output": "../elsewhere"}}})",
                            "/presets/a/output"),
                   "inside the project"));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"w": {"platform": "windows",
                                "macos": {"notarize": false}}}})",
                            "/presets/w/macos"),
                   "only macos presets"));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"m": {"platform": "macos",
                                "macos": {"notarize": true}}}})",
                            "/presets/m/macos/notarize"),
                   "Developer ID"));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"m": {"platform": "macos",
                                "macos": {"entitlements": "/etc/app.plist"}}}})",
                            "/presets/m/macos/entitlements"),
                   "inside the project"));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"w": {"platform": "windows",
                                "windows": {"timestamp_url": "ftp://example.com"}}}})",
                            "/presets/w/windows/timestamp_url"),
                   "http"));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "android",
                                "dedicated_server": true}}})",
                            "/presets/a/dedicated_server"),
                   "only linux, windows and macos"));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"bad name": {"platform": "web"}}})",
                            "/presets/bad name"),
                   "letters, digits"));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"linux": {"platform": "web"}}})",
                            "/presets/linux/platform"),
                   "named after a platform"));

    CHECK(exporter::validate_presets(parse(R"json({"format": 1, "presets": {
        "store": {"platform": "macos", "output": "dist/mac",
                  "macos": {"codesign_identity": "Developer ID Application: Example (ABCDE12345)",
                            "entitlements": "macos/game.entitlements", "notarize": true}}
    }})json"))
              .empty());
}

TEST_CASE("android presets choose ABIs, a package and a version code") {
    auto presets = exporter::parse_presets(parse(R"({
        "format": 1,
        "presets": {
            "android": {"platform": "android"},
            "phones": {"platform": "android", "android": {"abis": ["arm64-v8a"],
                       "package": "com.example.phones", "version_code": 42}}
        }
    })"));
    REQUIRE(presets.ok());
    const exporter::Preset& defaults = presets.value().at("android");
    CHECK(defaults.android.abis == exporter::kDefaultAndroidAbis);
    CHECK(defaults.android.package.empty());
    CHECK(defaults.android.version_code == 0);
    const exporter::Preset& phones = presets.value().at("phones");
    CHECK(phones.android.abis == std::vector<std::string>{"arm64-v8a"});
    CHECK(phones.android.package == "com.example.phones");
    CHECK(phones.android.version_code == 42);

    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "android",
                                "android": {"abis": ["arm64-v8a", "x86_64", "arm64-v8a"]}}}})",
                            "/presets/a/android/abis/2"),
                   "listed twice"));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "android",
                                "android": {"abis": ["mips"]}}}})",
                            "/presets/a/android/abis/0"),
                   "arm64-v8a"));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "android",
                                "android": {"package": "com.example.my-game"}}}})",
                            "/presets/a/android/package"),
                   "letters, digits and '_'"));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "android",
                                "android": {"version_code": 0}}}})",
                            "/presets/a/android/version_code"),
                   "1"));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"w": {"platform": "web",
                                "android": {"abis": ["x86_64"]}}}})",
                            "/presets/w/android"),
                   "only android presets"));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "android",
                                "android": {"keystore_password": "x"}}}})",
                            "/presets/a/android/keystore_password"),
                   "environment variables"));

    auto extended = exporter::parse_presets(parse(R"({
        "format": 1,
        "presets": {
            "store": {"platform": "android", "android": {
                "format": "aab",
                "manifest_placeholders": {"hostName": "play.example.com", "scheme": "mygame"},
                "minify": true,
                "proguard_rules": "android/keep.pro"
            }},
            "dual": {"platform": "android", "android": {"format": "both"}}
        }
    })"));
    REQUIRE_MESSAGE(extended.ok(), (extended.ok() ? std::string() : extended.error().message));
    const exporter::AndroidOptions& opts = extended.value().at("store").android;
    CHECK(opts.format == "aab");
    CHECK(extended.value().at("dual").android.format == "both");
    CHECK(opts.minify);
    CHECK(opts.proguard_rules == "android/keep.pro");
    REQUIRE(opts.manifest_placeholders.size() == 2);
    CHECK(opts.manifest_placeholders.at("hostName") == "play.example.com");
    CHECK(opts.manifest_placeholders.at("scheme") == "mygame");

    CHECK(defaults.android.format == "apk");
    CHECK(defaults.android.manifest_placeholders.empty());
    CHECK_FALSE(defaults.android.minify);
    CHECK(defaults.android.proguard_rules.empty());

    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "android",
                                "android": {"format": "tar"}}}})",
                            "/presets/a/android/format"),
                   "expected one of"));

    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "android",
                                "android": {"manifest_placeholders": {"123bad": "v"}}}}})",
                            "/presets/a/android/manifest_placeholders/123bad"),
                   "identifier"));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "android",
                                "android": {"manifest_placeholders": {"apiToken": "abc"}}}}})",
                            "/presets/a/android/manifest_placeholders/apiToken"),
                   "environment variables"));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "android",
                                "android": {"manifest_placeholders": {"applicationId": "a.b"}}}}})",
                            "/presets/a/android/manifest_placeholders/applicationId"),
                   "android.package"));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "android",
                                "android": {"manifest_placeholders": {"bad": 42}}}}})",
                            "/presets/a/android/manifest_placeholders/bad"),
                   "string"));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "android",
                                "android": {"minify": "yes"}}}})",
                            "/presets/a/android/minify"),
                   "boolean"));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "android",
                                "android": {"proguard_rules": "../escape.pro"}}}})",
                            "/presets/a/android/proguard_rules"),
                   "inside the project"));
}

TEST_CASE("android dex command plan switches cleanly between d8 and R8") {
    exporter::AndroidTools tools;
    tools.build_tools = "/sdk/build-tools/36.0.0";
    tools.java_home = "/jdk";
    exporter::detail::ApkInfo info;
    info.package = "com.example.game";
    info.debug = false;
    info.minify = false;
    const std::string android_jar = "/sdk/platforms/android-36/android.jar";
    const std::filesystem::path dex_dir = "/work/dex";
    const std::string classes_jar = "/work/classes.jar";
    const std::vector<std::string> jars{"/work/lib.jar"};
    const std::vector<std::string> rules{"/work/engine-keep.pro", "/aar/proguard.txt",
                                         "/proj/custom.pro"};

    const auto d8_args = exporter::detail::android_dex_args(tools, info, android_jar, dex_dir,
                                                            classes_jar, jars, rules);
#ifdef _WIN32
    const std::string expected_d8 = (std::filesystem::path(tools.build_tools) / "d8.bat").string();
#else
    const std::string expected_d8 = (std::filesystem::path(tools.build_tools) / "d8").string();
#endif
    CHECK(d8_args == std::vector<std::string>{expected_d8, "--release", "--min-api", "30", "--lib",
                                              android_jar, "--output", dex_dir.string(),
                                              classes_jar, jars[0]});

    info.debug = true;
    const auto d8_debug_args = exporter::detail::android_dex_args(tools, info, android_jar, dex_dir,
                                                                  classes_jar, jars, rules);
    CHECK(d8_debug_args == std::vector<std::string>{expected_d8, "--debug", "--min-api", "30",
                                                    "--lib", android_jar, "--output",
                                                    dex_dir.string(), classes_jar, jars[0]});
    info.debug = false;

    info.minify = true;
    const std::string mapping_path = "/work/mapping.txt";
    const auto r8_args = exporter::detail::android_dex_args(tools, info, android_jar, dex_dir,
                                                            classes_jar, jars, rules, mapping_path);
    REQUIRE(r8_args.size() >= 17);
    CHECK(contains(r8_args[0], "java"));
    CHECK(std::ranges::find(r8_args, "-cp") != r8_args.end());
    CHECK(std::ranges::find(
              r8_args, (std::filesystem::path(tools.build_tools) / "lib" / "d8.jar").string()) !=
          r8_args.end());
    CHECK(std::ranges::find(r8_args, "com.android.tools.r8.R8") != r8_args.end());
    CHECK(std::ranges::find(r8_args, "--release") != r8_args.end());
    CHECK(std::ranges::find(r8_args, "--min-api") != r8_args.end());
    CHECK(std::ranges::find(r8_args, "--lib") != r8_args.end());
    CHECK(std::ranges::find(r8_args, "--output") != r8_args.end());
    int pg_conf_count = 0;
    bool saw_map_output = false;
    for (std::size_t i = 0; i + 1 < r8_args.size(); ++i) {
        if (r8_args[i] == "--pg-conf") {
            CHECK(r8_args[i + 1] == rules[static_cast<std::size_t>(pg_conf_count)]);
            ++pg_conf_count;
        }
        if (r8_args[i] == "--pg-map-output") {
            CHECK(r8_args[i + 1] == mapping_path);
            saw_map_output = true;
        }
    }
    CHECK(pg_conf_count == 3);
    CHECK(saw_map_output);
    CHECK(r8_args[r8_args.size() - 2] == classes_jar);
    CHECK(r8_args[r8_args.size() - 1] == jars[0]);

    const std::string baseline = exporter::detail::android_baseline_keep_rules();
    CHECK(contains(baseline, "-keepattributes"));
    CHECK(contains(baseline, "native <methods>"));
    CHECK(contains(baseline, "org.libsdl.app.**"));
    CHECK(contains(baseline, "org.slashengine.**"));
    CHECK(contains(baseline, "com.slashengine.**"));
}

TEST_CASE("android aab command plans use proto format, bundletool, and env-based jarsigner") {
    exporter::AndroidTools tools;
    tools.build_tools = "/sdk/build-tools/36.0.0";
    tools.java_home = "/jdk";
    exporter::detail::ApkInfo info;
    info.package = "com.example.game";
    info.version_code = 42;
    info.version_name = "1.2.3";
    info.debug = false;
    const std::filesystem::path tree = "/work/android";
    const std::string android_jar = "/sdk/platforms/android-36/android.jar";
    const std::string aapt_proguard = "/work/aab/aapt_rules.pro";

    const auto apk_link = exporter::detail::android_aapt2_link_args(
        tools, info, "/work/apk/unaligned.apk", tree, android_jar, false, aapt_proguard);
    CHECK(std::ranges::find(apk_link, "--proto-format") == apk_link.end());
    const auto pg_it = std::ranges::find(apk_link, "--proguard");
    REQUIRE(pg_it != apk_link.end());
    REQUIRE(pg_it + 1 != apk_link.end());
    CHECK(*(pg_it + 1) == aapt_proguard);

    const auto proto_link = exporter::detail::android_aapt2_link_args(
        tools, info, "/work/aab/base-proto.apk", tree, android_jar, true, aapt_proguard);
    CHECK(std::ranges::find(proto_link, "--proto-format") != proto_link.end());
    const auto proto_pg_it = std::ranges::find(proto_link, "--proguard");
    REQUIRE(proto_pg_it != proto_link.end());
    REQUIRE(proto_pg_it + 1 != proto_link.end());
    CHECK(*(proto_pg_it + 1) == aapt_proguard);

    const auto build_jar = exporter::detail::android_bundletool_build_args(
        "/jdk/bin/java", "/tc/bundletool-all-1.18.3.jar", "/work/base.zip", "/work/out.aab");
    CHECK(build_jar == std::vector<std::string>{
                           "/jdk/bin/java", "-jar", "/tc/bundletool-all-1.18.3.jar", "build-bundle",
                           "--modules=/work/base.zip", "--output=/work/out.aab"});

    const auto build_bin = exporter::detail::android_bundletool_build_args(
        "/jdk/bin/java", "/usr/local/bin/bundletool", "/work/base.zip", "/work/out.aab");
    CHECK(build_bin == std::vector<std::string>{"/usr/local/bin/bundletool", "build-bundle",
                                                "--modules=/work/base.zip",
                                                "--output=/work/out.aab"});

    const auto validate_jar = exporter::detail::android_bundletool_validate_args(
        "/jdk/bin/java", "/tc/bundletool-all-1.18.3.jar", "/work/out.aab");
    CHECK(validate_jar == std::vector<std::string>{"/jdk/bin/java", "-jar",
                                                   "/tc/bundletool-all-1.18.3.jar", "validate",
                                                   "--bundle=/work/out.aab"});

    const auto validate_bin = exporter::detail::android_bundletool_validate_args(
        "/jdk/bin/java", "/usr/local/bin/bundletool", "/work/out.aab");
    CHECK(validate_bin == std::vector<std::string>{"/usr/local/bin/bundletool", "validate",
                                                   "--bundle=/work/out.aab"});

    const auto sign_args = exporter::detail::android_jarsigner_args(
        "/jdk/bin/jarsigner", "/keys/upload.jks", "upload", "SLASH_ANDROID_KEYSTORE_PASSWORD",
        "SLASH_ANDROID_KEY_PASSWORD", "/work/signed.aab");
    CHECK(sign_args == std::vector<std::string>{"/jdk/bin/jarsigner", "-keystore",
                                                "/keys/upload.jks", "-storepass:env",
                                                "SLASH_ANDROID_KEYSTORE_PASSWORD", "-keypass:env",
                                                "SLASH_ANDROID_KEY_PASSWORD", "-digestalg",
                                                "SHA-256", "/work/signed.aab", "upload"});
    CHECK(std::ranges::find(sign_args, "-sigalg") == sign_args.end());
    CHECK(std::ranges::find(sign_args, "-storepass") == sign_args.end());
    CHECK(std::ranges::find(sign_args, "-keypass") == sign_args.end());
    CHECK(std::ranges::find(sign_args, "android") == sign_args.end());

    const exporter::Toolchain bt = exporter::bundletool();
    CHECK(bt.name == "bundletool");
    CHECK(bt.url.starts_with("https://github.com/google/bundletool/releases/download/"));
    CHECK(bt.url.ends_with(std::string(exporter::bundletool_jar())));
    CHECK(bt.sha256.size() == 64);
    CHECK(bt.sha256.find_first_not_of("0123456789abcdef") == std::string::npos);
}

TEST_CASE("android aab base module staging produces exact App Bundle layout") {
    namespace fs = std::filesystem;
    const fs::path root = fs::absolute("exporter_aab_stage_test");
    fs::remove_all(root);
    const struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{root};

    const fs::path proto_src = root / "proto_src";
    fs::create_directories(proto_src / "res" / "values");
    fs::create_directories(proto_src / "assets");
    REQUIRE(
        slash::platform::write_file((proto_src / "AndroidManifest.xml").string(), "manifest").ok());
    REQUIRE(slash::platform::write_file((proto_src / "resources.pb").string(), "pb").ok());
    REQUIRE(
        slash::platform::write_file((proto_src / "res" / "values" / "strings.xml").string(), "str")
            .ok());
    REQUIRE(slash::platform::write_file((proto_src / "assets" / "data.txt").string(), "data").ok());

    const fs::path proto_apk = root / "base-proto.apk";
    slash::platform::ProcessOptions zip_opts;
    zip_opts.working_directory = proto_src.string();
    auto zipped = slash::platform::run_process({"cmake", "-E", "tar", "cf", proto_apk.string(),
                                                "--format=zip", "--", "AndroidManifest.xml",
                                                "resources.pb", "res", "assets"},
                                               zip_opts);
    REQUIRE(zipped.ok());
    REQUIRE(zipped.value().exit_code == 0);

    const fs::path dex_dir = root / "dex";
    fs::create_directories(dex_dir);
    REQUIRE(slash::platform::write_file((dex_dir / "classes.dex").string(), "dex1").ok());
    REQUIRE(slash::platform::write_file((dex_dir / "classes2.dex").string(), "dex2").ok());
    REQUIRE(slash::platform::write_file((dex_dir / "note.txt").string(), "skip").ok());

    const fs::path lib_dir = root / "lib";
    fs::create_directories(lib_dir / "arm64-v8a");
    REQUIRE(
        slash::platform::write_file((lib_dir / "arm64-v8a" / "libmain.so").string(), "so").ok());
    REQUIRE(
        slash::platform::write_file((lib_dir / "arm64-v8a" / "debug.txt").string(), "skip").ok());

    const fs::path base_zip = root / "out" / "base.zip";
    auto staged = exporter::detail::stage_aab_base_module(proto_apk, dex_dir, lib_dir,
                                                          root / "stage", base_zip);
    REQUIRE_MESSAGE(staged.ok(), (staged.ok() ? std::string() : staged.error().message));
    REQUIRE(fs::is_regular_file(base_zip));

    const fs::path check_dir = root / "check";
    auto unpacked = exporter::detail::safe_unpack_archive(base_zip, check_dir);
    REQUIRE_MESSAGE(unpacked.ok(), (unpacked.ok() ? std::string() : unpacked.error().message));

    CHECK(fs::is_regular_file(check_dir / "manifest" / "AndroidManifest.xml"));
    CHECK_FALSE(fs::exists(check_dir / "AndroidManifest.xml"));
    CHECK(fs::is_regular_file(check_dir / "resources.pb"));
    CHECK(fs::is_regular_file(check_dir / "res" / "values" / "strings.xml"));
    CHECK(fs::is_regular_file(check_dir / "assets" / "data.txt"));
    CHECK(fs::is_regular_file(check_dir / "dex" / "classes.dex"));
    CHECK(fs::is_regular_file(check_dir / "dex" / "classes2.dex"));
    CHECK_FALSE(fs::exists(check_dir / "dex" / "note.txt"));
    CHECK(fs::is_regular_file(check_dir / "lib" / "arm64-v8a" / "libmain.so"));
    CHECK_FALSE(fs::exists(check_dir / "lib" / "arm64-v8a" / "debug.txt"));
}

TEST_CASE("android finds jarsigner and bundletool from toolchains folder") {
    namespace fs = std::filesystem;
    const fs::path root = fs::absolute("exporter_aab_tools_test");
    fs::remove_all(root);
    const struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{root};

    exporter::AndroidTools tools;
    tools.java_home = (root / "jdk").string();
    fs::create_directories(root / "jdk" / "bin");
    CHECK_FALSE(exporter::detail::find_jarsigner(tools).ok());

#ifdef _WIN32
    const fs::path js_bin = root / "jdk" / "bin" / "jarsigner.exe";
#else
    const fs::path js_bin = root / "jdk" / "bin" / "jarsigner";
#endif
    REQUIRE(slash::platform::write_file(js_bin.string(), "stub").ok());
    const auto found_js = exporter::detail::find_jarsigner(tools);
    REQUIRE(found_js.ok());
    CHECK(fs::path(found_js.value()) == js_bin);

    const fs::path tc_dir = root / "toolchains";
    const fs::path bt_dir = tc_dir / "bundletool";
    fs::create_directories(bt_dir);
    const fs::path bt_jar = bt_dir / "bundletool-all-1.18.3.jar";
    REQUIRE(slash::platform::write_file(bt_jar.string(), "jar").ok());
    {
        const ScopedVariable unset_bt(std::string(exporter::kBundletoolPath), "");
        const auto found_bt = exporter::detail::find_bundletool(tc_dir);
        REQUIRE_MESSAGE(found_bt.ok(), (found_bt.ok() ? std::string() : found_bt.error().message));
        CHECK(fs::path(found_bt.value()) == bt_jar);
    }
    const fs::path custom_bt = root / "custom-bundletool.jar";
    REQUIRE(slash::platform::write_file(custom_bt.string(), "jar").ok());
    {
        const ScopedVariable override_bt(std::string(exporter::kBundletoolPath),
                                         custom_bt.string());
        const auto found_bt = exporter::detail::find_bundletool(tc_dir);
        REQUIRE_MESSAGE(found_bt.ok(), (found_bt.ok() ? std::string() : found_bt.error().message));
        CHECK(fs::path(found_bt.value()) == custom_bt);
    }
    {
        const ScopedVariable missing_bt(std::string(exporter::kBundletoolPath),
                                        (root / "missing-bundletool.jar").string());
        const auto found_bt = exporter::detail::find_bundletool(tc_dir);
        REQUIRE_FALSE(found_bt.ok());
        CHECK(contains(found_bt.error().message, std::string(exporter::kBundletoolPath)));
    }

    tools.build_tools = (root / "build-tools" / "36.0.0").string();
    const auto missing_d8 = exporter::detail::android_r8_jar(tools);
    REQUIRE_FALSE(missing_d8.ok());
    CHECK(contains(missing_d8.error().message, "which is missing"));
    const fs::path d8_jar = fs::path(tools.build_tools) / "lib" / "d8.jar";
    fs::create_directories(d8_jar.parent_path());
    REQUIRE(slash::platform::write_file(d8_jar.string(), "r8").ok());
    const auto found_d8 = exporter::detail::android_r8_jar(tools);
    REQUIRE_MESSAGE(found_d8.ok(), (found_d8.ok() ? std::string() : found_d8.error().message));
    CHECK(fs::path(found_d8.value()) == d8_jar);
}

TEST_CASE("android package names follow Java's rules") {
    CHECK(exporter::android_package_problem("com.example.pong").empty());
    CHECK(exporter::android_package_problem("org.slash_engine.Game2").empty());
    CHECK(contains(exporter::android_package_problem("pong"), "two or more parts"));
    CHECK(contains(exporter::android_package_problem("com..pong"), "single dots"));
    CHECK(contains(exporter::android_package_problem("com.example.my-game"), "\"my-game\""));
    CHECK(contains(exporter::android_package_problem("com.example.2048"), "start with a letter"));
    CHECK(contains(exporter::android_package_problem("com.example.new"), "Java keyword"));
}

TEST_CASE("android version codes grow with the version") {
    CHECK(exporter::android_version_code("0.1.0").value() == 1000);
    CHECK(exporter::android_version_code("1.2.3").value() == 1002003);
    CHECK(exporter::android_version_code("2100.0.0").value() == 2100000000);
    CHECK(contains(exporter::android_version_code("1.1000.0").error().message, "version_code"));
    CHECK(contains(exporter::android_version_code("2101.0.0").error().message, "version_code"));
    CHECK_FALSE(exporter::android_version_code("0.0.0").ok());
    CHECK_FALSE(exporter::android_version_code("1.2").ok());
}

namespace {

void touch(const std::filesystem::path& path, std::string_view text = "") {
    std::filesystem::create_directories(path.parent_path());
    REQUIRE(slash::platform::write_file(path.string(), text).ok());
}

std::string exe(std::string_view name) {
#ifdef _WIN32
    return std::string(name) + ".exe";
#else
    return std::string(name);
#endif
}

}

TEST_CASE("android exports find the newest stable SDK tools, an NDK and a JDK") {
    const std::filesystem::path root = "exporter_android_tools";
    std::filesystem::remove_all(root);
    const std::filesystem::path sdk = root / "sdk";
    for (const char* version : {"34.0.0", "35.0.1", "36.1.0", "37.0.0-rc1"}) {
        touch(sdk / "build-tools" / version / exe("aapt2"));
    }
    for (const char* level :
         {"android-35", "android-36", "android-36-ext19", "android-37.0", "android-37.2-beta3"}) {
        touch(sdk / "platforms" / level / "android.jar");
    }
    const std::filesystem::path ndk = root / "ndk";
    touch(ndk / "source.properties", "Pkg.Desc = Android NDK\nPkg.Revision = 27.3.13750724\n");
    touch(ndk / "build" / "cmake" / "android.toolchain.cmake");
    const std::filesystem::path jdk = root / "jdk";
    for (const char* tool : {"javac", "jar", "keytool"}) {
        touch(jdk / "bin" / exe(tool));
    }
    touch(jdk / "release", "IMPLEMENTOR=\"Eclipse Adoptium\"\nJAVA_VERSION=\"17.0.20\"\n");

    exporter::AndroidSearch search;
    search.sdk = sdk.string();
    search.ndk = ndk.string();
    search.java_home = jdk.string();
    auto tools = exporter::find_android_tools(search);
    REQUIRE_MESSAGE(tools.ok(), (tools.ok() ? std::string() : tools.error().message));
    CHECK(std::filesystem::path(tools.value().build_tools).filename() == "36.1.0");
    CHECK(std::filesystem::path(tools.value().platform).filename() == "android-37.0");
    CHECK(tools.value().ndk == ndk.string());
    CHECK(tools.value().java_home == jdk.string());

    touch(jdk / "release", "JAVA_VERSION=\"11.0.2\"\n");
    auto old_java = exporter::find_android_tools(search);
    REQUIRE_FALSE(old_java.ok());
    CHECK(contains(old_java.error().message, "found Java 11.0.2"));

    touch(ndk / "source.properties", "Pkg.Revision = 26.1.10909125\n");
    auto old_ndk = exporter::find_android_tools(search);
    REQUIRE_FALSE(old_ndk.ok());
    CHECK(contains(old_ndk.error().message, "NDK r27"));

    std::filesystem::remove_all(sdk / "platforms" / "android-37.0");
    std::filesystem::remove_all(sdk / "platforms" / "android-36");
    auto no_platform = exporter::find_android_tools(search);
    REQUIRE_FALSE(no_platform.ok());
    CHECK(contains(no_platform.error().message, "platforms;android-36"));

    search.sdk = (root / "missing").string();
    auto no_sdk = exporter::find_android_tools(search);
    REQUIRE_FALSE(no_sdk.ok());
    CHECK(contains(no_sdk.error().message, "ANDROID_HOME"));
    CHECK(contains(no_sdk.error().message,
                   "slash-cli toolchain install android --accept-android-sdk-license"));
    std::filesystem::remove_all(root);
}

TEST_CASE("ios presets build for the Simulator unless they name a team") {
    auto presets = exporter::parse_presets(parse(R"({
        "format": 1,
        "presets": {
            "ios": {"platform": "ios"},
            "store": {"platform": "ios", "ios": {"team_id": "ABCDE12345",
                      "bundle_id": "com.example.pong", "build_number": 7}},
            "team-sim": {"platform": "ios", "ios": {"team_id": "ABCDE12345",
                         "destination": "simulator"}}
        }
    })"));
    REQUIRE(presets.ok());
    const exporter::Preset& defaults = presets.value().at("ios");
    CHECK(defaults.ios.destination == exporter::kIosSimulator);
    CHECK(defaults.ios.team_id.empty());
    CHECK(defaults.ios.bundle_id.empty());
    CHECK(defaults.ios.build_number == 0);
    const exporter::Preset& store = presets.value().at("store");
    CHECK(store.ios.destination == exporter::kIosDevice);
    CHECK(store.ios.team_id == "ABCDE12345");
    CHECK(store.ios.bundle_id == "com.example.pong");
    CHECK(store.ios.build_number == 7);
    CHECK(store.ios.codesign_identity.empty());
    CHECK(presets.value().at("team-sim").ios.destination == exporter::kIosSimulator);
    CHECK(exporter::validate_presets(parse(R"({"format": 1, "presets": {"a": {"platform": "ios",
              "ios": {"destination": "device", "codesign_identity": "-"}}}})"))
              .empty());

    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "ios",
                                "ios": {"destination": "device"}}}})",
                            "/presets/a/ios/destination"),
                   "team_id"));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "ios",
                                "ios": {"team_id": "abcde12345"}}}})",
                            "/presets/a/ios/team_id"),
                   "10 capital letters"));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "ios",
                                "ios": {"bundle_id": "com.example.my_game"}}}})",
                            "/presets/a/ios/bundle_id"),
                   "\"my_game\""));
    CHECK_FALSE(error_at(R"({"format": 1, "presets": {"a": {"platform": "ios",
                             "ios": {"build_number": 0}}}})",
                         "/presets/a/ios/build_number")
                    .empty());
    CHECK(contains(error_at(R"({"format": 1, "presets": {"m": {"platform": "macos",
                                "ios": {"team_id": "ABCDE12345"}}}})",
                            "/presets/m/ios"),
                   "only ios presets"));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "ios",
                                "ios": {"certificate_password": "x"}}}})",
                            "/presets/a/ios/certificate_password"),
                   "environment variables"));

    auto hardened = exporter::parse_presets(parse(R"({
        "format": 1,
        "presets": {
            "app": {"platform": "ios", "ios": {
                "entitlements": "ios/game.entitlements",
                "privacy_manifest": "ios/PrivacyInfo.xcprivacy",
                "uses_non_exempt_encryption": true
            }}
        }
    })"));
    REQUIRE(hardened.ok());
    CHECK(defaults.ios.entitlements.empty());
    CHECK(defaults.ios.privacy_manifest.empty());
    CHECK_FALSE(defaults.ios.uses_non_exempt_encryption);
    const exporter::Preset& app = hardened.value().at("app");
    CHECK(app.ios.entitlements == "ios/game.entitlements");
    CHECK(app.ios.privacy_manifest == "ios/PrivacyInfo.xcprivacy");
    CHECK(app.ios.uses_non_exempt_encryption);

    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "ios",
                                "ios": {"entitlements": "../secret.entitlements"}}}})",
                            "/presets/a/ios/entitlements"),
                   "inside the project"));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "ios",
                                "ios": {"privacy_manifest": "/abs/PrivacyInfo.xcprivacy"}}}})",
                            "/presets/a/ios/privacy_manifest"),
                   "inside the project"));
    CHECK_FALSE(error_at(R"({"format": 1, "presets": {"a": {"platform": "ios",
                             "ios": {"uses_non_exempt_encryption": "yes"}}}})",
                         "/presets/a/ios/uses_non_exempt_encryption")
                    .empty());

    CHECK(defaults.ios.package == exporter::kIosPackageIpa);
    auto archive_presets = exporter::parse_presets(parse(R"({
        "format": 1,
        "presets": {
            "archive": {"platform": "ios", "ios": {
                "team_id": "ABCDE12345",
                "package": "xcarchive"
            }},
            "store": {"platform": "ios", "ios": {
                "team_id": "ABCDE12345",
                "package": "app-store"
            }}
        }
    })"));
    REQUIRE(archive_presets.ok());
    CHECK(archive_presets.value().at("archive").ios.package == exporter::kIosPackageXcarchive);
    CHECK(archive_presets.value().at("store").ios.package == exporter::kIosPackageAppStore);

    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "ios",
                                "ios": {"package": "dmg"}}}})",
                            "/presets/a/ios/package"),
                   "\"ipa\", \"xcarchive\", \"app-store\""));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "ios",
                                "ios": {"destination": "simulator", "package": "xcarchive"}}}})",
                            "/presets/a/ios/package"),
                   "device"));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "ios",
                                "ios": {"destination": "simulator", "package": "app-store"}}}})",
                            "/presets/a/ios/package"),
                   "device"));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "ios",
                                "ios": {"destination": "device", "codesign_identity": "-",
                                        "package": "app-store"}}}})",
                            "/presets/a/ios/package"),
                   "ad hoc"));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "ios",
                                "ios": {"package": "app-store"}}}})",
                            "/presets/a/ios/package"),
                   "device"));
}

TEST_CASE("ios codesign args gate --timestamp on signing identity") {
    const auto ad_hoc = exporter::detail::ios_codesign_args("-", "/work/MyGame.app");
    CHECK(ad_hoc == std::vector<std::string>{"codesign", "--force", "--sign", "-",
                                             "--timestamp=none", "/work/MyGame.app"});
    CHECK(std::ranges::find(ad_hoc, "--timestamp") == ad_hoc.end());

    const auto dist =
        exporter::detail::ios_codesign_args("Apple Distribution: Example (ABCDE12345)",
                                            "/work/MyGame.app", "/work/entitlements.plist", true);
    CHECK(dist == std::vector<std::string>{
                      "codesign", "--force", "--sign", "Apple Distribution: Example (ABCDE12345)",
                      "--timestamp", "--entitlements", "/work/entitlements.plist",
                      "--generate-entitlement-der", "/work/MyGame.app"});
    CHECK(std::ranges::find(dist, "--timestamp=none") == dist.end());

    const auto no_der =
        exporter::detail::ios_codesign_args("Apple Development: Example (ABCDE12345)",
                                            "/work/Share.appex", "/work/share.entitlements", false);
    CHECK(no_der == std::vector<std::string>{"codesign", "--force", "--sign",
                                             "Apple Development: Example (ABCDE12345)",
                                             "--timestamp", "--entitlements",
                                             "/work/share.entitlements", "/work/Share.appex"});
}

TEST_CASE("nested_code_sign_targets orders PlugIns and Frameworks inside-out") {
    namespace fs = std::filesystem;
    const fs::path root = fs::absolute("exporter_ios_nested_sign_test");
    fs::remove_all(root);
    const struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{root};

    const fs::path app = root / "MyGame.app";
    const fs::path ext_dylib = app / "PlugIns" / "Share.appex" / "Frameworks" / "libext.dylib";
    const fs::path share_appex = app / "PlugIns" / "Share.appex";
    const fs::path xpc_service = app / "XPCServices" / "Helper.xpc";
    const fs::path nested_bar = app / "Frameworks" / "Foo.framework" / "Frameworks" / "Bar.dylib";
    const fs::path versioned_fw = app / "Frameworks" / "Ver.framework";
    const fs::path versioned_inner =
        versioned_fw / "Versions" / "A" / "Frameworks" / "libver.dylib";
    const fs::path foo_fw = app / "Frameworks" / "Foo.framework";
    const fs::path root_dylib = app / "Frameworks" / "libroot.dylib";
    const fs::path raw_so = app / "Frameworks" / "libextra.so";
    const fs::path raw_bin = app / "Frameworks" / "helpertool";
    const fs::path raw_bundle = app / "Frameworks" / "Assets.bundle";
    const fs::path notes = app / "Frameworks" / "notes.txt";

    touch(ext_dylib, "dylib");
    touch(xpc_service / "Contents" / "MacOS" / "Helper", "bin");
    touch(nested_bar, "dylib");
    touch(versioned_inner, "dylib");
    touch(root_dylib, "dylib");
    touch(raw_so, "so");
    touch(raw_bin, "bin");
    touch(raw_bundle / "Info.plist", "plist");
    touch(notes, "ignore");
#ifndef _WIN32
    fs::create_symlink(root_dylib, app / "Frameworks" / "link.dylib");
    fs::create_symlink(versioned_fw / "Versions" / "A", versioned_fw / "Versions" / "Current");
    const fs::path outside_dir = root / "outside";
    touch(outside_dir / "escape.dylib", "bad");
    fs::create_symlink(outside_dir, app / "Extensions");
    const fs::path outside_versions = root / "outside_versions";
    touch(outside_versions / "A" / "Frameworks" / "escape_ver.dylib", "bad");
    const fs::path bad_ver_fw = app / "Frameworks" / "BadVer.framework";
    fs::create_directories(bad_ver_fw);
    fs::create_symlink(outside_versions, bad_ver_fw / "Versions");
#endif

    const std::vector<fs::path> targets = exporter::detail::nested_code_sign_targets(app);
    const auto index_of = [&](const std::vector<fs::path>& list,
                              const fs::path& path) -> std::size_t {
        const auto found = std::ranges::find(list, path);
        REQUIRE_MESSAGE(found != list.end(), "missing target: " << path.string());
        return static_cast<std::size_t>(found - list.begin());
    };

#ifndef _WIN32
    CHECK(targets.size() == 9);
    CHECK(std::ranges::find(targets, app / "Extensions" / "escape.dylib") == targets.end());
    CHECK(std::ranges::find(targets, bad_ver_fw / "Versions" / "A" / "Frameworks" /
                                         "escape_ver.dylib") == targets.end());
    CHECK(std::ranges::find(targets, app / "Frameworks" / "link.dylib") == targets.end());
#else
    CHECK(targets.size() == 8);
#endif
    CHECK(index_of(targets, ext_dylib) < index_of(targets, share_appex));
    CHECK(index_of(targets, nested_bar) < index_of(targets, foo_fw));
    CHECK(index_of(targets, versioned_inner) < index_of(targets, versioned_fw));
    CHECK(index_of(targets, nested_bar) < index_of(targets, ext_dylib));
    CHECK(index_of(targets, foo_fw) < index_of(targets, root_dylib));
    CHECK(index_of(targets, root_dylib) < index_of(targets, share_appex));
    CHECK(std::ranges::find(targets, xpc_service) != targets.end());
    CHECK(std::ranges::find(targets, raw_so) == targets.end());
    CHECK(std::ranges::find(targets, app) == targets.end());

    const std::vector<fs::path> ios_targets = exporter::detail::nested_code_sign_targets(app, true);
    CHECK(index_of(ios_targets, nested_bar) < index_of(ios_targets, raw_so));
    CHECK(index_of(ios_targets, ext_dylib) < index_of(ios_targets, raw_so));
    CHECK(index_of(ios_targets, versioned_inner) < index_of(ios_targets, raw_bin));
    CHECK(std::ranges::find(ios_targets, raw_bundle) != ios_targets.end());
    CHECK(std::ranges::find(ios_targets, raw_so) != ios_targets.end());
    CHECK(std::ranges::find(ios_targets, raw_bin) != ios_targets.end());
#ifndef _WIN32
    CHECK(std::ranges::find(ios_targets, app / "Frameworks" / "link.dylib") == ios_targets.end());
#endif

    const std::vector<fs::path> macos_fw_targets =
        exporter::detail::nested_framework_sign_targets(app / "Frameworks");
    CHECK(index_of(macos_fw_targets, nested_bar) < index_of(macos_fw_targets, foo_fw));
    CHECK(index_of(macos_fw_targets, versioned_inner) < index_of(macos_fw_targets, versioned_fw));
    CHECK(std::ranges::find(macos_fw_targets, raw_so) != macos_fw_targets.end());
    CHECK(std::ranges::find(macos_fw_targets, raw_bin) != macos_fw_targets.end());
    CHECK(std::ranges::find(macos_fw_targets, raw_bundle) != macos_fw_targets.end());
    CHECK(std::ranges::find(macos_fw_targets, notes) != macos_fw_targets.end());
#ifndef _WIN32
    CHECK(exporter::detail::nested_framework_sign_targets(app / "Extensions").empty());
#endif
}

TEST_CASE("ios privacy manifest generates default and merges custom entries") {
    const auto default_xml = exporter::detail::ios_privacy_manifest_plist();
    REQUIRE_MESSAGE(default_xml.ok(),
                    (default_xml.ok() ? std::string() : default_xml.error().message));
    CHECK(contains(default_xml.value(), "<key>NSPrivacyTracking</key>\n    <false/>"));
    CHECK(contains(default_xml.value(), "<key>NSPrivacyTrackingDomains</key>\n    <array/>"));
    CHECK(contains(default_xml.value(), "<key>NSPrivacyCollectedDataTypes</key>\n    <array/>"));
    CHECK(contains(default_xml.value(), "NSPrivacyAccessedAPICategoryFileTimestamp"));
    CHECK(contains(default_xml.value(), "<string>C617.1</string>"));
    CHECK(exporter::parse_xml(default_xml.value()).ok());

    constexpr std::string_view kCustom = R"(<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>NSPrivacyTracking</key>
    <true/>
    <key>NSPrivacyTrackingDomains</key>
    <array>
        <string>analytics.example.com</string>
    </array>
    <key>NSPrivacyAccessedAPITypes</key>
    <array>
        <dict>
            <key>NSPrivacyAccessedAPIType</key>
            <string>NSPrivacyAccessedAPICategoryUserDefaults</string>
            <key>NSPrivacyAccessedAPITypeReasons</key>
            <array>
                <string>CA92.1</string>
            </array>
        </dict>
    </array>
</dict>
</plist>)";
    const auto merged = exporter::detail::ios_privacy_manifest_plist(kCustom);
    REQUIRE_MESSAGE(merged.ok(), (merged.ok() ? std::string() : merged.error().message));
    CHECK(contains(merged.value(), "<key>NSPrivacyTracking</key>\n    <true/>"));
    CHECK(contains(merged.value(), "analytics.example.com"));
    CHECK(contains(merged.value(), "NSPrivacyAccessedAPICategoryUserDefaults"));
    CHECK(contains(merged.value(), "CA92.1"));
    CHECK(contains(merged.value(), "NSPrivacyAccessedAPICategoryFileTimestamp"));
    CHECK(contains(merged.value(), "C617.1"));
    CHECK(exporter::parse_xml(merged.value()).ok());

    constexpr std::string_view kExistingTimestamp = R"(<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0">
<dict>
    <key>NSPrivacyAccessedAPITypes</key>
    <array>
        <dict>
            <key>NSPrivacyAccessedAPIType</key>
            <string>NSPrivacyAccessedAPICategoryFileTimestamp</string>
            <key>NSPrivacyAccessedAPITypeReasons</key>
            <array>
                <string>DDA9.1</string>
            </array>
        </dict>
    </array>
</dict>
</plist>)";
    const auto appended = exporter::detail::ios_privacy_manifest_plist(kExistingTimestamp);
    REQUIRE(appended.ok());
    CHECK(contains(appended.value(), "DDA9.1"));
    CHECK(contains(appended.value(), "C617.1"));
    const std::size_t first = appended.value().find("NSPrivacyAccessedAPICategoryFileTimestamp");
    CHECK(first != std::string::npos);
    CHECK(appended.value().find("NSPrivacyAccessedAPICategoryFileTimestamp", first + 1) ==
          std::string::npos);

    const auto deduped = exporter::detail::ios_privacy_manifest_plist(appended.value());
    REQUIRE(deduped.ok());
    const std::size_t first_reason = deduped.value().find("C617.1");
    CHECK(first_reason != std::string::npos);
    CHECK(deduped.value().find("C617.1", first_reason + 1) == std::string::npos);

    CHECK_FALSE(exporter::detail::ios_privacy_manifest_plist("<plist><broken").ok());
    CHECK_FALSE(exporter::detail::ios_privacy_manifest_plist("<plist><array/></plist>").ok());
    CHECK_FALSE(
        exporter::detail::ios_privacy_manifest_plist(
            R"(<plist><dict><key>NSPrivacyAccessedAPITypes</key><string>bad</string></dict></plist>)")
            .ok());
}

TEST_CASE("merge_ios_entitlements merges capabilities and protects profile identity keys") {
    constexpr std::string_view kBase = R"(<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0">
<dict>
    <key>application-identifier</key>
    <string>ABCDE12345.com.example.game</string>
    <key>com.apple.developer.team-identifier</key>
    <string>ABCDE12345</string>
    <key>get-task-allow</key>
    <false/>
</dict>
</plist>)";
    constexpr std::string_view kCustom = R"(<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0">
<dict>
    <key>application-identifier</key>
    <string>ABCDE12345.com.example.game</string>
    <key>aps-environment</key>
    <string>production</string>
    <key>com.apple.developer.associated-domains</key>
    <array>
        <string>applinks:example.com</string>
    </array>
</dict>
</plist>)";
    const auto merged = exporter::detail::merge_ios_entitlements(kBase, kCustom);
    REQUIRE_MESSAGE(merged.ok(), (merged.ok() ? std::string() : merged.error().message));
    CHECK(contains(merged.value(), "ABCDE12345.com.example.game"));
    CHECK(contains(merged.value(), "com.apple.developer.team-identifier"));
    CHECK(contains(merged.value(), "aps-environment"));
    CHECK(contains(merged.value(), "production"));
    CHECK(contains(merged.value(), "applinks:example.com"));
    const std::size_t first_app_id = merged.value().find("application-identifier");
    CHECK(first_app_id != std::string::npos);
    CHECK(merged.value().find("application-identifier", first_app_id + 1) == std::string::npos);

    constexpr std::string_view kConflictApp = R"(<plist><dict>
        <key>application-identifier</key><string>OTHER99999.com.example.other</string>
    </dict></plist>)";
    const auto conflict_app = exporter::detail::merge_ios_entitlements(kBase, kConflictApp);
    REQUIRE_FALSE(conflict_app.ok());
    CHECK(contains(conflict_app.error().message, "application-identifier"));

    constexpr std::string_view kConflictTeam = R"(<plist><dict>
        <key>com.apple.developer.team-identifier</key><string>OTHER99999</string>
    </dict></plist>)";
    const auto conflict_team = exporter::detail::merge_ios_entitlements(kBase, kConflictTeam);
    REQUIRE_FALSE(conflict_team.ok());
    CHECK(contains(conflict_team.error().message, "team-identifier"));

    CHECK_FALSE(exporter::detail::merge_ios_entitlements(kBase, "<plist><dict><key>a</key>").ok());
    const auto custom_only = exporter::detail::merge_ios_entitlements("", kCustom);
    REQUIRE(custom_only.ok());
    CHECK(contains(custom_only.value(), "aps-environment"));

    constexpr std::string_view kRich = R"(<plist version="1.0">
<dict>
    <key>issued-at</key>
    <date>2026-12-21T00:00:00Z</date>
    <key>cert-blob</key>
    <data>YWJjZA==</data>
    <key>escaped</key>
    <string>A &amp; B &lt; C</string>
    <key>cdata-note</key>
    <string><![CDATA[x < y & z]]></string>
    <key>nested</key>
    <dict>
        <key>flag</key>
        <true/>
        <key>empty-list</key>
        <array/>
        <key>empty-dict</key>
        <dict/>
    </dict>
</dict>
</plist>)";
    const auto rich = exporter::detail::merge_ios_entitlements(kRich, "");
    REQUIRE_MESSAGE(rich.ok(), (rich.ok() ? std::string() : rich.error().message));
    CHECK(contains(rich.value(), "<date>2026-12-21T00:00:00Z</date>"));
    CHECK(contains(rich.value(), "<data>YWJjZA==</data>"));
    CHECK(contains(rich.value(), "A &amp; B &lt; C"));
    CHECK(contains(rich.value(), "x &lt; y &amp; z"));
    CHECK(contains(rich.value(), "<array/>"));
    CHECK(contains(rich.value(), "<dict/>"));
    CHECK(exporter::parse_xml(rich.value()).ok());

    const auto dup = exporter::detail::merge_ios_entitlements(
        R"(<plist><dict><key>a</key><true/><key>a</key><false/></dict></plist>)", "");
    REQUIRE_FALSE(dup.ok());
    CHECK(contains(dup.error().message, "duplicate"));

    const auto unsupported = exporter::detail::merge_ios_entitlements(
        R"(<plist><dict><key>a</key><bogus>1</bogus></dict></plist>)", "");
    REQUIRE_FALSE(unsupported.ok());
    CHECK(contains(unsupported.error().message, "unsupported"));

    const auto odd = exporter::detail::merge_ios_entitlements(
        R"(<plist><dict><key>orphan</key></dict></plist>)", "");
    REQUIRE_FALSE(odd.ok());
    CHECK(contains(odd.error().message, "without a value"));

    const auto binary_plist = exporter::detail::merge_ios_entitlements("bplist00\x00\x01\x02", "");
    REQUIRE_FALSE(binary_plist.ok());
    CHECK(contains(binary_plist.error().message, "XML plists only"));
}

TEST_CASE("ios configures and declares ITSAppUsesNonExemptEncryption") {
    exporter::IosOptions ios;
    const auto off_args = exporter::detail::ios_configure_args(ios, false, "com.example.game");
    CHECK(std::ranges::find(off_args, "-DSLASH_IOS_USES_NON_EXEMPT_ENCRYPTION=OFF") !=
          off_args.end());
    ios.uses_non_exempt_encryption = true;
    const auto on_args = exporter::detail::ios_configure_args(ios, false, "com.example.game");
    CHECK(std::ranges::find(on_args, "-DSLASH_IOS_USES_NON_EXEMPT_ENCRYPTION=ON") != on_args.end());

#if defined(SLASH_TEST_ENGINE_SOURCE_DIR)
    const std::filesystem::path root = SLASH_TEST_ENGINE_SOURCE_DIR;
    const auto plist_in =
        slash::platform::read_file((root / "export" / "ios" / "Info.plist.in").string());
    REQUIRE(plist_in.ok());
    CHECK(contains(plist_in.value(), "<key>ITSAppUsesNonExemptEncryption</key>"));
    CHECK(contains(plist_in.value(), "${SLASH_ENCRYPTION_PLIST}"));
    const auto export_cmake =
        slash::platform::read_file((root / "export" / "CMakeLists.txt").string());
    REQUIRE(export_cmake.ok());
    CHECK(contains(export_cmake.value(), "SLASH_ENCRYPTION_PLIST"));
    CHECK(contains(export_cmake.value(), "SLASH_IOS_USES_NON_EXEMPT_ENCRYPTION"));
#endif
}

TEST_CASE("ios dsym targets, dsymutil and strip args preserve symbols before signing") {
    namespace fs = std::filesystem;
    const fs::path root = fs::absolute("exporter_ios_dsym_test");
    fs::remove_all(root);
    const struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{root};

    const fs::path app = root / "MyGame.app";
    const fs::path main_bin = app / "MyGame";
    const fs::path fw_bin = app / "Frameworks" / "Foo.framework" / "Foo";
    const fs::path dylib = app / "Frameworks" / "libbar.dylib";
    touch(main_bin, "macho");
    touch(fw_bin, "macho");
    touch(dylib, "macho");
    touch(app / "Frameworks" / "notes.txt", "ignore");
    touch(app / "Frameworks" / "Empty.framework" / "Info.plist", "plist");
#ifndef _WIN32
    fs::create_symlink(dylib, app / "Frameworks" / "link.dylib");
#endif

    const auto targets = exporter::detail::ios_dsym_targets(app, "MyGame");
    REQUIRE(targets.size() == 3);
    CHECK(targets[0] == main_bin);
    CHECK(targets[1] == fw_bin);
    CHECK(targets[2] == dylib);

    CHECK(exporter::detail::ios_dsym_bundle_name(main_bin, app, "MyGame") == "MyGame.app.dSYM");
    CHECK(exporter::detail::ios_dsym_bundle_name(fw_bin, app, "MyGame") == "Foo.framework.dSYM");
    CHECK(exporter::detail::ios_dsym_bundle_name(dylib, app, "MyGame") == "libbar.dylib.dSYM");

    CHECK(exporter::detail::ios_build_config(true, exporter::kIosPackageIpa) == "Debug");
    CHECK(exporter::detail::ios_build_config(true, exporter::kIosPackageXcarchive) == "Debug");
    CHECK(exporter::detail::ios_build_config(true, exporter::kIosPackageAppStore) == "Debug");
    CHECK(exporter::detail::ios_build_config(false, exporter::kIosPackageIpa) == "Release");
    CHECK(exporter::detail::ios_build_config(false, exporter::kIosPackageXcarchive) ==
          "RelWithDebInfo");
    CHECK(exporter::detail::ios_build_config(false, exporter::kIosPackageAppStore) ==
          "RelWithDebInfo");
    CHECK(exporter::detail::ios_should_install_strip(false, exporter::kIosPackageIpa));
    CHECK_FALSE(exporter::detail::ios_should_install_strip(true, exporter::kIosPackageIpa));
    CHECK_FALSE(exporter::detail::ios_should_install_strip(false, exporter::kIosPackageXcarchive));
    CHECK_FALSE(exporter::detail::ios_should_install_strip(false, exporter::kIosPackageAppStore));

    exporter::IosOptions archive_ios;
    archive_ios.destination = std::string(exporter::kIosDevice);
    archive_ios.package = std::string(exporter::kIosPackageXcarchive);
    const auto archive_cfg =
        exporter::detail::ios_configure_args(archive_ios, false, "com.example.game");
    CHECK(std::ranges::find(archive_cfg, "-DSLASH_DEBUG_INFO=ON") != archive_cfg.end());
    const auto archive_dbg_cfg =
        exporter::detail::ios_configure_args(archive_ios, true, "com.example.game");
    CHECK(std::ranges::find(archive_dbg_cfg, "-DSLASH_DEBUG_INFO=ON") == archive_dbg_cfg.end());

    CHECK(exporter::detail::ios_dsymutil_args(main_bin, root / "dSYMs" / "MyGame.app.dSYM") ==
          std::vector<std::string>{"xcrun", "dsymutil", main_bin.string(), "-o",
                                   (root / "dSYMs" / "MyGame.app.dSYM").string()});
    CHECK(exporter::detail::ios_strip_args(main_bin) ==
          std::vector<std::string>{"xcrun", "strip", "-S", "-x", main_bin.string()});
}

TEST_CASE("ios xcarchive Info.plist and layout stage Products, dSYMs, and metadata") {
    namespace fs = std::filesystem;
    const fs::path root = fs::absolute("exporter_ios_xcarchive_test");
    fs::remove_all(root);
    const struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{root};

    exporter::detail::IosArchiveInfo info;
    info.name = "My & Game";
    info.scheme_name = "MyGame";
    info.app_bundle_name = "MyGame.app";
    info.architectures = {"arm64"};
    info.bundle_id = "com.example.mygame";
    info.short_version = "1.2.3";
    info.bundle_version = "42";
    info.signing_identity = "Apple Distribution: Example Inc (ABCDE12345)";
    info.team_id = "ABCDE12345";
    info.creation_date_utc = "2026-12-21T08:30:00Z";

    const auto plist = exporter::detail::ios_archive_info_plist(info);
    REQUIRE_MESSAGE(plist.ok(), (plist.ok() ? std::string() : plist.error().message));
    CHECK(contains(plist.value(), "<key>ArchiveVersion</key>\n    <integer>2</integer>"));
    CHECK(
        contains(plist.value(), "<key>CreationDate</key>\n    <date>2026-12-21T08:30:00Z</date>"));
    CHECK(contains(plist.value(), "<key>Name</key>\n    <string>My &amp; Game</string>"));
    CHECK(contains(plist.value(), "<key>SchemeName</key>\n    <string>MyGame</string>"));
    CHECK(contains(plist.value(),
                   "<key>ApplicationPath</key>\n        <string>Applications/MyGame.app</string>"));
    CHECK(contains(plist.value(), "<key>Architectures</key>\n        <array>\n            "
                                  "<string>arm64</string>\n        </array>"));
    CHECK(contains(plist.value(),
                   "<key>CFBundleIdentifier</key>\n        <string>com.example.mygame</string>"));
    CHECK(contains(plist.value(),
                   "<key>CFBundleShortVersionString</key>\n        <string>1.2.3</string>"));
    CHECK(contains(plist.value(), "<key>CFBundleVersion</key>\n        <string>42</string>"));
    CHECK(contains(plist.value(), "<key>SigningIdentity</key>\n        <string>Apple Distribution: "
                                  "Example Inc (ABCDE12345)</string>"));
    CHECK(contains(plist.value(), "<key>Team</key>\n        <string>ABCDE12345</string>"));
    CHECK(exporter::parse_xml(plist.value()).ok());

    auto bad_date = info;
    bad_date.creation_date_utc = "not-a-date";
    CHECK_FALSE(exporter::detail::ios_archive_info_plist(bad_date).ok());

    auto bad_bundle = info;
    bad_bundle.app_bundle_name = "../Escape.app";
    CHECK_FALSE(exporter::detail::ios_archive_info_plist(bad_bundle).ok());

    const fs::path app = root / "MyGame.app";
    const fs::path dsyms = root / "dSYMs";
    const fs::path archive = root / "MyGame.xcarchive";
    touch(app / "MyGame", "macho");
    touch(app / "Info.plist", "<plist><dict/></plist>");
    touch(dsyms / "MyGame.app.dSYM" / "Contents" / "Info.plist", "<plist><dict/></plist>");
    touch(dsyms / "Foo.dSYM" / "Contents" / "Info.plist", "<plist><dict/></plist>");
    touch(dsyms / "ignore.txt", "ignore");

    const auto staged = exporter::detail::stage_ios_xcarchive(app, dsyms, archive, info,
                                                              (root / "log.txt").string());
    REQUIRE_MESSAGE(staged.ok(), (staged.ok() ? std::string() : staged.error().message));
    CHECK(fs::is_regular_file(archive / "Products" / "Applications" / "MyGame.app" / "MyGame"));
    CHECK(fs::is_regular_file(archive / "Products" / "Applications" / "MyGame.app" / "Info.plist"));
    CHECK(fs::is_regular_file(archive / "dSYMs" / "MyGame.app.dSYM" / "Contents" / "Info.plist"));
    CHECK(fs::is_regular_file(archive / "dSYMs" / "Foo.dSYM" / "Contents" / "Info.plist"));
    CHECK_FALSE(fs::exists(archive / "dSYMs" / "ignore.txt"));
    const auto written_plist = slash::platform::read_file((archive / "Info.plist").string());
    REQUIRE(written_plist.ok());
    CHECK(written_plist.value() == plist.value());

    touch(archive / "stale.txt", "old");
    const fs::path empty_dsyms = root / "empty-dSYMs";
    fs::create_directories(empty_dsyms);
    const auto replaced = exporter::detail::stage_ios_xcarchive(app, empty_dsyms, archive, info,
                                                                (root / "log.txt").string());
    REQUIRE_MESSAGE(replaced.ok(), (replaced.ok() ? std::string() : replaced.error().message));
    CHECK_FALSE(fs::exists(archive / "stale.txt"));
    CHECK(fs::is_directory(archive / "dSYMs"));
    CHECK(fs::is_empty(archive / "dSYMs"));
}

TEST_CASE("ios export options plist prefers profile UUID, installs profile, and locates IPA") {
    namespace fs = std::filesystem;
    const fs::path root = fs::absolute("exporter_ios_export_helpers_test");
    fs::remove_all(root);
    const struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{root};

    exporter::detail::IosExportOptions options;
    options.team_id = "ABCDE12345";
    options.signing_certificate = "Apple Distribution: Example & Co (ABCDE12345)";
    options.bundle_id = "com.example.mygame";
    options.profile_name = "MyGame App Store";
    options.profile_uuid = "11111111-2222-3333-4444-555555555555";

    CHECK(exporter::detail::ios_export_profile_ref(options.profile_uuid, options.profile_name) ==
          "11111111-2222-3333-4444-555555555555");
    CHECK(exporter::detail::ios_export_profile_ref("", options.profile_name) == "MyGame App Store");

    const auto plist = exporter::detail::ios_export_options_plist(options);
    REQUIRE_MESSAGE(plist.ok(), (plist.ok() ? std::string() : plist.error().message));
    CHECK(contains(plist.value(), "<key>method</key>\n    <string>app-store-connect</string>"));
    CHECK(contains(plist.value(), "<key>teamID</key>\n    <string>ABCDE12345</string>"));
    CHECK(contains(plist.value(), "<key>signingStyle</key>\n    <string>manual</string>"));
    CHECK(contains(plist.value(), "<key>signingCertificate</key>\n    <string>Apple Distribution: "
                                  "Example &amp; Co (ABCDE12345)</string>"));
    CHECK(contains(
        plist.value(),
        "<key>provisioningProfiles</key>\n    <dict>\n        <key>com.example.mygame</key>\n      "
        "  <string>11111111-2222-3333-4444-555555555555</string>\n    </dict>"));
    CHECK(contains(plist.value(), "<key>uploadSymbols</key>\n    <true/>"));
    CHECK(contains(plist.value(), "<key>stripSwiftSymbols</key>\n    <true/>"));
    CHECK(exporter::parse_xml(plist.value()).ok());

    auto fallback = options;
    fallback.profile_uuid.clear();
    const auto fallback_plist = exporter::detail::ios_export_options_plist(fallback);
    REQUIRE(fallback_plist.ok());
    CHECK(contains(fallback_plist.value(), "<string>MyGame App Store</string>"));

    auto missing_profile = options;
    missing_profile.profile_uuid.clear();
    missing_profile.profile_name.clear();
    CHECK_FALSE(exporter::detail::ios_export_options_plist(missing_profile).ok());

    CHECK(exporter::detail::ios_xcodebuild_export_args("/work/MyGame.xcarchive", "/work/export",
                                                       "/work/ExportOptions.plist") ==
          std::vector<std::string>{"xcrun", "xcodebuild", "-exportArchive", "-archivePath",
                                   "/work/MyGame.xcarchive", "-exportPath", "/work/export",
                                   "-exportOptionsPlist", "/work/ExportOptions.plist"});

    const fs::path home = root / "home";
    const fs::path src_profile = root / "external.mobileprovision";
    touch(src_profile, "profile-bytes");
    const auto installed = exporter::detail::ensure_ios_profile_installed(
        src_profile, "11111111-2222-3333-4444-555555555555", home);
    REQUIRE_MESSAGE(installed.ok(), (installed.ok() ? std::string() : installed.error().message));
    const fs::path expected_mobile = home / "Library" / "MobileDevice" / "Provisioning Profiles" /
                                     "11111111-2222-3333-4444-555555555555.mobileprovision";
    const fs::path expected_xcode = home / "Library" / "Developer" / "Xcode" / "UserData" /
                                    "Provisioning Profiles" /
                                    "11111111-2222-3333-4444-555555555555.mobileprovision";
    CHECK(installed.value() == expected_xcode);
    CHECK(fs::is_regular_file(expected_mobile));
    CHECK(fs::is_regular_file(expected_xcode));
    CHECK(slash::platform::read_file(expected_mobile.string()).value() == "profile-bytes");
    CHECK(slash::platform::read_file(expected_xcode.string()).value() == "profile-bytes");

    const fs::path home2 = root / "home2";
    const fs::path xcode_profile = home2 / "Library" / "Developer" / "Xcode" / "UserData" /
                                   "Provisioning Profiles" /
                                   "aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee.mobileprovision";
    const fs::path mobile_profile2 = home2 / "Library" / "MobileDevice" / "Provisioning Profiles" /
                                     "aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee.mobileprovision";
    touch(xcode_profile, "xcode-profile");
    const auto existing = exporter::detail::ensure_ios_profile_installed(
        src_profile, "aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee", home2);
    REQUIRE(existing.ok());
    CHECK(existing.value() == xcode_profile);
    CHECK(fs::is_regular_file(mobile_profile2));
    CHECK(slash::platform::read_file(xcode_profile.string()).value() == "xcode-profile");
    CHECK(slash::platform::read_file(mobile_profile2.string()).value() == "xcode-profile");

    const fs::path home3 = root / "home3";
    const fs::path legacy_profile = home3 / "Library" / "MobileDevice" / "Provisioning Profiles" /
                                    "bbbbbbbb-cccc-dddd-eeee-ffffffffffff.mobileprovision";
    const fs::path xcode_profile3 = home3 / "Library" / "Developer" / "Xcode" / "UserData" /
                                    "Provisioning Profiles" /
                                    "bbbbbbbb-cccc-dddd-eeee-ffffffffffff.mobileprovision";
    touch(legacy_profile, "legacy-profile");
    const auto migrated = exporter::detail::ensure_ios_profile_installed(
        src_profile, "bbbbbbbb-cccc-dddd-eeee-ffffffffffff", home3);
    REQUIRE(migrated.ok());
    CHECK(migrated.value() == xcode_profile3);
    CHECK(fs::is_regular_file(xcode_profile3));
    CHECK(slash::platform::read_file(legacy_profile.string()).value() == "legacy-profile");
    CHECK(slash::platform::read_file(xcode_profile3.string()).value() == "legacy-profile");

    CHECK_FALSE(exporter::detail::ensure_ios_profile_installed(src_profile, "../bad", home).ok());

    const fs::path empty_export = root / "export-empty";
    fs::create_directories(empty_export);
    CHECK_FALSE(exporter::detail::locate_exported_ipa(empty_export, "MyGame").ok());

    const fs::path exact_export = root / "export-exact";
    touch(exact_export / "MyGame.ipa", "ipa1");
    touch(exact_export / "Other.ipa", "ipa2");
    const auto exact = exporter::detail::locate_exported_ipa(exact_export, "MyGame");
    REQUIRE(exact.ok());
    CHECK(exact.value() == exact_export / "MyGame.ipa");

    const fs::path single_export = root / "export-single";
    touch(single_export / "SchemeName.ipa", "ipa");
    const auto single = exporter::detail::locate_exported_ipa(single_export, "MyGame");
    REQUIRE(single.ok());
    CHECK(single.value() == single_export / "SchemeName.ipa");

    const fs::path multi_export = root / "export-multi";
    touch(multi_export / "One.ipa", "ipa1");
    touch(multi_export / "Two.ipa", "ipa2");
    CHECK_FALSE(exporter::detail::locate_exported_ipa(multi_export, "MyGame").ok());

    exporter::detail::IosSigning signing;
    exporter::detail::Failure failure;
    exporter::IosOptions debug_store;
    debug_store.team_id = "ABCDE12345";
    debug_store.destination = std::string(exporter::kIosDevice);
    debug_store.package = std::string(exporter::kIosPackageAppStore);
    CHECK_FALSE(exporter::detail::prepare_ios(debug_store, "com.example.mygame", true,
                                              root / "work", signing, failure, root));
    CHECK(contains(failure.message, "release"));
}

TEST_CASE("desktop packaging presets validate macOS, Windows, and Linux package formats") {
    const auto defaults = exporter::parse_presets(parse(R"({
        "format": 1,
        "presets": {
            "m": {"platform": "macos"},
            "w": {"platform": "windows"},
            "l": {"platform": "linux"}
        }
    })"));
    REQUIRE(defaults.ok());
    CHECK(defaults.value().at("m").macos.package == exporter::kMacosPackageApp);
    CHECK(defaults.value().at("m").macos.installer_identity.empty());
    CHECK(defaults.value().at("w").windows.sign_dlls);
    CHECK(defaults.value().at("w").windows.package == exporter::kWindowsPackageFolder);
    CHECK(defaults.value().at("w").windows.publisher.empty());
    CHECK(defaults.value().at("l").linux_options.package == exporter::kLinuxPackageFolder);

    const auto custom = exporter::parse_presets(parse(R"json({
        "format": 1,
        "presets": {
            "mac-dmg": {"platform": "macos", "macos": {"package": "dmg"}},
            "mac-pkg": {"platform": "macos", "macos": {
                "package": "pkg",
                "installer_identity": "Developer ID Installer: Example (ABCDE12345)"
            }},
            "win-msix": {"platform": "windows", "windows": {
                "sign": true,
                "sign_dlls": false,
                "package": "msix",
                "publisher": "CN=Example Inc"
            }},
            "linux-appimage": {"platform": "linux", "linux": {"package": "appimage"}}
        }
    })json"));
    REQUIRE_MESSAGE(custom.ok(), (custom.ok() ? std::string() : custom.error().message));
    CHECK(custom.value().at("mac-dmg").macos.package == exporter::kMacosPackageDmg);
    CHECK(custom.value().at("mac-pkg").macos.package == exporter::kMacosPackagePkg);
    CHECK(custom.value().at("mac-pkg").macos.installer_identity ==
          "Developer ID Installer: Example (ABCDE12345)");
    CHECK_FALSE(custom.value().at("win-msix").windows.sign_dlls);
    CHECK(custom.value().at("win-msix").windows.package == exporter::kWindowsPackageMsix);
    CHECK(custom.value().at("win-msix").windows.publisher == "CN=Example Inc");
    CHECK(custom.value().at("linux-appimage").linux_options.package ==
          exporter::kLinuxPackageAppImage);

    CHECK_FALSE(error_at(R"({"format": 1, "presets": {"m": {"platform": "macos",
                             "macos": {"package": "exe"}}}})",
                         "/presets/m/macos/package")
                    .empty());
    CHECK_FALSE(error_at(R"json({"format": 1, "presets": {"m": {"platform": "macos",
                             "macos": {"package": "pkg", "notarize": true,
                                       "codesign_identity": "Developer ID Application: Example (ABCDE12345)"}}}})json",
                         "/presets/m/macos/installer_identity")
                    .empty());
    CHECK(exporter::parse_presets(parse(R"json({"format": 1, "presets": {"m": {"platform": "macos",
                             "macos": {"package": "pkg", "notarize": true,
                                       "codesign_identity": "Developer ID Application: Example (ABCDE12345)",
                                       "installer_identity": "Developer ID Installer: Example (ABCDE12345)"}}}})json"))
              .ok());
    CHECK_FALSE(error_at(R"({"format": 1, "presets": {"w": {"platform": "windows",
                             "windows": {"package": "msix"}}}})",
                         "/presets/w/windows/publisher")
                    .empty());
    CHECK_FALSE(error_at(R"({"format": 1, "presets": {"w": {"platform": "windows",
                             "windows": {"package": "msix", "publisher": "Example Inc"}}}})",
                         "/presets/w/windows/publisher")
                    .empty());
    CHECK_FALSE(error_at(R"({"format": 1, "presets": {"l": {"platform": "linux",
                             "linux": {"package": "deb"}}}})",
                         "/presets/l/linux/package")
                    .empty());
}

TEST_CASE("windows signing targets and commands avoid passwords on argv") {
    namespace fs = std::filesystem;
    const fs::path root = fs::absolute("exporter_windows_sign_test");
    fs::remove_all(root);
    const struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{root};

    touch(root / "MyGame.exe", "exe");
    touch(root / "hello.dll", "dll1");
    touch(root / "sub" / "plugin.DLL", "dll2");
    touch(root / "data" / "ignored.dll", "data-dll");
    touch(root / "readme.txt", "txt");
#ifndef _WIN32
    fs::create_symlink(root / "hello.dll", root / "linked.dll");
#endif

    const auto with_dlls = exporter::detail::windows_sign_targets(root, "MyGame", true);
    REQUIRE_MESSAGE(with_dlls.ok(), (with_dlls.ok() ? std::string() : with_dlls.error().message));
    REQUIRE(with_dlls.value().size() == 3);
    CHECK(with_dlls.value()[0] == root / "MyGame.exe");
    CHECK(with_dlls.value()[1] == root / "hello.dll");
    CHECK(with_dlls.value()[2] == root / "sub" / "plugin.DLL");

    const auto exe_only = exporter::detail::windows_sign_targets(root, "MyGame", false);
    REQUIRE_MESSAGE(exe_only.ok(), (exe_only.ok() ? std::string() : exe_only.error().message));
    REQUIRE(exe_only.value().size() == 1);
    CHECK(exe_only.value()[0] == root / "MyGame.exe");

    const auto missing_exe = exporter::detail::windows_sign_targets(root, "Missing", true);
    CHECK_FALSE(missing_exe.ok());

    const auto signtool = exporter::detail::windows_signtool_args(
        "signtool.exe", "0123456789ABCDEF0123456789ABCDEF01234567", "http://timestamp.digicert.com",
        with_dlls.value());
    CHECK(std::ranges::find(signtool, "/p") == signtool.end());
    CHECK(std::ranges::find(signtool, "/sha1") != signtool.end());
    CHECK(std::ranges::find(signtool, "/tr") != signtool.end());
    CHECK(std::ranges::find(signtool, "/td") != signtool.end());
    CHECK(signtool.back() == (root / "sub" / "plugin.DLL").string());

    const auto no_ts = exporter::detail::windows_signtool_args(
        "signtool.exe", "0123456789ABCDEF0123456789ABCDEF01234567", "", exe_only.value());
    CHECK(std::ranges::find(no_ts, "/tr") == no_ts.end());
    CHECK(std::ranges::find(no_ts, "/p") == no_ts.end());

    const std::string import_pw = exporter::detail::windows_pfx_import_powershell_script(true);
    CHECK(contains(import_pw, "$env:SLASH_WINDOWS_CERTIFICATE_PATH"));
    CHECK(contains(import_pw, "$env:SLASH_WINDOWS_CERTIFICATE_PASSWORD"));
    CHECK(contains(import_pw, "X509Certificate2Collection"));
    CHECK(contains(import_pw, "X509Store"));
    CHECK(contains(import_pw, "PersistKeySet"));
    CHECK(contains(import_pw, "HasPrivateKey"));
    CHECK(contains(import_pw, "SIGN "));
    CHECK(contains(import_pw, "IMPORTED_KEY "));
    CHECK(contains(import_pw, "IMPORTED_CERT "));
    CHECK(import_pw.find('"') == std::string::npos);

    const std::string import_nopw = exporter::detail::windows_pfx_import_powershell_script(false);
    CHECK(contains(import_nopw, "$env:SLASH_WINDOWS_CERTIFICATE_PATH"));
    CHECK_FALSE(contains(import_nopw, "SLASH_WINDOWS_CERTIFICATE_PASSWORD"));
    CHECK(contains(import_nopw, "[string]$null"));
    CHECK(import_nopw.find('"') == std::string::npos);

    const auto import_cmd = exporter::detail::windows_pfx_import_command(true);
    CHECK(import_cmd.front() == "powershell");
    CHECK(import_cmd.back() == import_pw);

    constexpr std::string_view kLeaf = "0123456789ABCDEF0123456789ABCDEF01234567";
    constexpr std::string_view kLeafLower = "0123456789abcdef0123456789abcdef01234567";
    constexpr std::string_view kCa = "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
    constexpr std::string_view kRootCa = "BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB";

    const auto preexisting =
        exporter::detail::parse_windows_pfx_import_output("SIGN " + std::string(kLeaf) + "\r\n");
    REQUIRE(preexisting.ok());
    CHECK(preexisting.value().signing_thumbprint == kLeaf);
    CHECK(preexisting.value().imported_with_key.empty());
    CHECK(preexisting.value().imported_without_key.empty());

    const auto single_new =
        exporter::detail::parse_windows_pfx_import_output("WARNING: noisy line\r\n"
                                                          "SIGN " +
                                                          std::string(kLeafLower) +
                                                          "\r\n"
                                                          "IMPORTED_KEY " +
                                                          std::string(kLeafLower) + "\r\n");
    REQUIRE(single_new.ok());
    CHECK(single_new.value().signing_thumbprint == kLeaf);
    CHECK(single_new.value().imported_with_key == std::vector<std::string>{std::string(kLeaf)});
    CHECK(single_new.value().imported_without_key.empty());

    const auto chain = exporter::detail::parse_windows_pfx_import_output("noise before\n"
                                                                         "SIGN " +
                                                                         std::string(kLeaf) +
                                                                         "\n"
                                                                         "IMPORTED_CERT " +
                                                                         std::string(kCa) +
                                                                         "\n"
                                                                         "IMPORTED_CERT " +
                                                                         std::string(kCa) +
                                                                         "\n"
                                                                         "IMPORTED_CERT " +
                                                                         std::string(kRootCa) +
                                                                         "\n"
                                                                         "IMPORTED_KEY " +
                                                                         std::string(kLeaf) +
                                                                         "\n"
                                                                         "IMPORTED_CERT " +
                                                                         std::string(kLeaf) +
                                                                         "\n"
                                                                         "noise after\n");
    REQUIRE(chain.ok());
    CHECK(chain.value().signing_thumbprint == kLeaf);
    CHECK(chain.value().imported_with_key == std::vector<std::string>{std::string(kLeaf)});
    CHECK(chain.value().imported_without_key ==
          std::vector<std::string>{std::string(kCa), std::string(kRootCa)});

    const auto promote = exporter::detail::parse_windows_pfx_import_output(
        "SIGN " + std::string(kLeaf) + "\nIMPORTED_CERT " + std::string(kLeaf) + "\nIMPORTED_KEY " +
        std::string(kLeaf) + "\n");
    REQUIRE(promote.ok());
    CHECK(promote.value().imported_with_key == std::vector<std::string>{std::string(kLeaf)});
    CHECK(promote.value().imported_without_key.empty());

    CHECK_FALSE(exporter::detail::parse_windows_pfx_import_output("no markers here\n").ok());
    CHECK_FALSE(exporter::detail::parse_windows_pfx_import_output("SIGN ABC\n").ok());
    CHECK_FALSE(exporter::detail::parse_windows_pfx_import_output("SIGN " + std::string(kLeaf) +
                                                                  "\nIMPORTED_KEY bad;rm\n")
                    .ok());
    CHECK_FALSE(exporter::detail::parse_windows_pfx_import_output("SIGN " + std::string(kLeaf) +
                                                                  "\nIMPORTED_CERT ZZZZ\n")
                    .ok());
    CHECK_FALSE(exporter::detail::parse_windows_pfx_import_output(
                    "SIGN " + std::string(kLeaf) + "\nSIGN " + std::string(kCa) + "\n")
                    .ok());

    const auto cleanup_key = exporter::detail::windows_pfx_cleanup_command(kLeaf, true);
    CHECK(cleanup_key.front() == "powershell");
    CHECK(contains(cleanup_key.back(), "Remove-Item"));
    CHECK(contains(cleanup_key.back(), kLeaf));
    CHECK(contains(cleanup_key.back(), "-DeleteKey"));

    const auto cleanup_cert = exporter::detail::windows_pfx_cleanup_command(kCa, false);
    CHECK(cleanup_cert.front() == "powershell");
    CHECK(contains(cleanup_cert.back(), "Remove-Item"));
    CHECK(contains(cleanup_cert.back(), kCa));
    CHECK_FALSE(contains(cleanup_cert.back(), "-DeleteKey"));

    const auto bad_cleanup =
        exporter::detail::windows_pfx_cleanup_command("bad; Remove-Item C:\\", true);
    CHECK(bad_cleanup.empty());
    CHECK(exporter::detail::windows_pfx_cleanup_command("ABCDEF", true).empty());

    const auto verify =
        exporter::detail::windows_authenticode_check_args("signtool.exe", root / "hello.dll");
    CHECK(verify == std::vector<std::string>{"signtool.exe", "verify", "/pa", "/q",
                                             (root / "hello.dll").string()});

    const auto ossl_verify =
        exporter::detail::osslsigncode_verify_args("osslsigncode", root / "hello.dll");
    CHECK(ossl_verify ==
          std::vector<std::string>{"osslsigncode", "verify", "-in", (root / "hello.dll").string()});

    const auto ossl = exporter::detail::osslsigncode_args(
        "osslsigncode", "/tmp/cert.pfx", "/tmp/pass.tmp", "https://timestamp.digicert.com",
        "/tmp/in.exe", "/tmp/out.exe");
    CHECK(std::ranges::find(ossl, "-pass") == ossl.end());
    CHECK(std::ranges::find(ossl, "-readpass") != ossl.end());
    CHECK(ossl == std::vector<std::string>{"osslsigncode", "sign", "-pkcs12", "/tmp/cert.pfx",
                                           "-readpass", "/tmp/pass.tmp", "-h", "sha256", "-ts",
                                           "https://timestamp.digicert.com", "-in", "/tmp/in.exe",
                                           "-out", "/tmp/out.exe"});

    const auto ossl_nopw = exporter::detail::osslsigncode_args("osslsigncode", "/tmp/cert.pfx", {},
                                                               "", "/tmp/in.exe", "/tmp/out.exe");
    CHECK(std::ranges::find(ossl_nopw, "-readpass") == ossl_nopw.end());
    CHECK(std::ranges::find(ossl_nopw, "-pass") == ossl_nopw.end());
    CHECK(std::ranges::find(ossl_nopw, "-ts") == ossl_nopw.end());
}

TEST_CASE("desktop packaging helpers generate valid commands, XML, and AppDir") {
    namespace fs = std::filesystem;
    const fs::path root = fs::absolute("exporter_desktop_packaging_test");
    fs::remove_all(root);
    const struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{root};

    CHECK(exporter::detail::macos_dmg_args("My Game", "/work/dmg", "/out/MyGame.dmg") ==
          std::vector<std::string>{"hdiutil", "create", "-volname", "My Game", "-srcfolder",
                                   "/work/dmg", "-ov", "-format", "UDZO", "/out/MyGame.dmg"});
    CHECK(exporter::detail::macos_pkg_args("/work/MyGame.app", "/out/MyGame.pkg") ==
          std::vector<std::string>{"productbuild", "--component", "/work/MyGame.app",
                                   "/Applications", "/out/MyGame.pkg"});
    CHECK(exporter::detail::macos_pkg_args("/work/MyGame.app", "/out/MyGame.pkg",
                                           "Developer ID Installer: Example (ABCDE12345)") ==
          std::vector<std::string>{
              "productbuild", "--component", "/work/MyGame.app", "/Applications", "--sign",
              "Developer ID Installer: Example (ABCDE12345)", "/out/MyGame.pkg"});

    exporter::detail::WindowsAppxManifestInfo appx;
    appx.identity_name = "com.example.mygame";
    appx.publisher = "CN=Example & Co";
    appx.version = "1.2.3";
    appx.display_name = "My & Game";
    appx.publisher_display_name = "Example & Co";
    appx.executable = "MyGame.exe";
    appx.application_id = "MyGame";
    const auto manifest = exporter::detail::windows_appx_manifest_xml(appx);
    REQUIRE_MESSAGE(manifest.ok(), (manifest.ok() ? std::string() : manifest.error().message));
    CHECK(contains(manifest.value(), R"(Name="com.example.mygame")"));
    CHECK(contains(manifest.value(), R"(Publisher="CN=Example &amp; Co")"));
    CHECK(contains(manifest.value(), R"(Version="1.2.3.0")"));
    CHECK(contains(manifest.value(), R"(<DisplayName>My &amp; Game</DisplayName>)"));
    CHECK(contains(manifest.value(), R"(Executable="MyGame.exe")"));
    CHECK(exporter::parse_xml(manifest.value()).ok());

    auto bad_pub = appx;
    bad_pub.publisher = "Example Inc";
    CHECK_FALSE(exporter::detail::windows_appx_manifest_xml(bad_pub).ok());

    CHECK(exporter::detail::windows_makeappx_args("/work/msix", "/out/MyGame.msix") ==
          std::vector<std::string>{"makeappx.exe", "pack", "/d", "/work/msix", "/p",
                                   "/out/MyGame.msix", "/o"});

    const std::string desktop = exporter::detail::linux_appdir_desktop_file("My Game", "mygame");
    CHECK(contains(desktop, "[Desktop Entry]"));
    CHECK(contains(desktop, "Name=My Game"));
    CHECK(contains(desktop, "Exec=mygame"));
    CHECK(contains(desktop, "Icon=mygame"));
    const std::string apprun = exporter::detail::linux_appdir_apprun_script("mygame");
    CHECK(contains(apprun, "#!/bin/sh"));
    CHECK(contains(apprun, "usr/bin/mygame"));

    const fs::path folder = root / "linux-folder";
    const fs::path appdir = root / "MyGame.AppDir";
    touch(folder / "mygame", "elf");
    touch(folder / "data" / "project.json", "{}");
    const auto staged = exporter::detail::stage_linux_appdir(folder, "mygame", "My Game", appdir);
    REQUIRE_MESSAGE(staged.ok(), (staged.ok() ? std::string() : staged.error().message));
    CHECK(fs::is_regular_file(appdir / "usr" / "bin" / "mygame"));
    CHECK(fs::is_regular_file(appdir / "usr" / "bin" / "data" / "project.json"));
    CHECK(fs::is_regular_file(appdir / "mygame.desktop"));
    CHECK(fs::is_regular_file(appdir / "AppRun"));
#ifndef _WIN32
    const auto perms = fs::status(appdir / "AppRun").permissions();
    CHECK((perms & fs::perms::owner_exec) != fs::perms::none);
#endif
    CHECK(exporter::detail::linux_appimagetool_args("/usr/bin/appimagetool", appdir,
                                                    root / "mygame-x86_64.AppImage") ==
          std::vector<std::string>{"/usr/bin/appimagetool", appdir.string(),
                                   (root / "mygame-x86_64.AppImage").string()});
    CHECK(exporter::detail::check_linux_appimage_host("linux").ok());
    const auto mac_host = exporter::detail::check_linux_appimage_host("macos");
    CHECK_FALSE(mac_host.ok());
    CHECK(contains(mac_host.error().message, "Linux"));
    const auto win_host = exporter::detail::check_linux_appimage_host("windows");
    CHECK_FALSE(win_host.ok());
    CHECK(contains(win_host.error().message, "Linux"));
}

TEST_CASE("ios bundle IDs use letters, digits and '-'") {
    CHECK(exporter::ios_bundle_id_problem("com.example.pong").empty());
    CHECK(exporter::ios_bundle_id_problem("com.example.my-game2").empty());
    CHECK(exporter::ios_bundle_id_problem("com.example.2048").empty());
    CHECK(contains(exporter::ios_bundle_id_problem("pong"), "two or more parts"));
    CHECK(contains(exporter::ios_bundle_id_problem("com..pong"), "single dots"));
    CHECK(contains(exporter::ios_bundle_id_problem("com.example.pong."), "single dots"));
    CHECK(contains(exporter::ios_bundle_id_problem("com.example.my_game"), "\"my_game\""));
}

TEST_CASE("ios exports test on a booted iPhone Simulator, else the newest one") {
    json::Value list = parse(R"({"devices": {
        "com.apple.CoreSimulator.SimRuntime.iOS-13-7": [
            {"udid": "OLD", "name": "iPhone 11", "state": "Shutdown", "isAvailable": true,
             "deviceTypeIdentifier": "com.apple.CoreSimulator.SimDeviceType.iPhone-11"}],
        "com.apple.CoreSimulator.SimRuntime.iOS-17-10": [
            {"udid": "A", "name": "iPhone 15", "state": "Shutdown", "isAvailable": true,
             "deviceTypeIdentifier": "com.apple.CoreSimulator.SimDeviceType.iPhone-15"},
            {"udid": "PAD", "name": "iPad Air", "state": "Booted", "isAvailable": true,
             "deviceTypeIdentifier": "com.apple.CoreSimulator.SimDeviceType.iPad-Air"}],
        "com.apple.CoreSimulator.SimRuntime.iOS-17-5": [
            {"udid": "B", "name": "iPhone 15 Pro", "state": "Shutdown", "isAvailable": true,
             "deviceTypeIdentifier": "com.apple.CoreSimulator.SimDeviceType.iPhone-15-Pro"}],
        "com.apple.CoreSimulator.SimRuntime.iOS-18-0": [
            {"udid": "GONE", "name": "iPhone 16", "state": "Shutdown", "isAvailable": false,
             "deviceTypeIdentifier": "com.apple.CoreSimulator.SimDeviceType.iPhone-16"}],
        "com.apple.CoreSimulator.SimRuntime.watchOS-11-0": [
            {"udid": "WATCH", "name": "Apple Watch Series 10", "state": "Booted",
             "isAvailable": true}]
    }})");
    auto newest = exporter::pick_simulator(list);
    REQUIRE(newest.has_value());
    CHECK(newest->udid == "A");
    CHECK(newest->name == "iPhone 15");
    CHECK_FALSE(newest->booted);

    list["devices"]["com.apple.CoreSimulator.SimRuntime.iOS-17-5"].as_array()[0]["state"] =
        "Booted";
    auto booted = exporter::pick_simulator(list);
    REQUIRE(booted.has_value());
    CHECK(booted->udid == "B");
    CHECK(booted->booted);

    CHECK_FALSE(exporter::pick_simulator(parse(R"({"devices": {
        "com.apple.CoreSimulator.SimRuntime.iOS-13-7": [
            {"udid": "OLD", "name": "iPhone 11", "state": "Booted", "isAvailable": true}]
    }})"))
                    .has_value());
    CHECK_FALSE(exporter::pick_simulator(parse(R"({"devices": {}})")).has_value());
    CHECK_FALSE(exporter::pick_simulator(parse("[]")).has_value());
}

TEST_CASE("ios device builds pick the team's codesign identity") {
    constexpr std::string_view kIdentities =
        R"ids(  1) 1111111111111111111111111111111111111111 "Apple Development: Jamie Doe (XYZ9876543)"
  2) 2222222222222222222222222222222222222222 "Apple Distribution: Example Inc (ABCDE12345)"
  3) 3333333333333333333333333333333333333333 "Apple Distribution: Other Studio (QWERT67890)"
  4) 2222222222222222222222222222222222222222 "Apple Distribution: Example Inc (ABCDE12345)"
     4 valid identities found
)ids";
    auto development =
        exporter::find_codesign_identity(kIdentities, "Apple Development", "ABCDE12345");
    REQUIRE(development.ok());
    CHECK(development.value().hash == "1111111111111111111111111111111111111111");
    auto distribution =
        exporter::find_codesign_identity(kIdentities, "Apple Distribution", "ABCDE12345");
    REQUIRE(distribution.ok());
    CHECK(distribution.value().name == "Apple Distribution: Example Inc (ABCDE12345)");
    auto by_hash = exporter::find_codesign_identity(
        kIdentities, "3333333333333333333333333333333333333333", "ABCDE12345");
    REQUIRE(by_hash.ok());
    CHECK(by_hash.value().name == "Apple Distribution: Other Studio (QWERT67890)");
    auto by_name = exporter::find_codesign_identity(
        kIdentities, "Apple Distribution: Other Studio (QWERT67890)", "ABCDE12345");
    REQUIRE(by_name.ok());
    CHECK(by_name.value().hash == "3333333333333333333333333333333333333333");

    auto ambiguous =
        exporter::find_codesign_identity(kIdentities, "Apple Distribution", "ZZZZZ00000");
    REQUIRE_FALSE(ambiguous.ok());
    CHECK(contains(ambiguous.error().message, "Other Studio"));
    CHECK(contains(ambiguous.error().message, "codesign_identity"));
    auto missing = exporter::find_codesign_identity(kIdentities, "iPhone Distribution", "");
    REQUIRE_FALSE(missing.ok());
    CHECK(contains(missing.error().message, "security find-identity"));
    CHECK_FALSE(exporter::find_codesign_identity("", "Apple Development", "ABCDE12345").ok());
}

TEST_CASE("ios provisioning profiles cover exact and wildcard bundle IDs") {
    CHECK(
        exporter::profile_covers("ABCDE12345.com.example.pong", "ABCDE12345", "com.example.pong"));
    CHECK_FALSE(
        exporter::profile_covers("ABCDE12345.com.example.pong", "ABCDE12345", "com.example.pongs"));
    CHECK(exporter::profile_covers("ABCDE12345.*", "ABCDE12345", "com.example.pong"));
    CHECK(exporter::profile_covers("ABCDE12345.com.example.*", "ABCDE12345", "com.example.pong"));
    CHECK_FALSE(
        exporter::profile_covers("ABCDE12345.com.example.*", "ABCDE12345", "org.example.pong"));
    CHECK_FALSE(exporter::profile_covers("QWERT67890.*", "ABCDE12345", "com.example.pong"));
    CHECK_FALSE(exporter::profile_covers("ABCDE12345*", "ABCDE12345", "com.example.pong"));
    CHECK_FALSE(exporter::profile_covers("ABCDE12345.*", "", "com.example.pong"));
}

TEST_CASE("linux presets choose an architecture") {
    auto presets = exporter::parse_presets(parse(R"({
        "format": 1,
        "presets": {
            "linux": {"platform": "linux"},
            "pi": {"platform": "linux", "linux": {"arch": "arm64"}}
        }
    })"));
    REQUIRE(presets.ok());
    CHECK(presets.value().at("linux").linux_options.arch == exporter::kLinuxX86_64);
    CHECK(presets.value().at("pi").linux_options.arch == exporter::kLinuxArm64);
    CHECK(contains(error_at(R"({"format": 1, "presets": {"a": {"platform": "linux",
                                "linux": {"arch": "arm46"}}}})",
                            "/presets/a/linux/arch"),
                   "\"x86_64\", \"arm64\""));
    CHECK(contains(error_at(R"({"format": 1, "presets": {"w": {"platform": "windows",
                                "linux": {"arch": "arm64"}}}})",
                            "/presets/w/linux"),
                   "only linux presets"));
}

TEST_CASE("toolchains hash their downloads with SHA-256") {
    CHECK(exporter::sha256_hex("") ==
          "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(exporter::sha256_hex("abc") ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(exporter::sha256_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    const std::string million(1'000'000, 'a');
    CHECK(exporter::sha256_hex(million) ==
          "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");

    const std::filesystem::path file = "exporter_sha256.bin";
    REQUIRE(slash::platform::write_file(file.string(), million).ok());
    auto hashed = exporter::sha256_file(file);
    REQUIRE(hashed.ok());
    CHECK(hashed.value() == exporter::sha256_hex(million));
    std::filesystem::remove(file);
    CHECK_FALSE(exporter::sha256_file(file).ok());
}

TEST_CASE("toolchains are pinned per host and chosen per platform") {
    const std::vector<exporter::Toolchain> toolchains = exporter::host_toolchains();
    const auto has = [&toolchains](std::string_view name) {
        return std::any_of(toolchains.begin(), toolchains.end(),
                           [name](const exporter::Toolchain& t) { return t.name == name; });
    };
    for (const exporter::Toolchain& toolchain : toolchains) {
        CAPTURE(toolchain.name);
        CHECK(toolchain.url.starts_with("https://"));
        CHECK(toolchain.sha256.size() == 64);
        CHECK(toolchain.sha256.find_first_not_of("0123456789abcdef") == std::string::npos);
        CHECK_FALSE(toolchain.version.empty());
        CHECK_FALSE(toolchain.description.empty());
    }
#if defined(_WIN32)
    CHECK_FALSE(has("llvm-mingw"));
    CHECK(exporter::toolchains_for("windows").empty());
#elif defined(__APPLE__) || (defined(__linux__) && defined(__x86_64__))
    CHECK(has("llvm-mingw"));
    CHECK(exporter::toolchains_for("windows") == std::vector<std::string>{"llvm-mingw"});
    CHECK(exporter::toolchains_for("linux") ==
          std::vector<std::string>{"llvm-mingw", "linux-sysroot-x86_64"});
    CHECK(exporter::toolchains_for("linux", exporter::kLinuxArm64) ==
          std::vector<std::string>{"llvm-mingw", "linux-sysroot-arm64"});
    for (const std::string& name : exporter::toolchains_for("linux", exporter::kLinuxArm64)) {
        CHECK(has(name));
    }
#endif
    CHECK(exporter::toolchains_for("macos").empty());

    const std::vector<std::string> web = exporter::toolchains_for("web");
#if defined(__APPLE__) || defined(_WIN32)
    CHECK(web == std::vector<std::string>{"emscripten", "node", "python"});
#else
    CHECK(web == std::vector<std::string>{"emscripten", "node"});
#endif
#if defined(__APPLE__) || defined(__linux__) || (defined(_WIN32) && defined(_M_X64))
    for (const std::string& name : web) {
        CHECK(has(name));
    }
    const auto emscripten =
        std::find_if(toolchains.begin(), toolchains.end(),
                     [](const exporter::Toolchain& t) { return t.name == "emscripten"; });
    REQUIRE(emscripten != toolchains.end());
    CHECK(emscripten->version == "6.0.10");
    CHECK(emscripten->folder == "install");
    CHECK(contains(emscripten->url, "storage.googleapis.com/webassembly/"));
#endif
}

TEST_CASE("the Android SDK installs from a pinned JDK and command-line tools") {
    const std::optional<exporter::AndroidInstall> install = exporter::android_install();
#if defined(__APPLE__) || (defined(__linux__) && defined(__x86_64__)) ||                           \
    (defined(_WIN32) && defined(_M_X64))
    REQUIRE(install.has_value());
    for (const exporter::Toolchain* toolchain : {&install->jdk, &install->command_line_tools}) {
        CAPTURE(toolchain->name);
        CHECK(toolchain->sha256.size() == 64);
        CHECK(toolchain->sha256.find_first_not_of("0123456789abcdef") == std::string::npos);
        CHECK_FALSE(toolchain->description.empty());
    }
    CHECK(install->jdk.name == "jdk");
    CHECK(install->jdk.version == "21.0.12.1+1");
    CHECK(install->jdk.folder == "jdk-21.0.12.1+1");
    CHECK(install->jdk.url.starts_with(
        "https://github.com/adoptium/temurin21-binaries/releases/download/"));
    CHECK(install->command_line_tools.name == "android-cmdline-tools");
    CHECK(install->command_line_tools.folder == "cmdline-tools");
    CHECK(install->command_line_tools.url.starts_with("https://dl.google.com/android/repository/"));
    CHECK(install->command_line_tools.url.ends_with("15859902_latest.zip"));
    CHECK(install->packages == std::vector<std::string>{"platform-tools", "build-tools;36.0.0",
                                                        "platforms;android-36", "ndk;27.3.13750724",
                                                        "cmake;3.31.6"});
#else
    CHECK_FALSE(install.has_value());
#endif

    if (install) {
        const std::filesystem::path dir = std::filesystem::absolute("exporter_android_refused");
        std::filesystem::remove_all(dir);
        auto refused = exporter::install_android(*install, dir, false);
        REQUIRE_FALSE(refused.ok());
        CHECK(contains(refused.error().message, "https://developer.android.com/studio/terms"));
        CHECK_FALSE(std::filesystem::exists(dir));
    }
}

TEST_CASE("downloaded Emscripten gets a config naming its tools") {
    const std::filesystem::path root = "/opt/toolchains";
    const exporter::WebTools tools = exporter::web_tools(
        {root / "emscripten-6.0.10", root / "node-22.16.0", root / "python-3.13.3"});
    CHECK(tools.toolchain_file == root / "emscripten-6.0.10" / "emscripten" / "cmake" / "Modules" /
                                      "Platform" / "Emscripten.cmake");
#ifdef _WIN32
    CHECK(tools.node == root / "node-22.16.0" / "bin" / "node.exe");
    CHECK(tools.python == root / "python-3.13.3" / "python.exe");
#else
    CHECK(tools.node == root / "node-22.16.0" / "bin" / "node");
    CHECK(tools.python == root / "python-3.13.3" / "bin" / "python3");
#endif
    CHECK(tools.config == "LLVM_ROOT = '" + (root / "emscripten-6.0.10" / "bin").generic_string() +
                              "'\nBINARYEN_ROOT = '" +
                              (root / "emscripten-6.0.10").generic_string() + "'\nNODE_JS = '" +
                              tools.node.generic_string() + "'\n");

    const exporter::WebTools linux_tools =
        exporter::web_tools({"/home/o'neil/emscripten", "/home/o'neil/node"});
    CHECK(linux_tools.python.empty());
    CHECK(contains(linux_tools.config, "BINARYEN_ROOT = '/home/o\\'neil/emscripten'\n"));
}

#ifndef _WIN32
TEST_CASE("toolchains install from a checked archive") {
    const std::filesystem::path folder = std::filesystem::absolute("exporter_toolchains");
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder / "src" / "kit-1.0" / "bin");
    REQUIRE(slash::platform::write_file((folder / "src" / "kit-1.0" / "bin" / "tool").string(),
                                        "#!/bin/sh\n")
                .ok());
    const std::filesystem::path archive = folder / "kit.tar.gz";
    auto packed = slash::platform::run_process(
        {"tar", "-czf", archive.string(), "-C", (folder / "src").string(), "kit-1.0"}, {});
    REQUIRE(packed.ok());
    REQUIRE(packed.value().exit_code == 0);
    auto bytes = slash::platform::read_file(archive.string());
    REQUIRE(bytes.ok());

    exporter::Toolchain kit{.name = "kit",
                            .version = "1.0",
                            .description = "A test toolchain",
                            .url = "file://" + archive.generic_string(),
                            .sha256 = exporter::sha256_hex(bytes.value()),
                            .folder = "kit-1.0"};
    const std::filesystem::path dir = folder / "toolchains";

    exporter::Toolchain tampered = kit;
    tampered.sha256 = exporter::sha256_hex("something else");
    auto rejected = exporter::install_toolchain(tampered, dir);
    REQUIRE_FALSE(rejected.ok());
    CHECK(contains(rejected.error().message, "has SHA-256 " + kit.sha256));
    CHECK_FALSE(exporter::installed_toolchain(kit, dir).has_value());
    CHECK(std::distance(std::filesystem::directory_iterator(dir),
                        std::filesystem::directory_iterator()) == 0);

    auto installed = exporter::install_toolchain(kit, dir);
    REQUIRE_MESSAGE(installed.ok(), (installed.ok() ? std::string() : installed.error().message));
    CHECK(installed.value() == dir / "kit-1.0");
    CHECK(std::filesystem::is_regular_file(dir / "kit-1.0" / "bin" / "tool"));
    REQUIRE(exporter::installed_toolchain(kit, dir).has_value());
    CHECK(*exporter::installed_toolchain(kit, dir) == installed.value());

    exporter::Toolchain moved = kit;
    moved.url = "file://" + (folder / "missing.tar.gz").generic_string();
    auto again = exporter::install_toolchain(moved, dir);
    REQUIRE(again.ok());
    CHECK(again.value() == installed.value());

    exporter::Toolchain missing = moved;
    missing.version = "2.0";
    auto failed = exporter::install_toolchain(missing, dir);
    REQUIRE_FALSE(failed.ok());
    CHECK(contains(failed.error().message, "could not download kit"));
    std::filesystem::remove_all(folder);
}
#endif

#ifndef _WIN32
namespace {

exporter::Toolchain pack_toolchain(const std::filesystem::path& folder, const std::string& name,
                                   const std::string& archive_name) {
    const std::filesystem::path archive = folder / archive_name;
    slash::platform::ProcessOptions in_folder;
    in_folder.working_directory = folder.string();
    auto packed = archive_name.ends_with(".zip")
                      ? slash::platform::run_process({SLASH_TEST_CMAKE, "-E", "tar", "cf",
                                                      archive.string(), "--format=zip", name},
                                                     in_folder)
                      : slash::platform::run_process(
                            {"tar", "-czf", archive.string(), "-C", folder.string(), name}, {});
    REQUIRE(packed.ok());
    REQUIRE(packed.value().exit_code == 0);
    auto bytes = slash::platform::read_file(archive.string());
    REQUIRE(bytes.ok());
    return {.name = name,
            .version = "1",
            .description = "A test toolchain",
            .url = "file://" + archive.generic_string(),
            .sha256 = exporter::sha256_hex(bytes.value()),
            .folder = name};
}

}

TEST_CASE("the Android SDK installs with sdkmanager and exports find it") {
    const std::filesystem::path folder = std::filesystem::absolute("exporter_android_install");
    std::filesystem::remove_all(folder);
    const std::filesystem::path src = folder / "src";

#ifdef __APPLE__
    const std::filesystem::path jdk_home = src / "jdk-test" / "Contents" / "Home";
#else
    const std::filesystem::path jdk_home = src / "jdk-test";
#endif
    for (const char* tool : {"javac", "jar", "keytool"}) {
        touch(jdk_home / "bin" / tool);
    }
    touch(jdk_home / "release", "JAVA_VERSION=\"21.0.12\"\n");

    const std::filesystem::path sdkmanager = src / "cmdline-tools" / "bin" / "sdkmanager";
    touch(sdkmanager, R"(#!/bin/sh
tools="$(dirname "$0")/.."
echo "run with JAVA_HOME=$JAVA_HOME $*" >> "$tools/calls.txt"
read answer
[ "$answer" = y ] || { echo "The following packages can not be installed since their licenses were not accepted"; exit 1; }
for arg in "$@"; do
  case "$arg" in
    --sdk_root=*) root="${arg#--sdk_root=}" ;;
    --package_file=*) cp "${arg#--package_file=}" "$tools/packages.txt" ;;
  esac
done
mkdir -p "$root/build-tools/36.0.0" "$root/platforms/android-36" "$root/ndk/27.3.13750724/build/cmake"
touch "$root/build-tools/36.0.0/aapt2" "$root/platforms/android-36/android.jar" "$root/ndk/27.3.13750724/build/cmake/android.toolchain.cmake"
echo "Pkg.Revision = 27.3.13750724" > "$root/ndk/27.3.13750724/source.properties"
)");
    std::filesystem::permissions(sdkmanager, std::filesystem::perms::owner_exec,
                                 std::filesystem::perm_options::add);

    exporter::AndroidInstall install;
    install.jdk = pack_toolchain(src, "jdk-test", "jdk.tar.gz");
    install.jdk.name = "jdk";
    const std::optional<exporter::AndroidInstall> pinned = exporter::android_install();
    if (pinned) {
        install.jdk.version = pinned->jdk.version;
    }
    install.command_line_tools = pack_toolchain(src, "cmdline-tools", "tools.zip");
    install.command_line_tools.name = "android-cmdline-tools";
    install.packages = {"platform-tools", "build-tools;36.0.0", "platforms;android-36",
                        "ndk;27.3.13750724"};
    const std::filesystem::path dir = folder / "toolchains";

    exporter::AndroidFolders none = exporter::installed_android(install, dir);
    CHECK(none.sdk.empty());
    CHECK(none.java_home.empty());

    auto installed = exporter::install_android(install, dir, true);
    REQUIRE_MESSAGE(installed.ok(), (installed.ok() ? std::string() : installed.error().message));
    CHECK(installed.value().sdk == dir / "android-sdk");
#ifdef __APPLE__
    CHECK(installed.value().java_home ==
          dir / ("jdk-" + install.jdk.version) / "Contents" / "Home");
#else
    CHECK(installed.value().java_home == dir / ("jdk-" + install.jdk.version));
#endif
    const std::filesystem::path tools = dir / "android-cmdline-tools-1";
    auto calls = slash::platform::read_file((tools / "calls.txt").string());
    REQUIRE(calls.ok());
    CHECK(calls.value() ==
          "run with JAVA_HOME=" + installed.value().java_home.string() +
              " --sdk_root=" + installed.value().sdk.string() +
              " --package_file=" + (installed.value().sdk / ".slash-packages.txt").string() + "\n");
    auto packages = slash::platform::read_file((tools / "packages.txt").string());
    REQUIRE(packages.ok());
    CHECK(packages.value() ==
          "platform-tools\nbuild-tools;36.0.0\nplatforms;android-36\nndk;27.3.13750724\n");
    CHECK_FALSE(std::filesystem::exists(installed.value().sdk / ".slash-packages.txt"));

    exporter::AndroidFolders found = exporter::installed_android(install, dir);
    CHECK(found.sdk == installed.value().sdk);
    CHECK(found.java_home == installed.value().java_home);

    auto again = exporter::install_android(install, dir, true);
    REQUIRE(again.ok());
    calls = slash::platform::read_file((tools / "calls.txt").string());
    REQUIRE(calls.ok());
    CHECK(std::ranges::count(calls.value(), '\n') == 1);
    install.packages.emplace_back("cmake;3.31.6");
    CHECK(exporter::installed_android(install, dir).sdk.empty());
    REQUIRE(exporter::install_android(install, dir, true).ok());
    calls = slash::platform::read_file((tools / "calls.txt").string());
    REQUIRE(calls.ok());
    CHECK(std::ranges::count(calls.value(), '\n') == 2);

    if (pinned) {
        const ScopedVariable toolchains(std::string(exporter::kToolchainsDirVariable),
                                        dir.string());
        std::vector<std::unique_ptr<ScopedVariable>> unset;
        for (const char* name : {"ANDROID_HOME", "ANDROID_SDK_ROOT", "ANDROID_NDK_HOME",
                                 "ANDROID_NDK_ROOT", "ANDROID_NDK", "JAVA_HOME"}) {
            unset.push_back(std::make_unique<ScopedVariable>(name, ""));
        }
        auto tools_found = exporter::find_android_tools();
        REQUIRE_MESSAGE(tools_found.ok(),
                        (tools_found.ok() ? std::string() : tools_found.error().message));
        CHECK(tools_found.value().sdk == installed.value().sdk.string());
        CHECK(tools_found.value().java_home == installed.value().java_home.string());
        CHECK(tools_found.value().ndk ==
              (installed.value().sdk / "ndk" / "27.3.13750724").string());
    }

    touch(dir / "android-sdk" / ".slash-android-sdk.json", "{}");
    const std::filesystem::path stubborn = tools / "bin" / "sdkmanager";
    touch(stubborn, "#!/bin/sh\necho 'Accept? (y/N): '\nexit 1\n");
    std::filesystem::permissions(stubborn, std::filesystem::perms::owner_exec,
                                 std::filesystem::perm_options::add);
    auto failed = exporter::install_android(install, dir, true);
    REQUIRE_FALSE(failed.ok());
    CHECK(contains(failed.error().message, "sdkmanager could not install the Android SDK"));
    CHECK(contains(failed.error().message, "Accept? (y/N)"));
    std::filesystem::remove_all(folder);
}
#endif

TEST_CASE("presets fall back to platform defaults and suggest names") {
    auto presets = exporter::parse_presets(
        parse(R"({"format": 1, "presets": {"mac-store": {"platform": "macos"}}})"));
    REQUIRE(presets.ok());
    auto named = exporter::find_preset(presets.value(), "mac-store");
    REQUIRE(named.ok());
    CHECK(named.value().platform == "macos");
    auto defaults = exporter::find_preset(presets.value(), "linux");
    REQUIRE(defaults.ok());
    CHECK(defaults.value().name == "linux");
    CHECK(defaults.value().platform == "linux");

    auto misspelled = exporter::find_preset(presets.value(), "mac-stor");
    REQUIRE_FALSE(misspelled.ok());
    CHECK(contains(misspelled.error().message, "did you mean \"mac-store\""));
    auto unknown = exporter::find_preset(presets.value(), "playstation");
    REQUIRE_FALSE(unknown.ok());
    CHECK(contains(unknown.error().message, "macos, windows, linux, web, android or ios"));
}

TEST_CASE("presets load from the project folder") {
    const std::filesystem::path folder = "exporter_presets_project";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    auto none = exporter::load_presets(folder.string());
    REQUIRE(none.ok());
    CHECK(none.value().empty());

    REQUIRE(slash::platform::write_file((folder / "export_presets.json").string(),
                                        R"({"format": 1, "presets": {"a": {"platform": "wbe"}}})")
                .ok());
    auto broken = exporter::load_presets(folder.string());
    REQUIRE_FALSE(broken.ok());
    CHECK(contains(broken.error().message, "export_presets.json /presets/a/platform"));

    REQUIRE(slash::platform::write_file(
                (folder / "project.json").string(),
                R"({"format": 1, "name": "Presets", "main_scene": "main.scene.json"})")
                .ok());
    exporter::ExportOptions options;
    options.target = "linux";
    options.project = folder.string();
    const exporter::ExportResult result = exporter::export_game(options);
    CHECK_FALSE(result.ok);
    const json::Value* error = result.json.find("error");
    REQUIRE(error != nullptr);
    CHECK(error->find("step")->as_string() == "validate");
    REQUIRE(error->find("errors") != nullptr);
    CHECK(error->find("errors")->as_array()[0].find("file")->as_string() == "export_presets.json");
    CHECK_FALSE(std::filesystem::exists(folder / ".slash"));
    std::filesystem::remove_all(folder);
}

TEST_CASE("exports ship textures, frames, material, animation and tile set files, and check them "
          "first") {
    const std::filesystem::path folder = "exporter_sprites_project";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder / "sprites");
    const auto write = [&](const std::string& path, std::string_view text) {
        REQUIRE(slash::platform::write_file((folder / path).string(), text).ok());
    };
    write("project.json", R"({"format": 1, "name": "Sprites", "main_scene": "main.scene.json"})");
    write("main.scene.json", R"({"format": 1, "entities": {"map": {"components": {
        "TileLayer2D": {"tile_set": "sprites/ground.tileset.json", "legend": {"r": "rock"},
                         "rows": ["rx"]}}}}})");
    const slash::render::Image image{
        .width = 2, .height = 1, .pixels = {255, 0, 0, 255, 0, 0, 255, 255}};
    write("sprites/hero.png", slash::render::encode_png(image).value());
    write(
        "sprites/hero.frames.json",
        R"({"format": 1, "animations": {"walk": {"texture": "sprites/hero.png", "hframes": 2}}})");
    write("sprites/notes.md", "not part of the game");
    write("sprites/broken.png", "not an image");
    write("sprites/bad.frames.json", R"({"format": 1, "animations": {"walk": {"frames": [0]}}})");
    write("sprites/glow.material.json",
          R"({"format": 1, "color": {"op": "mul", "args": ["color", 2]}, "blend": "add"})");
    write("sprites/bad.material.json", R"({"format": 1, "color": "colr"})");
    write("sprites/hero.anim.json", R"({"format": 1, "animations": {"spin": {"length": 1,
        "tracks": [{"path": "Transform2D/rotation", "keys": [{"time": 0, "value": 0}]}]}}})");
    write("sprites/bad.anim.json", R"({"format": 1, "animations": {"spin": {"length": 1,
        "tracks": [{"path": "Transform2D/rotation", "keys": [{"time": 0, "value": "fast"}]}]}}})");
    write("sprites/ground.tileset.json", R"({"format": 1, "sources": {"ground": {
        "texture": "sprites/hero.png", "tiles": {"0,0": {"name": "rock"}}}}})");
    write("sprites/bad.tileset.json", R"({"format": 1, "sources": {"ground": {
        "texture": "sprites/hero.png", "tiles": {"0,0": {"terrain": "grass"}}}}})");

#if defined(__APPLE__)
    const std::string host = "macos";
#elif defined(_WIN32)
    const std::string host = "windows";
#else
    const std::string host = "linux";
#endif
    exporter::ExportOptions options;
    options.target = host;
    options.project = folder.string();
    const exporter::ExportResult result = exporter::export_game(options);
    CHECK_FALSE(result.ok);
    const json::Value* error = result.json.find("error");
    REQUIRE(error != nullptr);
    CHECK(error->find("step")->as_string() == "validate");
    REQUIRE(error->find("errors") != nullptr);
    std::vector<std::string> problems;
    for (const json::Value& problem : error->find("errors")->as_array()) {
        problems.push_back(problem.find("file")->as_string() + " " +
                           problem.find("path")->as_string() + " " +
                           problem.find("message")->as_string());
    }
    std::ranges::sort(problems);
    REQUIRE(problems.size() == 6);
    INFO(problems[0], "\n", problems[1], "\n", problems[2], "\n", problems[3], "\n", problems[4],
         "\n", problems[5]);
    CHECK(problems[0] == "main.scene.json /entities/map/components/TileLayer2D/rows/0 column 1: "
                         "\"x\" is not in the legend");
    CHECK(problems[1] == "sprites/bad.anim.json /animations/spin/tracks/0/keys/0/value expected "
                         "number, got string");
    CHECK(contains(problems[2], "sprites/bad.frames.json /animations/walk/frames/0 a frame number "
                                "needs the animation's \"texture\""));
    CHECK(problems[3] ==
          "sprites/bad.material.json /color no node, param or input \"colr\"; did you mean "
          "\"color\"?");
    CHECK(problems[4] == "sprites/bad.tileset.json /sources/ground/tiles/0,0/terrain no terrain "
                         "set has a terrain named \"grass\"");
    CHECK(contains(problems[5], "sprites/broken.png  not a PNG, BMP, JPEG or KTX2 image"));

    const std::filesystem::path data = folder / ".slash" / "export" / host / "data";
    CHECK(std::filesystem::exists(data / "sprites" / "hero.png"));
    CHECK(std::filesystem::exists(data / "sprites" / "hero.frames.json"));
    CHECK(std::filesystem::exists(data / "sprites" / "glow.material.json"));
    CHECK(std::filesystem::exists(data / "sprites" / "hero.anim.json"));
    CHECK(std::filesystem::exists(data / "sprites" / "ground.tileset.json"));
    CHECK(std::filesystem::exists(data / "main.scene.json"));
    CHECK_FALSE(std::filesystem::exists(data / "sprites" / "notes.md"));
    std::filesystem::remove_all(folder);
}

TEST_CASE("a dedicated server preset ships no textures or baked lighting, but checks them") {
    auto presets = exporter::parse_presets(parse(R"({"format": 1, "presets": {
        "server": {"platform": "linux", "dedicated_server": true}, "game": {"platform": "linux"}}})"));
    REQUIRE(presets.ok());
    CHECK(presets.value().at("server").dedicated_server);
    CHECK_FALSE(presets.value().at("game").dedicated_server);

    const std::filesystem::path folder = "exporter_server_project";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder / "sprites");
    const auto write = [&](const std::string& path, std::string_view text) {
        REQUIRE(slash::platform::write_file((folder / path).string(), text).ok());
    };
#if defined(__APPLE__)
    const std::string host = "macos";
#elif defined(_WIN32)
    const std::string host = "windows";
#else
    const std::string host = "linux";
#endif
    write("project.json", R"({"format": 1, "name": "Arena", "main_scene": "main.scene.json"})");
    write("export_presets.json", R"({"format": 1, "presets": {"server": {"platform": ")" + host +
                                     R"(", "dedicated_server": true}}})");
    write("main.scene.json", R"({"format": 1, "entities": {"hero": {"components": {
        "Transform2D": {}, "Sprite2D": {"texture": "sprites/hero.png"}, "Bogus": {}}}}})");
    const slash::render::Image image{
        .width = 2, .height = 1, .pixels = {255, 0, 0, 255, 0, 0, 255, 255}};
    write("sprites/hero.png", slash::render::encode_png(image).value());
    write("sprites/broken.png", "not an image");
    write("sprites/hero.frames.json",
          R"({"format": 1, "animations": {"walk": {"texture": "sprites/hero.png"}}})");

    exporter::ExportOptions options;
    options.target = "server";
    options.project = folder.string();
    const exporter::ExportResult result = exporter::export_game(options);
    CHECK_FALSE(result.ok);
    const json::Value* error = result.json.find("error");
    REQUIRE(error != nullptr);
    REQUIRE(error->find("errors") != nullptr);
    std::vector<std::string> problems;
    for (const json::Value& problem : error->find("errors")->as_array()) {
        problems.push_back(problem.find("file")->as_string() + " " +
                           problem.find("message")->as_string());
    }
    std::ranges::sort(problems);
    REQUIRE(problems.size() == 2);
    CHECK(contains(problems[0], "main.scene.json"));
    CHECK(contains(problems[1], "sprites/broken.png"));
    const std::filesystem::path data = folder / ".slash" / "export" / "server" / "data";
    CHECK(std::filesystem::exists(data / "main.scene.json"));
    CHECK(std::filesystem::exists(data / "sprites" / "hero.frames.json"));
    CHECK_FALSE(std::filesystem::exists(data / "sprites" / "hero.png"));
    std::filesystem::remove_all(folder);
}

TEST_CASE("exports compile each material's shader into its file, and check the shaders first") {
    const std::filesystem::path folder = "exporter_shaders_project";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder / "shaders");
    const auto write = [&](const std::string& path, std::string_view text) {
        REQUIRE(slash::platform::write_file((folder / path).string(), text).ok());
    };
    write("project.json", R"({"format": 1, "name": "Shaders", "main_scene": "main.scene.json"})");
    write("main.scene.json", R"({"format": 1, "entities": {}})");
    write("shaders/tint.hlsl", "void fragment() {\n    COLOR *= tint;\n}\n");
    write("shaders/bad.hlsl", "void fragment() {\n    COLOR *= tnt;\n}\n");
    write("tint.material.json", R"({"format": 1, "params": {"tint": {"type": "color"}},
        "shader": "shaders/tint.hlsl"})");
    write("bad.material.json", R"({"format": 1, "params": {"tint": {"type": "color"}},
        "shader": "shaders/bad.hlsl"})");

#if defined(__APPLE__)
    const std::string host = "macos";
#elif defined(_WIN32)
    const std::string host = "windows";
#else
    const std::string host = "linux";
#endif
    exporter::ExportOptions options;
    options.target = host;
    options.project = folder.string();
    const exporter::ExportResult result = exporter::export_game(options);
    CHECK_FALSE(result.ok);
    const json::Value* error = result.json.find("error");
    REQUIRE(error != nullptr);
    CHECK(error->find("step")->as_string() == "validate");
    REQUIRE(error->find("errors") != nullptr);
    REQUIRE(error->find("errors")->size() == 1);
    const json::Value& problem = error->find("errors")->as_array()[0];
    CHECK(problem.find("file")->as_string() == "bad.material.json");
    CHECK(problem.find("path")->as_string() == "/shader");
    CHECK(problem.find("message")->as_string() == "shaders/bad.hlsl:2: 'tnt' : unknown variable");

    const std::filesystem::path data = folder / ".slash" / "export" / host / "data";
    CHECK_FALSE(std::filesystem::exists(data / "shaders"));
    auto staged = slash::platform::read_file((data / "tint.material.json").string());
    REQUIRE(staged.ok());
    const json::Value doc = json::parse(staged.value()).value();
    CHECK(doc.find("shader")->as_string() == "shaders/tint.hlsl");
    const json::Value* compiled = doc.find("compiled");
    REQUIRE(compiled != nullptr);
    CHECK(compiled->find("cpu_fragment") != nullptr);
    CHECK((compiled->find("msl_fragment") != nullptr) == (host == "macos"));
    CHECK((compiled->find("spirv_fragment") != nullptr) == (host != "macos"));
    CHECK((compiled->find("hlsl") != nullptr) == (host == "windows"));
    std::filesystem::remove_all(folder);
}

TEST_CASE("exports ship fonts and themes and check them, and the controls of scenes, first") {
    const std::filesystem::path folder = "exporter_fonts_project";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder / "fonts");
    std::filesystem::create_directories(folder / "ui");
    const auto write = [&](const std::string& path, std::string_view text) {
        REQUIRE(slash::platform::write_file((folder / path).string(), text).ok());
    };
    write("project.json", R"({"format": 1, "name": "Fonts", "main_scene": "main.scene.json"})");
    write("main.scene.json", R"({"format": 1, "entities": {"panel": {"components": {
        "Widget": {"children": ["panel"],
                    "theme_override_fonts": {"font": "fonts/title.font.json"}},
        "Label": {"text": "Paused"}}}}})");
    const std::span<const std::uint8_t> roboto = slash::text::default_font();
    write("fonts/roboto.ttf",
          std::string_view(reinterpret_cast<const char*>(roboto.data()), roboto.size()));
    write(
        "fonts/title.font.json",
        R"({"format": 1, "font": "fonts/roboto.ttf", "multichannel_signed_distance_field": true})");
    write("fonts/broken.ttf", "not a font");
    write("fonts/bad.font.json", R"({"format": 1, "font": "fonts/title.woff"})");
    write("ui/game.theme.json", R"({"format": 1, "types": {"Label": {"font_sizes": {
        "font_size": 20}}}})");
    write("ui/bad.theme.json", R"({"format": 1, "types": {"Lable": {}}})");

#if defined(__APPLE__)
    const std::string host = "macos";
#elif defined(_WIN32)
    const std::string host = "windows";
#else
    const std::string host = "linux";
#endif
    exporter::ExportOptions options;
    options.target = host;
    options.project = folder.string();
    const exporter::ExportResult result = exporter::export_game(options);
    CHECK_FALSE(result.ok);
    const json::Value* error = result.json.find("error");
    REQUIRE(error != nullptr);
    CHECK(error->find("step")->as_string() == "validate");
    REQUIRE(error->find("errors") != nullptr);
    std::vector<std::string> problems;
    for (const json::Value& problem : error->find("errors")->as_array()) {
        problems.push_back(problem.find("file")->as_string() + " " +
                           problem.find("path")->as_string() + " " +
                           problem.find("message")->as_string());
    }
    std::ranges::sort(problems);
    REQUIRE(problems.size() == 4);
    INFO(problems[0], "\n", problems[1], "\n", problems[2], "\n", problems[3]);
    CHECK(problems[0] == "fonts/bad.font.json /font expected a .ttf or .otf file");
    CHECK(problems[1] == "fonts/broken.ttf  not a TrueType or OpenType font");
    CHECK(problems[2] ==
          "main.scene.json /entities/panel/components/Widget/children/0 a control can't be "
          "its own child");
    CHECK(problems[3] ==
          "ui/bad.theme.json /types/Lable \"Lable\" isn't a control type; did you mean "
          "\"Label\"?");

    const std::filesystem::path data = folder / ".slash" / "export" / host / "data";
    CHECK(std::filesystem::exists(data / "fonts" / "roboto.ttf"));
    CHECK(std::filesystem::exists(data / "fonts" / "title.font.json"));
    CHECK(std::filesystem::exists(data / "ui" / "game.theme.json"));
    std::filesystem::remove_all(folder);
}

TEST_CASE("exports ship sounds, .audio.json and .bus_layout.json files and check them first") {
    const std::filesystem::path folder = "exporter_audio_project";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder / "audio");
    const auto write = [&](const std::string& path, std::string_view text) {
        REQUIRE(slash::platform::write_file((folder / path).string(), text).ok());
    };
    write("project.json", R"({"format": 1, "name": "Sounds", "main_scene": "main.scene.json",
        "audio": {"bus_layout": "audio/main.bus_layout.json"}})");
    write("main.scene.json", R"({"format": 1, "entities": {}})");
    const std::vector<slash::audio::Frame> beep(100, slash::audio::Frame{0.5F, 0.5F});
    write("audio/beep.wav", slash::audio::encode_wav(beep, 44100));
    write("audio/broken.ogg", "not a sound");
    write(
        "audio/steps.audio.json",
        R"({"format": 1, "streams": [{"stream": "audio/beep.wav"}], "playback_mode": "shuffle"})");
    write("audio/main.bus_layout.json",
          R"({"format": 1, "buses": [{"name": "Master"}, {"name": "Sfx", "send": "Sfxx"}]})");

#if defined(__APPLE__)
    const std::string host = "macos";
#elif defined(_WIN32)
    const std::string host = "windows";
#else
    const std::string host = "linux";
#endif
    exporter::ExportOptions options;
    options.target = host;
    options.project = folder.string();
    const exporter::ExportResult result = exporter::export_game(options);
    CHECK_FALSE(result.ok);
    const json::Value* error = result.json.find("error");
    REQUIRE(error != nullptr);
    CHECK(error->find("step")->as_string() == "validate");
    REQUIRE(error->find("errors") != nullptr);
    std::vector<std::string> problems;
    for (const json::Value& problem : error->find("errors")->as_array()) {
        problems.push_back(problem.find("file")->as_string() + " " +
                           problem.find("path")->as_string());
    }
    std::ranges::sort(problems);
    CHECK(problems == std::vector<std::string>{"audio/broken.ogg ",
                                               "audio/main.bus_layout.json /buses/1/send",
                                               "audio/steps.audio.json /playback_mode"});
    const std::filesystem::path data = folder / ".slash" / "export" / host / "data";
    CHECK(std::filesystem::exists(data / "audio" / "beep.wav"));
    CHECK(std::filesystem::exists(data / "audio" / "main.bus_layout.json"));
    std::filesystem::remove_all(folder);
}

TEST_CASE("exports ship translation files and check them first") {
    const std::filesystem::path folder = "exporter_l10n_project";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder / "lang");
    const auto write = [&](const std::string& path, std::string_view text) {
        REQUIRE(slash::platform::write_file((folder / path).string(), text).ok());
    };
    write("project.json", R"({"format": 1, "name": "Words", "main_scene": "main.scene.json",
        "internationalization": {"locale": {"translations": ["lang/menu.csv", "lang/bad.csv"]}}})");
    write("main.scene.json", R"({"format": 1, "entities": {}})");
    write("lang/menu.csv", "keys,fr\nPlay,Jouer\n");
    write("lang/bad.csv", "keys,fr,french\nPlay,Jouer,Jouer\n");
    write("lang/de.po", "msgid \"Play\"\nmsgstr \"Spielen\"\nmsgid \"x\"\n");
    write("lang/notes.csv", "not,a,translation\n");

#if defined(__APPLE__)
    const std::string host = "macos";
#elif defined(_WIN32)
    const std::string host = "windows";
#else
    const std::string host = "linux";
#endif
    exporter::ExportOptions options;
    options.target = host;
    options.project = folder.string();
    const exporter::ExportResult result = exporter::export_game(options);
    CHECK_FALSE(result.ok);
    const json::Value* error = result.json.find("error");
    REQUIRE(error != nullptr);
    CHECK(error->find("step")->as_string() == "validate");
    REQUIRE(error->find("errors") != nullptr);
    std::vector<std::string> problems;
    for (const json::Value& problem : error->find("errors")->as_array()) {
        problems.push_back(problem.find("file")->as_string() + " " +
                           problem.find("message")->as_string());
    }
    std::ranges::sort(problems);
    REQUIRE(problems.size() == 2);
    CHECK(problems[0] == "lang/bad.csv line 1: column 3 names no locale; it is left out");
    CHECK(problems[1] == "lang/de.po line 4: the file ends in the middle of a message");
    const std::filesystem::path data = folder / ".slash" / "export" / host / "data";
    CHECK(std::filesystem::exists(data / "lang" / "menu.csv"));
    CHECK_FALSE(std::filesystem::exists(data / "lang" / "notes.csv"));
    std::filesystem::remove_all(folder);
}

TEST_CASE("exports ship glTF models with their buffers and images, and check them first") {
    const std::filesystem::path folder = "exporter_model_project";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder / "models");
    const auto write = [&](const std::string& path, std::string_view text) {
        REQUIRE(slash::platform::write_file((folder / path).string(), text).ok());
    };
    write("project.json", R"({"format": 1, "name": "Models", "main_scene": "main.scene.json"})");
    write("main.scene.json", R"({"format": 1, "entities": {"house": {"components": {
        "Transform3D": {}, "Model3D": {"mesh": "models/house.gltf"}}}}})");
    slash::test::Gltf house = slash::test::quad(0);
    house.document["images"] = parse(R"([{"uri": "wood.jpg"}])");
    house.document["textures"] = parse(R"([{"source": 0}])");
    house.document["materials"] =
        parse(R"([{"pbrMetallicRoughness": {"baseColorTexture": {"index": 0}}}])");
    write("models/house.gltf", house.gltf("house.bin"));
    write("models/house.bin", house.bin);
    slash::render::Image wood;
    wood.width = 2;
    wood.height = 2;
    wood.pixels.assign(16, 128);
    write("models/wood.jpg", slash::test::make_jpeg(wood));
    house.document["images"] = parse(R"([{"uri": "gone.png"}])");
    write("models/broken.gltf", house.gltf("house.bin"));

#if defined(__APPLE__)
    const std::string host = "macos";
#elif defined(_WIN32)
    const std::string host = "windows";
#else
    const std::string host = "linux";
#endif
    exporter::ExportOptions options;
    options.target = host;
    options.project = folder.string();
    const exporter::ExportResult result = exporter::export_game(options);
    CHECK_FALSE(result.ok);
    const json::Value* error = result.json.find("error");
    REQUIRE(error != nullptr);
    CHECK(error->find("step")->as_string() == "validate");
    REQUIRE(error->find("errors") != nullptr);
    std::vector<std::string> problems;
    for (const json::Value& problem : error->find("errors")->as_array()) {
        problems.push_back(problem.find("file")->as_string() + " " +
                           problem.find("path")->as_string());
    }
    CHECK(problems == std::vector<std::string>{"models/broken.gltf /images/0/uri"});
    const std::filesystem::path data = folder / ".slash" / "export" / host / "data";
    CHECK(std::filesystem::exists(data / "models" / "house.gltf"));
    CHECK(std::filesystem::exists(data / "models" / "house.bin"));
    CHECK(std::filesystem::exists(data / "models" / "wood.jpg"));
    std::filesystem::remove_all(folder);
}

TEST_CASE("a preset's model_quality ships model recipes as that tier makes them") {
    const std::filesystem::path folder = "exporter_quality_project";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder / "props");
    const auto write = [&](const std::string& path, std::string_view text) {
        REQUIRE(slash::platform::write_file((folder / path).string(), text).ok());
    };
#if defined(__APPLE__)
    const std::string host = "macos";
#elif defined(_WIN32)
    const std::string host = "windows";
#else
    const std::string host = "linux";
#endif
    write("project.json", R"({"format": 1, "name": "Crates", "main_scene": "main.scene.json"})");
    write("main.scene.json", R"({"format": 1, "entities": {"crate": {"components": {
        "Transform3D": {}, "Model3D": {"mesh": "props/crate.model.json::burnt"}}}}})");
    write("props/crate.model.json", R"({"format": 1, "parts": [
        {"name": "box", "shape": "box",
         "children": [{"name": "hole", "shape": "sphere", "operation": "subtraction",
                       "radius": 0.2, "position": [0, 0, 0.5]}]},
        {"name": "lid", "shape": "box", "size": [1, 0.05, 1], "position": [0, 0.5, 0]}],
        "variants": {"burnt": {"parts": {"lid": null}}},
        "quality": {"phone": {"parts": {"hole": null}}}})");
    write("props/plain.model.json", R"({"format": 1, "parts": [{"shape": "box"}]})");
    write("props/broken.model.json", R"({"format": 1, "parts": []})");
    const auto presets = [&](std::string_view tier) {
        write("export_presets.json",
              R"({"format": 1, "presets": {")" + host + R"(": {"platform": ")" + host +
                  R"(", "model_quality": ")" + std::string(tier) + R"("}}})");
    };
    const auto problems_of = [](const exporter::ExportResult& result) {
        std::vector<std::string> problems;
        const json::Value* error = result.json.find("error");
        REQUIRE(error != nullptr);
        REQUIRE(error->find("errors") != nullptr);
        for (const json::Value& problem : error->find("errors")->as_array()) {
            problems.push_back(problem.find("file")->as_string() + " " +
                               problem.find("path")->as_string() + " " +
                               problem.find("message")->as_string());
        }
        return problems;
    };
    exporter::ExportOptions options;
    options.target = host;
    options.project = folder.string();

    presets("phone");
    auto problems = problems_of(exporter::export_game(options));
    REQUIRE(problems.size() == 1);
    CHECK(problems[0].starts_with("props/broken.model.json /parts "));
    const std::filesystem::path data = folder / ".slash" / "export" / host / "data";
    auto shipped = slash::platform::read_file((data / "props" / "crate.model.json").string());
    REQUIRE(shipped.ok());
    const json::Value crate = parse(shipped.value());
    CHECK(crate.find("quality") == nullptr);
    CHECK(crate.find("variants") != nullptr);
    CHECK(crate.find("parts")->as_array()[0].find("children")->as_array().empty());
    CHECK(slash::platform::read_file((data / "props" / "plain.model.json").string()).value() ==
          R"({"format": 1, "parts": [{"shape": "box"}]})");

    presets("phnoe");
    problems = problems_of(exporter::export_game(options));
    REQUIRE(problems.size() == 2);
    CHECK(problems[1] == "export_presets.json /presets/" + host +
                             "/model_quality no model recipe has the quality tier \"phnoe\" "
                             "(did you mean \"phone\"?)");
    std::filesystem::remove_all(folder);
}

TEST_CASE("exports ship .blend models as the glTF Blender makes of them, and check them first") {
    const std::filesystem::path folder = "exporter_blend_project";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder / "models");
    const auto write = [&](const std::string& path, std::string_view text) {
        REQUIRE(slash::platform::write_file((folder / path).string(), text).ok());
    };
    write("project.json", R"({"format": 1, "name": "Models", "main_scene": "main.scene.json"})");
    write("main.scene.json", R"({"format": 1, "entities": {"house": {"components": {
        "Transform3D": {}, "Model3D": {"mesh": "models/house.blend"}}}}})");
    write("models/house.blend", "BLENDER-fake\n" + slash::test::quad().gltf());
    write("models/broken.blend", "not a blend file");
    REQUIRE(SDL_setenv_unsafe("SLASH_BLENDER_PATH", SLASH_FAKE_BLENDER, 1) == 0);

#if defined(__APPLE__)
    const std::string host = "macos";
#elif defined(_WIN32)
    const std::string host = "windows";
#else
    const std::string host = "linux";
#endif
    exporter::ExportOptions options;
    options.target = host;
    options.project = folder.string();
    const exporter::ExportResult result = exporter::export_game(options);
    SDL_unsetenv_unsafe("SLASH_BLENDER_PATH");
    CHECK_FALSE(result.ok);
    const json::Value* error = result.json.find("error");
    REQUIRE(error != nullptr);
    CHECK(error->find("step")->as_string() == "validate");
    REQUIRE(error->find("errors") != nullptr);
    const json::Array& problems = error->find("errors")->as_array();
    REQUIRE(problems.size() == 1);
    CHECK(problems[0].find("file")->as_string() == "models/broken.blend");
    CHECK(problems[0].find("message")->as_string().starts_with(
        "Blender couldn't convert it (exit code 1): "));
    const std::filesystem::path data = folder / ".slash" / "export" / host / "data";
    auto shipped = slash::platform::read_file((data / "models" / "house.blend").string());
    REQUIRE(shipped.ok());
    CHECK(shipped.value().starts_with("glTF"));
    std::filesystem::remove_all(folder);
}

TEST_CASE("exports ship providers.json without its replay settings, and check it first") {
    const std::filesystem::path folder = "exporter_ai_project";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    const auto write = [&](const std::string& path, std::string_view text) {
        REQUIRE(slash::platform::write_file((folder / path).string(), text).ok());
    };
    write("project.json", R"({"format": 1, "name": "Talk", "main_scene": "main.scene.json"})");
    write("providers.json", R"({
        "providers": {"local": {"type": "openai", "model": "llama3.2", "url": "http://localhost:11434/v1"}},
        "roles": {"dialogue": "local"},
        "replay": {"file": "tests/ai.replay.jsonl", "mode": "replay"}})");
#if defined(__APPLE__)
    const std::string host = "macos";
#elif defined(_WIN32)
    const std::string host = "windows";
#else
    const std::string host = "linux";
#endif
    exporter::ExportOptions options;
    options.target = host;
    options.project = folder.string();
    const auto problems = [&options] {
        const exporter::ExportResult result = exporter::export_game(options);
        CHECK_FALSE(result.ok);
        std::vector<std::string> found;
        const json::Value* error = result.json.find("error");
        REQUIRE(error != nullptr);
        REQUIRE(error->find("errors") != nullptr);
        for (const json::Value& problem : error->find("errors")->as_array()) {
            found.push_back(problem.find("file")->as_string() + " " +
                            problem.find("path")->as_string());
        }
        return found;
    };
    CHECK(problems() == std::vector<std::string>{"project.json /main_scene"});
    const std::filesystem::path staged =
        folder / ".slash" / "export" / host / "data" / "providers.json";
    const json::Value shipped = parse(slash::platform::read_file(staged.string()).value());
    CHECK(shipped.find("replay") == nullptr);
    CHECK(shipped.find("roles")->find("dialogue")->as_string() == "local");

    write("providers.json", R"({"providers": {}, "roles": {"dialogue": "hosted"}})");
    CHECK(problems() ==
          std::vector<std::string>{"providers.json /roles/dialogue", "project.json /main_scene"});
    CHECK_FALSE(std::filesystem::exists(staged));
    std::filesystem::remove_all(folder);
}

TEST_CASE("export.run checks its request before building") {
    command::SessionOptions options;
    options.project_root = SLASH_TEST_DATA_DIR "/game";
    Engine engine(options);
    const command::Command* run = engine.commands.find("export.run");
    REQUIRE(run != nullptr);
    CHECK(run->capabilities == std::vector<command::Capability>{command::Capability::Filesystem,
                                                                command::Capability::Build});

    command::Reply reply = engine.session->call("export.run", parse(R"({"preset": "macso"})"));
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.code == command::code::kInvalidArgument);
    CHECK(contains(reply.message, "did you mean \"macos\""));
    CHECK(reply.data.find("step")->as_string() == "options");

    reply = engine.session->call("export.run", parse(R"({"preset": "linux", "tset": true})"));
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.code == command::code::kInvalidParams);

    options.capabilities = {command::Capability::Read, command::Capability::Filesystem};
    Engine limited(options);
    reply = limited.session->call("export.run", parse(R"({"preset": "linux"})"));
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.code == command::code::kPermissionDenied);
    CHECK(contains(reply.message, "build"));

#ifndef __APPLE__
    reply = engine.session->call("export.run", parse(R"({"preset": "ios"})"));
    REQUIRE_FALSE(reply.ok);
    CHECK(contains(reply.message, "ios games can't be built on"));
#endif
}

TEST_CASE("otool -D install names parse universal dylibs and frameworks") {
    using slash::exporter::detail::framework_binary;
    using slash::exporter::detail::install_name_for;
    using slash::exporter::detail::parse_install_names;
    namespace fs = std::filesystem;

    const std::string two_arches = "libfoo.dylib (architecture x86_64):\n"
                                   "@loader_path/libfoo.dylib\n"
                                   "libfoo.dylib (architecture arm64):\n"
                                   "/opt/vendor/libfoo.dylib\n";
    CHECK(parse_install_names(two_arches) ==
          std::vector<std::string>{"@loader_path/libfoo.dylib", "/opt/vendor/libfoo.dylib"});

    const std::string duplicates = "libfoo.dylib (architecture x86_64):\r\n"
                                   "  /opt/vendor/libfoo.dylib  \r\n"
                                   "libfoo.dylib (architecture arm64):\r\n"
                                   "/opt/vendor/libfoo.dylib\r\n"
                                   "libfoo.dylib (architecture arm64e):\r\n"
                                   "@loader_path/libfoo.dylib\r\n";
    CHECK(parse_install_names(duplicates) ==
          std::vector<std::string>{"/opt/vendor/libfoo.dylib", "@loader_path/libfoo.dylib"});

    CHECK(parse_install_names("libfoo.dylib:\n").empty());
    CHECK(parse_install_names("   \n\r\n").empty());

    const fs::path folder = fs::absolute("exporter_framework_binary_test");
    fs::remove_all(folder);
    const fs::path foo_bin = folder / "Foo.framework" / "Versions" / "Current" / "Foo";
    const fs::path bar_bin = folder / "Bar.framework" / "Bar";
    const fs::path dot_bin = folder / "..dot.framework" / "..dot";
    const fs::path dylib = folder / "libx.dylib";
    const fs::path empty_fw = folder / "Empty.framework";
    const fs::path other = folder / "notes.txt";
    fs::create_directories(foo_bin.parent_path());
    fs::create_directories(bar_bin.parent_path());
    fs::create_directories(dot_bin.parent_path());
    fs::create_directories(empty_fw);
    REQUIRE(slash::platform::write_file(foo_bin.string(), "foo").ok());
    REQUIRE(slash::platform::write_file(bar_bin.string(), "bar").ok());
    REQUIRE(slash::platform::write_file(dot_bin.string(), "dot").ok());
    REQUIRE(slash::platform::write_file(dylib.string(), "lib").ok());
    REQUIRE(slash::platform::write_file(other.string(), "txt").ok());

    CHECK(framework_binary(folder / "Foo.framework") == foo_bin);
    CHECK(framework_binary(folder / "Bar.framework") == bar_bin);
    CHECK(framework_binary(dylib) == dylib);
    CHECK_FALSE(framework_binary(empty_fw).has_value());
    CHECK_FALSE(framework_binary(other).has_value());

    const auto bar_target = install_name_for(bar_bin, folder);
    CHECK(bar_target.file == fs::canonical(bar_bin));
    CHECK(bar_target.install_name == "@rpath/Bar.framework/Bar");

    const auto dot_target = install_name_for(dot_bin, folder);
    CHECK(dot_target.file == fs::canonical(dot_bin));
    CHECK(dot_target.install_name == "@rpath/..dot.framework/..dot");

    const auto dylib_target = install_name_for(dylib, folder);
    CHECK(dylib_target.file == dylib);
    CHECK(dylib_target.install_name == "@rpath/libx.dylib");

#ifndef _WIN32
    const fs::path ver_a = folder / "Ver.framework" / "Versions" / "A" / "Ver";
    fs::create_directories(ver_a.parent_path());
    REQUIRE(slash::platform::write_file(ver_a.string(), "ver").ok());
    fs::create_directory_symlink("A", folder / "Ver.framework" / "Versions" / "Current");
    fs::create_symlink("Versions/Current/Ver", folder / "Ver.framework" / "Ver");
    const std::optional<fs::path> ver_found = framework_binary(folder / "Ver.framework");
    REQUIRE(ver_found == folder / "Ver.framework" / "Ver");
    const auto ver_target = install_name_for(*ver_found, folder);
    CHECK(ver_target.file == fs::canonical(ver_a));
    CHECK(ver_target.install_name == "@rpath/Ver.framework/Versions/A/Ver");

    const fs::path outside = folder.parent_path() / "exporter_framework_outside_test";
    fs::remove_all(outside);
    fs::create_directories(outside);
    const fs::path outside_bin = outside / "Esc";
    REQUIRE(slash::platform::write_file(outside_bin.string(), "esc").ok());
    const fs::path esc_link = folder / "Esc.framework" / "Esc";
    fs::create_directories(esc_link.parent_path());
    fs::create_symlink(outside_bin, esc_link);
    const auto esc_target = install_name_for(esc_link, folder);
    CHECK(esc_target.file == esc_link);
    CHECK(esc_target.install_name == "@rpath/Esc.framework/Esc");
    fs::remove_all(outside);
#endif

    fs::remove_all(folder);
}

#ifdef __APPLE__
TEST_CASE("fix_install_names rewrites framework target and preserves symlink") {
    using slash::exporter::detail::Failure;
    using slash::exporter::detail::fix_install_names;
    using slash::exporter::detail::parse_install_names;
    namespace fs = std::filesystem;

    const fs::path root = fs::temp_directory_path() / "slash_exporter_fix_install_names_test";
    fs::remove_all(root);
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{root};

    const fs::path frameworks = root / "Frameworks";
    const fs::path foo_dir = frameworks / "Foo.framework";
    const fs::path foo_ver_a = foo_dir / "Versions" / "A" / "Foo";
    const fs::path libx = frameworks / "libx.dylib";
    const fs::path foo_c = root / "foo.c";
    const fs::path libx_c = root / "libx.c";
    const fs::path main_c = root / "main.c";
    const fs::path exe = root / "game";

    fs::create_directories(foo_ver_a.parent_path());
    REQUIRE(slash::platform::write_file(foo_c.string(), "int foo_fn(void) { return 1; }\n").ok());
    REQUIRE(slash::platform::write_file(libx_c.string(), "int x_fn(void) { return 2; }\n").ok());
    REQUIRE(slash::platform::write_file(
                main_c.string(),
                "int foo_fn(void); int x_fn(void); int main(void) { return foo_fn() + x_fn(); }\n")
                .ok());

    slash::platform::ProcessOptions opts;
    opts.tail_lines = 1000;
    opts.max_line_length = 0;

    auto run = [&](const std::vector<std::string>& args) {
        auto result = slash::platform::run_process(args, opts);
        INFO("command failed: " << (result ? result.value().tail : result.error().message));
        REQUIRE(result.ok());
        REQUIRE(result.value().exit_code == 0);
        return result.value();
    };

    run({"clang", "-dynamiclib", "-install_name", "/opt/vendor/Foo.framework/Versions/A/Foo", "-o",
         foo_ver_a.string(), foo_c.string()});
    fs::create_directory_symlink("A", foo_dir / "Versions" / "Current");
    fs::create_symlink("Versions/Current/Foo", foo_dir / "Foo");

    run({"clang", "-dynamiclib", "-install_name", "/opt/x/libx.dylib", "-o", libx.string(),
         libx_c.string()});

    run({"clang", "-headerpad_max_install_names", "-o", exe.string(), main_c.string(),
         (foo_dir / "Foo").string(), libx.string()});

    Failure failure;
    REQUIRE_MESSAGE(fix_install_names(frameworks, exe, opts, failure), failure.message);

    CHECK(parse_install_names(run({"otool", "-D", foo_ver_a.string()}).tail) ==
          std::vector<std::string>{"@rpath/Foo.framework/Versions/A/Foo"});
    CHECK(parse_install_names(run({"otool", "-D", libx.string()}).tail) ==
          std::vector<std::string>{"@rpath/libx.dylib"});
    CHECK(fs::is_symlink(foo_dir / "Foo"));

    const std::string linked = run({"otool", "-L", exe.string()}).tail;
    CHECK(contains(linked, "@rpath/Foo.framework/Versions/A/Foo"));
    CHECK(contains(linked, "@rpath/libx.dylib"));
    CHECK_FALSE(contains(linked, "/opt/vendor/"));
    CHECK_FALSE(contains(linked, "/opt/x/"));
}
#endif

TEST_CASE("exports bake standard heads, stage licenses and notices, and require face data") {
    namespace fs = std::filesystem;
    CHECK(slash::scene3d::baked_head_path("characters/mira.character.json") ==
          "characters/mira.head.glb");
    CHECK(slash::scene3d::baked_head_path("faces/hero.face.json") == "faces/hero.head.glb");

#if defined(__APPLE__)
    const std::string host = "macos";
#elif defined(_WIN32)
    const std::string host = "windows";
#else
    const std::string host = "linux";
#endif

    {
        const ScopedVariable stand_in("SLASH_FACE_DATA", "stand_in");
        const fs::path folder = fs::temp_directory_path() / "slash_exporter_std_head_bake";
        fs::remove_all(folder);
        struct Cleanup {
            fs::path p;
            ~Cleanup() { fs::remove_all(p); }
        } cleanup{folder};
        fs::create_directories(folder / "characters");
        REQUIRE(slash::platform::write_file(
                    (folder / "project.json").string(),
                    R"({"format": 1, "name": "Heads", "main_scene": "main.scene.json"})")
                    .ok());
        REQUIRE(slash::platform::write_file(
                    (folder / "main.scene.json").string(),
                    R"({"format": 1, "entities": {"bad": {"components": {"Bogus": {}}}}})")
                    .ok());
        REQUIRE(
            slash::platform::write_file(
                (folder / "characters" / "mira.character.json").string(),
                R"({"format": 1, "name": "Mira", "face": {"head": "standard", "regions": {"mouth_width": 4}}})")
                .ok());

        exporter::ExportOptions options;
        options.target = host;
        options.project = folder.string();
        const exporter::ExportResult result = exporter::export_game(options);
        CHECK_FALSE(result.ok);

        const fs::path data = folder / ".slash" / "export" / host / "data";
        const fs::path baked_glb = data / "characters" / "mira.head.glb";
        REQUIRE(fs::exists(baked_glb));
        auto glb_bytes = slash::platform::read_file(baked_glb.string());
        REQUIRE(glb_bytes.ok());
        auto head_model =
            slash::scene3d::load_model(glb_bytes.value(), "characters/mira.head.glb", {});
        REQUIRE_MESSAGE(head_model.ok(), head_model.error().message);
        REQUIRE_FALSE(head_model.value().meshes.empty());
        CHECK(head_model.value().meshes[0].blend_shapes.size() == 56);
        CHECK(head_model.value().meshes[0].surfaces.size() == 13);

        CHECK(fs::exists(data / "licenses" / "ict-facekit-light" / "LICENSE"));
        CHECK(fs::exists(data / "licenses" / "momentum-human-rig" / "LICENSE.txt"));
        auto notices = slash::platform::read_file((data / "licenses" / "NOTICES.txt").string());
        REQUIRE(notices.ok());
        CHECK(contains(notices.value(), "ICT FaceKit Light"));
        CHECK(contains(notices.value(), "Momentum Human Rig"));

        auto staged_char =
            slash::platform::read_file((data / "characters" / "mira.character.json").string());
        REQUIRE(staged_char.ok());
        const json::Value staged_doc = parse(staged_char.value());
        CHECK(staged_doc.find("face")->find("baked")->as_string() == "characters/mira.head.glb");

        const ScopedVariable unset_stand_in("SLASH_FACE_DATA", "");
        slash::scene3d::set_face_base_source({});
        bool saw_missing = false;
        const slash::log::Sink prev_sink = slash::log::sink();
        slash::log::set_sink([&](slash::log::Level /*level*/, std::string_view line) {
            if (line.find("face_data_missing") != std::string_view::npos) {
                saw_missing = true;
            }
        });
        const slash::scene3d::ModelReader staged_reader =
            [&](std::string_view rel) -> slash::Result<std::string> {
            return slash::platform::read_file((data / std::string(rel)).string());
        };
        auto loaded = slash::scene3d::load_model(staged_char.value(),
                                                 "characters/mira.character.json", staged_reader);
        slash::log::set_sink(prev_sink);
        REQUIRE_MESSAGE(loaded.ok(), loaded.error().message);
        CHECK_FALSE(saw_missing);
        CHECK(loaded.value().meshes[0].blend_shapes.size() == 56);
    }

    {
        const ScopedVariable stand_in("SLASH_FACE_DATA", "stand_in");
        const fs::path folder = fs::temp_directory_path() / "slash_exporter_proc_only_heads";
        fs::remove_all(folder);
        struct Cleanup {
            fs::path p;
            ~Cleanup() { fs::remove_all(p); }
        } cleanup{folder};
        fs::create_directories(folder / "characters");
        REQUIRE(slash::platform::write_file(
                    (folder / "project.json").string(),
                    R"({"format": 1, "name": "ProcOnly", "main_scene": "main.scene.json"})")
                    .ok());
        REQUIRE(slash::platform::write_file(
                    (folder / "main.scene.json").string(),
                    R"({"format": 1, "entities": {"bad": {"components": {"Bogus": {}}}}})")
                    .ok());
        REQUIRE(slash::platform::write_file(
                    (folder / "characters" / "proc.character.json").string(),
                    R"({"format": 1, "name": "Proc", "face": {"controls": {"nose.length": 0.3}}})")
                    .ok());

        exporter::ExportOptions options;
        options.target = host;
        options.project = folder.string();
        (void)exporter::export_game(options);
        const fs::path data = folder / ".slash" / "export" / host / "data";
        CHECK_FALSE(fs::exists(data / "licenses" / "ict-facekit-light"));
        CHECK_FALSE(fs::exists(data / "licenses" / "momentum-human-rig"));
        CHECK_FALSE(fs::exists(data / "licenses" / "NOTICES.txt"));
    }

    {
        const fs::path empty_data = fs::temp_directory_path() / "slash_exporter_empty_face_data";
        fs::remove_all(empty_data);
        fs::create_directories(empty_data);
        const fs::path folder = fs::temp_directory_path() / "slash_exporter_missing_face_data";
        fs::remove_all(folder);
        struct Cleanup {
            fs::path a;
            fs::path b;
            ~Cleanup() {
                fs::remove_all(a);
                fs::remove_all(b);
            }
        } cleanup{empty_data, folder};
        fs::create_directories(folder / "characters");
        REQUIRE(slash::platform::write_file(
                    (folder / "project.json").string(),
                    R"({"format": 1, "name": "Missing", "main_scene": "main.scene.json"})")
                    .ok());
        REQUIRE(slash::platform::write_file((folder / "main.scene.json").string(),
                                            R"({"format": 1, "entities": {}})")
                    .ok());
        REQUIRE(slash::platform::write_file(
                    (folder / "characters" / "mira.character.json").string(),
                    R"({"format": 1, "name": "Mira", "face": {"head": "standard"}})")
                    .ok());

        const ScopedVariable no_stand_in("SLASH_FACE_DATA", "");
        const ScopedVariable data_dir_env("SLASH_DATA_DIR", empty_data.string());
        exporter::ExportOptions options;
        options.target = host;
        options.project = folder.string();
        const exporter::ExportResult result = exporter::export_game(options);
        CHECK_FALSE(result.ok);
        const json::Value* err = result.json.find("error");
        REQUIRE(err != nullptr);
        CHECK(err->find("step")->as_string() == "validate");
        REQUIRE(err->find("errors") != nullptr);
        REQUIRE_FALSE(err->find("errors")->as_array().empty());
        CHECK(contains(err->find("errors")->as_array()[0].find("message")->as_string(),
                       "slash-cli data install face"));
    }

    {
        const ScopedVariable stand_in("SLASH_FACE_DATA", "stand_in");
        const fs::path folder = fs::temp_directory_path() / "slash_exporter_inherited_std_head";
        fs::remove_all(folder);
        struct Cleanup {
            fs::path p;
            ~Cleanup() { fs::remove_all(p); }
        } cleanup{folder};
        fs::create_directories(folder / "characters");
        fs::create_directories(folder / "faces");
        REQUIRE(slash::platform::write_file(
                    (folder / "project.json").string(),
                    R"({"format": 1, "name": "Inherited", "main_scene": "main.scene.json"})")
                    .ok());
        REQUIRE(slash::platform::write_file(
                    (folder / "main.scene.json").string(),
                    R"({"format": 1, "entities": {"bad": {"components": {"Bogus": {}}}}})")
                    .ok());
        REQUIRE(slash::platform::write_file(
                    (folder / "faces" / "base.face.json").string(),
                    R"({"format": 1, "head": "standard", "regions": {"mouth_width": 4}})")
                    .ok());
        REQUIRE(
            slash::platform::write_file(
                (folder / "characters" / "inherited.character.json").string(),
                R"({"format": 1, "name": "Inherited", "face": {"from": "faces/base.face.json"}})")
                .ok());

        exporter::ExportOptions options;
        options.target = host;
        options.project = folder.string();
        (void)exporter::export_game(options);
        const fs::path data = folder / ".slash" / "export" / host / "data";
        REQUIRE(fs::exists(data / "characters" / "inherited.head.glb"));
        auto staged_char =
            slash::platform::read_file((data / "characters" / "inherited.character.json").string());
        REQUIRE(staged_char.ok());
        const json::Value staged_doc = parse(staged_char.value());
        const json::Value* staged_face = staged_doc.find("face");
        REQUIRE(staged_face != nullptr);
        CHECK(staged_face->find("baked")->as_string() == "characters/inherited.head.glb");
        CHECK(staged_face->find("from") == nullptr);
        CHECK(staged_face->find("format") == nullptr);

        const ScopedVariable unset_stand_in("SLASH_FACE_DATA", "");
        slash::scene3d::set_face_base_source({});
        bool saw_missing = false;
        const slash::log::Sink prev_sink = slash::log::sink();
        slash::log::set_sink([&](slash::log::Level /*level*/, std::string_view line) {
            if (line.find("face_data_missing") != std::string_view::npos) {
                saw_missing = true;
            }
        });
        const slash::scene3d::ModelReader only_baked_reader =
            [&](std::string_view rel) -> slash::Result<std::string> {
            if (rel == "characters/inherited.head.glb") {
                return slash::platform::read_file((data / std::string(rel)).string());
            }
            return slash::make_error(slash::ErrorCode::NotFound, "parent intentionally absent");
        };
        auto loaded = slash::scene3d::load_model(
            staged_char.value(), "characters/inherited.character.json", only_baked_reader);
        slash::log::set_sink(prev_sink);
        REQUIRE_MESSAGE(loaded.ok(), loaded.error().message);
        CHECK_FALSE(saw_missing);
        CHECK(loaded.value().meshes[0].blend_shapes.size() == 56);
    }

    {
        const fs::path fake_data = fs::temp_directory_path() / "slash_exporter_missing_lic_data";
        const fs::path folder = fs::temp_directory_path() / "slash_exporter_missing_lic_proj";
        fs::remove_all(fake_data);
        fs::remove_all(folder);
        struct Cleanup {
            fs::path a;
            fs::path b;
            ~Cleanup() {
                fs::remove_all(a);
                fs::remove_all(b);
            }
        } cleanup{fake_data, folder};
        for (const exporter::DataPackage& pkg : exporter::data_packages()) {
            const fs::path dir = fake_data / pkg.download.name;
            fs::create_directories(dir);
            REQUIRE(slash::platform::write_file((dir / ".slash-installed").string(),
                                                std::string("{\"sha256\":\"") +
                                                    pkg.download.sha256 + "\"}")
                        .ok());
        }
        fs::create_directories(folder / "characters");
        REQUIRE(slash::platform::write_file(
                    (folder / "project.json").string(),
                    R"({"format": 1, "name": "MissingLic", "main_scene": "main.scene.json"})")
                    .ok());
        REQUIRE(slash::platform::write_file((folder / "main.scene.json").string(),
                                            R"({"format": 1, "entities": {}})")
                    .ok());
        REQUIRE(
            slash::platform::write_file(
                (folder / "characters" / "mira.character.json").string(),
                R"({"format": 1, "name": "Mira", "face": {"head": "standard", "baked": "characters/mira.head.glb"}})")
                .ok());

        const ScopedVariable no_stand_in("SLASH_FACE_DATA", "");
        const ScopedVariable data_dir_env("SLASH_DATA_DIR", fake_data.string());
        exporter::ExportOptions options;
        options.target = host;
        options.project = folder.string();
        const exporter::ExportResult result = exporter::export_game(options);
        CHECK_FALSE(result.ok);
        const json::Value* err = result.json.find("error");
        REQUIRE(err != nullptr);
        CHECK(err->find("step")->as_string() == "stage");
        CHECK(contains(err->find("message")->as_string(), "missing license file"));
    }
}
