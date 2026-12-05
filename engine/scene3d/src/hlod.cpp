#include "slash/scene3d/hlod.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace slash::scene3d {
namespace {

real_t dot(Vec3 a, Vec3 b) {
    return (a.x * b.x) + (a.y * b.y) + (a.z * b.z);
}

Vec3 cross(Vec3 a, Vec3 b) {
    return {(a.y * b.z) - (a.z * b.y), (a.z * b.x) - (a.x * b.z), (a.x * b.y) - (a.y * b.x)};
}

Vec3 normalized(Vec3 v) {
    const real_t length = std::sqrt(dot(v, v));
    return length > 0 ? v * (1 / length) : v;
}

Vec3 vec(const std::array<float, 3>& v) {
    return {v[0], v[1], v[2]};
}

std::array<float, 3> floats(Vec3 v) {
    return {static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)};
}

// The triangles a surface goes in with: the finest of its LODs with at most detail times its
// own, else its coarsest.
const std::vector<std::uint32_t>& pick_indices(const ModelSurface& surface, float detail) {
    const std::size_t triangles = surface.indices.size() / 3;
    const auto most = static_cast<std::size_t>(
        std::floor(static_cast<double>(detail) * static_cast<double>(triangles)));
    if (triangles <= most || surface.lods.empty()) {
        return surface.indices;
    }
    for (const SurfaceLod& lod : surface.lods) {
        if (lod.indices.size() / 3 <= most) {
            return lod.indices;
        }
    }
    return surface.lods.back().indices;
}

// Merges models' images and materials, each once.
class Materials {
public:
    explicit Materials(Model& into) : into_(into) {}

    // The merged index of a source's material, or -1 for the default one.
    int add(const Model& model, int material) {
        if (material < 0 || static_cast<std::size_t>(material) >= model.materials.size()) {
            return -1;
        }
        ModelMaterial merged = model.materials[static_cast<std::size_t>(material)];
        for (int* image : {&merged.albedo_image, &merged.metallic_image, &merged.roughness_image,
                           &merged.normal_image, &merged.emission_image}) {
            *image = add_image(model, *image);
        }
        for (std::size_t i = 0; i < into_.materials.size(); ++i) {
            if (same(into_.materials[i], merged)) {
                return static_cast<int>(i);
            }
        }
        into_.materials.push_back(std::move(merged));
        return static_cast<int>(into_.materials.size() - 1);
    }

private:
    static bool same(const ModelMaterial& a, const ModelMaterial& b) {
        return a.name == b.name && a.standard == b.standard && a.albedo_image == b.albedo_image &&
               a.metallic_image == b.metallic_image && a.roughness_image == b.roughness_image &&
               a.normal_image == b.normal_image && a.emission_image == b.emission_image;
    }

    int add_image(const Model& model, int image) {
        if (image < 0 || static_cast<std::size_t>(image) >= model.images.size()) {
            return -1;
        }
        const ModelImage& source = model.images[static_cast<std::size_t>(image)];
        // A file once for every model; an image inside a model once for that model.
        const std::pair<const Model*, std::string> key{source.path.empty() ? &model : nullptr,
                                                       source.path.empty() ? std::to_string(image)
                                                                           : source.path};
        if (const auto found = images_.find(key); found != images_.end()) {
            return found->second;
        }
        into_.images.push_back(source);
        const int index = static_cast<int>(into_.images.size() - 1);
        images_.emplace(key, index);
        return index;
    }

    Model& into_;
    std::map<std::pair<const Model*, std::string>, int> images_;
};

} // namespace

