// Making a model game-ready (cleanup.hpp): turning, scaling and moving it by its root, then
// taking the light out of its textures, simplifying and unwrapping its surfaces, and making what
// it collides as.

#include "slash/scene3d/cleanup.hpp"

#include "model_internal.hpp"

#include "slash/scene3d/collision.hpp"
#include "slash/scene3d/lightmap.hpp"
#include "slash/scene3d/skeleton.hpp"
#include "slash/world/tree3d.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <meshoptimizer.h>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace slash::scene3d {

namespace {

// sin and cos of 45 degrees: a quarter turn's quaternion.
constexpr float kHalfTurn = 0.70710678F;
// How many times the simplifier is asked again, aiming lower, when the surfaces' shares don't
// add up to the budget.
constexpr int kSimplifyTries = 4;
// The paint stacks' texture size (R56): replace_uvs scales its atlas to about this many texels
// square, so a painted texture of that size gets about one texel for each texel the atlas has.
constexpr float kPaintTexels = 512.0F;
// The share of an atlas its charts fill once xatlas has packed them with padding and block
// alignment; the texel size is worked out so the atlas comes out near kPaintTexels square.
constexpr float kPackingShare = 0.6F;
// The texel sizes replace_uvs asks xatlas for, in meters: the lightmap's 0.2 m at the coarsest
// (a very large model), and 0.5 mm at the finest (a tiny one).
constexpr float kLargestTexel = 0.2F;
constexpr float kSmallestTexel = 0.0005F;

// The turn that takes an axis to +y.
Result<Quat> up_turn(std::string_view up) {
    if (up.empty() || up == "y") {
        return Quat{};
    }
    if (up == "z") {
        return Quat{-kHalfTurn, 0.0F, 0.0F, kHalfTurn};
    }
    if (up == "-z") {
        return Quat{kHalfTurn, 0.0F, 0.0F, kHalfTurn};
    }
    if (up == "x") {
        return Quat{0.0F, 0.0F, kHalfTurn, kHalfTurn};
    }
    if (up == "-x") {
        return Quat{0.0F, 0.0F, -kHalfTurn, kHalfTurn};
    }
    if (up == "-y") {
        return Quat{1.0F, 0.0F, 0.0F, 0.0F};
    }
    return make_error(ErrorCode::InvalidArgument,
                      std::string(R"(up is "y", "-y", "x", "-x", "z" or "-z", not ")") +
                          std::string(up) + "\"");
}

// Puts the whole model through a turn, then a uniform scale, then a move, by its root: the nodes
// without a parent and the parts where they are.
void transform_root(Model& model, const Quat& turn, float scale, Vec3 move) {
    const world::Affine3D basis = world::rotation_basis(turn);
    world::Affine3D whole = basis;
    whole.x = whole.x * scale;
    whole.y = whole.y * scale;
    whole.z = whole.z * scale;
    whole.origin = move;
    for (ModelNode& node : model.nodes) {
        if (node.parent >= 0 && static_cast<std::size_t>(node.parent) < model.nodes.size()) {
            continue;
        }
        node.position = move + (basis.basis(node.position) * scale);
        node.rotation = multiply(turn, node.rotation);
        node.scale = node.scale * scale;
    }
    for (ModelPart& part : model.parts) {
        part.transform = whole * part.transform;
    }
    for (ModelCollision& collision : model.collision) {
        for (Vec3& point : collision.points) {
            point = whole.apply(point);
        }
    }
}

// A surface's per-vertex lists (skin weights and blend shapes' offsets) taken from the vertices
// sources names, one for each vertex it now has.
void follow_vertices(ModelSurface& surface, const std::vector<std::uint32_t>& sources) {
    const auto pick = [&sources](auto& list) {
        if (list.empty()) {
            return;
        }
        std::remove_reference_t<decltype(list)> picked;
        picked.reserve(sources.size());
        for (const std::uint32_t source : sources) {
            picked.push_back(list[source]);
        }
        list = std::move(picked);
    };
    pick(surface.weights);
    for (SurfaceBlendShape& shape : surface.blend_shapes) {
        pick(shape.positions);
        pick(shape.normals);
        pick(shape.tangents);
    }
}

// The surface with only the vertices its triangles use, in the order they first use them.
void compact(ModelSurface& surface) {
    std::vector<std::uint32_t> remap(surface.vertices.size(), UINT32_MAX);
    std::vector<render::Vertex3D> kept;
    std::vector<std::uint32_t> sources;
    for (std::uint32_t& index : surface.indices) {
        if (remap[index] == UINT32_MAX) {
            remap[index] = static_cast<std::uint32_t>(kept.size());
            kept.push_back(surface.vertices[index]);
            sources.push_back(index);
        }
        index = remap[index];
    }
    surface.vertices = std::move(kept);
    follow_vertices(surface, sources);
}

// Each mesh's triangles times the parts that draw it.
std::size_t drawn_triangles(const Model& model) {
    std::size_t total = 0;
    for (const ModelPart& part : model.parts) {
        if (part.mesh >= model.meshes.size()) {
            continue;
        }
        for (const ModelSurface& surface : model.meshes[part.mesh].surfaces) {
            total += surface.indices.size() / 3;
        }
    }
    return total;
}

// Simplifies every surface to its share of the budget, from the surfaces as they were.
Result<void> simplify(Model& model, std::size_t budget) {
    const std::size_t before = drawn_triangles(model);
    if (before <= budget) {
        return {};
    }
    const std::vector<ModelMesh> original = model.meshes;
    double share = static_cast<double>(budget) / static_cast<double>(before);
    std::size_t reached = before;
    for (int attempt = 0; attempt < kSimplifyTries && reached > budget; ++attempt) {
        for (std::size_t m = 0; m < original.size(); ++m) {
            for (std::size_t s = 0; s < original[m].surfaces.size(); ++s) {
                const ModelSurface& from = original[m].surfaces[s];
                ModelSurface& into = model.meshes[m].surfaces[s];
                const std::size_t triangles = from.indices.size() / 3;
                if (triangles == 0) {
                    continue;
                }
                const auto target = std::max<std::size_t>(
                    1, static_cast<std::size_t>(static_cast<double>(triangles) * share));
                std::vector<std::uint32_t> indices(from.indices.size());
                const std::size_t count =
                    meshopt_simplify(indices.data(), from.indices.data(), from.indices.size(),
                                     from.vertices.front().position.data(), from.vertices.size(),
                                     sizeof(render::Vertex3D), target * 3, 1.0F, 0, nullptr);
                indices.resize(count);
                into = from;
                into.indices = std::move(indices);
                compact(into);
            }
        }
        reached = drawn_triangles(model);
        if (reached > budget) {
            share *= static_cast<double>(budget) / static_cast<double>(reached);
        }
    }
    if (reached > budget) {
        model.meshes = original;
        return make_error(ErrorCode::InvalidArgument,
                          "the simplifier gets it down to " + std::to_string(reached) +
                              " triangles, not " + std::to_string(budget));
    }
    for (ModelMesh& mesh : model.meshes) {
        for (ModelSurface& surface : mesh.surfaces) {
            generate_lods(surface);
        }
    }
    return {};
}

bool has_uvs(const ModelSurface& surface) {
    return std::ranges::any_of(surface.vertices, [&](const render::Vertex3D& vertex) {
        return vertex.uv != surface.vertices.front().uv;
    });
}

// Gives every surface of every mesh new texture coordinates from one unwrap of the whole model,
// so all of them share one atlas at one texel scale. Positions are read where the model's parts
// put them (as mesh_map_mesh merges them), while the vertices stay in their mesh's space. A mesh
// is unwrapped where its first part puts it, one drawn by no part in its own space; copies of a
// mesh drawn by several parts share its texels, and are counted in report.shared.
void unwrap_shared(Model& model, CleanupReport& report) {
    struct Placed {
        std::size_t mesh = 0;
        std::size_t surface = 0;
        std::uint32_t first = 0; // its first vertex in the joint list
    };
    std::vector<Placed> placed;
    std::vector<render::Vertex3D> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<std::uint32_t> owner; // each joint vertex's index into placed
    for (std::size_t m = 0; m < model.meshes.size(); ++m) {
        const ModelPart* first_part = nullptr;
        std::size_t parts = 0;
        for (const ModelPart& part : model.parts) {
            if (part.mesh != m) {
                continue;
            }
            if (parts == 0) {
                first_part = &part;
            }
            ++parts;
        }
        if (parts > 1) {
            ++report.shared;
        }
        const world::Affine3D inverse =
            first_part != nullptr ? first_part->transform.inverse() : world::Affine3D{};
        for (std::size_t s = 0; s < model.meshes[m].surfaces.size(); ++s) {
            const ModelSurface& surface = model.meshes[m].surfaces[s];
            if (surface.indices.size() < 3) {
                continue;
            }
            const auto first = static_cast<std::uint32_t>(vertices.size());
            for (render::Vertex3D vertex : surface.vertices) {
                if (first_part != nullptr) {
                    const auto [position, normal] =
                        place_point(vertex, first_part->transform, inverse);
                    vertex.position = {static_cast<float>(position.x),
                                       static_cast<float>(position.y),
                                       static_cast<float>(position.z)};
                    vertex.normal = {static_cast<float>(normal.x), static_cast<float>(normal.y),
                                     static_cast<float>(normal.z)};
                }
                vertices.push_back(vertex);
                owner.push_back(static_cast<std::uint32_t>(placed.size()));
            }
            for (const std::uint32_t index : surface.indices) {
                indices.push_back(first + index);
            }
            placed.push_back({.mesh = m, .surface = s, .first = first});
        }
    }
    if (placed.empty()) {
        return;
    }
    // The texel size that makes the atlas about kPaintTexels square: the model's whole placed
    // surface, over the texels a paint texture has to give it.
    double area = 0.0;
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
        const auto& a = vertices[indices[i]].position;
        const auto& b = vertices[indices[i + 1]].position;
        const auto& c = vertices[indices[i + 2]].position;
        const double e1[3] = {static_cast<double>(b[0]) - a[0], static_cast<double>(b[1]) - a[1],
                              static_cast<double>(b[2]) - a[2]};
        const double e2[3] = {static_cast<double>(c[0]) - a[0], static_cast<double>(c[1]) - a[1],
                              static_cast<double>(c[2]) - a[2]};
        const double x = (e1[1] * e2[2]) - (e1[2] * e2[1]);
        const double y = (e1[2] * e2[0]) - (e1[0] * e2[2]);
        const double z = (e1[0] * e2[1]) - (e1[1] * e2[0]);
        area += 0.5 * std::sqrt((x * x) + (y * y) + (z * z));
    }
    const auto texel = static_cast<float>(
        std::sqrt(area / (static_cast<double>(kPaintTexels) * kPaintTexels * kPackingShare)));
    auto unwrap =
        unwrap_lightmap(vertices, indices, std::clamp(texel, kSmallestTexel, kLargestTexel));
    if (!unwrap) {
        return; // nothing of any area to map
    }
    const LightmapUnwrap& out = unwrap.value();
    // Which surface each unwrapped triangle belongs to, by the source vertex of its first
    // corner (no triangle mixes surfaces, whose vertices are apart), whatever order the
    // triangles come in.
    struct Rebuilt {
        std::vector<render::Vertex3D> vertices;
        std::vector<std::uint32_t> sources;
        std::vector<std::uint32_t> indices;
    };
    std::vector<Rebuilt> rebuilt(placed.size());
    std::vector<std::uint32_t> remap(out.xref.size(), UINT32_MAX);
    for (std::size_t i = 0; i + 2 < out.indices.size(); i += 3) {
        const std::uint32_t who = owner[out.xref[out.indices[i]]];
        Rebuilt& into = rebuilt[who];
        const ModelSurface& surface = model.meshes[placed[who].mesh].surfaces[placed[who].surface];
        for (std::size_t k = 0; k < 3; ++k) {
            const std::uint32_t corner = out.indices[i + k];
            if (remap[corner] == UINT32_MAX) {
                const std::uint32_t source = out.xref[corner] - placed[who].first;
                render::Vertex3D vertex = surface.vertices[source];
                vertex.uv = out.uv2[corner];
                vertex.uv2 = out.uv2[corner];
                remap[corner] = static_cast<std::uint32_t>(into.vertices.size());
                into.vertices.push_back(vertex);
                into.sources.push_back(source);
            }
            into.indices.push_back(remap[corner]);
        }
    }
    for (std::size_t i = 0; i < placed.size(); ++i) {
        if (rebuilt[i].indices.empty()) {
            continue; // every triangle without area: left as it was
        }
        ModelSurface& surface = model.meshes[placed[i].mesh].surfaces[placed[i].surface];
        // The tangents the vertices had were made for the old coordinates, which xatlas has
        // turned and joined, so MikkTSpace makes them again from the new ones. It takes
        // counter-clockwise triangles where the model's are clockwise, and may split vertices;
        // origins says which of the rebuilt vertices each came from.
        Triangles triangles;
        triangles.vertices = std::move(rebuilt[i].vertices);
        triangles.indices = std::move(rebuilt[i].indices);
        triangles.origins.resize(triangles.vertices.size());
        for (std::size_t v = 0; v < triangles.origins.size(); ++v) {
            triangles.origins[v] = static_cast<std::uint32_t>(v);
        }
        for (std::size_t k = 0; k + 2 < triangles.indices.size(); k += 3) {
            std::swap(triangles.indices[k + 1], triangles.indices[k + 2]);
        }
        generate_tangents(triangles);
        for (std::size_t k = 0; k + 2 < triangles.indices.size(); k += 3) {
            std::swap(triangles.indices[k + 1], triangles.indices[k + 2]);
        }
        std::vector<std::uint32_t> sources;
        sources.reserve(triangles.origins.size());
        for (const std::uint32_t origin : triangles.origins) {
            sources.push_back(rebuilt[i].sources[origin]);
        }
        surface.vertices = std::move(triangles.vertices);
        follow_vertices(surface, sources);
        surface.indices = std::move(triangles.indices);
        generate_lods(surface);
        ++report.unwrapped;
    }
}

} // namespace

