#include "slash/core/jobs.hpp"
#include "slash/core/json.hpp"
#include "slash/exporter/staging.hpp"
#include "slash/exporter/symbols.hpp"
#include "slash/exporter/template.hpp"
#include "slash/platform/file.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

using namespace slash;
using namespace slash::exporter;
namespace fs = std::filesystem;

struct TempDir {
    fs::path path;
    explicit TempDir(std::string_view name) {
        std::error_code ec;
        path = fs::temp_directory_path(ec) / ("slash_p1_06_" + std::string(name));
        fs::remove_all(path, ec);
        fs::create_directories(path, ec);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

TEST_CASE("Prebuilt export templates package, verify checksums, reject symlinks/tampering, and "
          "match targets") {
    const TempDir tmp("templates");
    const fs::path tpl_dir = tmp.path / "macos-arm64-release";
    std::error_code ec;
    fs::create_directories(tpl_dir / "lib", ec);
    REQUIRE(platform::write_file((tpl_dir / "lib" / "libslash_engine.a").string(), "ENGINE_ARCHIVE")
                .ok());
    REQUIRE(
        platform::write_file((tpl_dir / "lib" / "libslash_deps.a").string(), "DEPS_ARCHIVE").ok());

    auto packaged =
        package_export_template(tpl_dir, "0.2.0", "macos-arm64", "Release", "abi-deadbeef",
                                {"lib/libslash_engine.a", "lib/libslash_deps.a"}, {"include"},
                                {"SLASH_PREBUILT=1"}, {"-framework Metal"});
    REQUIRE(packaged.ok());
    CHECK(packaged.value().archives.size() == 2U);

    auto valid = validate_export_template(tpl_dir);
    REQUIRE(valid.ok());
    CHECK(valid.value() == packaged.value());

    auto found =
        find_matching_export_template(tmp.path, "macos-arm64", "Release", "0.2.0", "abi-deadbeef");
    REQUIRE(found.has_value());
    CHECK(found->valid);
    CHECK(found->directory == tpl_dir);

    CHECK_FALSE(
        find_matching_export_template(tmp.path, "linux-x86_64", "Release", "0.2.0", "abi-deadbeef")
            .has_value());
    CHECK_FALSE(
        find_matching_export_template(tmp.path, "macos-arm64", "Debug", "0.2.0", "abi-deadbeef")
            .has_value());

    REQUIRE(
        platform::write_file((tpl_dir / "lib" / "libslash_engine.a").string(), "TAMPERED!").ok());
    CHECK_FALSE(validate_export_template(tpl_dir).ok());

    CHECK_FALSE(
        package_export_template(tpl_dir, "0.2.0", "macos-arm64", "Release", "abi", {"../escape.a"})
            .ok());

    const fs::path outside = tmp.path / "secret.a";
    REQUIRE(platform::write_file(outside.string(), "SECRET").ok());
    fs::create_symlink(outside, tpl_dir / "lib" / "link.a", ec);
    if (!ec) {
        CHECK_FALSE(package_export_template(tpl_dir, "0.2.0", "macos-arm64", "Release", "abi",
                                            {"lib/link.a"})
                        .ok());
    }
}

TEST_CASE("Incremental multi-threaded staging skips unchanged files, handles Pool(0), recovers "
          "corrupt manifests, and preserves state on error") {
    const TempDir tmp("staging");
    const fs::path src = tmp.path / "project";
    const fs::path dst = tmp.path / "staged";
    std::error_code ec;
    fs::create_directories(src / "scenes", ec);
    fs::create_directories(src / "textures", ec);
    REQUIRE(platform::write_file((src / "scenes" / "main.scene.json").string(), "{\"v\":1}").ok());
    REQUIRE(platform::write_file((src / "textures" / "hero.png").string(), "PNGDATA_A").ok());
    REQUIRE(platform::write_file((src / "textures" / "old.png").string(), "OLD_ASSET").ok());

    jobs::Pool pool(4);
    const std::vector<std::string> pass1{"scenes/main.scene.json", "textures/hero.png",
                                         "textures/old.png"};
    auto s1 = stage_files_incremental(src, dst, pass1, &pool);
    REQUIRE(s1.ok());
    CHECK(s1.value().copied == 3U);
    CHECK(s1.value().skipped == 0U);
    CHECK(s1.value().pruned == 0U);

    jobs::Pool zero_pool(0);
    auto s2 = stage_files_incremental(src, dst, pass1, &zero_pool);
    REQUIRE(s2.ok());
    CHECK(s2.value().copied == 0U);
    CHECK(s2.value().skipped == 3U);
    CHECK(s2.value().pruned == 0U);

    const auto missing_err = stage_files_incremental(
        src, dst, {"scenes/main.scene.json", "textures/does_not_exist.png"}, &pool);
    CHECK_FALSE(missing_err.ok());
    CHECK(missing_err.error().code == ErrorCode::NotFound);
    CHECK(fs::exists(dst / "textures" / "old.png"));

    REQUIRE(
        platform::write_file((src / "textures" / "hero.png").string(), "PNGDATA_B_UPDATED").ok());
    const std::vector<std::string> pass3{"scenes/main.scene.json", "textures/hero.png"};
    auto s3 = stage_files_incremental(src, dst, pass3, &pool);
    REQUIRE(s3.ok());
    CHECK(s3.value().copied == 1U);
    CHECK(s3.value().skipped == 1U);
    CHECK(s3.value().pruned == 1U);
    CHECK_FALSE(fs::exists(dst / "textures" / "old.png"));

    REQUIRE(
        platform::write_file((dst / std::string(kStageManifestFile)).string(), "{corrupt").ok());
    auto s4 = stage_files_incremental(src, dst, pass3, nullptr);
    REQUIRE(s4.ok());
    CHECK(s4.value().copied == 2U);

    const fs::path outside = tmp.path / "outside.txt";
    REQUIRE(platform::write_file(outside.string(), "OUTSIDE").ok());
    fs::create_symlink(outside, src / "escape_link.txt", ec);
    if (!ec) {
        CHECK_FALSE(stage_files_incremental(src, dst, {"escape_link.txt"}, nullptr).ok());
    }

    CHECK_FALSE(stage_files_incremental(src, dst, {"../bad.txt"}, nullptr).ok());
}

TEST_CASE("Crash symbol archival packages PDB, dSYM, and split-DWARF with SHA-256 manifests") {
    const TempDir tmp("symbols");
    const fs::path sym_root = tmp.path / "symbols";
    std::error_code ec;

    const fs::path win_bin = tmp.path / "game.exe";
    const fs::path win_pdb = tmp.path / "game.pdb";
    REQUIRE(platform::write_file(win_bin.string(), "PE_BINARY").ok());
    REQUIRE(platform::write_file(win_pdb.string(), "PDB_PAYLOAD").ok());

    SymbolArchiveOptions win_opts;
    win_opts.binary_path = win_bin;
    win_opts.symbols_root = sym_root;
    win_opts.target_platform = "windows";
    win_opts.build_id = "build-win-1";
    win_opts.run_external_tools = false;
    auto win_res = archive_crash_symbols(win_opts);
    REQUIRE(win_res.ok());
    CHECK(win_res.value().kind == SymbolKind::Pdb);
    CHECK(fs::is_regular_file(win_res.value().archived_symbol_path));
    CHECK(fs::is_regular_file(win_res.value().manifest_path));

    const fs::path mac_bin = tmp.path / "game";
    const fs::path mac_dsym = tmp.path / "game.dSYM" / "Contents" / "Resources" / "DWARF";
    fs::create_directories(mac_dsym, ec);
    REQUIRE(platform::write_file(mac_bin.string(), "MACHO_BINARY").ok());
    REQUIRE(platform::write_file((mac_dsym / "game").string(), "DWARF_PAYLOAD").ok());

    SymbolArchiveOptions mac_opts;
    mac_opts.binary_path = mac_bin;
    mac_opts.symbols_root = sym_root;
    mac_opts.target_platform = "macos";
    mac_opts.build_id = "build-mac-1";
    mac_opts.run_external_tools = false;
    auto mac_res = archive_crash_symbols(mac_opts);
    REQUIRE(mac_res.ok());
    CHECK(mac_res.value().kind == SymbolKind::Dsym);
    CHECK(fs::is_directory(mac_res.value().archived_symbol_path));

    const fs::path lin_bin = tmp.path / "game_linux";
    const fs::path lin_dbg = tmp.path / "game_linux.debug";
    REQUIRE(platform::write_file(lin_bin.string(), "ELF_BINARY").ok());
    REQUIRE(platform::write_file(lin_dbg.string(), "SPLIT_DWARF_PAYLOAD").ok());

    SymbolArchiveOptions lin_opts;
    lin_opts.binary_path = lin_bin;
    lin_opts.symbols_root = sym_root;
    lin_opts.target_platform = "linux";
    lin_opts.build_id = "build-lin-1";
    lin_opts.run_external_tools = false;
    auto lin_res = archive_crash_symbols(lin_opts);
    REQUIRE(lin_res.ok());
    CHECK(lin_res.value().kind == SymbolKind::SplitDwarf);
    CHECK(fs::is_regular_file(lin_res.value().archived_symbol_path));
}

}
