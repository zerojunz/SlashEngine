#include "../tools/exporter/src/steps.hpp"

#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/exporter/android.hpp"
#include "slash/exporter/android_library.hpp"
#include "slash/exporter/commands.hpp"
#include "slash/exporter/maven.hpp"
#include "slash/exporter/sdk.hpp"
#include "slash/exporter/toolchains.hpp"
#include "slash/exporter/xml.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/process.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <SDL3/SDL_stdinc.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace json = slash::json;
namespace command = slash::command;
namespace exporter = slash::exporter;
namespace fs = std::filesystem;

namespace {

bool contains(std::string_view text, std::string_view part) {
    return text.find(part) != std::string_view::npos;
}

void write(const fs::path& path, std::string_view text) {
    fs::create_directories(path.parent_path());
    REQUIRE(slash::platform::write_file(path.string(), text).ok());
}

std::string read(const fs::path& path) {
    auto text = slash::platform::read_file(path.string());
    REQUIRE_MESSAGE(text.ok(), path.string());
    return std::move(text).value();
}

exporter::XmlElement xml(std::string_view text) {
    auto parsed = exporter::parse_xml(text);
    REQUIRE_MESSAGE(parsed.ok(), (parsed.ok() ? std::string() : parsed.error().message));
    return std::move(parsed).value();
}

std::string xml_error(std::string_view text) {
    auto parsed = exporter::parse_xml(text);
    REQUIRE_FALSE(parsed.ok());
    return parsed.error().message;
}

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE_MESSAGE(parsed.ok(), (parsed.ok() ? std::string() : parsed.error().message));
    return std::move(parsed).value();
}

std::vector<std::string> names(const exporter::XmlElement& element, std::string_view tag) {
    std::vector<std::string> out;
    for (const exporter::XmlElement& child : element.children) {
        if (child.name == tag) {
            const std::string* name = child.attribute("android:name");
            out.push_back(name != nullptr ? *name : std::string());
        }
    }
    return out;
}

const exporter::XmlElement* named(const exporter::XmlElement& element, std::string_view tag,
                                  std::string_view name) {
    for (const exporter::XmlElement& child : element.children) {
        const std::string* value = child.attribute("android:name");
        if (child.name == tag && value != nullptr && *value == name) {
            return &child;
        }
    }
    return nullptr;
}

constexpr std::string_view kAppManifest = R"(<?xml version="1.0" encoding="utf-8"?>
<manifest xmlns:android="http://schemas.android.com/apk/res/android" package="com.example.game">
    <uses-permission android:name="android.permission.VIBRATE" />
    <uses-feature android:glEsVersion="0x00030000" />
    <application android:label="Game" android:hasCode="true">
        <activity android:name="com.example.game.GameActivity" android:exported="true" />
    </application>
</manifest>
)";

struct Repository {
    fs::path root;

    [[nodiscard]] std::string url() const { return "file://" + root.generic_string(); }

    [[nodiscard]] fs::path folder(std::string_view group, std::string_view artifact,
                                  std::string_view version) const {
        std::string path(group);
        for (char& c : path) {
            c = c == '.' ? '/' : c;
        }
        return root / path / artifact / version;
    }

    void add(std::string_view group, std::string_view artifact, std::string_view version,
             std::string_view body, std::string_view packaging = "jar") const {
        const fs::path dir = folder(group, artifact, version);
        const std::string stem = std::string(artifact) + "-" + std::string(version);
        write(dir / (stem + ".pom"),
              "<?xml version=\"1.0\"?>\n<project><modelVersion>4.0.0</modelVersion><groupId>" +
                  std::string(group) + "</groupId><artifactId>" + std::string(artifact) +
                  "</artifactId><version>" + std::string(version) + "</version><packaging>" +
                  std::string(packaging) + "</packaging>" + std::string(body) + "</project>\n");
        if (packaging != "pom") {
            write(dir / (stem + "." + std::string(packaging)),
                  std::string(artifact) + " " + std::string(version));
        }
    }

    void list(std::string_view group, std::string_view artifact,
              const std::vector<std::string>& versions) const {
        std::string body = "<metadata><versioning><versions>";
        for (const std::string& version : versions) {
            body += "<version>" + version + "</version>";
        }
        body += "</versions></versioning></metadata>";
        write(folder(group, artifact, "") / "maven-metadata.xml", body);
    }
};

std::string dependency(std::string_view group, std::string_view artifact, std::string_view version,
                       std::string_view extra = {}) {
    return "<dependency><groupId>" + std::string(group) + "</groupId><artifactId>" +
           std::string(artifact) + "</artifactId>" +
           (version.empty() ? std::string() : "<version>" + std::string(version) + "</version>") +
           std::string(extra) + "</dependency>";
}

std::vector<std::string> describe(const std::vector<exporter::MavenArtifact>& artifacts) {
    std::vector<std::string> out;
    for (const exporter::MavenArtifact& artifact : artifacts) {
        out.push_back(artifact.id + " " + artifact.type);
    }
    return out;
}

