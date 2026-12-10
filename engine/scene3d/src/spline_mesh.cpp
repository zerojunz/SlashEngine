#include "slash/scene3d/spline_mesh.hpp"

#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/world/tree3d.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace slash::scene3d {

namespace {

using Float3 = std::array<float, 3>;

Vec3 vec(Float3 v) {
    return {static_cast<real_t>(v[0]), static_cast<real_t>(v[1]), static_cast<real_t>(v[2])};
}

Float3 floats(Vec3 v) {
    return {static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)};
}

Vec3 normalized(Vec3 v) {
    const real_t length = std::sqrt((v.x * v.x) + (v.y * v.y) + (v.z * v.z));
    return length > real_t{0} ? v * (real_t{1} / length) : v;
}

// Which of a model's axes lies along the curve, and which go across it and up.
struct Axes {
    int forward = 2;
    int across = 0;
    int up = 1;
    // Whether across runs against the curve's right (+x), keeping the frame right-handed: the
    // curve's way is its -z, so a model's +z along it turns its +x to the curve's -x.
    bool across_flipped = true;
};

Axes axes_of(const std::string& forward) {
    if (forward == "x") {
        // x along, y up, z to the right.
        return {.forward = 0, .across = 2, .up = 1, .across_flipped = false};
    }
    if (forward == "y") {
        // y along, z up, x to the right.
        return {.forward = 1, .across = 0, .up = 2, .across_flipped = false};
    }
    return {};
}

// A frame on the curve: where it is, the way it goes, and right and up across it, rolled.
struct Frame {
    Vec3 origin;
    Vec3 forward;
    Vec3 right;
    Vec3 up;
};

Frame frame_at(const world::Curve3D& curve, float offset, float roll) {
    const world::Affine3D at = curve.sample_with_rotation(offset, true, true);
    Frame out{.origin = at.origin,
              .forward = normalized(at.z * real_t{-1}),
              .right = normalized(at.x),
              .up = normalized(at.y)};
    if (roll != 0.0F) {
        const Vec2f turn = cos_sin(roll);
        const auto c = static_cast<real_t>(turn.x);
        const auto s = static_cast<real_t>(turn.y);
        const Vec3 right = (out.right * c) + (out.up * s);
        const Vec3 up = (out.up * c) - (out.right * s);
        out.right = right;
        out.up = up;
    }
    return out;
}

float mix(float a, float b, float t) {
    return a + ((b - a) * t);
}

// Meters to the centimeter, as "6.0" or "9.25".
std::string meters(float value) {
    return json::write(json::Value(std::round(static_cast<double>(value) * 100.0) / 100.0),
                       json::Style::Compact);
}

} // namespace

