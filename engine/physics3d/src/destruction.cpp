
#include "space.hpp"

#include "slash/core/hash.hpp"
#include "slash/core/json.hpp"
#include "slash/core/log.hpp"
#include "slash/core/math.hpp"
#include "slash/physics3d/physics3d.hpp"
#include "slash/scene3d/fracture.hpp"
#include "slash/scene3d/primitive.hpp"
#include "slash/scene3d/ragdoll.hpp"
#include "slash/scene3d/terrain.hpp"
#include "slash/world/components.hpp"
#include "slash/world/damage.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/world.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace slash::physics3d {

namespace {

using world::Destructible3D;
using world::FracturePiece3D;

Vec3 cross(Vec3 a, Vec3 b) {
    return {(a.y * b.z) - (a.z * b.y), (a.z * b.x) - (a.x * b.z), (a.x * b.y) - (a.y * b.x)};
}

float length(Vec3 v) {
    return std::sqrt((v.x * v.x) + (v.y * v.y) + (v.z * v.z));
}

world::Transform3D placed(const world::World& world, const world::Tree3D& tree,
                          entt::entity entity) {
    world::Transform3D out;
    const auto* own = world.ecs().try_get<const world::Transform3D>(entity);
    if (own != nullptr && tree.transform_parent(entity) == entt::null) {
        out = *own;
        out.children.clear();
        return out;
    }
    const world::Affine3D global = tree.global(entity);
    out.position = global.origin;
    out.scale = {length(global.x), length(global.y), length(global.z)};
    world::Affine3D turn = global;
    turn.origin = {};
    const auto unit = [](Vec3 v, float size) {
        return size > 0.0F ? Vec3{v.x / size, v.y / size, v.z / size} : v;
    };
    turn.x = unit(turn.x, out.scale.x);
    turn.y = unit(turn.y, out.scale.y);
    turn.z = unit(turn.z, out.scale.z);
    out.rotation = world::euler(turn);
    if (own != nullptr) {
        out.visible = own->visible;
    }
    return out;
}

Result<entt::entity> create_piece(world::World& world, std::string_view body, std::size_t number) {
    if (body.empty()) {
        return world.create();
    }
    for (std::size_t extra = 0;; ++extra) {
        std::string id = std::string(body) + "_" + std::to_string(number);
        if (extra > 0) {
            id += "_" + std::to_string(extra);
        }
        if (world.find(id) == entt::null) {
            return world.create(id);
        }
    }
}

void copy_looks(entt::registry& ecs, entt::entity out, const world::Model3D& instance,
                const std::optional<scene3d::Primitive>& shape,
                const std::optional<world::Surface3D>& material) {
    ecs.emplace<world::Model3D>(out, instance);
    if (shape.has_value()) {
        std::visit(
            [&ecs, out](const auto& mesh) { ecs.emplace<std::decay_t<decltype(mesh)>>(out, mesh); },
            *shape);
    }
    if (material.has_value()) {
        ecs.emplace<world::Surface3D>(out, *material);
    }
}

Vec3 scaled(Vec3 v, Vec3 by) {
    return {v.x * by.x, v.y * by.y, v.z * by.z};
}

float volume_scale(Vec3 scale) {
    return std::abs(scale.x * scale.y * scale.z);
}

float cube_root(float x) {
    return x > 0.0F ? slash::exp(slash::ln(x) / 3.0F) : 0.0F;
}

struct SlotPool {
    std::size_t next = 1;
    std::vector<std::size_t> free_slots;
};

struct SlotRef {
    std::string base;
    std::size_t slot = 0;
};

struct DestructionState {
    std::set<std::string> unsettled;
    bool started = false;
    struct Pending {
        std::string id;
        std::optional<Vec3> at;
        float push = 0.0F;
    };
    std::vector<Pending> pending;
    int budget = -1;
    std::unordered_map<std::string, SlotPool> effect_slots;
    std::unordered_map<entt::entity, SlotRef> owned_effect_slots;
};

DestructionState& state_of(world::World& world) {
    auto& ctx = world.ecs().ctx();
    if (ctx.find<DestructionState>() == nullptr) {
        ctx.emplace<DestructionState>();
        world.add_reset([](world::World& w) {
            if (auto* state = w.ecs().ctx().find<DestructionState>(); state != nullptr) {
                *state = {};
            }
        });
    }
    return ctx.get<DestructionState>();
}

const world::DamageProfile* profile_of(const world::World& world,
                                       const Destructible3D& destructible,
                                       std::shared_ptr<const world::DamageProfile>& keep) {
    if (destructible.profile.empty()) {
        return nullptr;
    }
    auto loaded = world::load_damage(world, destructible.profile, destructible.overrides);
    if (!loaded) {
        return nullptr;
    }
    keep = loaded.value();
    return keep.get();
}

bool anchored_by(std::string_view anchors, const scene3d::FracturePiece& piece, Vec3 low,
                 Vec3 high) {
    if (anchors == "all") {
        return true;
    }
    if (anchors == "none") {
        return false;
    }
    const Vec3 size = high - low;
    const auto eps = static_cast<float>(0.02F * std::max<real_t>({size.x, size.y, size.z, 1e-3F}));
    if (anchors == "ends") {
        const bool along_x = size.x >= size.z;
        const float lo = along_x ? low.x : low.z;
        const float hi = along_x ? high.x : high.z;
        const float plo = along_x ? piece.low.x : piece.low.z;
        const float phi = along_x ? piece.high.x : piece.high.z;
        return plo <= lo + eps || phi >= hi - eps;
    }
    return piece.low.y <= low.y + eps;
}

std::pair<Vec3, Vec3> bounds_of(const std::vector<scene3d::FracturePiece>& pieces) {
    Vec3 low{1e30F, 1e30F, 1e30F};
    Vec3 high{-1e30F, -1e30F, -1e30F};
    for (const scene3d::FracturePiece& piece : pieces) {
        low = {std::min(low.x, piece.low.x), std::min(low.y, piece.low.y),
               std::min(low.z, piece.low.z)};
        high = {std::max(high.x, piece.high.x), std::max(high.y, piece.high.y),
                std::max(high.z, piece.high.z)};
    }
    return {low, high};
}

std::pair<Vec3, Vec3> whole_bounds(const world::World& world, entt::entity entity,
                                   const world::FractureCut& first) {
    world::FractureCut cut = first;
    cut.index = 0;
    auto fracture =
        scene3d::fracture_of(world, entity, std::span<const world::FractureCut>(&cut, 1));
    if (fracture) {
        return bounds_of(fracture.value()->pieces);
    }
    return bounds_of({});
}

std::optional<std::pair<Vec3, Vec3>> piece_bounds(const world::World& world, entt::entity entity) {
    if (!world.ecs().all_of<FracturePiece3D>(entity)) {
        return std::nullopt;
    }
    auto made = scene3d::damaged_piece_of(world, entity);
    if (!made) {
        return std::nullopt;
    }
    return std::pair{made.value()->low, made.value()->high};
}

std::optional<std::pair<Vec3, Vec3>> mesh_bounds(const world::World& world, entt::entity entity) {
    if (scene3d::draws_damaged(world, entity)) {
        auto made = scene3d::damaged_piece_of(world, entity);
        if (!made) {
            return std::nullopt;
        }
        return std::pair{made.value()->low, made.value()->high};
    }
    const world::FractureCut whole{.pattern = "voronoi",
                                   .cells = 1,
                                   .seed = 0,
                                   .at = {},
                                   .fine = 0.0F,
                                   .index = 0,
                                   .dents = {},
                                   .carves = {}};
    auto fracture =
        scene3d::fracture_of(world, entity, std::span<const world::FractureCut>(&whole, 1));
    if (!fracture || fracture.value()->pieces.empty()) {
        return std::nullopt;
    }
    const scene3d::FracturePiece& made = fracture.value()->pieces.front();
    return std::pair{made.low, made.high};
}

Vec3 clamped(Vec3 p, const std::pair<Vec3, Vec3>& box) {
    return {std::clamp(p.x, box.first.x, box.second.x), std::clamp(p.y, box.first.y, box.second.y),
            std::clamp(p.z, box.first.z, box.second.z)};
}

struct OverTerrain {
    Vec2 cell;
    float above = 0.0F;
};
std::optional<OverTerrain> over_terrain(const world::World& world, entt::entity entity, Vec3 at) {
    const auto* terrain = world.ecs().try_get<const world::Terrain3D>(entity);
    if (terrain == nullptr) {
        return std::nullopt;
    }
    const auto data = scene3d::terrain_data(world, entity);
    if (data->empty()) {
        return std::nullopt;
    }
    const world::Tree3D tree(world);
    const world::Affine3D cells =
        scene3d::terrain_transform(*terrain, data->resolution, tree.global(entity));
    const Vec3 local = cells.inverse().apply(at);
    const auto last = static_cast<float>(data->resolution - 1);
    if (local.x < 0.0F || local.z < 0.0F || local.x > last || local.z > last) {
        return std::nullopt;
    }
    const float ground =
        data->interpolated_height(static_cast<float>(local.x), static_cast<float>(local.z));
    return OverTerrain{.cell = {local.x, local.z},
                       .above = static_cast<float>((local.y - ground) * terrain->map_scale.y)};
}

constexpr std::size_t kMaxDents = 64;
constexpr std::size_t kMaxCarves = 64;
constexpr std::size_t kMaxCraters = 256;

void reshape(world::World& world, entt::entity entity) {
    auto& ecs = world.ecs();
    auto* shape = ecs.try_get<world::Collider3D>(entity);
    if (shape == nullptr || shape->shape == "world_boundary") {
        return;
    }
    auto made = scene3d::damaged_piece_of(world, entity);
    if (!made) {
        return;
    }
    const scene3d::FracturePiece& piece = *made.value();
    world::Collider3D out = *shape;
    out.position = {};
    out.rotation = {};
    out.points.clear();
    out.faces.clear();
    if (ecs.all_of<world::RigidBody3D>(entity)) {
        out.shape = "convex_polygon";
        out.points = piece.hull;
    } else {
        out.shape = "concave_polygon";
        for (const scene3d::MeshSurface& surface : piece.mesh.surfaces) {
            for (const std::uint32_t index : surface.indices) {
                const auto& p = surface.vertices[index].position;
                out.faces.push_back({p[0], p[1], p[2]});
            }
        }
    }
    *shape = std::move(out);
}

}