struct ScopedVariable {
    std::string name;
    ScopedVariable(std::string variable, const std::string& value) : name(std::move(variable)) {
        REQUIRE(SDL_setenv_unsafe(name.c_str(), value.c_str(), 1) == 0);
    }
    ScopedVariable(const ScopedVariable&) = delete;
    ScopedVariable& operator=(const ScopedVariable&) = delete;
    ScopedVariable(ScopedVariable&&) = delete;
    ScopedVariable& operator=(ScopedVariable&&) = delete;
    ~ScopedVariable() { SDL_unsetenv_unsafe(name.c_str()); }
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

TEST_CASE("XML is read and written as Android's tools write it") {
    const exporter::XmlElement manifest = xml(
        "\xEF\xBB\xBF<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!-- a comment -->\n"
        "<!DOCTYPE manifest>\n"
        "<manifest xmlns:android='http://schemas.android.com/apk/res/android' package=\"a.b\">\n"
        "  <application>\n"
        "    <meta-data android:name=\"k\" android:value=\"a &amp; b &#x263A; &#65;\"/>\n"
        "  </application>\n"
        "  <note>  <![CDATA[<raw> & text]]>  </note>\n"
        "</manifest>\n");
    CHECK(manifest.name == "manifest");
    REQUIRE(manifest.attribute("package") != nullptr);
    CHECK(*manifest.attribute("package") == "a.b");
    CHECK(manifest.child_text("note") == "<raw> & text");
    const exporter::XmlElement* application = manifest.child("application");
    REQUIRE(application != nullptr);
    REQUIRE(application->children.size() == 1);
    CHECK(*application->children[0].attribute("android:value") == "a & b \xE2\x98\xBA A");

    const std::string written = exporter::write_xml(manifest);
    CHECK(written.starts_with("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<manifest\n"
                              "    xmlns:android=\"http://schemas.android.com/apk/res/android\"\n"
                              "    package=\"a.b\">\n"));
    CHECK(contains(written, "android:value=\"a &amp; b \xE2\x98\xBA A\" />"));
    CHECK(contains(written, "    <note>&lt;raw&gt; &amp; text</note>\n"));
    CHECK(exporter::write_xml(xml(written)) == written);

    CHECK(xml_error("") == "line 1: expected the root element");
    CHECK(xml_error("<a>\n<b></a>") == "line 2: </a> closes <b>");
    CHECK(xml_error("<a x='1' x='2'/>") == "line 1: <a> has the attribute x twice");
    CHECK(xml_error("<a>\n\n&nbsp;</a>") == "line 3: unknown entity &nbsp;");
    CHECK(xml_error("<a>") == "line 1: <a> is never closed");
    CHECK(xml_error("<a/><b/>") == "line 1: unexpected content after the root element");
    CHECK(contains(xml_error("<!DOCTYPE a [<!ENTITY x 'y'>]><a/>"), "internal subset"));
}

TEST_CASE("Maven coordinates and versions are read and ordered as Gradle does") {
    auto core = exporter::parse_maven_coordinate("androidx.core:core:1.13.1");
    REQUIRE(core.ok());
    CHECK(core.value().group == "androidx.core");
    CHECK(core.value().artifact == "core");
    CHECK(core.value().version == "1.13.1");
    CHECK(core.value().module() == "androidx.core:core");
    CHECK(core.value().id() == "androidx.core:core:1.13.1");
    auto classified = exporter::parse_maven_coordinate("com.example:kit:2.0:natives@aar");
    REQUIRE(classified.ok());
    CHECK(classified.value().classifier == "natives");
    CHECK(classified.value().type == "aar");
    CHECK(classified.value().id() == "com.example:kit:2.0:natives");
    auto ranged = exporter::parse_maven_coordinate("com.example:kit:[1.0,2.0)");
    REQUIRE(ranged.ok());
    CHECK(ranged.value().version == "[1.0,2.0)");

    for (const char* bad : {"androidx.core:core", "a:b:c:d:e", "a:b:1.0@zip", "a b:c:1.0",
                            "a:..:1.0", "a:b:../1.0", "a:b:[1.0", ":b:1.0"}) {
        INFO(bad);
        auto parsed = exporter::parse_maven_coordinate(bad);
        REQUIRE_FALSE(parsed.ok());
        CHECK(contains(parsed.error().message, "is not a Maven coordinate"));
    }

    const auto older = [](std::string_view a, std::string_view b) {
        return exporter::compare_maven_versions(a, b) < 0 &&
               exporter::compare_maven_versions(b, a) > 0;
    };
    CHECK(older("1.9", "1.10"));
    CHECK(older("1.0", "1.0.1"));
    CHECK(older("1.0-rc1", "1.0"));
    CHECK(older("1.0-alpha01", "1.0-beta01"));
    CHECK(older("1.0-beta01", "1.0-rc01"));
    CHECK(older("1.0-dev", "1.0-alpha"));
    CHECK(older("1.0-rc", "1.0-release"));
    CHECK(older("1.0-a", "1.0.1"));
    CHECK(older("1.0a", "1.0.0"));
    CHECK(exporter::compare_maven_versions("1.01", "1.1") == 0);
    CHECK(exporter::compare_maven_versions("1.0-RC1", "1.0-rc1") == 0);

    CHECK(exporter::is_maven_range("[1.0,2.0)"));
    CHECK(exporter::is_maven_range("(,1.0],[1.2,)"));
    CHECK(exporter::is_maven_range("[1.5]"));
    CHECK_FALSE(exporter::is_maven_range("1.0"));
    CHECK_FALSE(exporter::is_maven_range("[1.0"));
    CHECK(exporter::in_maven_range("1.5", "[1.0,2.0)"));
    CHECK(exporter::in_maven_range("1.0", "[1.0,2.0)"));
    CHECK_FALSE(exporter::in_maven_range("2.0", "[1.0,2.0)"));
    CHECK_FALSE(exporter::in_maven_range("1.1", "(,1.0],[1.2,)"));
    CHECK(exporter::in_maven_range("1.3", "(,1.0],[1.2,)"));
    CHECK(exporter::in_maven_range("1.5", "[1.5]"));
}

TEST_CASE("sdk.lock.json files round trip and joined graphs keep the newest version") {
    exporter::MavenLock lock;
    lock.dependencies = {"com.example:kit:1.0"};
    lock.repositories = {"https://repo.example/maven2"};
    lock.artifacts = {{"com.example:kit:1.0", "aar", "https://repo.example/maven2/kit.aar",
                       std::string(64, 'a')}};
    const json::Value written = exporter::maven_lock_json(lock);
    auto read_back = exporter::parse_maven_lock(written);
    REQUIRE(read_back.ok());
    CHECK(read_back.value().dependencies == lock.dependencies);
    CHECK(read_back.value().repositories == lock.repositories);
    CHECK(describe(read_back.value().artifacts) ==
          std::vector<std::string>{"com.example:kit:1.0 aar"});
    CHECK(read_back.value().artifacts[0].url == lock.artifacts[0].url);
    CHECK(read_back.value().artifacts[0].sha256 == lock.artifacts[0].sha256);

    json::Value bad = written;
    bad["artifacts"].as_array()[0]["sha256"] = "ABC";
    CHECK(exporter::parse_maven_lock(bad).error().message ==
          "/maven/artifacts/0/sha256: expected 64 lowercase hex digits");
    bad = written;
    bad["artifacts"].as_array()[0]["id"] = "com.example:../../escape:1.0";
    CHECK(contains(exporter::parse_maven_lock(bad).error().message, "/maven/artifacts/0"));
    bad = written;
    bad["artifacts"].as_array()[0]["type"] = "zip";
    CHECK(contains(exporter::parse_maven_lock(bad).error().message, "aar or jar"));

    CHECK(exporter::maven_artifact_path(lock.artifacts[0], "cache") ==
          fs::path("cache") / "com/example/kit/1.0" / "kit-1.0.aar");
    CHECK(exporter::maven_artifact_path({"com.example:kit:1.0:natives", "jar", "", ""}, "c") ==
          fs::path("c") / "com/example/kit/1.0" / "kit-1.0-natives.jar");

    const std::vector<exporter::MavenArtifact> a{{"x:core:1.2", "aar", "", ""},
                                                 {"x:util:1.0", "jar", "", ""}};
    const std::vector<exporter::MavenArtifact> b{{"x:core:1.10", "aar", "", ""},
                                                 {"x:util:1.0", "jar", "", ""},
                                                 {"x:util:1.0:natives", "jar", "", ""},
                                                 {"y:extra:3.0", "jar", "", ""}};
    CHECK(describe(exporter::merge_maven_artifacts({a, b})) ==
          std::vector<std::string>{"x:core:1.10 aar", "x:util:1.0 jar", "x:util:1.0:natives jar",
                                   "y:extra:3.0 jar"});

    CHECK(exporter::maven_repositories({}) ==
          std::vector<std::string>(exporter::kDefaultMavenRepositories.begin(),
                                   exporter::kDefaultMavenRepositories.end()));
    CHECK(exporter::maven_repositories({"https://a.example/m2/"}) ==
          std::vector<std::string>{"https://a.example/m2"});
}

TEST_CASE("library manifests merge into the game's as Android's manifest merger does") {
    const exporter::XmlElement app = xml(kAppManifest);
    const exporter::XmlElement first = xml(R"(<manifest
        xmlns:android="http://schemas.android.com/apk/res/android"
        xmlns:tools="http://schemas.android.com/tools" package="com.vendor.ads">
    <uses-sdk android:minSdkVersion="21" />
    <uses-permission android:name="android.permission.INTERNET" />
    <uses-permission android:name="android.permission.VIBRATE" android:maxSdkVersion="25" />
    <permission android:name="${applicationId}.ADS_PERMISSION" android:protectionLevel="signature" />
    <queries><intent><action android:name="android.intent.action.VIEW" /></intent></queries>
    <application android:appComponentFactory="com.vendor.Factory" android:label="Ads">
        <activity android:name="com.vendor.ads.AdActivity" android:exported="false" />
        <provider android:name="com.vendor.ads.Init" android:authorities="${applicationId}.ads"
                  android:exported="false" tools:node="merge" />
        <meta-data android:name="com.vendor.ads.VERSION" android:value="1" />
    </application>
</manifest>)");
    const exporter::XmlElement second = xml(R"(<manifest
        xmlns:android="http://schemas.android.com/apk/res/android"
        xmlns:tools="http://schemas.android.com/tools" package="com.vendor.core">
    <uses-permission android:name="android.permission.INTERNET" />
    <uses-permission android:name="android.permission.READ_PHONE_STATE" tools:node="remove" />
    <queries><intent><action android:name="android.intent.action.VIEW" /></intent></queries>
    <application>
        <activity android:name="com.vendor.ads.AdActivity" android:theme="@style/Clear" />
        <meta-data android:name="com.vendor.ads.VERSION" android:value="2" tools:node="replace" />
        <service android:name="com.vendor.core.Sync" tools:ignore="ExportedService" />
    </application>
</manifest>)");

    auto merged = exporter::merge_android_manifests(
        app, {{"com.vendor:ads:1.0", first}, {"com.vendor:core:1.0", second}}, "com.example.game",
        30);
    REQUIRE_MESSAGE(merged.ok(), (merged.ok() ? std::string() : merged.error().message));
    const exporter::XmlElement& manifest = merged.value();
    std::vector<std::string> tags;
    for (const exporter::XmlElement& child : manifest.children) {
        tags.push_back(child.name);
    }
    CHECK(tags == std::vector<std::string>{"uses-permission", "uses-feature", "uses-permission",
                                           "permission", "queries", "application"});
    CHECK(names(manifest, "uses-permission") ==
          std::vector<std::string>{"android.permission.VIBRATE", "android.permission.INTERNET"});
    CHECK(*named(manifest, "uses-permission", "android.permission.VIBRATE")
               ->attribute("android:maxSdkVersion") == "25");
    CHECK(named(manifest, "permission", "com.example.game.ADS_PERMISSION") != nullptr);
    const exporter::XmlElement* application = manifest.child("application");
    REQUIRE(application != nullptr);
    CHECK(*application->attribute("android:label") == "Game");
    CHECK(*application->attribute("android:appComponentFactory") == "com.vendor.Factory");
    CHECK(names(*application, "activity") ==
          std::vector<std::string>{"com.example.game.GameActivity", "com.vendor.ads.AdActivity"});
    const exporter::XmlElement* activity =
        named(*application, "activity", "com.vendor.ads.AdActivity");
    CHECK(*activity->attribute("android:exported") == "false");
    CHECK(*activity->attribute("android:theme") == "@style/Clear");
    const exporter::XmlElement* provider = named(*application, "provider", "com.vendor.ads.Init");
    REQUIRE(provider != nullptr);
    CHECK(*provider->attribute("android:authorities") == "com.example.game.ads");
    CHECK(provider->attribute("tools:node") == nullptr);
    CHECK(*named(*application, "meta-data", "com.vendor.ads.VERSION")->attribute("android:value") ==
          "2");
    CHECK(named(*application, "service", "com.vendor.core.Sync")->attribute("tools:ignore") ==
          nullptr);
    CHECK(manifest.attribute("xmlns:tools") == nullptr);
    CHECK_FALSE(contains(exporter::write_xml(manifest), "tools:"));

    const exporter::XmlElement remover = xml(R"(<manifest
        xmlns:android="http://schemas.android.com/apk/res/android"
        xmlns:tools="http://schemas.android.com/tools">
    <uses-permission android:name="android.permission.VIBRATE" tools:node="remove" />
</manifest>)");
    auto removed = exporter::merge_android_manifests(app, {{"remover", remover}}, "g", 30);
    REQUIRE(removed.ok());
    CHECK(names(removed.value(), "uses-permission").empty());

    const exporter::XmlElement newer = xml(R"(<manifest><uses-sdk android:minSdkVersion="33" />
</manifest>)");
    CHECK(exporter::merge_android_manifests(app, {{"com.vendor:new:1.0", newer}}, "g", 30)
              .error()
              .message == "com.vendor:new:1.0 needs Android API level 33 (its minSdkVersion); "
                          "games run on API level 30 and up");
    const exporter::XmlElement placeholder = xml(R"(<manifest><application>
    <meta-data android:name="key" android:value="${adsKey}" /></application></manifest>)");
    CHECK(contains(
        exporter::merge_android_manifests(app, {{"ads", placeholder}}, "g", 30).error().message,
        "ads: android:value in <meta-data> uses ${adsKey}, a Gradle manifest "
        "placeholder"));
}

TEST_CASE("Android libraries add their code, native libraries, assets and resources") {
    const fs::path folder = fs::absolute("android_libraries");
    fs::remove_all(folder);
    const fs::path tree = folder / "tree";
    write(tree / "AndroidManifest.xml", kAppManifest);
    write(tree / "assets" / "data" / "main.scene.json", "game");
    write(tree / "assets" / "vendor.txt", "game's own");

    const fs::path library = folder / "src" / "ads.androidlib";
    write(library / "AndroidManifest.xml", R"(<manifest
        xmlns:android="http://schemas.android.com/apk/res/android" package="com.vendor.ads">
    <uses-permission android:name="android.permission.INTERNET" />
    <application><meta-data android:name="ads.VERSION" android:value="@string/ads_version" />
    </application>
</manifest>)");
    write(library / "classes.jar", "classes");
    write(library / "libs" / "helper.jar", "helper");
    write(library / "jni" / "arm64-v8a" / "libads.so", "arm64");
    write(library / "jni" / "x86" / "libads.so", "x86");
    write(library / "assets" / "vendor.txt", "the library's");
    write(library / "assets" / "ads.cfg", "cfg");
    write(library / "res" / "values" / "strings.xml",
          "<resources><string name=\"ads_version\">1.0</string></resources>");
    write(folder / "src" / "util.jar", "util");
    write(folder / "src" / "perms" / "AndroidManifest.xml",
          R"(<manifest xmlns:android="http://schemas.android.com/apk/res/android">
    <uses-permission android:name="android.permission.ACCESS_NETWORK_STATE" /></manifest>)");

    std::vector<exporter::AndroidLibrary> libraries{
        {"ads", library},
        {"com.example:util:1.0", folder / "src" / "util.jar"},
        {"perms", folder / "src" / "perms"}};
#ifndef _WIN32
    const fs::path aar_source = folder / "src" / "kit";
    write(aar_source / "AndroidManifest.xml",
          R"(<manifest package="com.vendor.kit"><application /></manifest>)");
    write(aar_source / "classes.jar", "kit classes");
    write(aar_source / "R.txt", "int string kit_name 0x7f010001\n");
    slash::platform::ProcessOptions process;
    process.working_directory = aar_source.string();
    auto zipped = slash::platform::run_process(
        {"cmake", "-E", "tar", "cf", (folder / "src" / "kit-2.0.aar").string(), "--format=zip",
         "AndroidManifest.xml", "classes.jar", "R.txt"},
        process);
    REQUIRE(zipped.ok());
    REQUIRE(zipped.value().exit_code == 0);
    libraries.push_back({"com.vendor:kit:2.0", folder / "src" / "kit-2.0.aar"});
#endif

    auto added =
        exporter::add_android_libraries(libraries, tree, folder / "work", {"arm64-v8a", "x86_64"},
                                        "com.example.game", exporter::kAndroidMinSdk);
    REQUIRE_MESSAGE(added.ok(), (added.ok() ? std::string() : added.error().message));
    CHECK(read(tree / "jars" / "ads.jar") == "classes");
    CHECK(read(tree / "jars" / "ads-helper.jar") == "helper");
    CHECK(read(tree / "jars" / "com.example-util-1.0.jar") == "util");
    CHECK(read(tree / "lib" / "arm64-v8a" / "libads.so") == "arm64");
    CHECK_FALSE(fs::exists(tree / "lib" / "x86"));
    CHECK(read(tree / "assets" / "vendor.txt") == "game's own");
    CHECK(read(tree / "assets" / "ads.cfg") == "cfg");
    REQUIRE(added.value().folders.size() == 1);
    CHECK(added.value().folders[0] == fs::absolute(library) / "res");
    const exporter::XmlElement manifest = xml(read(tree / "AndroidManifest.xml"));
    CHECK(names(manifest, "uses-permission") ==
          std::vector<std::string>{"android.permission.VIBRATE", "android.permission.INTERNET",
                                   "android.permission.ACCESS_NETWORK_STATE"});
    CHECK(named(*manifest.child("application"), "meta-data", "ads.VERSION") != nullptr);
#ifndef _WIN32
    CHECK(read(tree / "jars" / "com.vendor-kit-2.0.jar") == "kit classes");
    CHECK(added.value().packages == std::vector<std::string>{"com.vendor.ads", "com.vendor.kit"});
#else
    CHECK(added.value().packages == std::vector<std::string>{"com.vendor.ads"});
#endif

    write(folder / "src" / "nameless" / "AndroidManifest.xml", "<manifest />");
    write(folder / "src" / "nameless" / "res" / "values" / "v.xml", "<resources />");
    CHECK(exporter::add_android_libraries({{"nameless", folder / "src" / "nameless"}}, tree,
                                          folder / "work", {"arm64-v8a"}, "com.example.game", 30)
              .error()
              .message == "nameless has resources but its AndroidManifest.xml names no package");
    CHECK(exporter::add_android_libraries({{"lib", folder / "src" / "missing"}}, tree,
                                          folder / "work", {"arm64-v8a"}, "g", 30)
              .error()
              .message == "lib: expected an .aar or .jar file or an Android library folder, not " +
                              (folder / "src" / "missing").generic_string());
    fs::remove_all(folder);
}

#ifndef _WIN32
TEST_CASE("Maven dependencies resolve as Gradle resolves them and are pinned by SHA-256") {
    const fs::path folder = fs::absolute("maven_resolve");
    fs::remove_all(folder);
    const Repository google{folder / "google"};
    const Repository central{folder / "central"};

    central.add("com.vendor", "parent", "5",
                R"(<properties><kit.version>2.1</kit.version>
        </properties><dependencyManagement><dependencies>)" +
                    dependency("com.vendor", "util", "1.4") +
                    "</dependencies></dependencyManagement>",
                "pom");
    central.add("com.vendor", "bom", "1",
                "<dependencyManagement><dependencies>" + dependency("org.other", "log", "3.0") +
                    "</dependencies></dependencyManagement>",
                "pom");
    google.add("com.vendor", "ads", "2.0",
               "<parent><groupId>com.vendor</groupId><artifactId>parent</artifactId>"
               "<version>5</version></parent><dependencyManagement><dependencies>" +
                   dependency("com.vendor", "bom", "1", "<type>pom</type><scope>import</scope>") +
                   "</dependencies></dependencyManagement><dependencies>" +
                   dependency("com.vendor", "kit", "${kit.version}", "<type>aar</type>") +
                   dependency("com.vendor", "util", "") + dependency("org.other", "log", "") +
                   dependency("junit", "junit", "4.13", "<scope>test</scope>") +
                   dependency("org.other", "optional", "1.0", "<optional>true</optional>") +
                   dependency("org.other", "heavy", "1.0",
                              "<exclusions><exclusion><groupId>org.other</groupId>"
                              "<artifactId>bloat</artifactId></exclusion></exclusions>") +
                   "</dependencies>",
               "aar");
    google.add("com.vendor", "kit", "2.1",
               "<dependencies>" + dependency("com.vendor", "util", "[1.0,2.0)") +
                   "</dependencies>");
    fs::rename(google.folder("com.vendor", "kit", "2.1") / "kit-2.1.jar",
               google.folder("com.vendor", "kit", "2.1") / "kit-2.1.aar");
    central.add("com.vendor", "util", "1.4", "");
    central.add("com.vendor", "util", "1.9", "");
    central.add("com.vendor", "util", "2.0", "");
    central.list("com.vendor", "util", {"1.4", "1.9", "2.0", "1.10-SNAPSHOT"});
    central.add("org.other", "log", "3.0", "");
    central.add("org.other", "heavy", "1.0",
                "<dependencies>" + dependency("org.other", "bloat", "1.0") + "</dependencies>");
    google.add("com.vendor", "ui", "1.0", "", "aar");
    write(google.folder("com.vendor", "ui", "1.0") / "ui-1.0.pom",
          "<project><groupId>com.vendor</groupId><artifactId>ui</artifactId>"
          "<version>1.0</version></project>");

