#include "slash/render/shader_pack.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <vector>

namespace {

using namespace slash::render;

TEST_CASE("ShaderPack serializes, verifies SHA-256 integrity, and packages DXC SM6 DXIL entries") {
    ShaderPack pack;
    const std::vector<std::uint8_t> dxil{'D', 'X', 'B', 'C', 0x10U, 0x20U, 0x30U, 0x40U};
    const auto entry = ShaderPack::package_dxc_sm6_entry("pbr_mesh", ShaderPackStage::Fragment,
                                                         0xA1B2C3D4ULL, "ps_6_6", "fs_main", dxil);
    REQUIRE(entry.ok());
    REQUIRE(pack.add_entry(entry.value()).ok());

    const auto bad_sm = ShaderPack::package_dxc_sm6_entry("pbr_mesh", ShaderPackStage::Fragment,
                                                          1ULL, "ps_5_0", "fs_main", dxil);
    CHECK_FALSE(bad_sm.ok());

    const auto bad_magic = ShaderPack::package_dxc_sm6_entry(
        "pbr_mesh", ShaderPackStage::Fragment, 1ULL, "ps_6_0", "fs_main", {'N', 'O', 'P', 'E'});
    CHECK_FALSE(bad_magic.ok());

    ShaderPackEntry msl;
    msl.key = {.shader_name = "pbr_mesh",
               .stage = ShaderPackStage::Vertex,
               .format = ShaderBytecodeFormat::Msl,
               .variant_hash = 0x11ULL};
    msl.shader_model = "metal_3_1";
    msl.entry_point = "vs_main";
    msl.bytecode = {'M', 'T', 'L', 'B', 1U, 2U, 3U};
    REQUIRE(pack.add_entry(std::move(msl)).ok());

    CHECK(pack.stats().entry_count == 2U);
    CHECK(pack.stats().total_bytecode_bytes == dxil.size() + 7U);

    const auto blob = pack.serialize();
    REQUIRE(blob.ok());

    const auto decoded = ShaderPack::deserialize(blob.value());
    REQUIRE(decoded.ok());
    const ShaderPackEntry* found = decoded.value().find({.shader_name = "pbr_mesh",
                                                         .stage = ShaderPackStage::Fragment,
                                                         .format = ShaderBytecodeFormat::Dxil,
                                                         .variant_hash = 0xA1B2C3D4ULL});
    REQUIRE(found != nullptr);
    CHECK(found->shader_model == "ps_6_6");
    CHECK(found->bytecode == dxil);

    std::vector<std::uint8_t> tampered = blob.value();
    tampered.back() ^= 0xFFU;
    CHECK_FALSE(ShaderPack::deserialize(tampered).ok());

    const auto tmp = std::filesystem::temp_directory_path() / "slash_test_shader_pack.slsp";
    REQUIRE(pack.save_file(tmp).ok());
    const auto loaded = ShaderPack::load_file(tmp);
    REQUIRE(loaded.ok());
    CHECK(loaded.value().stats().entry_count == 2U);
    std::filesystem::remove(tmp);
}

}