std::string deform_body(world::World& world, entt::entity entity,
                        const world::DamageProfile& profile, float dealt, std::string_view kind,
                        std::optional<Vec3> at, std::optional<Vec3> direction) {
    auto& ecs = world.ecs();
    auto* destructible = world.valid(entity) ? ecs.try_get<Destructible3D>(entity) : nullptr;
    const world::DeformSettings& deform = profile.deform;
    if (destructible == nullptr || dealt <= 0.0F || !at.has_value()) {
        return {};
    }
    const bool explosive = kind == "explosive";
    if (auto* terrain = ecs.try_get<world::Terrain3D>(entity); terrain != nullptr) {
        if (!explosive || deform.carve <= 0.0F || terrain->craters.size() >= kMaxCraters) {
            return {};
        }
        const float radius = std::min(dealt * deform.carve, deform.max_carve);
        const auto over = over_terrain(world, entity, *at);
        if (!over.has_value() || std::abs(over->above) >= radius || radius <= 0.0F) {
            return {};
        }
        const float reach = std::sqrt((radius * radius) - (over->above * over->above));
        const auto across = static_cast<float>(std::max<real_t>(terrain->map_scale.x, 1e-6F));
        terrain->craters.push_back(
            {.center = over->cell,
             .radius = reach / across,
             .depth = reach * deform.crater_depth /
                      static_cast<float>(std::max<real_t>(terrain->map_scale.y, 1e-6F))});
        return "crater";
    }
    if (!ecs.all_of<world::Model3D>(entity)) {
        return {};
    }
    const auto bounds = mesh_bounds(world, entity);
    if (!bounds.has_value()) {
        return {};
    }
    const world::Tree3D tree(world);
    const world::Transform3D place = placed(world, tree, entity);
    const world::Affine3D inverse = world::affine(place).inverse();
    const Vec3 local = inverse.apply(*at);
    const float scale = std::max(cube_root(volume_scale(place.scale)), 1e-6F);
    const Vec3 middle = (bounds->first + bounds->second) * 0.5F;
    const Vec3 surface = clamped(local, *bounds);
    Vec3 along = middle - surface;
    if (direction.has_value()) {
        along = inverse.basis(*direction);
    } else if (length(along) <= 1e-6F) {
        along = middle - local;
    }
    if (const float size = length(along); size > 1e-6F) {
        along = along * (1.0F / size);
    } else {
        along = {0.0F, -1.0F, 0.0F};
    }
    const bool carves = explosive && deform.carve > 0.0F;
    if (carves) {
        const float radius = std::min(dealt * deform.carve, deform.max_carve) / scale;
        if (length(surface - local) >= radius || destructible->carves.size() >= kMaxCarves) {
            return {};
        }
        destructible->carves.push_back({.from = local, .to = local, .radius = radius});
        reshape(world, entity);
        return "carve";
    }
    if (kind == "pierce" && deform.hole > 0.0F) {
        if (destructible->carves.size() >= kMaxCarves) {
            return {};
        }
        const float radius = std::min(dealt * deform.hole, deform.max_hole) / scale;
        const float through = length(bounds->second - bounds->first) + (2.0F * radius);
        const Vec3 from = surface - (along * radius);
        destructible->carves.push_back(
            {.from = from, .to = from + (along * through), .radius = radius});
        reshape(world, entity);
        return "hole";
    }
    const bool dents = kind == "blunt" || kind == "impact" || explosive;
    if (dents && deform.dent > 0.0F) {
        const float radius = deform.dent_radius / scale;
        const float depth = std::min(dealt * deform.dent, deform.max_dent) / scale;
        for (world::MeshDent& dent : destructible->dents) {
            if (length(dent.at - surface) < radius * 0.5F) {
                const float deeper = std::min(dent.depth + depth, deform.max_dent / scale);
                if (deeper <= dent.depth) {
                    return {};
                }
                dent.depth = deeper;
                return "dent";
            }
        }
        if (destructible->dents.size() >= kMaxDents) {
            return {};
        }
        destructible->dents.push_back(
            {.at = surface, .direction = along, .radius = radius, .depth = depth});
        return "dent";
    }
    return {};
}