    exporter::MavenOptions options;
    options.repositories = {google.url(), central.url() + "/"};
    options.cache = folder / "cache";
    auto lock = exporter::resolve_maven({"com.vendor:ads:2.0", "com.vendor:ui:1.0"}, options);
    REQUIRE_MESSAGE(lock.ok(), (lock.ok() ? std::string() : lock.error().message));
    CHECK(describe(lock.value().artifacts) ==
          std::vector<std::string>{"com.vendor:ads:2.0 aar", "com.vendor:kit:2.1 aar",
                                   "com.vendor:ui:1.0 aar", "com.vendor:util:1.9 jar",
                                   "org.other:heavy:1.0 jar", "org.other:log:3.0 jar"});
    CHECK(lock.value().dependencies ==
          std::vector<std::string>{"com.vendor:ads:2.0", "com.vendor:ui:1.0"});
    CHECK(lock.value().repositories == std::vector<std::string>{google.url(), central.url()});
    const exporter::MavenArtifact& util = lock.value().artifacts[3];
    CHECK(util.url == central.url() + "/com/vendor/util/1.9/util-1.9.jar");
    CHECK(util.sha256 == exporter::sha256_hex("util 1.9"));
    CHECK(lock.value().artifacts[0].url == google.url() + "/com/vendor/ads/2.0/ads-2.0.aar");

