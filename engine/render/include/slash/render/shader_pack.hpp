#pragma once

#include "slash/core/result.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::render {

enum class ShaderBytecodeFormat : std::uint8_t { SpirV = 0U, Msl = 1U, Dxil = 2U, Wgsl = 3U };

enum class ShaderPackStage : std::uint8_t {
    Vertex = 0U,
    Fragment = 1U,
    Compute = 2U,
    Mesh = 3U,
    RayGen = 4U
};

struct ShaderPackKey {
    std::string shader_name;
    ShaderPackStage stage = ShaderPackStage::Fragment;
    ShaderBytecodeFormat format = ShaderBytecodeFormat::Dxil;
    std::uint64_t variant_hash = 0U;

    bool operator==(const ShaderPackKey&) const = default;
    auto operator<=>(const ShaderPackKey&) const = default;
};

struct ShaderPackEntry {
    ShaderPackKey key{}; // NOLINT(readability-redundant-member-init)
    std::string shader_model;
    std::string entry_point = "main";
    std::string sha256;
    std::vector<std::uint8_t> bytecode;
};

struct ShaderPackStats {
    std::size_t entry_count = 0U;
    std::size_t total_bytecode_bytes = 0U;
    std::uint32_t format_version = 1U;
};

class ShaderPack {
public:
    static constexpr std::uint32_t kFormatVersion = 1U;

    void clear() noexcept;
    Result<void> add_entry(ShaderPackEntry entry);
    [[nodiscard]] const ShaderPackEntry* find(const ShaderPackKey& key) const noexcept;
    [[nodiscard]] ShaderPackStats stats() const noexcept;

    [[nodiscard]] Result<std::vector<std::uint8_t>> serialize() const;
    [[nodiscard]] static Result<ShaderPack> deserialize(std::span<const std::uint8_t> bytes);

    [[nodiscard]] Result<void> save_file(const std::filesystem::path& path) const;
    [[nodiscard]] static Result<ShaderPack> load_file(const std::filesystem::path& path);

    [[nodiscard]] static Result<ShaderPackEntry>
    package_dxc_sm6_entry(std::string shader_name, ShaderPackStage stage,
                          std::uint64_t variant_hash, std::string shader_model,
                          std::string entry_point, std::vector<std::uint8_t> dxil_bytecode);

private:
    std::map<ShaderPackKey, ShaderPackEntry> entries_;
};

}