namespace {

bool touching(const std::pair<Vec3, Vec3>& a, const std::pair<Vec3, Vec3>& b, float eps) {
    return a.first.x <= b.second.x + eps && b.first.x <= a.second.x + eps &&
           a.first.y <= b.second.y + eps && b.first.y <= a.second.y + eps &&
           a.first.z <= b.second.z + eps && b.first.z <= a.second.z + eps;
}

void set_loose(world::World& world, entt::entity entity, float lifetime) {
    auto& ecs = world.ecs();
    auto* piece = ecs.try_get<FracturePiece3D>(entity);
    if (piece == nullptr) {
        return;
    }
    if (auto* rigid = ecs.try_get<world::RigidBody3D>(entity); rigid != nullptr && rigid->frozen) {
        rigid->frozen = false;
        rigid->sleeping = false;
        if (piece->lifetime <= 0.0F) {
            piece->lifetime = lifetime;
        }
    }
    for (const world::FractureLink& link : piece->links) {
        const entt::entity other = world.find(link.piece);
        if (other == entt::null) {
            continue;
        }
        if (auto* there = ecs.try_get<FracturePiece3D>(other); there != nullptr) {
            const std::string id(world.id_of(entity));
            std::erase_if(there->links,
                          [&](const world::FractureLink& l) { return l.piece == id; });
        }
    }
    piece->links.clear();
    piece->anchored = false;
    if (!piece->group.empty()) {
        state_of(world).unsettled.insert(piece->group);
    }
}

void show_state(world::World& world, entt::entity entity, const world::DamageProfile& profile,
                int from, int to) {
    auto& ecs = world.ecs();
    const auto state_at = [&](int s) -> const world::DamageState* {
        return s > 0 && static_cast<std::size_t>(s) <= profile.states.size()
                   ? &profile.states[static_cast<std::size_t>(s - 1)]
                   : nullptr;
    };
    const world::DamageState* before = state_at(from);
    const world::DamageState* after = state_at(to);
    if (auto* material = ecs.try_get<world::Surface3D>(entity); material != nullptr) {
        Vec4 color = material->albedo_color;
        if (before != nullptr && before->tinted) {
            const auto undo = [](float c, float t) { return t > 0.0F ? c / t : c; };
            color = {undo(color.x, before->tint.x), undo(color.y, before->tint.y),
                     undo(color.z, before->tint.z), undo(color.w, before->tint.w)};
        }
        if (after != nullptr && after->tinted) {
            color = {color.x * after->tint.x, color.y * after->tint.y, color.z * after->tint.z,
                     color.w * after->tint.w};
        }
        material->albedo_color = color;
    }
    if (auto* instance = ecs.try_get<world::Model3D>(entity);
        instance != nullptr && after != nullptr) {
        if (!after->material.empty()) {
            instance->material = after->material;
        }
        if (!after->mesh.empty() && !ecs.all_of<FracturePiece3D>(entity)) {
            instance->mesh = after->mesh;
        }
    }
}

}