    auto cached = exporter::fetch_maven_artifact(util, options.cache);
    REQUIRE(cached.ok());
    CHECK(cached.value() == exporter::maven_artifact_path(util, options.cache));
    fs::remove(cached.value());
    auto fetched = exporter::fetch_maven_artifact(util, options.cache);
    REQUIRE(fetched.ok());
    CHECK(read(fetched.value()) == "util 1.9");
    exporter::MavenArtifact tampered = util;
    tampered.sha256 = exporter::sha256_hex("something else");
    fs::remove(fetched.value());
    auto rejected = exporter::fetch_maven_artifact(tampered, options.cache);
    REQUIRE_FALSE(rejected.ok());
    CHECK(contains(rejected.error().message, "has SHA-256 " + util.sha256));
    CHECK_FALSE(fs::exists(fetched.value()));

    auto missing = exporter::resolve_maven({"com.vendor:gone:1.0"}, options);
    REQUIRE_FALSE(missing.ok());
    CHECK(contains(missing.error().message, "com.vendor:gone:1.0: com/vendor/gone/1.0/gone-1.0.pom "
                                            "is in none of the repositories"));
    central.add("com.vendor", "broken", "1.0",
                "<dependencies>" + dependency("com.vendor", "util", "[3.0,)") + "</dependencies>");
    auto unmet = exporter::resolve_maven({"com.vendor:broken:1.0"}, options);
    REQUIRE_FALSE(unmet.ok());
    CHECK(contains(unmet.error().message, "no version of com.vendor:util in [3.0,) is in the "
                                          "repositories"));
    fs::remove_all(folder);
}

TEST_CASE("Maven resolver keeps every classifier requested for the same module") {
    const fs::path folder = fs::absolute("maven_classifiers");
    fs::remove_all(folder);
    const Repository central{folder / "central"};

    central.add("com.vendor", "lib", "1.0", "");
    write(central.folder("com.vendor", "lib", "1.0") / "lib-1.0-natives-arm64.jar", "lib arm64");
    write(central.folder("com.vendor", "lib", "1.0") / "lib-1.0-natives-x86_64.jar", "lib x86_64");

    central.add("com.vendor", "core", "1.0", "");
    write(central.folder("com.vendor", "core", "1.0") / "core-1.0-sources.jar", "core sources");
    central.add("com.vendor", "root", "1.0",
                "<dependencies>" +
                    dependency("com.vendor", "core", "1.0", "<classifier>sources</classifier>") +
                    dependency("com.vendor", "core", "1.0") + "</dependencies>");

    exporter::MavenOptions options;
    options.repositories = {central.url()};
    options.cache = folder / "cache";

    auto roots = exporter::resolve_maven(
        {"com.vendor:lib:1.0:natives-x86_64", "com.vendor:lib:1.0:natives-arm64"}, options);
    REQUIRE_MESSAGE(roots.ok(), (roots.ok() ? std::string() : roots.error().message));
    REQUIRE(roots.value().artifacts.size() == 2);
    CHECK(describe(roots.value().artifacts) ==
          std::vector<std::string>{"com.vendor:lib:1.0:natives-arm64 jar",
                                   "com.vendor:lib:1.0:natives-x86_64 jar"});
    CHECK(roots.value().artifacts[0].url ==
          central.url() + "/com/vendor/lib/1.0/lib-1.0-natives-arm64.jar");
    CHECK(roots.value().artifacts[0].sha256 == exporter::sha256_hex("lib arm64"));
    CHECK(exporter::maven_artifact_path(roots.value().artifacts[0], options.cache).filename() ==
          "lib-1.0-natives-arm64.jar");
    CHECK(roots.value().artifacts[1].url ==
          central.url() + "/com/vendor/lib/1.0/lib-1.0-natives-x86_64.jar");
    CHECK(roots.value().artifacts[1].sha256 == exporter::sha256_hex("lib x86_64"));
    CHECK(exporter::maven_artifact_path(roots.value().artifacts[1], options.cache).filename() ==
          "lib-1.0-natives-x86_64.jar");

    auto transitive = exporter::resolve_maven({"com.vendor:root:1.0"}, options);
    REQUIRE_MESSAGE(transitive.ok(),
                    (transitive.ok() ? std::string() : transitive.error().message));
    REQUIRE(transitive.value().artifacts.size() == 3);
    CHECK(describe(transitive.value().artifacts) ==
          std::vector<std::string>{"com.vendor:core:1.0 jar", "com.vendor:core:1.0:sources jar",
                                   "com.vendor:root:1.0 jar"});
    CHECK(transitive.value().artifacts[0].url ==
          central.url() + "/com/vendor/core/1.0/core-1.0.jar");
    CHECK(transitive.value().artifacts[0].sha256 == exporter::sha256_hex("core 1.0"));
    CHECK(
        exporter::maven_artifact_path(transitive.value().artifacts[0], options.cache).filename() ==
        "core-1.0.jar");
    CHECK(transitive.value().artifacts[1].url ==
          central.url() + "/com/vendor/core/1.0/core-1.0-sources.jar");
    CHECK(transitive.value().artifacts[1].sha256 == exporter::sha256_hex("core sources"));
    CHECK(
        exporter::maven_artifact_path(transitive.value().artifacts[1], options.cache).filename() ==
        "core-1.0-sources.jar");
    CHECK(transitive.value().artifacts[2].url ==
          central.url() + "/com/vendor/root/1.0/root-1.0.jar");
    CHECK(transitive.value().artifacts[2].sha256 == exporter::sha256_hex("root 1.0"));
    CHECK(
        exporter::maven_artifact_path(transitive.value().artifacts[2], options.cache).filename() ==
        "root-1.0.jar");

    fs::remove_all(folder);
}

