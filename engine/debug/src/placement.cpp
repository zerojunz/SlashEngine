#include "slash/debug/placement.hpp"

#include "slash/navigation/navigation.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree3d.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <ranges>
#include <utility>

namespace slash::debug {
namespace {

// Whether entity is ancestor or under it, by a tree's parent links.
template <typename Tree>
bool under(const Tree& tree, entt::entity entity, entt::entity ancestor) {
    for (entt::entity at = entity; at != entt::null; at = tree.parent(at)) {
        if (at == ancestor) {
            return true;
        }
    }
    return false;
}

// Whether a point is in a triangle, either way round.
bool in_triangle(float x, float y, const render::Vertex2D& a, const render::Vertex2D& b,
                 const render::Vertex2D& c) {
    const auto side = [&](const render::Vertex2D& p, const render::Vertex2D& q) {
        return ((q.x - p.x) * (y - p.y)) - ((q.y - p.y) * (x - p.x));
    };
    const float ab = side(a, b);
    const float bc = side(b, c);
    const float ca = side(c, a);
    return (ab >= 0.0F && bc >= 0.0F && ca >= 0.0F) || (ab <= 0.0F && bc <= 0.0F && ca <= 0.0F);
}

// Whether a frame item covers a point: one of its triangles does.
bool covers(const canvas::FrameItem& item, float x, float y) {
    for (const canvas::FramePiece& piece : item.pieces) {
        const std::vector<render::Vertex2D>& v = piece.vertices;
        if (v.size() % 3 != 0) {
            ScreenRect bounds;
            for (const render::Vertex2D& vertex : v) {
                bounds.add(vertex.x, vertex.y);
            }
            if (!bounds.empty() && bounds.contains(x, y)) {
                return true;
            }
            continue;
        }
        for (std::size_t i = 0; i + 2 < v.size(); i += 3) {
            if (in_triangle(x, y, v[i], v[i + 1], v[i + 2])) {
                return true;
            }
        }
    }
    return false;
}

ScreenRect marker(Vec2 at) {
    ScreenRect rect;
    const float x = to_float(at.x);
    const float y = to_float(at.y);
    rect.add(x - (kMarker / 2.0F), y - (kMarker / 2.0F));
    rect.add(x + (kMarker / 2.0F), y + (kMarker / 2.0F));
    return rect;
}

Vec3 unit(Vec3 v) {
    const double x = v.x;
    const double y = v.y;
    const double z = v.z;
    const double l = std::sqrt((x * x) + (y * y) + (z * z));
    if (l <= 1.0e-9) {
        return {};
    }
    return Vec3{static_cast<real_t>(x / l), static_cast<real_t>(y / l), static_cast<real_t>(z / l)};
}

// How far along the ray it enters the box (0 when it starts inside), or nothing when it misses:
// the slab test.
std::optional<double> enters(const Placement::Ray& ray, Vec3 min, Vec3 max) {
    double near = 0.0;
    double far = std::numeric_limits<double>::max();
    const std::array<double, 3> from{ray.from.x, ray.from.y, ray.from.z};
    const std::array<double, 3> toward{ray.toward.x, ray.toward.y, ray.toward.z};
    const std::array<double, 3> low{min.x, min.y, min.z};
    const std::array<double, 3> high{max.x, max.y, max.z};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        if (std::abs(toward[axis]) < 1.0e-12) {
            if (from[axis] < low[axis] || from[axis] > high[axis]) {
                return std::nullopt;
            }
            continue;
        }
        double a = (low[axis] - from[axis]) / toward[axis];
        double b = (high[axis] - from[axis]) / toward[axis];
        if (a > b) {
            std::swap(a, b);
        }
        near = std::max(near, a);
        far = std::min(far, b);
        if (near > far) {
            return std::nullopt;
        }
    }
    return near;
}

} // namespace

void ScreenRect::add(float x, float y) {
    min_x = std::min(min_x, x);
    min_y = std::min(min_y, y);
    max_x = std::max(max_x, x);
    max_y = std::max(max_y, y);
}