Result<std::vector<entt::entity>> break_body(world::World& world, entt::entity entity, float push,
                                             std::optional<Vec3> from) {
    auto& ecs = world.ecs();
    const auto* destructible =
        world.valid(entity) ? ecs.try_get<const Destructible3D>(entity) : nullptr;
    if (destructible == nullptr) {
        return Error{.code = ErrorCode::InvalidArgument, .message = "has no Destructible3D"};
    }
    const auto* rigid = ecs.try_get<const world::RigidBody3D>(entity);
    const auto* fixed = ecs.try_get<const world::StaticBody3D>(entity);
    if (rigid == nullptr && fixed == nullptr) {
        return Error{.code = ErrorCode::InvalidArgument,
                     .message = "is no StaticBody3D or RigidBody3D, so it has no body to break"};
    }
    std::shared_ptr<const world::DamageProfile> keep;
    const world::DamageProfile* profile = profile_of(world, *destructible, keep);
    if (!destructible->profile.empty() && profile == nullptr) {
        auto loaded = world::load_damage(world, destructible->profile, destructible->overrides);
        return Error{.code = ErrorCode::InvalidArgument,
                     .message = "can't break: " +
                                (loaded ? std::string("its profile") : loaded.error().message)};
    }
    if (profile != nullptr && profile->fracture.pattern == "none") {
        return Error{.code = ErrorCode::InvalidArgument,
                     .message = "can't break: its profile's fracture pattern is none"};
    }
    const world::Tree3D tree(world);
    const world::Transform3D place = placed(world, tree, entity);
    const world::Affine3D global = world::affine(place);
    const std::string id(world.id_of(entity));
    const auto* own_piece = ecs.try_get<const FracturePiece3D>(entity);

    std::vector<world::FractureCut> cuts;
    if (own_piece != nullptr) {
        cuts = scene3d::piece_cuts(*own_piece);
    }
    const Vec3 hit_local = from.has_value() ? global.inverse().apply(*from) : Vec3{};
    if (profile != nullptr) {
        world::FractureCut cut =
            world::damage_cut(*profile, hit_local, destructible->level,
                              fnv1a_32(id) ^ static_cast<std::uint32_t>(world.tick()));
        if (!from.has_value() && own_piece == nullptr) {
            cut.at = {};
        }
        cut.dents = destructible->dents;
        cut.carves = destructible->carves;
        cuts.push_back(cut);
    } else {
        cuts.push_back({.pattern = "voronoi",
                        .cells = destructible->pieces,
                        .seed = destructible->seed,
                        .at = {},
                        .fine = 0.0F,
                        .index = 0,
                        .dents = destructible->dents,
                        .carves = destructible->carves});
    }
    auto fracture = scene3d::fracture_of(world, entity, cuts);
    if (!fracture) {
        return Error{.code = fracture.error().code,
                     .message = "can't break: " + fracture.error().message};
    }
    const std::vector<scene3d::FracturePiece>& pieces = fracture.value()->pieces;
    if (pieces.empty()) {
        return Error{.code = ErrorCode::InvalidArgument,
                     .message = "can't break: no cell holds any of its mesh"};
    }

    double volume = 0.0;
    Vec3 middle;
    for (const scene3d::FracturePiece& piece : pieces) {
        volume += piece.volume;
        const auto share = static_cast<float>(piece.volume);
        middle =
            middle + Vec3{piece.center.x * share, piece.center.y * share, piece.center.z * share};
    }
    if (volume > 0.0) {
        const auto whole = static_cast<float>(volume);
        middle = {middle.x / whole, middle.y / whole, middle.z / whole};
    }
    const Vec3 center = global.apply(middle);
    const Vec3 away_from = from.value_or(center);

    world::RigidBody3D base;
    float mass = destructible->mass;
    Vec3 linear;
    Vec3 angular;
    if (rigid != nullptr) {
        base = *rigid;
        mass = rigid->mass;
        linear = rigid->linear_velocity;
        angular = rigid->angular_velocity;
    } else {
        base.collision_layer = fixed->collision_layer;
        base.collision_mask = fixed->collision_mask;
        base.friction = fixed->friction;
        base.bounce = fixed->bounce;
        base.physics_material = fixed->physics_material;
    }
    if (profile != nullptr && (rigid == nullptr || own_piece != nullptr)) {
        mass = static_cast<float>(volume) * volume_scale(place.scale) * profile->density;
    }
    const bool standing = rigid == nullptr || (own_piece != nullptr && rigid->frozen);
    const bool connected = profile != nullptr && profile->connected && standing;
    base.frozen = false;
    base.frozen_mode = "static";
    base.sleeping = false;
    base.inertia = {};
    base.lock_rotation = false;
    base.constant_force = {};
    base.constant_torque = {};
    const world::Model3D instance = ecs.get<const world::Model3D>(entity);
    std::optional<world::Surface3D> material;
    if (const auto* standard = ecs.try_get<const world::Surface3D>(entity); standard != nullptr) {
        material = *standard;
    }
    auto primitive = scene3d::primitive_of(world, entity);
    const auto shape = primitive ? primitive.value() : std::nullopt;
    const Destructible3D settings = *destructible;
    const float lifetime = profile != nullptr ? profile->debris.lifetime : settings.debris_lifetime;
    if (profile != nullptr && push == 0.0F) {
        push = profile->debris.push;
    }
    const std::string group =
        own_piece != nullptr && !own_piece->group.empty() ? own_piece->group : id;
    const std::vector<world::FractureLink> parent_links =
        own_piece != nullptr ? own_piece->links : std::vector<world::FractureLink>{};
    const bool parent_anchored = own_piece != nullptr && own_piece->anchored;
    std::pair<Vec3, Vec3> whole{};
    float fine = 0.0F;
    if (profile != nullptr) {
        whole = own_piece != nullptr ? whole_bounds(world, entity, cuts.front())
                                     : std::pair<Vec3, Vec3>{};
        if (own_piece == nullptr) {
            whole = bounds_of(pieces);
        }
        const Vec3 size = whole.second - whole.first;
        fine = profile->fracture.fine > 0.0F ? profile->fracture.fine
                                             : 0.25F * std::max({size.x, size.y, size.z});
        for (int l = 0; l < settings.level; ++l) {
            fine *= 0.5F;
        }
    }
    const auto mean_volume = static_cast<float>(volume / static_cast<double>(pieces.size()));
    const float area_scale = cube_root(volume_scale(place.scale) * volume_scale(place.scale));

    std::vector<entt::entity> made;
    made.reserve(pieces.size());
    json::Array ids;
    std::vector<bool> loose(pieces.size(), !connected);
    if (connected && from.has_value()) {
        std::size_t nearest = 0;
        float nearest_distance = 1e30F;
        for (std::size_t i = 0; i < pieces.size(); ++i) {
            const Vec3 d = pieces[i].center - hit_local;
            const float distance = std::sqrt((d.x * d.x) + (d.y * d.y) + (d.z * d.z));
            loose[i] = distance <= fine;
            if (distance < nearest_distance) {
                nearest_distance = distance;
                nearest = i;
            }
        }
        if (!pieces.empty()) {
            loose[nearest] = true;
        }
    }
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        const scene3d::FracturePiece& piece = pieces[i];
        auto created = create_piece(world, id, i + 1);
        if (!created) {
            for (const entt::entity done : made) {
                world.destroy(done);
            }
            return created.error();
        }
        const entt::entity out = created.value();
        made.push_back(out);
        ids.emplace_back(std::string(world.id_of(out)));
        ecs.emplace<world::Transform3D>(out, place);
        copy_looks(ecs, out, instance, shape, material);
        const Vec3 at = global.apply(piece.center);
        const Vec3 arm = at - center;
        world::RigidBody3D body = base;
        body.mass = volume > 0.0 ? static_cast<float>(mass * (piece.volume / volume))
                                 : mass / static_cast<float>(pieces.size());
        body.mass = std::max(body.mass, 0.001F);
        body.linear_velocity = linear + cross(angular, arm);
        if (push != 0.0F && loose[i]) {
            const Vec3 out_dir = at - away_from;
            const float size = length(out_dir);
            if (size > 0.0F) {
                const float scale = push / size;
                body.linear_velocity =
                    body.linear_velocity +
                    Vec3{out_dir.x * scale, out_dir.y * scale, out_dir.z * scale};
            }
        }
        body.angular_velocity = angular;
        body.frozen = !loose[i];
        if (body.frozen) {
            body.linear_velocity = {};
            body.angular_velocity = {};
        }
        ecs.emplace<world::RigidBody3D>(out, body);
        world::Collider3D hull;
        hull.shape = "convex_polygon";
        hull.points = piece.hull;
        ecs.emplace<world::Collider3D>(out, std::move(hull));
        std::vector<world::FractureCut> own_cuts = cuts;
        own_cuts.back().index = static_cast<int>(i);
        FracturePiece3D made_piece{.pieces = settings.pieces,
                                   .seed = settings.seed,
                                   .index = static_cast<int>(i),
                                   .lifetime = loose[i] ? lifetime : 0.0F,
                                   .cuts = {},
                                   .group = {},
                                   .links = {},
                                   .anchored = false};
        if (profile != nullptr) {
            made_piece.cuts = std::move(own_cuts);
            if (connected) {
                made_piece.group = group;
                if (!loose[i]) {
                    made_piece.anchored =
                        own_piece == nullptr
                            ? anchored_by(profile->anchors, piece, whole.first, whole.second)
                            : parent_anchored &&
                                  anchored_by(profile->anchors, piece, whole.first, whole.second);
                }
            }
        }
        ecs.emplace<FracturePiece3D>(out, std::move(made_piece));
        if (profile != nullptr) {
            Destructible3D again = settings;
            again.level = settings.level + 1;
            again.dents.clear();
            again.carves.clear();
            again.state = 0;
            float health =
                profile->health *
                (mean_volume > 0.0F ? static_cast<float>(piece.volume) / mean_volume : 1.0F);
            for (int l = 0; l <= settings.level; ++l) {
                health *= 0.5F;
            }
            again.health = std::max(health, 0.001F);
            ecs.emplace<Destructible3D>(out, std::move(again));
        }
    }
    if (connected) {
        for (std::size_t i = 0; i < pieces.size(); ++i) {
            if (loose[i]) {
                continue;
            }
            auto& links = ecs.get<FracturePiece3D>(made[i]).links;
            for (const auto& [other, area] : pieces[i].neighbors) {
                const auto o = static_cast<std::size_t>(other);
                if (o < made.size() && !loose[o]) {
                    links.push_back(
                        {.piece = std::string(world.id_of(made[o])), .area = area * area_scale});
                }
            }
        }
        const Vec3 size = whole.second - whole.first;
        const auto eps =
            static_cast<float>(0.002F * std::max<real_t>({size.x, size.y, size.z, 1e-3F}));
        for (const world::FractureLink& link : parent_links) {
            const entt::entity other = world.find(link.piece);
            const auto bounds = other != entt::null ? piece_bounds(world, other) : std::nullopt;
            if (!bounds.has_value()) {
                continue;
            }
            std::vector<std::size_t> touch;
            for (std::size_t i = 0; i < pieces.size(); ++i) {
                if (!loose[i] && touching({pieces[i].low, pieces[i].high}, *bounds, eps)) {
                    touch.push_back(i);
                }
            }
            auto& theirs = ecs.get<FracturePiece3D>(other).links;
            std::erase_if(theirs, [&](const world::FractureLink& l) { return l.piece == id; });
            for (const std::size_t i : touch) {
                const float area = link.area / static_cast<float>(touch.size());
                const std::string child(world.id_of(made[i]));
                ecs.get<FracturePiece3D>(made[i]).links.push_back(
                    {.piece = link.piece, .area = area});
                theirs.push_back({.piece = child, .area = area});
            }
        }
        state_of(world).unsettled.insert(group);
    } else if (own_piece != nullptr && !own_piece->links.empty()) {
        for (const world::FractureLink& link : own_piece->links) {
            if (const entt::entity other = world.find(link.piece); other != entt::null) {
                if (auto* there = ecs.try_get<FracturePiece3D>(other); there != nullptr) {
                    std::erase_if(there->links,
                                  [&](const world::FractureLink& l) { return l.piece == id; });
                }
            }
        }
        if (!own_piece->group.empty()) {
            state_of(world).unsettled.insert(own_piece->group);
        }
    }
    world.destroy(entity);
    json::Value data;
    data["pieces"] = std::move(ids);
    world.emit("broken", id, std::move(data));
    return made;
}