TEST_CASE("sdk lock pins a package's Maven dependencies, and exports and checks need it") {
    const fs::path folder = fs::absolute("sdk_lock_project");
    fs::remove_all(folder);
    const Repository repository{folder / "repository"};
    repository.add("com.vendor", "ads", "2.0",
                   "<dependencies>" + dependency("com.vendor", "util", "1.0") + "</dependencies>",
                   "aar");
    repository.add("com.vendor", "util", "1.0", "");
    const fs::path game = folder / "game";
    write(game / "project.json", R"({"format": 1, "name": "Game",
        "main_scene": "main.scene.json", "sdks": ["sdks/ads"]})");
    write(game / "main.scene.json", R"({"format": 1, "entities": {}})");
    const std::string sdk_json = R"({"format": 1, "name": "ads", "version": "2.0",
        "license": "MIT", "platforms": {"android": {
          "maven": ["com.vendor:ads:2.0"], "maven_repositories": [")" +
                                 repository.url() + R"("]}}})";
    write(game / "sdks" / "ads" / "sdk.json", sdk_json);
    const ScopedVariable sdks_dir(std::string(exporter::kSdksDirVariable),
                                  (folder / "cache").string());

    json::Value checked = exporter::check_sdks(game, "android", false);
    REQUIRE(checked.find("problems")->as_array().size() == 1);
    const json::Value& problem = checked.find("problems")->as_array()[0];
    CHECK(problem.find("path")->as_string() == "/platforms/android/maven");
    CHECK(problem.find("message")->as_string() ==
          "sdks/ads has no sdk.lock.json pinning its Maven dependencies; run slash-cli sdk lock");
    CHECK(exporter::check_sdks(game, "linux", false).find("problems")->as_array().empty());

    exporter::LockSdksOptions options;
    options.project = game;
    options.dry_run = true;
    auto dry = exporter::lock_sdks(options);
    REQUIRE_MESSAGE(dry.ok(), (dry.ok() ? std::string() : dry.error().message));
    CHECK(dry.value().find("dry_run")->as_bool());
    CHECK_FALSE(fs::exists(game / "sdks" / "ads" / "sdk.lock.json"));

    options.dry_run = false;
    options.name = "adz";
    CHECK(contains(exporter::lock_sdks(options).error().message, "did you mean \"ads\"?"));
    options.name = "ads";
    auto locked = exporter::lock_sdks(options);
    REQUIRE(locked.ok());
    const json::Value& item = locked.value().find("sdks")->as_array()[0];
    CHECK(item.find("lock")->as_string() == "sdks/ads/sdk.lock.json");
    CHECK(item.find("artifacts")->as_int() == 2);
    CHECK(item.find("changed")->as_bool());
    const json::Value file = parse(read(game / "sdks" / "ads" / "sdk.lock.json"));
    CHECK(file.find("format")->as_int() == 1);
    CHECK(*file.find("maven")->find("dependencies") ==
          json::Value(json::Array{"com.vendor:ads:2.0"}));
    auto again = exporter::lock_sdks(options);
    REQUIRE(again.ok());
    CHECK_FALSE(again.value().find("sdks")->as_array()[0].find("changed")->as_bool());

    checked = exporter::check_sdks(game, "android", false);
    CHECK(checked.find("problems")->as_array().empty());
    CHECK(checked.find("sdks")->as_array()[0].find("maven")->as_int() == 2);

    write(game / "sdks" / "ads" / "sdk.json",
          std::string(sdk_json).replace(sdk_json.find("ads:2.0"), 7, "ads:2.1"));
    checked = exporter::check_sdks(game, "android", false);
    REQUIRE(checked.find("problems")->as_array().size() == 1);
    CHECK(contains(checked.find("problems")->as_array()[0].find("message")->as_string(),
                   "was made for other Maven dependencies or repositories; run slash-cli sdk "
                   "lock"));
    write(game / "sdks" / "ads" / "sdk.json", sdk_json);

    command::SessionOptions session_options;
    session_options.project_root = game.string();
    session_options.capabilities = {command::Capability::Read, command::Capability::Filesystem};
    {
        Engine engine(session_options);
        const command::Reply denied = engine.session->call("sdk.lock", parse("{}"));
        REQUIRE_FALSE(denied.ok);
        CHECK(denied.code == command::code::kPermissionDenied);
    }
    session_options.capabilities.push_back(command::Capability::Build);
    Engine engine(session_options);
    command::Reply reply = engine.session->call("sdk.lock", parse(R"({"dry_run": true})"));
    REQUIRE(reply.ok);
    CHECK(reply.value.find("dry_run")->as_bool());
    CHECK_FALSE(reply.value.find("sdks")->as_array()[0].find("changed")->as_bool());
    reply = engine.session->call("sdk.lock", parse(R"({"sdk": "nope"})"));
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.data.find("path")->as_string() == "/sdk");

    fs::remove(game / "sdks" / "ads" / "sdk.lock.json");
    write(game / "project.json",
          R"({"format": 1, "name": "Game", "main_scene": "main.scene.json"})");
    exporter::AddSdkOptions add;
    add.project = game;
    add.source = (game / "sdks" / "ads").string();
    auto added = exporter::add_sdk(add);
    REQUIRE_MESSAGE(added.ok(), (added.ok() ? std::string() : added.error().message));
    CHECK(added.value().find("needs_lock")->as_bool());
    fs::remove_all(folder);
}
#endif

TEST_CASE("sdk.json checks Android libraries, Maven coordinates and repositories") {
    const auto errors = [](std::string_view android) {
        std::vector<std::string> out;
        for (const auto& error : exporter::validate_sdk(parse(
                 R"({"format": 1, "name": "kit", "version": "1", "license": "MIT",
                     "platforms": {"android": )" +
                 std::string(android) + "}}"))) {
            out.push_back(error.path + ": " + error.message);
        }
        return out;
    };
    CHECK(errors(R"({"aars": ["libs/kit.aar", "kit.androidlib"],
                     "maven": ["androidx.core:core:1.13.1"],
                     "maven_repositories": ["https://maven.example/m2", "file:///srv/m2"]})")
              .empty());
    const std::vector<std::string> found =
        errors(R"({"aars": ["libs/{arch}/kit.aar"], "maven": ["androidx.core:core"],
                   "maven_repositories": ["http://maven.example/m2"]})");
    REQUIRE(found.size() == 3);
    CHECK(found[0] == "/platforms/android/aars/0: Android libraries serve every ABI; their paths "
                      "can't use {arch} or {build}");
    CHECK(contains(found[1], "/platforms/android/maven/0: \"androidx.core:core\" is not a Maven "
                             "coordinate"));
    CHECK(found[2] ==
          "/platforms/android/maven_repositories/0: expected an https:// or file:// address");
    bool linux_maven = false;
    for (const auto& error : exporter::validate_sdk(parse(
             R"({"format": 1, "name": "kit", "version": "1", "license": "MIT",
                 "platforms": {"linux": {"maven": ["a:b:1"]}}})"))) {
        linux_maven = linux_maven || error.path == "/platforms/linux/maven";
    }
    CHECK(linux_maven);
}

#ifndef _WIN32
TEST_CASE("a dependency's range cannot name a folder outside the Maven cache") {
    const fs::path folder = fs::absolute("maven_escape_range");
    fs::remove_all(folder);
    const Repository central{folder / "central"};
    central.add("com.vendor", "root", "1.0",
                "<dependencies>" +
                    dependency("com.vendor", "../../../../../outside/x", "[1.0,2.0)") +
                    "</dependencies>");
    exporter::MavenOptions options;
    options.repositories = {central.url()};
    options.cache = folder / "cache";
    auto lock = exporter::resolve_maven({"com.vendor:root:1.0"}, options);
    REQUIRE_FALSE(lock.ok());
    CHECK(contains(lock.error().message, "is not a Maven coordinate"));
    CHECK_FALSE(fs::exists(folder / "outside"));
    fs::remove_all(folder);
}

TEST_CASE("a dependency's classifier cannot name a file outside the Maven cache") {
    const fs::path folder = fs::absolute("maven_escape_classifier");
    fs::remove_all(folder);
    const Repository central{folder / "central"};
    central.add("com.vendor", "leaf", "1.0", "");
    central.add("com.vendor", "root", "1.0",
                "<dependencies>" +
                    dependency("com.vendor", "leaf", "1.0",
                               "<classifier>../../../../../outside/x</classifier>") +
                    "</dependencies>");
    exporter::MavenOptions options;
    options.repositories = {central.url()};
    options.cache = folder / "cache";
    auto lock = exporter::resolve_maven({"com.vendor:root:1.0"}, options);
    REQUIRE_FALSE(lock.ok());
    CHECK(contains(lock.error().message, "is not a Maven coordinate"));
    CHECK_FALSE(fs::exists(folder / "outside"));
    fs::remove_all(folder);
}
#endif

