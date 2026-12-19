// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "mesh_shading.hpp"

#include "slash/core/result.hpp"
#include "slash/render/device.hpp"
#include "slash/render/mesh.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace slash::render::detail {

inline constexpr std::uint32_t kDecalAtlasLevels = 5;
inline constexpr std::uint32_t kDecalAtlasBorder = 1U << kDecalAtlasLevels;
inline constexpr std::uint32_t kMaxStorageBytes = 1U << 27U;
inline constexpr std::size_t kMaxDecalAtlasTexels = kMaxStorageBytes / 4;

[[nodiscard]] std::vector<std::shared_ptr<const Image>> decal_images(const Decals3D& decals);
[[nodiscard]] std::vector<std::shared_ptr<const Image>> decal_images(const Scene3D& scene);

struct DecalAtlasLayout {
    std::uint32_t width = kDecalAtlasBorder;
    std::uint32_t height = kDecalAtlasBorder;
    std::vector<std::array<std::uint32_t, 2>> places;
};
[[nodiscard]] DecalAtlasLayout
layout_decal_atlas(const std::vector<std::array<std::uint32_t, 2>>& sizes);
[[nodiscard]] std::size_t decal_atlas_texels(std::uint32_t width, std::uint32_t height);

struct DecalAtlas {
    std::uint32_t width = kDecalAtlasBorder;
    std::uint32_t height = kDecalAtlasBorder;
    std::vector<std::uint32_t> texels;
    std::vector<std::shared_ptr<const Image>> images;
    std::vector<Float4> rects;
    std::uint64_t generation = 0;

    [[nodiscard]] Float4 rect(const std::shared_ptr<const Image>& image) const;
};
[[nodiscard]] DecalAtlas pack_decal_atlas(const Decals3D& decals);

class DecalAtlasCache {
public:
    bool update(const Decals3D& decals);
    bool update(const Scene3D& scene);
    [[nodiscard]] const DecalAtlas& atlas() const { return atlas_; }

private:
    bool update(std::vector<std::shared_ptr<const Image>> images);

    DecalAtlas atlas_;
    std::uint64_t packed_ = 0;
};

struct PlacedDecals {
    std::vector<MeshDecalUniforms> uniforms;
    std::vector<Mat4> boxes;
};
[[nodiscard]] PlacedDecals place_decals(const Scene3D& scene, const DecalAtlas& atlas);

[[nodiscard]] std::optional<MeshDecalUniforms> projector_record(const Light3D& light,
                                                                const DecalAtlas& atlas);

[[nodiscard]] Float3 projector_light(const MeshSceneUniforms& scene, const MeshMaps& maps,
                                     std::uint32_t projector, bool spot, const Float3& world);

void set_cluster_uniforms(MeshSceneUniforms& uniforms, const LightClusters& clusters,
                          const DecalAtlas* atlas, DecalFilter filter);

struct DecalSurface {
    Float3 base{};
    Float3 normal{};
    float ao = 1.0F;
    float roughness = 0.0F;
    float metallic = 0.0F;
    Float3 emitted{};
};
void apply_decals(const MeshSceneUniforms& scene, const MeshMaps& maps, const MeshPixel& pixel,
                  std::uint32_t layers, const Float3& geometry, DecalSurface& surface);

}