std::optional<Projected> project(const scene3d::CameraView& view, Vec3 point, Vec2 viewport) {
    const std::array<float, 4> p{to_float(point.x), to_float(point.y), to_float(point.z), 1.0F};
    std::array<float, 4> eye{};
    for (std::size_t row = 0; row < 4; ++row) {
        for (std::size_t col = 0; col < 4; ++col) {
            eye[row] += view.view[(col * 4) + row] * p[col];
        }
    }
    std::array<float, 4> clip{};
    for (std::size_t row = 0; row < 4; ++row) {
        for (std::size_t col = 0; col < 4; ++col) {
            clip[row] += view.projection[(col * 4) + row] * eye[col];
        }
    }
    if (!(clip[3] > 1.0e-4F)) {
        return std::nullopt;
    }
    const float x = clip[0] / clip[3];
    const float y = clip[1] / clip[3];
    return Projected{
        .at = {(x + 1.0F) * 0.5F * to_float(viewport.x), (1.0F - y) * 0.5F * to_float(viewport.y)},
        .depth = -eye[2]};
}

void Placement::update(const world::World& world, asset::Assets& assets,
                       const canvas::FrameContents& contents, Vec2 viewport, bool geometry_changed,
                       const std::optional<scene3d::CameraView>& view3d,
                       const std::optional<world::Affine2D>& view2d) {
    world_ = &world;
    contents_ = &contents;
    viewport_ = viewport;
    view2d_ = view2d;
    camera_.reset();
    bool any_3d = false;
    for (const entt::entity entity : world.ecs().view<world::Transform3D>()) {
        (void)entity;
        any_3d = true;
        break;
    }
    if (!any_3d) {
        boxes_.clear();
        return;
    }
    if (geometry_changed || boxes_.empty()) {
        boxes_.clear();
        for (const navigation::EntityGeometry& own :
             navigation::world_geometry(world, assets, navigation::NavigationMesh{})) {
            const std::vector<float>& points = own.geometry.vertices;
            if (points.size() < 3) {
                continue;
            }
            Box3 box{.min = {points[0], points[1], points[2]},
                     .max = {points[0], points[1], points[2]}};
            for (std::size_t i = 3; i + 2 < points.size(); i += 3) {
                box.min = {std::min<real_t>(box.min.x, points[i]),
                           std::min<real_t>(box.min.y, points[i + 1]),
                           std::min<real_t>(box.min.z, points[i + 2])};
                box.max = {std::max<real_t>(box.max.x, points[i]),
                           std::max<real_t>(box.max.y, points[i + 1]),
                           std::max<real_t>(box.max.z, points[i + 2])};
            }
            boxes_[own.entity] = box;
        }
    }
    if (view3d) {
        camera_ = view3d;
    } else {
        const world::Tree3D tree(world);
        const entt::entity current = scene3d::current_camera(world, tree);
        if (current != entt::null && viewport.y > 0.0F) {
            camera_ = scene3d::camera_view(world.ecs().get<world::Camera3D>(current),
                                           tree.global(current),
                                           to_float(viewport.x) / to_float(viewport.y));
        }
    }
}

std::optional<ScreenRect> Placement::rect(entt::entity entity) const {
    if (world_ == nullptr || !world_->valid(entity)) {
        return std::nullopt;
    }
    const world::World& world = *world_;
    ScreenRect rect;
    if (world.ecs().all_of<world::Transform3D>(entity)) {
        if (!camera_) {
            return std::nullopt;
        }
        const world::Tree3D tree(world);
        for (const auto& [owner, box] : boxes_) {
            if (!under(tree, owner, entity)) {
                continue;
            }
            for (int corner = 0; corner < 8; ++corner) {
                const Vec3 point{(corner & 1) != 0 ? box.max.x : box.min.x,
                                 (corner & 2) != 0 ? box.max.y : box.min.y,
                                 (corner & 4) != 0 ? box.max.z : box.min.z};
                if (const auto at = project(*camera_, point, viewport_)) {
                    rect.add(to_float(at->at.x), to_float(at->at.y));
                }
            }
        }
        if (rect.empty()) {
            const auto at = project(*camera_, tree.global(entity).origin, viewport_);
            if (!at) {
                return std::nullopt;
            }
            return marker(at->at);
        }
        return rect;
    }
    const world::Tree2D tree(world);
    if (contents_ != nullptr) {
        for (const canvas::FrameItem& item : contents_->items) {
            if (item.entity == entt::null || !world.valid(item.entity) ||
                !under(tree, item.entity, entity)) {
                continue;
            }
            for (const canvas::FramePiece& piece : item.pieces) {
                for (const render::Vertex2D& vertex : piece.vertices) {
                    rect.add(vertex.x, vertex.y);
                }
            }
        }
    }
    if (!rect.empty()) {
        return rect;
    }
    if (!world.ecs().all_of<world::Transform2D>(entity)) {
        return std::nullopt;
    }
    const Vec2 origin = tree.global(entity).position;
    return marker(view2d_ ? view2d_->apply(origin) : canvas::to_screen(world, origin, entity));
}