Result<CleanupReport> cleanup_model(Model& model, const CleanupOptions& options) {
    if (!model.skins.empty() || !model.animations.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          std::string("cleanup takes models without skins and animations for "
                                      "now, and this one has ") +
                              (model.skins.empty() ? "animations" : "a skin"));
    }
    CleanupReport report;
    report.triangles_before = drawn_triangles(model);
    report.bounds_before = bounds(model);

    auto turn = up_turn(options.up);
    if (!turn) {
        return turn.error();
    }
    if (turn.value() != Quat{}) {
        transform_root(model, turn.value(), 1.0F, {});
    }
    // The light comes out of its textures while it has all its detail to shade them with.
    if (options.delight > 0.0F) {
        auto delit = delight_textures(model, options.read, options.delight);
        if (!delit) {
            return delit.error();
        }
        report.delit = delit.value().textures;
        report.light = delit.value().light;
    }
    // Simplified before it is measured, since simplifying moves its bounds a little.
    if (options.triangles > 0) {
        if (auto simplified = simplify(model, options.triangles); !simplified) {
            return simplified.error();
        }
    }
    if (options.height > 0.0F) {
        const Bounds now = bounds(model);
        const float tall = now.max.y - now.min.y;
        if (tall <= 0.0F) {
            return make_error(ErrorCode::InvalidArgument,
                              "the model is flat along y, so it has no height to scale");
        }
        transform_root(model, {}, options.height / tall, {});
    } else if (options.scale > 0.0F && options.scale != 1.0F) {
        transform_root(model, {}, options.scale, {});
    }
    if (options.pivot) {
        const Bounds now = bounds(model);
        const Vec3 size = now.max - now.min;
        const Vec3 origin = {now.min.x + (size.x * options.pivot->x),
                             now.min.y + (size.y * options.pivot->y),
                             now.min.z + (size.z * options.pivot->z)};
        transform_root(model, {}, 1.0F, Vec3{} - origin);
    }
    if (options.replace_uvs) {
        unwrap_shared(model, report);
    } else if (options.uvs) {
        for (ModelMesh& mesh : model.meshes) {
            for (ModelSurface& surface : mesh.surfaces) {
                if (surface.indices.size() < 3 || has_uvs(surface)) {
                    continue;
                }
                auto unwrap = unwrap_lightmap(surface.vertices, surface.indices);
                if (!unwrap) {
                    continue; // nothing of any area to map
                }
                std::vector<render::Vertex3D> vertices;
                vertices.reserve(unwrap.value().xref.size());
                std::vector<std::uint32_t> sources;
                for (std::size_t i = 0; i < unwrap.value().xref.size(); ++i) {
                    render::Vertex3D vertex = surface.vertices[unwrap.value().xref[i]];
                    vertex.uv = unwrap.value().uv2[i];
                    vertex.uv2 = unwrap.value().uv2[i];
                    vertices.push_back(vertex);
                    sources.push_back(unwrap.value().xref[i]);
                }
                surface.vertices = std::move(vertices);
                follow_vertices(surface, sources);
                surface.indices = std::move(unwrap.value().indices);
                generate_lods(surface);
                ++report.unwrapped;
            }
        }
    }
    if (!options.collision.empty()) {
        DecomposeOptions decompose;
        if (options.max_hulls > 0) {
            decompose.max_hulls = options.max_hulls;
        }
        auto made = generate_collision(model, options.collision, decompose);
        if (!made) {
            return made.error();
        }
        report.collision = made.value();
    }
    report.triangles = drawn_triangles(model);
    return report;
}

} // namespace slash::scene3d