namespace {

constexpr float kHitImpulse = 2.0F;

enum class BodyKind : std::uint8_t { Thing, Living, Vehicle };

BodyKind kind_of(const entt::registry& ecs, entt::entity entity) {
    if (ecs.all_of<world::Vehicle3D>(entity)) {
        return BodyKind::Vehicle;
    }
    if (ecs.any_of<world::Ragdoll3D, world::Creature3D, world::Flesh3D, world::NpcAgent>(entity)) {
        return BodyKind::Living;
    }
    if (const auto* instance = ecs.try_get<const world::Model3D>(entity);
        instance != nullptr && (instance->mesh.ends_with(".character.json") ||
                                instance->mesh.ends_with(".creature.json"))) {
        return BodyKind::Living;
    }
    return BodyKind::Thing;
}

entt::entity create_effect(world::World& world, std::string_view body, std::string_view what,
                           bool track_slot = true) {
    DestructionState& state = state_of(world);
    const std::string base = std::string(body.empty() ? "damage" : body) + "_" + std::string(what);
    SlotPool& pool = state.effect_slots[base];
    while (true) {
        std::size_t n = 0;
        if (!pool.free_slots.empty()) {
            n = pool.free_slots.back();
            pool.free_slots.pop_back();
        } else {
            n = pool.next++;
        }
        const std::string id = n == 1 ? base : base + "_" + std::to_string(n);
        if (world.find(id) != entt::null) {
            continue;
        }
        auto made = world.acquire_pooled(id);
        if (!made) {
            if (pool.free_slots.size() < 256) {
                pool.free_slots.push_back(n);
            }
            if (pool.free_slots.size() + 1 == pool.next) {
                state.effect_slots.erase(base);
            }
            return entt::null;
        }
        if (track_slot) {
            state.owned_effect_slots.insert_or_assign(made.value(),
                                                      SlotRef{.base = base, .slot = n});
        } else {
            if (pool.free_slots.size() < 256) {
                pool.free_slots.push_back(n);
            }
            if (pool.free_slots.size() + 1 == pool.next) {
                state.effect_slots.erase(base);
            }
        }
        return made.value();
    }
}

void release_effect(world::World& world, DestructionState& state, entt::entity entity) {
    if (const auto found = state.owned_effect_slots.find(entity);
        found != state.owned_effect_slots.end()) {
        const std::string base = found->second.base;
        const std::size_t slot = found->second.slot;
        state.owned_effect_slots.erase(found);
        if (const auto pool_it = state.effect_slots.find(base);
            pool_it != state.effect_slots.end()) {
            SlotPool& pool = pool_it->second;
            if (pool.free_slots.size() < 256) {
                pool.free_slots.push_back(slot);
            }
            if (pool.free_slots.size() + 1 == pool.next) {
                state.effect_slots.erase(pool_it);
            }
        }
    }
    world.release_pooled(entity);
}

world::Transform3D placed_at(Vec3 position, Vec3 rotation) {
    world::Transform3D out;
    out.position = position;
    out.rotation = rotation;
    return out;
}

Vec3 normalized_or(Vec3 v, Vec3 fallback) {
    const float l = length(v);
    return l > 1e-6F ? v * (1.0F / l) : fallback;
}

world::Affine3D facing(Vec3 out) {
    world::Affine3D basis;
    basis.y = out;
    const Vec3 side = std::abs(out.y) < 0.9F ? Vec3{0.0F, 1.0F, 0.0F} : Vec3{1.0F, 0.0F, 0.0F};
    basis.x = normalized_or(cross(side, out), {1.0F, 0.0F, 0.0F});
    basis.z = cross(basis.x, out);
    return basis;
}

std::string leave_particles(world::World& world, std::string_view body, std::string_view what,
                            const world::ParticleEffect& effect, Vec3 at, Vec3 out, float scale) {
    const int amount = static_cast<int>(
        std::lround(static_cast<float>(effect.amount) * std::clamp(scale, 0.0F, 1.0F)));
    if (amount <= 0) {
        return {};
    }
    const entt::entity made = create_effect(world, body, what);
    if (made == entt::null) {
        return {};
    }
    auto& ecs = world.ecs();
    const bool dust = what == "dust";
    Vec3 down{0.0F, -9.8F, 0.0F};
    if (const detail::Space* space = detail::find_space(world); space != nullptr) {
        down = space->settings().gravity_vector * space->settings().gravity;
    }
    world::Emitter3D particles;
    particles.amount = amount;
    particles.lifetime = effect.lifetime;
    particles.one_shot = true;
    particles.burst = 1.0F;
    particles.randomness = 0.5F;
    particles.lifetime_randomness = 0.3F;
    particles.seed = static_cast<int>(fnv1a_32(world.id_of(made)) & 0x7FFFFFFFU);
    particles.direction = out;
    particles.spread = effect.spread;
    particles.initial_velocity_min = effect.speed * 0.5F;
    particles.initial_velocity_max = effect.speed;
    particles.gravity = down * effect.gravity;
    particles.color = effect.color;
    if (dust) {
        particles.damping_min = effect.speed;
        particles.damping_max = effect.speed;
        particles.scale_amount_curve = {Vec2{0.0F, 0.4F}, Vec2{1.0F, 1.0F}};
        particles.color_ramp = {
            world::GradientPoint{.offset = 0.0F, .color = {1.0F, 1.0F, 1.0F, 1.0F}},
            world::GradientPoint{.offset = 1.0F, .color = {1.0F, 1.0F, 1.0F, 0.0F}}};
    } else {
        particles.angle_max = 360.0F;
        particles.angular_velocity_min = -360.0F;
        particles.angular_velocity_max = 360.0F;
        particles.scale_amount_min = 0.5F;
    }
    ecs.emplace<world::Transform3D>(made, placed_at(at, {}));
    ecs.emplace<world::Emitter3D>(made, std::move(particles));
    const float size = effect.size;
    if (dust) {
        ecs.emplace<world::SphereGeometry>(
            made, world::SphereGeometry{
                      .radius = size * 0.5F, .height = size, .radial_segments = 8, .rings = 4});
    } else {
        ecs.emplace<world::BoxGeometry>(made,
                                        world::BoxGeometry{.size = {size, size * 0.6F, size}});
    }
    world::Surface3D material;
    material.vertex_color_use_as_albedo = true;
    if (dust || effect.color.w < 1.0F) {
        material.transparency = "alpha";
    }
    if (dust) {
        material.shading = "unshaded";
    }
    ecs.emplace<world::Surface3D>(made, std::move(material));
    ecs.emplace<world::DamageEffect>(
        made, world::DamageEffect{.lifetime = effect.lifetime * 1.5F, .body = std::string(body)});
    return std::string(world.id_of(made));
}

std::vector<std::string> leave_effects(world::World& world, std::string_view body,
                                       const world::EffectSet& set, Vec3 at, Vec3 out,
                                       float scale) {
    std::vector<std::string> made;
    if (set.empty()) {
        return made;
    }
    auto& ecs = world.ecs();
    for (const auto& [what, effect] :
         {std::pair<std::string_view, const world::ParticleEffect*>{"debris", &set.debris},
          std::pair<std::string_view, const world::ParticleEffect*>{"dust", &set.dust}}) {
        if (std::string id = leave_particles(world, body, what, *effect, at, out, scale);
            !id.empty()) {
            made.push_back(std::move(id));
        }
    }
    if (!set.decal.texture.empty()) {
        if (const entt::entity decal = create_effect(world, body, "decal"); decal != entt::null) {
            const float size = set.decal.size;
            ecs.emplace<world::Transform3D>(decal, placed_at(at, world::euler(facing(out))));
            world::Decal look;
            look.size = {size, size, size};
            look.texture_albedo = set.decal.texture;
            look.tint = set.decal.modulate;
            ecs.emplace<world::Decal>(decal, std::move(look));
            ecs.emplace<world::DamageEffect>(
                decal,
                world::DamageEffect{.lifetime = set.decal.lifetime, .body = std::string(body)});
            made.emplace_back(world.id_of(decal));
        }
    }
    if (!set.sound.stream.empty()) {
        if (const entt::entity sound = create_effect(world, body, "sound"); sound != entt::null) {
            ecs.emplace<world::Transform3D>(sound, placed_at(at, {}));
            world::SoundPlayer3D player;
            player.stream = set.sound.stream;
            player.volume_db = set.sound.volume_db;
            player.pitch = set.sound.pitch_scale;
            player.bus = set.sound.bus;
            player.autoplay = true;
            player.playing = true;
            ecs.emplace<world::SoundPlayer3D>(sound, std::move(player));
            ecs.emplace<world::DamageEffect>(
                sound,
                world::DamageEffect{.lifetime = set.sound.lifetime, .body = std::string(body)});
            made.emplace_back(world.id_of(sound));
        }
    }
    if (!set.vfx.empty()) {
        if (const entt::entity vfx = create_effect(world, body, "vfx", false); vfx != entt::null) {
            ecs.emplace<world::Transform3D>(vfx, placed_at(at, world::euler(facing(out))));
            world::VisualEffect3D effect;
            effect.recipe = set.vfx;
            effect.parameters["strength"] = static_cast<double>(std::clamp(scale, 0.0F, 1.0F));
            effect.free_on_finish = true;
            ecs.emplace<world::VisualEffect3D>(vfx, std::move(effect));
            made.emplace_back(world.id_of(vfx));
        }
    }
    return made;
}

Vec3 middle_of(const world::World& world, entt::entity entity) {
    const world::Tree3D tree(world);
    const world::Affine3D global = tree.global(entity);
    if (kind_of(world.ecs(), entity) == BodyKind::Thing) {
        if (const auto bounds = mesh_bounds(world, entity); bounds.has_value()) {
            return global.apply((bounds->first + bounds->second) * 0.5F);
        }
    }
    return global.origin;
}

void hit_ragdoll_at(world::World& world, entt::entity entity, Vec3 at, Vec3 way, float dealt) {
    const std::map<std::string, entt::entity> bones = scene3d::ragdoll_bones(world, entity);
    if (bones.empty()) {
        return;
    }
    const world::Tree3D tree(world);
    std::string nearest;
    float best = 1e30F;
    for (const auto& [bone, body] : bones) {
        const float d = length(tree.global(body).origin - at);
        if (d < best) {
            best = d;
            nearest = bone;
        }
    }
    if (auto hit = scene3d::hit_ragdoll(world, entity, nearest, way * (dealt * kHitImpulse));
        !hit) {
        log::warn("a hit can't reach a ragdoll",
                  {{"id", std::string(world.id_of(entity))}, {"error", hit.error().message}});
    }
}

void hurt(world::World& world, entt::entity entity, std::optional<Vec3> at,
          std::optional<Vec3> direction, float dealt) {
    if (!world.ecs().all_of<world::Ragdoll3D>(entity)) {
        return;
    }
    const Vec3 middle = middle_of(world, entity);
    const Vec3 where = at.value_or(middle);
    const Vec3 way = direction.has_value() ? normalized_or(*direction, {0.0F, 0.0F, -1.0F})
                                           : normalized_or(middle - where, {0.0F, 0.0F, -1.0F});
    hit_ragdoll_at(world, entity, where, way, dealt);
}

void finish(world::World& world, entt::entity entity, BodyKind kind, std::string_view by) {
    auto& ecs = world.ecs();
    json::Value data;
    if (!by.empty()) {
        data["by"] = std::string(by);
    }
    if (kind == BodyKind::Vehicle) {
        auto& vehicle = ecs.get<world::Vehicle3D>(entity);
        vehicle.enabled = false;
        vehicle.controls = {};
        world.emit("wrecked", world.id_of(entity), std::move(data));
        return;
    }
    if (auto* ragdoll = ecs.try_get<world::Ragdoll3D>(entity); ragdoll != nullptr) {
        ragdoll->state = "limp";
        ragdoll->rest_state = "limp";
    }
    if (auto* creature = ecs.try_get<world::Creature3D>(entity); creature != nullptr) {
        creature->enabled = false;
        creature->mind.mode = "dead";
        creature->mind.velocity = {};
    }
    world.emit("killed", world.id_of(entity), std::move(data));
}

bool may_cut(world::World& world, const world::DamageProfile* profile,
             const Destructible3D& destructible) {
    DestructionState& state = state_of(world);
    if (state.budget < 0) {
        return true;
    }
    int pieces = destructible.pieces;
    if (profile != nullptr) {
        pieces =
            destructible.level == 0 ? profile->fracture.pieces : profile->fracture.level_pieces;
    }
    const detail::Space* space = detail::find_space(world);
    const int full = space != nullptr ? space->settings().break_budget : 0;
    if (state.budget < pieces && state.budget < full) {
        return false;
    }
    state.budget = std::max(state.budget - std::max(pieces, 1), 0);
    return true;
}

Result<void> break_now(world::World& world, entt::entity entity,
                       const world::DamageProfile* profile, float push, std::optional<Vec3> at,
                       DamageReport& report) {
    const std::string id(world.id_of(entity));
    const Vec3 where = at.value_or(middle_of(world, entity));
    auto broken = break_body(world, entity, push, at);
    if (!broken) {
        return broken.error();
    }
    report.broke = true;
    for (const entt::entity made : broken.value()) {
        report.pieces.emplace_back(world.id_of(made));
    }
    if (profile != nullptr) {
        for (std::string& made :
             leave_effects(world, id, profile->effects.broken, where, {0.0F, 1.0F, 0.0F}, 1.0F)) {
            report.effects.push_back(std::move(made));
        }
    }
    return {};
}

}