std::optional<Placement::Ray> Placement::ray(Vec2 point) const {
    if (!camera_ || !(viewport_.x > 0.0F) || !(viewport_.y > 0.0F)) {
        return std::nullopt;
    }
    const std::array<float, 16>& projection = camera_->projection;
    if (projection[0] == 0.0F || projection[5] == 0.0F) {
        return std::nullopt;
    }
    const double x = (2.0 * static_cast<double>(point.x) / static_cast<double>(viewport_.x)) - 1.0;
    const double y = 1.0 - (2.0 * static_cast<double>(point.y) / static_cast<double>(viewport_.y));
    Ray out;
    if (projection[11] != 0.0F) {
        // Perspective: from the eye, through the point on the plane one unit ahead.
        out.from = camera_->eye.origin;
        out.toward = camera_->eye.basis(
            Vec3{static_cast<real_t>((x + projection[8]) / projection[0]),
                 static_cast<real_t>((y + projection[9]) / projection[5]), real_t{-1}});
    } else {
        // Orthographic: straight ahead, from the point on the camera's plane.
        out.from = camera_->eye.apply(
            Vec3{static_cast<real_t>((x - projection[12]) / projection[0]),
                 static_cast<real_t>((y - projection[13]) / projection[5]), real_t{0}});
        out.toward = camera_->eye.basis(Vec3{0, 0, -1});
    }
    out.toward = unit(out.toward);
    return out;
}

entt::entity Placement::pick(Vec2 point) const {
    if (world_ == nullptr) {
        return entt::null;
    }
    const world::World& world = *world_;
    const float x = to_float(point.x);
    const float y = to_float(point.y);
    // What drew last is on top.
    if (contents_ != nullptr) {
        for (const canvas::FrameItem& item : std::views::reverse(contents_->items)) {
            if (item.entity != entt::null && world.valid(item.entity) &&
                !world.id_of(item.entity).empty() && covers(item, x, y)) {
                return item.entity;
            }
        }
    }
    // The 3D shape the ray through the point enters first; of two it enters together, the
    // smaller, such as a crate standing on a floor.
    entt::entity nearest = entt::null;
    if (const std::optional<Ray> through = ray(point)) {
        double nearest_at = std::numeric_limits<double>::max();
        double nearest_size = std::numeric_limits<double>::max();
        for (const auto& [owner, box] : boxes_) {
            if (world.id_of(owner).empty()) {
                continue;
            }
            const std::optional<double> at = enters(*through, box.min, box.max);
            if (!at) {
                continue;
            }
            const Vec3 extent = box.max - box.min;
            const double size = static_cast<double>(extent.x) + static_cast<double>(extent.y) +
                                static_cast<double>(extent.z);
            constexpr double kSame = 1.0e-4;
            const bool together = *at < nearest_at + kSame;
            if (*at < nearest_at - kSame || (together && size < nearest_size) ||
                (together && size == nearest_size && nearest != entt::null &&
                 world.id_of(owner) < world.id_of(nearest))) {
                nearest_at = *at;
                nearest_size = size;
                nearest = owner;
            }
        }
    }
    if (nearest != entt::null) {
        return nearest;
    }
    // An entity that drew nothing, by its origin.
    for (const std::string_view id : world.ids()) {
        const entt::entity entity = world.find(id);
        if (!world.ecs().any_of<world::Transform2D, world::Transform3D>(entity)) {
            continue;
        }
        if (const auto shown = rect(entity); shown && shown->contains(x, y)) {
            return entity;
        }
    }
    return entt::null;
}

} // namespace slash::debug