namespace {

std::uint32_t zip_crc32(std::string_view data) {
    std::uint32_t crc = 0xFFFFFFFFU;
    for (const char ch : data) {
        crc ^= static_cast<std::uint8_t>(ch);
        for (int bit = 0; bit < 8; ++bit) {
            const std::uint32_t mask = 0U - (crc & 1U);
            crc = (crc >> 1U) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

void append_le16(std::string& out, std::uint16_t value) {
    out.push_back(static_cast<char>(value & 0xFFU));
    out.push_back(static_cast<char>((value >> 8U) & 0xFFU));
}

void append_le32(std::string& out, std::uint32_t value) {
    for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<char>((value >> (8 * i)) & 0xFFU));
    }
}

struct ZipEntrySpec {
    std::string name;
    std::string data;
};

void write_minimal_zip(const fs::path& path, const std::vector<ZipEntrySpec>& entries) {
    std::string file;
    std::string central;
    for (const ZipEntrySpec& entry : entries) {
        const auto offset = static_cast<std::uint32_t>(file.size());
        const std::uint32_t crc = zip_crc32(entry.data);
        const auto size = static_cast<std::uint32_t>(entry.data.size());
        const auto name_len = static_cast<std::uint16_t>(entry.name.size());

        append_le32(file, 0x04034B50U);
        append_le16(file, 20);
        append_le16(file, 0);
        append_le16(file, 0);
        append_le16(file, 0);
        append_le16(file, 0);
        append_le32(file, crc);
        append_le32(file, size);
        append_le32(file, size);
        append_le16(file, name_len);
        append_le16(file, 0);
        file.append(entry.name);
        file.append(entry.data);

        append_le32(central, 0x02014B50U);
        append_le16(central, 20);
        append_le16(central, 20);
        append_le16(central, 0);
        append_le16(central, 0);
        append_le16(central, 0);
        append_le16(central, 0);
        append_le32(central, crc);
        append_le32(central, size);
        append_le32(central, size);
        append_le16(central, name_len);
        append_le16(central, 0);
        append_le16(central, 0);
        append_le16(central, 0);
        append_le16(central, 0);
        append_le32(central, 0);
        append_le32(central, offset);
        central.append(entry.name);
    }
    const auto cd_offset = static_cast<std::uint32_t>(file.size());
    const auto cd_size = static_cast<std::uint32_t>(central.size());
    const auto count = static_cast<std::uint16_t>(entries.size());
    file.append(central);
    append_le32(file, 0x06054B50U);
    append_le16(file, 0);
    append_le16(file, 0);
    append_le16(file, count);
    append_le16(file, count);
    append_le32(file, cd_size);
    append_le32(file, cd_offset);
    append_le16(file, 0);

    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.good());
    out.write(file.data(), static_cast<std::streamsize>(file.size()));
    REQUIRE(out.good());
}

struct TarEntrySpec {
    std::string name;
    char type = '0';
    std::string linkname;
    std::string data;
    std::uint32_t mode = 0644;
    std::string uname;
};

void write_octal(std::array<char, 512>& header, std::size_t offset, std::size_t width,
                 std::uint64_t value) {
    for (std::size_t i = 0; i < width; ++i) {
        header[offset + i] = '0';
    }
    header[offset + width - 1] = '\0';
    std::size_t pos = width - 1;
    while (pos > 0) {
        --pos;
        header[offset + pos] = static_cast<char>('0' + (value & 7U));
        value >>= 3U;
    }
}

void write_field(std::array<char, 512>& header, std::size_t offset, std::size_t width,
                 std::string_view text) {
    const std::size_t count = std::min(width, text.size());
    for (std::size_t i = 0; i < count; ++i) {
        header[offset + i] = text[i];
    }
}

void write_minimal_tar(const fs::path& path, const std::vector<TarEntrySpec>& entries) {
    std::string file;
    for (const TarEntrySpec& entry : entries) {
        std::array<char, 512> header{};
        REQUIRE(entry.name.size() <= 100);
        REQUIRE(entry.linkname.size() <= 100);
        write_field(header, 0, 100, entry.name);
        write_octal(header, 100, 8, entry.mode);
        write_octal(header, 108, 8, 0);
        write_octal(header, 116, 8, 0);
        write_octal(header, 124, 12, entry.type == '0' ? entry.data.size() : 0);
        write_octal(header, 136, 12, 0);
        for (std::size_t i = 148; i < 156; ++i) {
            header[i] = ' ';
        }
        header[156] = entry.type;
        write_field(header, 157, 100, entry.linkname);
        write_field(header, 257, 6, "ustar");
        write_field(header, 263, 2, "00");
        write_field(header, 265, 32, entry.uname);
        std::uint32_t sum = 0;
        for (const char ch : header) {
            sum += static_cast<std::uint8_t>(ch);
        }
        write_octal(header, 148, 7, sum);
        header[155] = ' ';
        file.append(header.data(), header.size());
        if (entry.type == '0' && !entry.data.empty()) {
            file.append(entry.data);
            const std::size_t rem = entry.data.size() % 512;
            if (rem != 0) {
                file.append(512 - rem, '\0');
            }
        }
    }
    file.append(1024, '\0');

    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.good());
    out.write(file.data(), static_cast<std::streamsize>(file.size()));
    REQUIRE(out.good());
}

}

TEST_CASE("archive entry validation rejects traversal, absolute, drive, and control paths") {
    const std::vector<std::string> rejected = {
        "",
        "..",
        "../evil",
        "a/../../evil",
        "a/..",
        "a/./b/..",
        R"(sub\..\..\evil)",
        "/etc/passwd",
        R"(\windows\win.ini)",
        R"(\\server\share\file)",
        R"(C:\evil)",
        "C:evil",
        "c:/evil",
        std::string("a\0b", 3),
        "a\nb",
        "\x1b",
    };
    for (const std::string& entry : rejected) {
        const std::vector<std::string> single = {entry};
        const auto result = exporter::detail::validate_archive_entries(single, "bad.zip");
        CHECK_MESSAGE(!result.ok(), "should reject entry of length ", entry.size());
    }

    const std::vector<std::string> accepted = {
        "./",        "./classes.jar",   "res/values/strings.xml",
        "META-INF/", "a/b..c/file.txt", "dir/file with spaces.txt",
        "a/.../b",   "caf\xC3\xA9.txt",
    };
    CHECK(exporter::detail::validate_archive_entries(accepted, "good.aar").ok());
    const std::vector<std::string> empty;
    CHECK(exporter::detail::validate_archive_entries(empty, "empty.zip").ok());
}

TEST_CASE("safe archive extraction rejects zip-slip archives without creating escaped files") {
    const fs::path folder = fs::absolute("archive_zip_slip");
    fs::remove_all(folder);
    const fs::path archive = folder / "evil.aar";
    const fs::path dest = folder / "unpacked";
    write_minimal_zip(archive,
                      {{"../escaped.txt", "boom"}, {"AndroidManifest.xml", "<manifest/>"}});

    const auto direct = exporter::detail::safe_unpack_archive(archive, dest);
    REQUIRE_FALSE(direct.ok());
    CHECK(direct.error().code == slash::ErrorCode::InvalidArgument);
    CHECK_FALSE(fs::exists(folder / "escaped.txt"));
    CHECK_FALSE(fs::exists(dest / "AndroidManifest.xml"));

    exporter::AndroidLibrary lib;
    lib.name = "evil";
    lib.path = archive;
    const auto added = exporter::add_android_libraries({lib}, folder / "tree", folder / "work",
                                                       {"arm64-v8a"}, "com.example.game", 30);
    REQUIRE_FALSE(added.ok());
    CHECK(added.error().code == slash::ErrorCode::InvalidArgument);
    CHECK_FALSE(fs::exists(folder / "escaped.txt"));
    CHECK_FALSE(fs::exists(folder / "work" / "escaped.txt"));
    fs::remove_all(folder);
}

