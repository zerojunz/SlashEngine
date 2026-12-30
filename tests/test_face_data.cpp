#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/sha256.hpp"
#include "slash/exporter/commands.hpp"
#include "slash/exporter/data.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/process.hpp"

#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>
#include <string>

namespace {

namespace fs = std::filesystem;

struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& name) {
        path = fs::temp_directory_path() / ("slash-face-data-test-" + name);
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path, ec);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

slash::exporter::DataPackage make_test_package(const fs::path& root, const std::string& name,
                                               const std::string& license_text) {
    const fs::path src = root / ("src-" + name);
    std::error_code ec;
    fs::create_directories(src, ec);
    REQUIRE(slash::platform::write_file((src / "LICENSE").string(), license_text).ok());
    REQUIRE(slash::platform::write_file((src / "mesh.txt").string(), "v 0 0 0\n").ok());
    const fs::path archive = root / (name + ".tar.gz");
    slash::platform::ProcessOptions opts;
    auto tar = slash::platform::run_process(
        {"tar", "-czf", archive.string(), "-C", src.string(), "LICENSE", "mesh.txt"}, opts);
    REQUIRE(tar.ok());
    REQUIRE(tar.value().exit_code == 0);
    auto archive_sha = slash::exporter::sha256_file(archive);
    REQUIRE(archive_sha.ok());
    slash::exporter::DataPackage pkg;
    pkg.download.name = name;
    pkg.download.version = "v1";
    pkg.download.description = "test data package";
    pkg.download.url = "file://" + fs::absolute(archive).string();
    pkg.download.sha256 = archive_sha.value();
    pkg.download.folder = name;
    pkg.license = "MIT";
    pkg.license_file = "LICENSE";
    pkg.license_sha256 = slash::sha256_hex(license_text);
    pkg.notice = "Test notice";
    pkg.size = static_cast<std::uint64_t>(fs::file_size(archive));
    return pkg;
}

}

TEST_CASE("face data: the manifest lists the two packages with allowed licences") {
    const auto& packages = slash::exporter::data_packages();
    REQUIRE(packages.size() == 2);
    CHECK(packages[0].download.name == "ict-facekit-light");
    CHECK(packages[0].license == "MIT");
    CHECK(packages[0].download.sha256.size() == 64);
    CHECK(packages[0].license_sha256.size() == 64);
    CHECK(packages[1].download.name == "momentum-human-rig");
    CHECK(packages[1].license == "Apache-2.0");
    CHECK(packages[1].download.sha256.size() == 64);
    CHECK(packages[1].license_sha256.size() == 64);
}

TEST_CASE("face data: install unpacks, checks both hashes and marks the folder") {
    TempDir tmp("install-ok");
    const fs::path install_root = tmp.path / "data";
    const auto pkg = make_test_package(tmp.path, "demo", "MIT License\n");
    CHECK_FALSE(slash::exporter::installed_data(pkg, install_root).has_value());

    auto first = slash::exporter::install_data(pkg, install_root);
    REQUIRE(first.ok());
    CHECK(first.value() == fs::absolute(install_root / "demo"));
    auto found = slash::exporter::installed_data(pkg, install_root);
    REQUIRE(found.has_value());
    CHECK(fs::is_regular_file(*found / "mesh.txt"));

    auto second = slash::exporter::install_data(pkg, install_root);
    REQUIRE(second.ok());
    CHECK(second.value() == *found);
}

TEST_CASE("face data: a wrong archive hash or licence hash installs nothing") {
    TempDir tmp("bad-hash");
    const fs::path install_root = tmp.path / "data";
    auto bad_archive = make_test_package(tmp.path, "bad-arch", "MIT License\n");
    bad_archive.download.sha256[0] = bad_archive.download.sha256[0] == 'a' ? 'b' : 'a';
    auto r1 = slash::exporter::install_data(bad_archive, install_root);
    CHECK_FALSE(r1.ok());
    CHECK(r1.error().message.find("SHA-256") != std::string::npos);
    CHECK_FALSE(fs::exists(install_root / "bad-arch"));
    CHECK_FALSE(fs::exists(install_root / ".partial-bad-arch"));

    auto bad_lic = make_test_package(tmp.path, "bad-lic", "MIT License\n");
    bad_lic.license_sha256[0] = bad_lic.license_sha256[0] == 'a' ? 'b' : 'a';
    auto r2 = slash::exporter::install_data(bad_lic, install_root);
    CHECK_FALSE(r2.ok());
    CHECK(r2.error().message.find("LICENSE") != std::string::npos);
    CHECK_FALSE(fs::exists(install_root / "bad-lic"));
    CHECK_FALSE(fs::exists(install_root / ".partial-bad-lic"));
}

TEST_CASE("face data: a cut-off download is never used") {
    TempDir tmp("cutoff");
    const fs::path install_root = tmp.path / "data";
    const auto pkg = make_test_package(tmp.path, "half", "MIT License\n");
    fs::create_directories(install_root / "half");
    REQUIRE(
        slash::platform::write_file((install_root / "half" / "mesh.txt").string(), "partial").ok());
    CHECK_FALSE(slash::exporter::installed_data(pkg, install_root).has_value());

    auto installed = slash::exporter::install_data(pkg, install_root);
    REQUIRE(installed.ok());
    CHECK(slash::exporter::installed_data(pkg, install_root).has_value());
}

TEST_CASE("face data: data.install refuses an unknown package with a closest match") {
    slash::world::ComponentRegistry components;
    slash::command::Registry registry;
    slash::exporter::register_export_commands(registry);
    slash::command::SessionOptions opts;
    opts.write_files = false;
    opts.capabilities = {slash::command::Capability::Read, slash::command::Capability::Network,
                         slash::command::Capability::Build};
    slash::command::Session session(components, registry, opts);

    const slash::command::Reply list_reply = session.call("data.list", slash::json::Object{});
    REQUIRE(list_reply.ok);
    REQUIRE(list_reply.value.find("packages") != nullptr);
    CHECK(list_reply.value.find("packages")->as_array().size() == 2);

    slash::json::Value bad_params;
    bad_params["packages"] = slash::json::Array{"ict-facekit"};
    const slash::command::Reply reply = session.call("data.install", bad_params);
    CHECK_FALSE(reply.ok);
    REQUIRE(reply.data.find("path") != nullptr);
    CHECK(reply.data.find("path")->as_string() == "/packages/0");
    CHECK(reply.message.find("ict-facekit-light") != std::string::npos);
}