Result<DamageReport> damage_body(world::World& world, entt::entity entity, float amount,
                                 std::string_view kind, std::optional<Vec3> at, float push,
                                 std::optional<Vec3> direction, std::string_view by) {
    auto& ecs = world.ecs();
    auto* destructible = world.valid(entity) ? ecs.try_get<Destructible3D>(entity) : nullptr;
    if (destructible == nullptr) {
        return Error{.code = ErrorCode::InvalidArgument, .message = "has no Destructible3D"};
    }
    DamageReport report;
    report.id = std::string(world.id_of(entity));
    std::shared_ptr<const world::DamageProfile> keep;
    const world::DamageProfile* profile = profile_of(world, *destructible, keep);
    if (profile == nullptr) {
        if (!destructible->profile.empty()) {
            auto loaded = world::load_damage(world, destructible->profile, destructible->overrides);
            return Error{.code = ErrorCode::InvalidArgument,
                         .message = loaded ? "its profile can't be read" : loaded.error().message};
        }
        report.dealt = std::max(amount, 0.0F);
        if (report.dealt < destructible->damage_threshold || report.dealt <= 0.0F) {
            return report;
        }
        auto broken = break_body(world, entity, push, at);
        if (!broken) {
            return broken.error();
        }
        report.broke = true;
        for (const entt::entity piece : broken.value()) {
            report.pieces.emplace_back(world.id_of(piece));
        }
        return report;
    }
    const BodyKind body = kind_of(ecs, entity);
    const float full = destructible->health < 0.0F ? profile->health : destructible->health;
    if (full <= 0.0F && body != BodyKind::Thing) {
        return report;
    }
    report.dealt = world::damage_taken(*profile, amount, kind);
    report.health = std::max(full - report.dealt, 0.0F);
    destructible->health = report.health;
    const int before = destructible->state;
    const bool piece = ecs.all_of<FracturePiece3D>(entity);
    const int state = piece ? before : world::damage_state(*profile, report.health);
    report.state = state;
    if (state != before) {
        destructible->state = state;
        show_state(world, entity, *profile, before, state);
    }
    if (report.health > 0.0F && body == BodyKind::Thing) {
        report.deformed = deform_body(world, entity, *profile, report.dealt, kind, at, direction);
    }
    if (report.dealt > 0.0F) {
        json::Value data;
        data["dealt"] = report.dealt;
        data["health"] = report.health;
        data["kind"] = std::string(kind);
        if (state != before) {
            data["state"] = state;
        }
        if (!report.deformed.empty()) {
            data["deformed"] = report.deformed;
        }
        if (!by.empty()) {
            data["by"] = std::string(by);
        }
        world.emit("damaged", report.id, std::move(data));
        if (at.has_value() && !profile->effects.hit.empty()) {
            const Vec3 middle = middle_of(world, entity);
            const Vec3 out = direction.has_value()
                                 ? normalized_or(*direction * -1.0F, {0.0F, 1.0F, 0.0F})
                                 : normalized_or(*at - middle, {0.0F, 1.0F, 0.0F});
            const float scale = report.dealt / std::max(profile->effects.hit_scale, 1e-6F);
            report.effects = leave_effects(world, report.id, profile->effects.hit, *at, out, scale);
        }
        if (body == BodyKind::Living && report.health > 0.0F) {
            hurt(world, entity, at, direction, report.dealt);
        }
    }
    if (report.health > 0.0F || report.dealt <= 0.0F) {
        return report;
    }
    if (body != BodyKind::Thing) {
        const Vec3 where = middle_of(world, entity);
        if (body == BodyKind::Living) {
            if (ecs.all_of<world::Ragdoll3D>(entity)) {
                hit_ragdoll_at(world, entity, at.value_or(where),
                               direction.value_or(Vec3{0.0F, 0.0F, -1.0F}), report.dealt);
            }
            report.killed = true;
        } else {
            report.wrecked = true;
        }
        finish(world, entity, body, by);
        for (std::string& made : leave_effects(world, report.id, profile->effects.broken, where,
                                               {0.0F, 1.0F, 0.0F}, 1.0F)) {
            report.effects.push_back(std::move(made));
        }
        return report;
    }
    bool breaks =
        profile->fracture.pattern != "none" && destructible->level < profile->fracture.levels;
    if (breaks && piece && profile->fracture.min_size > 0.0F) {
        if (const auto bounds = piece_bounds(world, entity); bounds.has_value()) {
            const Vec3 size = scaled(bounds->second - bounds->first,
                                     ecs.all_of<world::Transform3D>(entity)
                                         ? ecs.get<const world::Transform3D>(entity).scale
                                         : Vec3{1.0F, 1.0F, 1.0F});
            breaks = std::max({std::abs(size.x), std::abs(size.y), std::abs(size.z)}) >=
                     profile->fracture.min_size;
        }
    }
    if (breaks) {
        if (!may_cut(world, profile, *destructible)) {
            state_of(world).pending.push_back({.id = report.id, .at = at, .push = push});
            report.queued = true;
            return report;
        }
        if (auto broken = break_now(world, entity, profile, push, at, report); !broken) {
            return broken.error();
        }
    } else if (piece) {
        const bool was_standing = ecs.all_of<world::RigidBody3D>(entity) &&
                                  ecs.get<const world::RigidBody3D>(entity).frozen;
        set_loose(world, entity, profile->debris.lifetime);
        report.fell = was_standing;
    }
    return report;
}