Result<Hlod> build_hlod(std::span<const HlodSource> sources, float detail) {
    if (std::isnan(detail) || detail < 0.0F || detail > 1.0F) {
        return make_error(ErrorCode::InvalidArgument, "detail must be from 0 to 1");
    }
    Hlod hlod;
    Materials materials(hlod.model);
    // The merged surfaces by material, in world space for now.
    std::map<int, ModelSurface> surfaces;
    // Their corners' positions in the world, which floats would round far from the origin.
    std::map<int, std::vector<Vec3>> positions;
    constexpr real_t kHuge = std::numeric_limits<real_t>::max();
    Bounds box{{kHuge, kHuge, kHuge}, {-kHuge, -kHuge, -kHuge}};
    for (const HlodSource& source : sources) {
        if (source.model == nullptr) {
            continue;
        }
        const Model& model = *source.model;
        for (const ModelPart& part : model.parts) {
            if (part.skin >= 0 || part.mesh >= model.meshes.size()) {
                continue;
            }
            const world::Affine3D place = source.place * part.transform;
            const bool mirrored = dot(cross(place.x, place.y), place.z) < 0;
            // Normals turn by the inverse transpose of the basis.
            const world::Affine3D inverse = place.inverse();
            for (const ModelSurface& surface : model.meshes[part.mesh].surfaces) {
                // The bounds hold the full surface, not the coarse one: a simplified surface's
                // corners shift with rounding, and the group is as big as its finest look.
                for (const render::Vertex3D& vertex : surface.vertices) {
                    const Vec3 position = place.apply(vec(vertex.position));
                    box.min = {std::min(box.min.x, position.x), std::min(box.min.y, position.y),
                               std::min(box.min.z, position.z)};
                    box.max = {std::max(box.max.x, position.x), std::max(box.max.y, position.y),
                               std::max(box.max.z, position.z)};
                }
                const std::vector<std::uint32_t>& indices = pick_indices(surface, detail);
                hlod.source_triangles += surface.indices.size() / 3;
                const int material = materials.add(model, surface.material);
                ModelSurface& merged = surfaces[material];
                std::vector<Vec3>& placed = positions[material];
                std::vector<std::uint32_t> remap(surface.vertices.size(),
                                                 std::numeric_limits<std::uint32_t>::max());
                for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
                    std::array<std::uint32_t, 3> corners{indices[i], indices[i + 1],
                                                         indices[i + 2]};
                    if (mirrored) {
                        std::swap(corners[1], corners[2]);
                    }
                    for (const std::uint32_t corner : corners) {
                        if (corner >= surface.vertices.size()) {
                            return make_error(ErrorCode::InvalidArgument,
                                              "a surface's index is past its vertices");
                        }
                        if (remap[corner] == std::numeric_limits<std::uint32_t>::max()) {
                            render::Vertex3D vertex = surface.vertices[corner];
                            placed.push_back(place.apply(vec(vertex.position)));
                            const Vec3 normal = vec(vertex.normal);
                            vertex.normal =
                                floats(normalized({dot(inverse.x, normal), dot(inverse.y, normal),
                                                   dot(inverse.z, normal)}));
                            const Vec3 tangent = normalized(place.basis(
                                {vertex.tangent[0], vertex.tangent[1], vertex.tangent[2]}));
                            vertex.tangent = {static_cast<float>(tangent.x),
                                              static_cast<float>(tangent.y),
                                              static_cast<float>(tangent.z),
                                              mirrored ? -vertex.tangent[3] : vertex.tangent[3]};
                            remap[corner] = static_cast<std::uint32_t>(merged.vertices.size());
                            merged.vertices.push_back(vertex);
                        }
                        merged.indices.push_back(remap[corner]);
                    }
                }
                if (merged.vertices.size() > render::kMaxMeshVertices ||
                    merged.indices.size() > render::kMaxMeshIndices) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "the merged surfaces have more corners than a mesh may");
                }
            }
        }
    }
    if (surfaces.empty()) {
        return make_error(ErrorCode::InvalidArgument, "the sources have no triangles to merge");
    }
    hlod.bounds = box;
    hlod.center = (box.min + box.max) * real_t{0.5};
    ModelMesh mesh;
    mesh.name = "hlod";
    for (auto& [material, surface] : surfaces) {
        surface.material = material;
        const std::vector<Vec3>& placed = positions[material];
        for (std::size_t i = 0; i < surface.vertices.size(); ++i) {
            surface.vertices[i].position = floats(placed[i] - hlod.center);
        }
        hlod.triangles += surface.indices.size() / 3;
        mesh.surfaces.push_back(std::move(surface));
    }
    hlod.model.meshes.push_back(std::move(mesh));
    ModelPart part;
    part.node = "hlod";
    hlod.model.parts.push_back(std::move(part));
    return hlod;
}

} // namespace slash::scene3d
