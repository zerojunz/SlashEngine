#pragma once


#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/render/material.hpp"
#include "slash/render/mesh.hpp"
#include "slash/render/shader.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::render {

struct PipelineKey {
    // NOLINTBEGIN(readability-redundant-member-init): designated initializers may leave them out
    std::string pass{};
    std::string target{};
    std::string shader{};
    std::string kind{};
    // NOLINTEND(readability-redundant-member-init)
    CullMode cull = CullMode::Back;
    BlendMode blend = BlendMode::Mix;
    bool blended = false;
    bool clustered = false;

    friend bool operator==(const PipelineKey&, const PipelineKey&) = default;
};

struct WarmUp {
    std::uint32_t made = 0;
    std::uint32_t ready = 0;
    std::uint32_t waiting = 0;
    std::uint32_t failed = 0;

    friend bool operator==(const WarmUp&, const WarmUp&) = default;
};

[[nodiscard]] std::string shader_hash(const CompiledShader& shader);

[[nodiscard]] std::string_view cull_mode_name(CullMode mode);
[[nodiscard]] std::optional<CullMode> parse_cull_mode(std::string_view name);

[[nodiscard]] json::Value pipelines_document(std::span<const PipelineKey> keys);
[[nodiscard]] Result<std::vector<PipelineKey>> parse_pipelines(const json::Value& document);
[[nodiscard]] std::vector<PipelineKey> merge_pipelines(std::vector<PipelineKey> keys,
                                                       std::span<const PipelineKey> more);

}