std::vector<DamageReport> damage_area(world::World& world, Vec3 center, float radius, float amount,
                                      std::string_view kind, float push, std::string_view by) {
    std::vector<DamageReport> out;
    const world::Tree3D tree(world);
    std::vector<std::pair<entt::entity, float>> hit;
    for (const entt::entity entity : world.ecs().view<const Destructible3D>()) {
        float distance = 0.0F;
        if (world.ecs().all_of<world::Terrain3D>(entity)) {
            const auto over = over_terrain(world, entity, center);
            if (!over.has_value()) {
                continue;
            }
            distance = std::abs(over->above);
        } else {
            const world::Affine3D global = tree.global(entity);
            Vec3 near = global.origin;
            if (kind_of(world.ecs(), entity) == BodyKind::Thing) {
                if (const auto bounds = mesh_bounds(world, entity); bounds.has_value()) {
                    near = global.apply(clamped(global.inverse().apply(center), *bounds));
                }
            }
            distance = length(near - center);
        }
        if (distance <= radius) {
            hit.emplace_back(entity, radius > 0.0F ? 1.0F - (distance / radius) : 1.0F);
        }
    }
    std::ranges::sort(hit, {}, [](const auto& h) { return entt::to_entity(h.first); });
    for (const auto& [entity, falloff] : hit) {
        if (!world.valid(entity)) {
            continue;
        }
        auto report = damage_body(world, entity, amount * falloff, kind, center, push * falloff,
                                  std::nullopt, by);
        if (report) {
            out.push_back(std::move(report.value()));
        }
    }
    return out;
}

