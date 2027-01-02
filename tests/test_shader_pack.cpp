#include "slash/core/sha256.hpp"
#include "slash/render/shader_pack.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace {

using namespace slash::render;

struct ScopedTempFile {
    std::filesystem::path path;
    ~ScopedTempFile() {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
};

std::filesystem::path make_unique_temp_pack_path() {
    const auto nonce =
        static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
    return std::filesystem::temp_directory_path() /
           ("slash_test_shader_pack_" + std::to_string(nonce) + ".slsp");
}

std::vector<std::uint8_t> build_slsp_with_payload(std::uint32_t version, std::uint32_t count,
                                                  const std::vector<std::uint8_t>& payload) {
    const std::string hex =
        payload.empty() ? slash::sha256_hex(std::string_view{})
                        : slash::sha256_hex(std::string_view(
                              reinterpret_cast<const char*>(payload.data()), payload.size()));
    std::vector<std::uint8_t> out{'S', 'L', 'S', 'P'};
    const auto push_u32 = [&out](std::uint32_t v) {
        out.push_back(static_cast<std::uint8_t>(v & 0xFFU));
        out.push_back(static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
        out.push_back(static_cast<std::uint8_t>((v >> 16U) & 0xFFU));
        out.push_back(static_cast<std::uint8_t>((v >> 24U) & 0xFFU));
    };
    push_u32(version);
    push_u32(count);
    for (std::size_t i = 0U; i < 32U; ++i) {
        const auto hv = [](char c) -> std::uint8_t {
            return (c >= '0' && c <= '9') ? static_cast<std::uint8_t>(c - '0')
                                          : static_cast<std::uint8_t>(10 + (c - 'a'));
        };
        out.push_back(static_cast<std::uint8_t>((hv(hex[i * 2U]) << 4U) | hv(hex[i * 2U + 1U])));
    }
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

TEST_CASE("ShaderPack serializes, verifies SHA-256 integrity, and packages DXC SM6 DXIL entries") {
    ShaderPack empty_pack;
    const auto empty_blob = empty_pack.serialize();
    REQUIRE(empty_blob.ok());
    const auto empty_decoded = ShaderPack::deserialize(empty_blob.value());
    REQUIRE(empty_decoded.ok());
    CHECK(empty_decoded.value().stats().entry_count == 0U);

    ShaderPack pack;
    const std::vector<std::uint8_t> dxil{'D', 'X', 'B', 'C', 0x10U, 0x20U, 0x30U, 0x40U};
    const auto entry = ShaderPack::package_dxc_sm6_entry("pbr_mesh", ShaderPackStage::Fragment,
                                                         0xA1B2C3D4ULL, "ps_6_6", "fs_main", dxil);
    REQUIRE(entry.ok());
    REQUIRE(pack.add_entry(entry.value()).ok());

    CHECK_FALSE(ShaderPack::package_dxc_sm6_entry("pbr_mesh", ShaderPackStage::Fragment, 1ULL,
                                                  "ps_5_0", "fs_main", dxil)
                    .ok());
    CHECK_FALSE(ShaderPack::package_dxc_sm6_entry("pbr_mesh", ShaderPackStage::Fragment, 1ULL,
                                                  "ps_6_", "fs_main", dxil)
                    .ok());
    CHECK_FALSE(ShaderPack::package_dxc_sm6_entry("pbr_mesh", ShaderPackStage::Fragment, 1ULL,
                                                  "ps_6_abc", "fs_main", dxil)
                    .ok());
    CHECK_FALSE(ShaderPack::package_dxc_sm6_entry("pbr_mesh", ShaderPackStage::Vertex, 1ULL,
                                                  "ps_6_6", "vs_main", dxil)
                    .ok());
    CHECK_FALSE(ShaderPack::package_dxc_sm6_entry("", ShaderPackStage::Fragment, 1ULL, "ps_6_6",
                                                  "fs_main", dxil)
                    .ok());
    CHECK_FALSE(ShaderPack::package_dxc_sm6_entry("pbr_mesh", ShaderPackStage::Fragment, 1ULL,
                                                  "ps_6_0", "fs_main", {'N', 'O', 'P', 'E'})
                    .ok());

    ShaderPackEntry bad_enum;
    bad_enum.key = {.shader_name = "bad",
                    .stage = static_cast<ShaderPackStage>(99U),
                    .format = ShaderBytecodeFormat::Msl,
                    .variant_hash = 0U};
    bad_enum.bytecode = {1U};
    CHECK_FALSE(pack.add_entry(std::move(bad_enum)).ok());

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
    CHECK(pack.stats().total_bytecode_bytes == static_cast<std::uint64_t>(dxil.size() + 7U));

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
    CHECK(decoded.value().find({.shader_name = "missing",
                                .stage = ShaderPackStage::Fragment,
                                .format = ShaderBytecodeFormat::Dxil,
                                .variant_hash = 0U}) == nullptr);

    std::vector<std::uint8_t> tampered = blob.value();
    tampered.back() ^= 0xFFU;
    CHECK_FALSE(ShaderPack::deserialize(tampered).ok());

    std::vector<std::uint8_t> truncated(blob.value().begin(), blob.value().begin() + 10);
    CHECK_FALSE(ShaderPack::deserialize(truncated).ok());

    const std::vector<std::uint8_t> bad_ver = build_slsp_with_payload(99U, 0U, {});
    CHECK_FALSE(ShaderPack::deserialize(bad_ver).ok());

    const std::vector<std::uint8_t> trailing = build_slsp_with_payload(1U, 0U, {0x01U});
    CHECK_FALSE(ShaderPack::deserialize(trailing).ok());

    ShaderPack single;
    REQUIRE(single.add_entry(entry.value()).ok());
    const auto single_blob = single.serialize();
    REQUIRE(single_blob.ok());
    std::vector<std::uint8_t> dup_payload(single_blob.value().begin() + 44,
                                          single_blob.value().end());
    const std::vector<std::uint8_t> entry_bytes = dup_payload;
    dup_payload.insert(dup_payload.end(), entry_bytes.begin(), entry_bytes.end());
    const std::vector<std::uint8_t> dup_blob = build_slsp_with_payload(1U, 2U, dup_payload);
    CHECK_FALSE(ShaderPack::deserialize(dup_blob).ok());

    ScopedTempFile tmp{make_unique_temp_pack_path()};
    REQUIRE(pack.save_file(tmp.path).ok());
    const auto loaded = ShaderPack::load_file(tmp.path);
    REQUIRE(loaded.ok());
    CHECK(loaded.value().stats().entry_count == 2U);

    CHECK_FALSE(ShaderPack::load_file(tmp.path.string() + ".does_not_exist").ok());

    pack.clear();
    CHECK(pack.stats().entry_count == 0U);
}

}
