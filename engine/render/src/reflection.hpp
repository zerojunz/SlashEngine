// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "mesh_shading.hpp"
#include "sky_shading.hpp"

#include "slash/render/mesh.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace slash::render::detail {

[[nodiscard]] std::vector<MeshProbeUniforms> probe_uniforms(const Reflections3D& reflections);
[[nodiscard]] Float4 reflections_uniform(const Reflections3D& reflections);

[[nodiscard]] std::uint32_t probe_levels(std::uint32_t size);

template <typename AtlasCubes>
[[nodiscard]] Result<void> check_reflections(const Scene3D& scene, const AtlasCubes& atlas_cubes);

struct ProbeLight {
    Float4 reflection{};
    Float4 ambient{};
};
[[nodiscard]] ProbeLight reflect_probes(std::span<const MeshProbeUniforms> probes,
                                        std::span<const CubeImage> cubes, float exposure,
                                        const Float3& world, const Float3& normal,
                                        const Float3& view, float roughness, std::uint32_t layers);

template <typename AtlasCubes>
Result<void> check_reflections(const Scene3D& scene, const AtlasCubes& atlas_cubes) {
    const Reflections3D& reflections = scene.reflections;
    if (!reflections.probes.empty()) {
        const std::uint32_t cubes = atlas_cubes(reflections.atlas);
        if (cubes == 0) {
            return make_error(ErrorCode::InvalidArgument,
                              "the reflections' atlas is not a texture made with cubes");
        }
        if (reflections.probes.size() > kMaxReflectionCubes) {
            return make_error(ErrorCode::InvalidArgument,
                              "a frame has at most 42 reflection probes");
        }
        for (const ReflectionProbe3D& probe : reflections.probes) {
            if (probe.cube >= cubes) {
                return make_error(ErrorCode::InvalidArgument,
                                  "a reflection probe's cube is past its atlas's");
            }
        }
    }
    if (scene.capture) {
        const std::uint32_t cubes = atlas_cubes(scene.capture->atlas);
        if (cubes == 0) {
            return make_error(ErrorCode::InvalidArgument,
                              "a capture's atlas is not a texture made with cubes");
        }
        if (scene.capture->cube >= cubes || scene.capture->face >= kCubeFaces) {
            return make_error(ErrorCode::InvalidArgument,
                              "a capture's cube or face is past its atlas's");
        }
    }
    return {};
}

}