std::vector<std::string> settle_group(world::World& world, std::string_view group) {
    auto& ecs = world.ecs();
    std::vector<entt::entity> members;
    for (const auto [entity, piece] : ecs.view<FracturePiece3D>().each()) {
        if (piece.group == group) {
            members.push_back(entity);
        }
    }
    std::ranges::sort(members, {}, [](entt::entity e) { return entt::to_entity(e); });
    std::unordered_map<std::string, std::size_t> index;
    std::vector<entt::entity> standing;
    for (const entt::entity entity : members) {
        const auto* rigid = ecs.try_get<const world::RigidBody3D>(entity);
        if (rigid != nullptr && rigid->frozen) {
            index.emplace(std::string(world.id_of(entity)), standing.size());
            standing.push_back(entity);
        }
    }
    const world::Tree3D tree(world);
    float gravity = 9.8F;
    if (const detail::Space* space = detail::find_space(world); space != nullptr) {
        gravity = space->settings().gravity;
    }
    std::vector<world::StressPiece> stress(standing.size());
    std::shared_ptr<const world::DamageProfile> keep;
    const world::DamageProfile* profile = nullptr;
    for (std::size_t i = 0; i < standing.size(); ++i) {
        const entt::entity entity = standing[i];
        auto& piece = ecs.get<FracturePiece3D>(entity);
        std::erase_if(piece.links,
                      [&](const world::FractureLink& l) { return !index.contains(l.piece); });
        if (profile == nullptr) {
            if (const auto* d = ecs.try_get<const Destructible3D>(entity); d != nullptr) {
                profile = profile_of(world, *d, keep);
            }
        }
        Vec3 middle = tree.global(entity).origin;
        if (const auto bounds = piece_bounds(world, entity); bounds.has_value()) {
            middle = tree.global(entity).apply((bounds->first + bounds->second) * 0.5F);
        }
        stress[i].center = middle;
        stress[i].weight = ecs.get<const world::RigidBody3D>(entity).mass * gravity;
        stress[i].anchored = piece.anchored;
        for (const world::FractureLink& link : piece.links) {
            stress[i].links.emplace_back(index.at(link.piece), link.area);
        }
    }
    std::vector<std::string> fell;
    if (profile == nullptr) {
        return fell;
    }
    const world::StressResult result =
        world::settle_stress(stress, profile->strength, profile->compression, {0.0F, 1.0F, 0.0F});
    for (const auto& [a, b] : result.broken) {
        auto& first = ecs.get<FracturePiece3D>(standing[a]).links;
        auto& second = ecs.get<FracturePiece3D>(standing[b]).links;
        const std::string a_id(world.id_of(standing[a]));
        const std::string b_id(world.id_of(standing[b]));
        std::erase_if(first, [&](const world::FractureLink& l) { return l.piece == b_id; });
        std::erase_if(second, [&](const world::FractureLink& l) { return l.piece == a_id; });
    }
    for (std::size_t i = 0; i < standing.size(); ++i) {
        if (result.falls[i]) {
            fell.emplace_back(world.id_of(standing[i]));
            set_loose(world, standing[i], profile->debris.lifetime);
        }
    }
    if (!fell.empty()) {
        json::Value data;
        json::Array ids;
        for (const std::string& f : fell) {
            ids.emplace_back(f);
        }
        data["pieces"] = std::move(ids);
        data["links_broken"] = static_cast<std::int64_t>(result.broken.size());
        world.emit("collapsed", group, std::move(data));
    }
    return fell;
}

namespace detail {

void break_and_age(world::World& world, Space& space, float seconds) {
    auto& ecs = world.ecs();
    DestructionState& state = state_of(world);
    if (!state.started) {
        state.started = true;
        for (const auto [entity, piece] : ecs.view<const FracturePiece3D>().each()) {
            if (!piece.group.empty() && !piece.links.empty()) {
                state.unsettled.insert(piece.group);
            }
        }
    }
    const int budget = space.settings().break_budget;
    state.budget = budget > 0 ? budget : -1;
    std::vector<DestructionState::Pending> waiting;
    waiting.swap(state.pending);
    for (const DestructionState::Pending& pending : waiting) {
        const entt::entity entity = world.find(pending.id);
        const auto* destructible =
            entity != entt::null ? ecs.try_get<const Destructible3D>(entity) : nullptr;
        if (destructible == nullptr || destructible->health != 0.0F) {
            continue;
        }
        std::shared_ptr<const world::DamageProfile> keep;
        const world::DamageProfile* profile = profile_of(world, *destructible, keep);
        if (!may_cut(world, profile, *destructible)) {
            state.pending.push_back(pending);
            continue;
        }
        DamageReport report;
        if (auto broken = break_now(world, entity, profile, pending.push, pending.at, report);
            !broken) {
            log::warn("a Destructible3D can't break",
                      {{"id", pending.id}, {"error", broken.error().message}});
        }
    }
    std::unordered_map<entt::entity, Space::Impact> impacts = space.take_impacts();
    if (!impacts.empty()) {
        std::vector<std::pair<entt::entity, Space::Impact>> hit;
        for (const entt::entity entity : ecs.view<const Destructible3D>()) {
            if (const auto found = impacts.find(entity); found != impacts.end()) {
                hit.emplace_back(entity, found->second);
            }
        }
        for (const auto& [entity, impact] : hit) {
            if (!world.valid(entity)) {
                continue;
            }
            const auto& destructible = ecs.get<const Destructible3D>(entity);
            if (destructible.profile.empty()) {
                if (auto broken = break_body(world, entity); !broken) {
                    log::warn("a Destructible3D can't break",
                              {{"id", std::string(world.id_of(entity))},
                               {"error", broken.error().message}});
                }
                continue;
            }
            std::shared_ptr<const world::DamageProfile> keep;
            const world::DamageProfile* profile = profile_of(world, destructible, keep);
            if (profile == nullptr) {
                continue;
            }
            const float past = impact.impulse - profile->impact_threshold;
            if (auto damaged = damage_body(world, entity, past * profile->impact_damage, "impact",
                                           impact.point, 0.0F);
                !damaged) {
                log::warn("a Destructible3D can't break", {{"id", std::string(world.id_of(entity))},
                                                           {"error", damaged.error().message}});
            }
        }
    }
    for (const auto [entity, piece] : ecs.view<FracturePiece3D>().each()) {
        for (const world::FractureLink& link : piece.links) {
            const entt::entity other = world.find(link.piece);
            const auto* rigid =
                other != entt::null ? ecs.try_get<const world::RigidBody3D>(other) : nullptr;
            if (rigid == nullptr || !rigid->frozen) {
                state.unsettled.insert(piece.group);
                break;
            }
        }
    }
    while (!state.unsettled.empty()) {
        const std::string group = *state.unsettled.begin();
        state.unsettled.erase(state.unsettled.begin());
        (void)settle_group(world, group);
    }
    state.budget = -1;
    std::vector<entt::entity> gone_pieces;
    std::vector<entt::entity> gone_effects;
    for (const auto [entity, piece] : ecs.view<FracturePiece3D>().each()) {
        if (piece.lifetime <= 0.0F) {
            continue;
        }
        piece.lifetime -= seconds;
        if (piece.lifetime <= 0.0F) {
            gone_pieces.push_back(entity);
        }
    }
    for (const auto [entity, effect, placed] :
         ecs.view<world::DamageEffect, const world::Transform3D>().each()) {
        if (effect.lifetime <= 0.0F) {
            continue;
        }
        effect.lifetime -= seconds;
        if (effect.lifetime <= 0.0F) {
            gone_effects.push_back(entity);
        }
    }
    for (const entt::entity entity : gone_pieces) {
        world.destroy(entity);
    }
    for (const entt::entity entity : gone_effects) {
        release_effect(world, state, entity);
    }
}

}

}