Result<BentMesh> bend_mesh(const std::shared_ptr<const Model>& model, const std::string& path,
                           const world::Curve3D& curve, const world::SplineMesh3D& spline,
                           entt::entity entity) {
    const Axes axes = axes_of(spline.forward_axis);
    // The model's surfaces where its parts put them, in its space.
    std::vector<std::pair<ModelSurface, int>> pieces;
    float low = std::numeric_limits<float>::max();
    float high = std::numeric_limits<float>::lowest();
    for (const ModelPart& part : model->parts) {
        for (const ModelSurface& surface : model->meshes[part.mesh].surfaces) {
            ModelSurface placed;
            placed.indices = surface.indices;
            placed.vertices = surface.vertices;
            for (render::Vertex3D& vertex : placed.vertices) {
                vertex.position = floats(part.transform.apply(vec(vertex.position)));
                vertex.normal = floats(normalized(part.transform.basis(vec(vertex.normal))));
                const Float3 tangent = floats(normalized(part.transform.basis(
                    vec({vertex.tangent[0], vertex.tangent[1], vertex.tangent[2]}))));
                vertex.tangent = {tangent[0], tangent[1], tangent[2], vertex.tangent[3]};
                const float along = vertex.position.at(static_cast<std::size_t>(axes.forward));
                low = std::min(low, along);
                high = std::max(high, along);
            }
            pieces.emplace_back(std::move(placed), surface.material);
        }
    }
    if (pieces.empty() || !(high > low)) {
        return make_error(ErrorCode::InvalidArgument, path + " has no length along " +
                                                          spline.forward_axis +
                                                          " to lay along the curve");
    }
    const float length = curve.length();
    const float start = std::clamp(spline.start, 0.0F, length);
    const float end = spline.end < 0.0F ? length : std::clamp(spline.end, 0.0F, length);
    if (!(end > start)) {
        return make_error(ErrorCode::InvalidArgument, "nothing to bend along: the curve is " +
                                                          meters(length) +
                                                          " meters, and end is not after start");
    }
    const float model_length = high - low;
    const float stretch = end - start;
    std::uint32_t copies = 1;
    if (spline.mode == "tile") {
        const float fit = std::round(stretch / model_length);
        if (fit > static_cast<float>(kMaxSplineMeshCopies)) {
            return make_error(ErrorCode::InvalidArgument,
                              "it would take " + std::to_string(static_cast<long long>(fit)) +
                                  " copies, more than " + std::to_string(kMaxSplineMeshCopies) +
                                  ": use a longer model or a shorter stretch");
        }
        copies = std::max<std::uint32_t>(1, static_cast<std::uint32_t>(fit));
    }
    const float each = stretch / static_cast<float>(copies);
    const float squash = each / model_length; // the model's length to the curve's

    BentMesh out;
    out.copies = copies;
    out.start = start;
    out.end = end;
    out.model_length = model_length;
    out.min = Vec3{std::numeric_limits<real_t>::max(), std::numeric_limits<real_t>::max(),
                   std::numeric_limits<real_t>::max()};
    out.max = out.min * real_t{-1};
    const auto f = static_cast<std::size_t>(axes.forward);
    const auto a = static_cast<std::size_t>(axes.across);
    const auto u = static_cast<std::size_t>(axes.up);
    const float flip = axes.across_flipped ? -1.0F : 1.0F;
    for (const auto& [piece, material] : pieces) {
        MeshSurface bent;
        bent.material = {.standard = std::nullopt,
                         .model_path = path,
                         .model = model,
                         .model_material = material,
                         .entity = entity};
        bent.vertices.reserve(piece.vertices.size() * copies);
        bent.indices.reserve(piece.indices.size() * copies);
        for (std::uint32_t copy = 0; copy < copies; ++copy) {
            const auto base = static_cast<std::uint32_t>(bent.vertices.size());
            for (const render::Vertex3D& vertex : piece.vertices) {
                const float within = (vertex.position.at(f) - low) / model_length;
                const float offset = start + ((static_cast<float>(copy) + within) * each);
                // How far through the whole stretch, for its scale and roll.
                const float through = (offset - start) / stretch;
                const Frame at =
                    frame_at(curve, offset, mix(spline.start_roll, spline.end_roll, through));
                const auto across =
                    static_cast<real_t>(mix(spline.start_scale.x, spline.end_scale.x, through));
                const auto up =
                    static_cast<real_t>(mix(spline.start_scale.y, spline.end_scale.y, through));
                const Vec3 side = at.right * static_cast<real_t>(flip);
                render::Vertex3D out_vertex = vertex;
                const Vec3 place = at.origin +
                                   (side * (static_cast<real_t>(vertex.position.at(a)) * across)) +
                                   (at.up * (static_cast<real_t>(vertex.position.at(u)) * up));
                out_vertex.position = floats(place);
                // Normals turn with the frame and lean as the scales squeeze: the inverse
                // transpose of the bend's local scaling.
                const auto turn = [&](const auto& v, bool normal) {
                    const real_t sa = normal ? real_t{1} / across : across;
                    const real_t su = normal ? real_t{1} / up : up;
                    const real_t sf = normal ? real_t{1} / static_cast<real_t>(squash)
                                             : static_cast<real_t>(squash);
                    return normalized((side * (static_cast<real_t>(v.at(a)) * sa)) +
                                      (at.up * (static_cast<real_t>(v.at(u)) * su)) +
                                      (at.forward * (static_cast<real_t>(v.at(f)) * sf)));
                };
                out_vertex.normal = floats(turn(vertex.normal, true));
                const Float3 tangent = floats(turn(vertex.tangent, false));
                out_vertex.tangent = {tangent[0], tangent[1], tangent[2], vertex.tangent[3]};
                out.min = {std::min(out.min.x, place.x), std::min(out.min.y, place.y),
                           std::min(out.min.z, place.z)};
                out.max = {std::max(out.max.x, place.x), std::max(out.max.y, place.y),
                           std::max(out.max.z, place.z)};
                bent.vertices.push_back(out_vertex);
            }
            for (const std::uint32_t index : piece.indices) {
                bent.indices.push_back(base + index);
            }
        }
        if (bent.vertices.size() > render::kMaxMeshVertices) {
            return make_error(ErrorCode::InvalidArgument, "its copies take " +
                                                              std::to_string(bent.vertices.size()) +
                                                              " vertices, more than a mesh holds");
        }
        out.surfaces.push_back(std::move(bent));
    }
    return out;
}

entt::entity spline_mesh_path(const world::World& world, entt::entity entity) {
    const auto& ecs = world.ecs();
    const auto* spline = ecs.try_get<const world::SplineMesh3D>(entity);
    if (spline != nullptr && spline->path != entt::null) {
        return ecs.valid(spline->path) && ecs.all_of<world::Spline3D>(spline->path) ? spline->path
                                                                                    : entt::null;
    }
    if (ecs.all_of<world::Spline3D>(entity)) {
        return entity;
    }
    const entt::entity parent = world::Tree3D(world).parent(entity);
    return parent != entt::null && ecs.all_of<world::Spline3D>(parent) ? parent : entt::null;
}

} // namespace slash::scene3d
