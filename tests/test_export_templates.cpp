#include "slash/core/jobs.hpp"
#include "slash/core/json.hpp"
#include "slash/exporter/staging.hpp"
#include "slash/exporter/symbols.hpp"
#include "slash/exporter/template.hpp"
#include "slash/platform/file.hpp"

#include <doctest/doctest.h>

#include <atomic>
#include <filesystem>
#include <string>
#include <vector>

namespace {

using namespace slash;
using namespace slash::exporter;
namespace fs = std::filesystem;

fs::path make_temp_dir(std::string_view tag) {
    static std::atomic<int> counter{1};
    const fs::path dir = fs::temp_directory_path() / ("slash_p1_06_" + std::string(tag) + "_" +
                                                      std::to_string(counter.fetch_add(1)));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

TEST_CASE("Export template manifest packaging, checksum verification, listing, and selection") {
    const fs::path root = make_temp_dir("templates");
    const fs::path tpl_dir = root / "macos-arm64-release";
    std::error_code ec;
    fs::create_directories(tpl_dir / "lib", ec);

    REQUIRE(platform::write_file((tpl_dir / "lib" / "libslash_runtime.a").string(),
                                 "fake-archive-runtime-bytes")
                .ok());
    REQUIRE(platform::write_file((tpl_dir / "lib" / "libslash_core.a").string(),
                                 "fake-archive-core-bytes")
                .ok());

    auto packaged = package_export_template(
        tpl_dir, "0.9.0", "macos-arm64", "Release", "abi-deadbeef",
        {"lib/libslash_runtime.a", "lib/libslash_core.a"}, {"include"}, {"SLASH_SHIPPING=1"}, {});
    REQUIRE(packaged.ok());
    CHECK(packaged.value().archives.size() == 2U);

    auto validated = validate_export_template(tpl_dir);
    REQUIRE(validated.ok());
    CHECK(validated.value() == packaged.value());

    const auto listed = list_export_templates(root);
    REQUIRE(listed.size() == 1U);
    CHECK(listed[0].valid);

    const auto found =
        find_matching_export_template(root, "macos-arm64", "Release", "0.9.0", "abi-deadbeef");
    REQUIRE(found.has_value());
    CHECK(found->directory == tpl_dir);

    CHECK_FALSE(
        find_matching_export_template(root, "windows-x86_64", "Release", "0.9.0").has_value());
    CHECK_FALSE(find_matching_export_template(root, "macos-arm64", "Release", "0.9.0", "abi-other")
                    .has_value());

    REQUIRE(platform::write_file((tpl_dir / "lib" / "libslash_core.a").string(),
                                 "tampered-bytes-different")
                .ok());
    CHECK_FALSE(validate_export_template(tpl_dir).ok());
    CHECK_FALSE(
        find_matching_export_template(root, "macos-arm64", "Release", "0.9.0", "abi-deadbeef")
            .has_value());

    CHECK_FALSE(
        package_export_template(tpl_dir, "0.9.0", "macos-arm64", "Release", "abi", {"../escape.a"})
            .ok());

    fs::remove_all(root, ec);
}

TEST_CASE("Incremental multi-threaded stage_files skips unchanged, updates changed, prunes stale, "
          "and matches single-threaded output") {
    const fs::path root = make_temp_dir("staging");
    const fs::path src = root / "src";
    const fs::path dst_st = root / "dst_st";
    const fs::path dst_mt = root / "dst_mt";
    std::error_code ec;
    fs::create_directories(src / "scenes", ec);
    fs::create_directories(src / "textures", ec);

    const std::vector<std::string> files = {
        "project.json",   "scenes/main.scene.json", "textures/a.png",
        "textures/b.png", "textures/c.png",
    };
    for (const std::string& rel : files) {
        REQUIRE(platform::write_file((src / rel).string(), "payload:" + rel).ok());
    }

    auto st1 = stage_files_incremental(src, dst_st, files, nullptr);
    REQUIRE(st1.ok());
    CHECK(st1.value().copied == 5U);
    CHECK(st1.value().skipped == 0U);
    CHECK(st1.value().pruned == 0U);

    jobs::Pool pool(4);
    auto mt1 = stage_files_incremental(src, dst_mt, files, &pool);
    REQUIRE(mt1.ok());
    CHECK(mt1.value() == st1.value());

    auto st2 = stage_files_incremental(src, dst_st, files, nullptr);
    REQUIRE(st2.ok());
    CHECK(st2.value().copied == 0U);
    CHECK(st2.value().skipped == 5U);
    CHECK(st2.value().pruned == 0U);

    REQUIRE(platform::write_file((src / "textures/b.png").string(), "updated-texture-b-v2").ok());
    const std::vector<std::string> reduced = {
        "project.json",
        "scenes/main.scene.json",
        "textures/a.png",
        "textures/b.png",
    };
    auto mt2 = stage_files_incremental(src, dst_mt, reduced, &pool);
    REQUIRE(mt2.ok());
    CHECK(mt2.value().copied == 1U);
    CHECK(mt2.value().skipped == 3U);
    CHECK(mt2.value().pruned == 1U);
    CHECK_FALSE(fs::exists(dst_mt / "textures/c.png", ec));
    auto staged_b = platform::read_file((dst_mt / "textures/b.png").string());
    REQUIRE(staged_b.ok());
    CHECK(staged_b.value() == "updated-texture-b-v2");

    CHECK_FALSE(stage_files_incremental(src, dst_st, {"../outside.txt"}, nullptr).ok());

    fs::remove_all(root, ec);
}

TEST_CASE("Crash symbol archival packages PDB, dSYM, and split-DWARF companions with manifest") {
    const fs::path root = make_temp_dir("symbols");
    const fs::path bin_dir = root / "bin";
    const fs::path sym_root = root / "symbols";
    std::error_code ec;
    fs::create_directories(bin_dir, ec);

    const fs::path win_exe = bin_dir / "game.exe";
    const fs::path win_pdb = bin_dir / "game.pdb";
    REQUIRE(platform::write_file(win_exe.string(), "MZ-fake-pe-binary").ok());
    REQUIRE(platform::write_file(win_pdb.string(), "Microsoft C/C++ MSF 7.00").ok());

    auto pdb_res = archive_crash_symbols({.binary_path = win_exe,
                                          .symbols_root = sym_root,
                                          .build_id = "win-1.0.0",
                                          .target_platform = "windows",
                                          .run_external_tools = false,
                                          .strip_binary = false});
    REQUIRE(pdb_res.ok());
    CHECK(pdb_res.value().kind == SymbolKind::Pdb);
    CHECK(fs::is_regular_file(pdb_res.value().archived_symbol_path, ec));
    CHECK(fs::is_regular_file(pdb_res.value().manifest_path, ec));
    auto manifest_text = platform::read_file(pdb_res.value().manifest_path.string());
    REQUIRE(manifest_text.ok());
    auto manifest_json = json::parse(manifest_text.value());
    REQUIRE(manifest_json.ok());
    CHECK(manifest_json.value().find("kind")->as_string() == "pdb");
    CHECK(manifest_json.value().find("build_id")->as_string() == "win-1.0.0");

    const fs::path mac_bin = bin_dir / "game_mac";
    const fs::path mac_dsym = bin_dir / "game_mac.dSYM" / "Contents" / "Resources" / "DWARF";
    fs::create_directories(mac_dsym, ec);
    REQUIRE(platform::write_file(mac_bin.string(), "macho-binary").ok());
    REQUIRE(platform::write_file((mac_dsym / "game_mac").string(), "dwarf-payload").ok());
    auto dsym_res = archive_crash_symbols({.binary_path = mac_bin,
                                           .symbols_root = sym_root,
                                           .build_id = "mac-1.0.0",
                                           .target_platform = "macos",
                                           .run_external_tools = false,
                                           .strip_binary = false});
    REQUIRE(dsym_res.ok());
    CHECK(dsym_res.value().kind == SymbolKind::Dsym);
    CHECK(fs::is_directory(dsym_res.value().archived_symbol_path, ec));

    const fs::path linux_bin = bin_dir / "game_linux";
    const fs::path linux_dbg = bin_dir / "game_linux.debug";
    REQUIRE(platform::write_file(linux_bin.string(), "elf-binary").ok());
    REQUIRE(platform::write_file(linux_dbg.string(), "split-dwarf-bytes").ok());
    auto elf_res = archive_crash_symbols({.binary_path = linux_bin,
                                          .symbols_root = sym_root,
                                          .build_id = "linux-1.0.0",
                                          .target_platform = "linux",
                                          .run_external_tools = false,
                                          .strip_binary = false});
    REQUIRE(elf_res.ok());
    CHECK(elf_res.value().kind == SymbolKind::SplitDwarf);

    CHECK_FALSE(archive_crash_symbols({.binary_path = win_exe,
                                       .symbols_root = sym_root,
                                       .build_id = "../bad",
                                       .target_platform = "windows",
                                       .run_external_tools = false,
                                       .strip_binary = false})
                    .ok());

    fs::remove_all(root, ec);
}

}