TEST_CASE("safe archive extraction unpacks valid zip and tar archives cleanly") {
    const fs::path folder = fs::absolute("archive_valid");
    fs::remove_all(folder);

    const fs::path aar = folder / "valid.aar";
    write_minimal_zip(
        aar,
        {{"./AndroidManifest.xml",
          R"(<manifest xmlns:android="http://schemas.android.com/apk/res/android" package="com.example.lib" />)"},
         {"META-INF/", ""},
         {"a/b..c/note.txt", "dots"},
         {"classes.jar", "jar"}});
    const fs::path zip_dest = folder / "zip_out";
    const auto zip_ok = exporter::detail::safe_unpack_archive(aar, zip_dest);
    REQUIRE_MESSAGE(zip_ok.ok(), (zip_ok.ok() ? std::string() : zip_ok.error().message));
    CHECK(fs::is_regular_file(zip_dest / "AndroidManifest.xml"));
    CHECK(fs::is_regular_file(zip_dest / "a" / "b..c" / "note.txt"));
    CHECK(read(zip_dest / "a" / "b..c" / "note.txt") == "dots");

    const fs::path tar = folder / "valid.tar";
    write_minimal_tar(
        tar, {{"dir/", '5', "", "", 0755, ""}, {"dir/hello.txt", '0', "", "world", 0644, ""}});
    const fs::path tar_dest = folder / "tar_out";
    const auto tar_ok = exporter::detail::safe_unpack_archive(tar, tar_dest);
    REQUIRE_MESSAGE(tar_ok.ok(), (tar_ok.ok() ? std::string() : tar_ok.error().message));
    CHECK(read(tar_dest / "dir" / "hello.txt") == "world");

    const fs::path sys_tar_dest = folder / "sys_tar_out";
    const auto sys_tar_ok = exporter::detail::safe_unpack_archive(tar, sys_tar_dest, {}, true);
    REQUIRE_MESSAGE(sys_tar_ok.ok(),
                    (sys_tar_ok.ok() ? std::string() : sys_tar_ok.error().message));
    CHECK(read(sys_tar_dest / "dir" / "hello.txt") == "world");

    write(folder / "tree" / "AndroidManifest.xml", kAppManifest);
    exporter::AndroidLibrary lib;
    lib.name = "valid";
    lib.path = aar;
    const auto added = exporter::add_android_libraries({lib}, folder / "tree", folder / "work",
                                                       {"arm64-v8a"}, "com.example.game", 30);
    REQUIRE_MESSAGE(added.ok(), (added.ok() ? std::string() : added.error().message));
    CHECK(fs::is_regular_file(folder / "tree" / "jars" / "valid.jar"));
    fs::remove_all(folder);
}

#ifndef _WIN32
TEST_CASE("safe archive extraction allows internal symlinks and rejects escaping symlinks") {
    const fs::path folder = fs::absolute("archive_symlinks");
    fs::remove_all(folder);
    const fs::path outside = folder / "outside";
    fs::create_directories(outside);

    const fs::path internal_tar = folder / "internal.tar";
    write_minimal_tar(internal_tar, {{"inner/", '5', "", "", 0755, ""},
                                     {"inner/target.txt", '0', "", "safe", 0644, ""},
                                     {"bin/", '5', "", "", 0755, ""},
                                     {"bin/link.txt", '2', "../inner/target.txt", "", 0777, ""}});
    const fs::path internal_dest = folder / "internal_out";
    const auto ok = exporter::detail::safe_unpack_archive(internal_tar, internal_dest);
    REQUIRE_MESSAGE(ok.ok(), (ok.ok() ? std::string() : ok.error().message));
    CHECK(fs::is_symlink(internal_dest / "bin" / "link.txt"));
    CHECK(read(internal_dest / "bin" / "link.txt") == "safe");

    const fs::path rel_esc_tar = folder / "rel_escape.tar";
    write_minimal_tar(rel_esc_tar, {{"sub/", '5', "", "", 0755, ""},
                                    {"sub/link", '2', "../../outside.txt", "", 0777, ""}});
    const fs::path rel_dest = folder / "rel_out";
    const auto rel_res = exporter::detail::safe_unpack_archive(rel_esc_tar, rel_dest);
    REQUIRE_FALSE(rel_res.ok());
    CHECK(rel_res.error().code == slash::ErrorCode::InvalidArgument);
    CHECK_FALSE(fs::exists(rel_dest));

    const fs::path abs_esc_tar = folder / "abs_escape.tar";
    write_minimal_tar(abs_esc_tar, {{"abs_link", '2', "/etc/passwd", "", 0777, ""}});
    const fs::path abs_dest = folder / "abs_out";
    const auto abs_res = exporter::detail::safe_unpack_archive(abs_esc_tar, abs_dest);
    REQUIRE_FALSE(abs_res.ok());
    CHECK(abs_res.error().code == slash::ErrorCode::InvalidArgument);
    CHECK_FALSE(fs::exists(abs_dest));

    const fs::path write_through_tar = folder / "write_through.tar";
    write_minimal_tar(write_through_tar, {{"esc_dir", '2', "../outside", "", 0777, ""},
                                          {"esc_dir/pwned.txt", '0', "", "pwned", 0644, ""}});
    const fs::path wt_dest = folder / "wt_out";
    const auto wt_res = exporter::detail::safe_unpack_archive(write_through_tar, wt_dest);
    REQUIRE_FALSE(wt_res.ok());
    CHECK(wt_res.error().code == slash::ErrorCode::InvalidArgument);
    CHECK_FALSE(fs::exists(outside / "pwned.txt"));
    CHECK_FALSE(fs::exists(wt_dest));

    const fs::path hardlink_tar = folder / "hardlink.tar";
    write_minimal_tar(hardlink_tar, {{"hl", '1', "../../outside.txt", "", 0644, ""}});
    const fs::path hl_dest = folder / "hl_out";
    const auto hl_res = exporter::detail::safe_unpack_archive(hardlink_tar, hl_dest);
    REQUIRE_FALSE(hl_res.ok());
    CHECK(hl_res.error().code == slash::ErrorCode::InvalidArgument);
    CHECK_FALSE(fs::exists(hl_dest));

    const fs::path spoof_tar = folder / "spoof_uname.tar";
    write_minimal_tar(spoof_tar, {{"e", '2', "../outside", "", 0777, "e -> ok"},
                                  {"e/pwned.txt", '0', "", "pwned", 0644, ""}});
    const fs::path spoof_dest = folder / "spoof_out";
    const auto spoof_res = exporter::detail::safe_unpack_archive(spoof_tar, spoof_dest);
    REQUIRE_FALSE(spoof_res.ok());
    CHECK(spoof_res.error().code == slash::ErrorCode::InvalidArgument);
    CHECK(contains(spoof_res.error().message, "could not verify symlink entry"));
    CHECK_FALSE(fs::exists(outside / "pwned.txt"));
    CHECK_FALSE(fs::exists(spoof_dest));

    const fs::path chain_tar = folder / "chain_escape.tar";
    write_minimal_tar(chain_tar, {{"d/", '5', "", "", 0755, ""},
                                  {"d/l", '2', "..", "", 0777, ""},
                                  {"e", '2', "d/l/../outside", "", 0777, ""},
                                  {"e/pwned.txt", '0', "", "pwned", 0644, ""}});
    const fs::path chain_dest = folder / "chain_out";
    const auto chain_res = exporter::detail::safe_unpack_archive(chain_tar, chain_dest);
    REQUIRE_FALSE(chain_res.ok());
    CHECK(chain_res.error().code == slash::ErrorCode::InvalidArgument);
    CHECK(contains(chain_res.error().message, "escapes extraction root"));
    CHECK_FALSE(fs::exists(outside / "pwned.txt"));
    CHECK_FALSE(fs::exists(chain_dest));

    const fs::path chain_case_tar = folder / "chain_case_escape.tar";
    write_minimal_tar(chain_case_tar, {{"d/", '5', "", "", 0755, ""},
                                       {"d/l", '2', "..", "", 0777, ""},
                                       {"e", '2', "d/L/../outside", "", 0777, ""},
                                       {"e/pwned.txt", '0', "", "pwned", 0644, ""}});
    const fs::path chain_case_dest = folder / "chain_case_out";
    const auto chain_case_res =
        exporter::detail::safe_unpack_archive(chain_case_tar, chain_case_dest);
    REQUIRE_FALSE(chain_case_res.ok());
    CHECK(chain_case_res.error().code == slash::ErrorCode::InvalidArgument);
    CHECK(contains(chain_case_res.error().message, "escapes extraction root"));
    CHECK_FALSE(fs::exists(outside / "pwned.txt"));
    CHECK_FALSE(fs::exists(chain_case_dest));

    const fs::path sys_zipslip_tar = folder / "sys_zipslip.tar";
    write_minimal_tar(sys_zipslip_tar, {{"../escaped_sys.txt", '0', "", "boom", 0644, ""}});
    const fs::path sys_zs_dest = folder / "sys_zs_out";
    const auto sys_zs_res =
        exporter::detail::safe_unpack_archive(sys_zipslip_tar, sys_zs_dest, {}, true);
    REQUIRE_FALSE(sys_zs_res.ok());
    CHECK(sys_zs_res.error().code == slash::ErrorCode::InvalidArgument);
    CHECK_FALSE(fs::exists(folder / "escaped_sys.txt"));
    CHECK_FALSE(fs::exists(sys_zs_dest));

    const fs::path sys_symlink_dest = folder / "sys_sym_out";
    const auto sys_sym_res =
        exporter::detail::safe_unpack_archive(rel_esc_tar, sys_symlink_dest, {}, true);
    REQUIRE_FALSE(sys_sym_res.ok());
    CHECK(sys_sym_res.error().code == slash::ErrorCode::InvalidArgument);
    CHECK_FALSE(fs::exists(sys_symlink_dest));

    fs::remove_all(folder);
}

TEST_CASE("post-extract symlink audit validates containment and rejects escapes and loops") {
    const fs::path folder = fs::absolute("archive_audit_direct");
    fs::remove_all(folder);
    const fs::path root = folder / "root";
    const fs::path outside = folder / "outside.txt";
    write(outside, "secret");

    write(root / "inner" / "target.txt", "ok");
    fs::create_directories(root / "bin");
    fs::create_symlink("../inner/target.txt", root / "bin" / "internal_link");
    CHECK(exporter::detail::audit_extracted_symlinks(root, "internal.tar").ok());

    fs::create_symlink("../../outside.txt", root / "bin" / "rel_escape");
    const auto rel_err = exporter::detail::audit_extracted_symlinks(root, "rel.tar");
    REQUIRE_FALSE(rel_err.ok());
    CHECK(rel_err.error().code == slash::ErrorCode::InvalidArgument);
    fs::remove(root / "bin" / "rel_escape");

    fs::create_symlink(outside, root / "bin" / "abs_escape");
    const auto abs_err = exporter::detail::audit_extracted_symlinks(root, "abs.tar");
    REQUIRE_FALSE(abs_err.ok());
    CHECK(abs_err.error().code == slash::ErrorCode::InvalidArgument);
    fs::remove(root / "bin" / "abs_escape");

    fs::create_symlink("../../missing_outside", root / "bin" / "dangling_escape");
    const auto dangling_err = exporter::detail::audit_extracted_symlinks(root, "dangling.tar");
    REQUIRE_FALSE(dangling_err.ok());
    CHECK(dangling_err.error().code == slash::ErrorCode::InvalidArgument);
    fs::remove(root / "bin" / "dangling_escape");

    fs::create_symlink("loop_b", root / "bin" / "loop_a");
    fs::create_symlink("loop_a", root / "bin" / "loop_b");
    const auto loop_err = exporter::detail::audit_extracted_symlinks(root, "loop.tar");
    REQUIRE_FALSE(loop_err.ok());
    CHECK(loop_err.error().code == slash::ErrorCode::InvalidArgument);

    fs::remove_all(folder);
}
#endif

TEST_CASE("manifest merging supports tools:replace, tools:remove, and custom placeholders") {
    const exporter::XmlElement app = xml(R"(<?xml version="1.0" encoding="utf-8"?>
<manifest xmlns:android="http://schemas.android.com/apk/res/android"
          xmlns:tools="http://schemas.android.com/tools"
          package="com.example.game">
    <application android:label="Game" android:allowBackup="true"
                 android:usesCleartextTraffic="true">
        <activity android:name="com.example.game.Main">
            <intent-filter>
                <data android:scheme="${scheme}" android:host="${hostName}" />
            </intent-filter>
        </activity>
    </application>
</manifest>)");
    const exporter::XmlElement overlay = xml(R"(<manifest
        xmlns:android="http://schemas.android.com/apk/res/android"
        xmlns:tools="http://schemas.android.com/tools"
        package="com.vendor.sdk">
    <application android:label="MergedGame" android:allowBackup="false"
                 tools:replace="android:label, allowBackup"
                 tools:remove="android:usesCleartextTraffic">
        <activity android:name="com.vendor.sdk.DeepLink" android:exported="true">
            <intent-filter>
                <data android:scheme="${scheme}" android:host="${hostName}"
                      android:pathPrefix="/${applicationId}" />
            </intent-filter>
        </activity>
        <meta-data android:name="com.vendor.sdk.TEMP" android:value="1"
                   tools:remove="android:value" />
    </application>
</manifest>)");

    const exporter::ManifestPlaceholders placeholders{{"scheme", "mygame"},
                                                      {"hostName", "play.example.com"}};
    auto merged = exporter::merge_android_manifests(app, {{"com.vendor:sdk:1.0", overlay}},
                                                    "com.example.game", 30, placeholders);
    REQUIRE_MESSAGE(merged.ok(), (merged.ok() ? std::string() : merged.error().message));
    const exporter::XmlElement& manifest = merged.value();
    const std::string output = exporter::write_xml(manifest);
    CHECK(manifest.attribute("xmlns:tools") == nullptr);
    CHECK_FALSE(contains(output, "tools:"));
    CHECK_FALSE(contains(output, "${"));

    const exporter::XmlElement* application = manifest.child("application");
    REQUIRE(application != nullptr);
    CHECK(*application->attribute("android:label") == "MergedGame");
    CHECK(*application->attribute("android:allowBackup") == "false");
    CHECK(application->attribute("android:usesCleartextTraffic") == nullptr);

    const exporter::XmlElement* main_act = named(*application, "activity", "com.example.game.Main");
    REQUIRE(main_act != nullptr);
    const exporter::XmlElement* main_data = main_act->child("intent-filter")->child("data");
    REQUIRE(main_data != nullptr);
    CHECK(*main_data->attribute("android:scheme") == "mygame");
    CHECK(*main_data->attribute("android:host") == "play.example.com");

    const exporter::XmlElement* dl_act = named(*application, "activity", "com.vendor.sdk.DeepLink");
    REQUIRE(dl_act != nullptr);
    const exporter::XmlElement* dl_data = dl_act->child("intent-filter")->child("data");
    REQUIRE(dl_data != nullptr);
    CHECK(*dl_data->attribute("android:scheme") == "mygame");
    CHECK(*dl_data->attribute("android:host") == "play.example.com");
    CHECK(*dl_data->attribute("android:pathPrefix") == "/com.example.game");

    const exporter::XmlElement* temp_meta = named(*application, "meta-data", "com.vendor.sdk.TEMP");
    REQUIRE(temp_meta != nullptr);
    CHECK(temp_meta->attribute("android:value") == nullptr);

    const exporter::XmlElement err_overlay = xml(R"(<manifest><application>
        <meta-data android:name="k" android:value="${missing}" />
    </application></manifest>)");
    auto err = exporter::merge_android_manifests(app, {{"bad", err_overlay}}, "com.example.game",
                                                 30, placeholders);
    REQUIRE_FALSE(err.ok());
    CHECK(contains(err.error().message, "${missing}"));

    const exporter::XmlElement activity_base = xml(R"(<?xml version="1.0" encoding="utf-8"?>
<manifest xmlns:android="http://schemas.android.com/apk/res/android"
          package="com.example.game">
    <application android:label="Game">
        <activity android:name="com.example.game.Main"
                  android:exported="false"
                  android:screenOrientation="portrait"
                  android:theme="@style/BaseTheme" />
    </application>
</manifest>)");
    const exporter::XmlElement activity_overlay = xml(R"(<manifest
        xmlns:android="http://schemas.android.com/apk/res/android"
        xmlns:tools="http://schemas.android.com/tools"
        package="com.vendor.sdk">
    <application>
        <activity android:name="com.example.game.Main"
                  android:exported="true"
                  tools:replace="android:exported"
                  tools:remove="screenOrientation" />
    </application>
</manifest>)");
    auto activity_merged = exporter::merge_android_manifests(
        activity_base, {{"com.vendor:sdk:1.0", activity_overlay}}, "com.example.game", 30);
    REQUIRE_MESSAGE(activity_merged.ok(),
                    (activity_merged.ok() ? std::string() : activity_merged.error().message));
    const exporter::XmlElement* merged_app = activity_merged.value().child("application");
    REQUIRE(merged_app != nullptr);
    const exporter::XmlElement* merged_main =
        named(*merged_app, "activity", "com.example.game.Main");
    REQUIRE(merged_main != nullptr);
    REQUIRE(merged_main->attribute("android:exported") != nullptr);
    CHECK(*merged_main->attribute("android:exported") == "true");
    CHECK(merged_main->attribute("android:screenOrientation") == nullptr);
    REQUIRE(merged_main->attribute("android:theme") != nullptr);
    CHECK(*merged_main->attribute("android:theme") == "@style/BaseTheme");
    CHECK_FALSE(contains(exporter::write_xml(activity_merged.value()), "tools:"));
}

#ifndef _WIN32
TEST_CASE("unpacked AAR proguard.txt files are collected in AndroidResources") {
    const fs::path folder = fs::absolute("android_proguard_collect");
    fs::remove_all(folder);
    const fs::path tree = folder / "tree";
    write(tree / "AndroidManifest.xml", kAppManifest);

    const fs::path aar_src = folder / "src" / "sdk";
    write(aar_src / "AndroidManifest.xml",
          R"(<manifest package="com.vendor.sdk"><application /></manifest>)");
    write(aar_src / "classes.jar", "classes");
    write(aar_src / "proguard.txt", "-keep class com.vendor.sdk.** { *; }\n");

    const fs::path aar = folder / "src" / "sdk-1.0.aar";
    slash::platform::ProcessOptions process;
    process.working_directory = aar_src.string();
    auto zipped =
        slash::platform::run_process({"cmake", "-E", "tar", "cf", aar.string(), "--format=zip",
                                      "AndroidManifest.xml", "classes.jar", "proguard.txt"},
                                     process);
    REQUIRE(zipped.ok());
    REQUIRE(zipped.value().exit_code == 0);

    auto added = exporter::add_android_libraries({{"sdk", aar}}, tree, folder / "work",
                                                 {"arm64-v8a"}, "com.example.game", 30);
    REQUIRE_MESSAGE(added.ok(), (added.ok() ? std::string() : added.error().message));
    REQUIRE(added.value().proguard_files.size() == 1);
    CHECK(fs::path(added.value().proguard_files[0]).filename() == "proguard.txt");
    CHECK(read(added.value().proguard_files[0]) == "-keep class com.vendor.sdk.** { *; }\n");
    fs::remove_all(folder);
}
#endif
