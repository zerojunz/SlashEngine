#pragma once

// Pipeline warm-up, as Unreal's PSO caches: a GPU device makes a pipeline the first time a frame
// needs one, which can stall that frame. A device lists the pipelines it made (pipelines), a run
// saves them to a .warmup.json file, and the next run makes them ahead with warm_up, before its
// first frame, or as soon as a game's shader they draw with is made.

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

// One pipeline a device makes on demand. pass names what it draws: "canvas" (2D, kind "sprite" or
// "material"), "mesh" (a material's meshes), "normal" (the prepass's normals, for SSAO and SSR) or
// "motion" (the prepass's normals and motion vectors, for TAA). target is the color target's
// format for canvas and mesh ("rgba8", "bgra8", "rgba16f", "rgb10a2", "rgba8_srgb" or
// "bgra8_srgb"); shader is a game's shader's shader_hash, or "" for the engine's own.
struct PipelineKey {
    // NOLINTBEGIN(readability-redundant-member-init): designated initializers may leave them out
    std::string pass{};
    std::string target{};
    std::string shader{};
    std::string kind{}; // canvas: "sprite" or "material"
    // NOLINTEND(readability-redundant-member-init)
    CullMode cull = CullMode::Back; // mesh, normal and motion
    BlendMode blend = BlendMode::Mix;
    bool blended = false;   // mesh: an Alpha material's, which blends and writes no depth
    bool clustered = false; // mesh: lit by the clustered renderer's clusters

    friend bool operator==(const PipelineKey&, const PipelineKey&) = default;
};

// What warm_up did: pipelines it made, ones already made, ones waiting for a game's shader that
// isn't made yet (they are made when it is), and ones it couldn't make.
struct WarmUp {
    std::uint32_t made = 0;
    std::uint32_t ready = 0;
    std::uint32_t waiting = 0;
    std::uint32_t failed = 0;

    friend bool operator==(const WarmUp&, const WarmUp&) = default;
};

// A compiled game shader's name in pipeline keys: 16 hex digits hashing its type and SPIR-V, the
// same on every platform and in every run.
[[nodiscard]] std::string shader_hash(const CompiledShader& shader);

// "back", "front" or "disabled".
[[nodiscard]] std::string_view cull_mode_name(CullMode mode);
[[nodiscard]] std::optional<CullMode> parse_cull_mode(std::string_view name);

// A .warmup.json document: {"format": 1, "pipelines": [...]}, each key with only its fields
// that differ from PipelineKey's defaults.
[[nodiscard]] json::Value pipelines_document(std::span<const PipelineKey> keys);
// The keys of a .warmup.json document; fails, at its JSON pointer, on an unknown pass, field
// or name.
[[nodiscard]] Result<std::vector<PipelineKey>> parse_pipelines(const json::Value& document);
// keys with each of more that it lacks added after them, in order.
[[nodiscard]] std::vector<PipelineKey> merge_pipelines(std::vector<PipelineKey> keys,
                                                       std::span<const PipelineKey> more);

} // namespace slash::render
