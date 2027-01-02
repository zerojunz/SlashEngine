// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#include "slash/scene3d/scene3d.hpp"

#include "small_helpers.hpp"
#include "world_access.hpp"

#include "slash/asset/assets.hpp"
#include "slash/core/json.hpp"
#include "slash/core/log.hpp"
#include "slash/core/math.hpp"
#include "slash/core/text.hpp"
#include "slash/procedural/foliage.hpp"
#include "slash/procedural/texture.hpp"
#include "slash/render/image.hpp"
#include "slash/render/light.hpp"
#include "slash/scene3d/blend_shapes.hpp"
#include "slash/scene3d/bone_attachment.hpp"
#include "slash/scene3d/cloth.hpp"
#include "slash/scene3d/cluster_streaming.hpp"
#include "slash/scene3d/csg.hpp"
#include "slash/scene3d/flesh.hpp"
#include "slash/scene3d/fluid.hpp"
#include "slash/scene3d/fracture.hpp"
#include "slash/scene3d/gpu_particles.hpp"
#include "slash/scene3d/grains.hpp"
#include "slash/scene3d/gridmap.hpp"
#include "slash/scene3d/hair.hpp"
#include "slash/scene3d/ik.hpp"
#include "slash/scene3d/lightmap.hpp"
#include "slash/scene3d/material.hpp"
#include "slash/scene3d/particle_collision.hpp"
#include "slash/scene3d/particles.hpp"
#include "slash/scene3d/ragdoll.hpp"
#include "slash/scene3d/soft_body.hpp"
#include "slash/scene3d/splats.hpp"
#include "slash/scene3d/standard_head.hpp"
#include "slash/scene3d/streaming.hpp"
#include "slash/scene3d/terrain.hpp"
#include "slash/scene3d/virtual_geometry.hpp"
#include "slash/scene3d/voxel_gi.hpp"
#include "slash/world/hair.hpp"
#include "slash/world/path.hpp"
#include "slash/world/serialize.hpp"
#include "slash/world/water.hpp"
#include "slash/world/wind.hpp"
#include "slash/world/world.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <variant>

namespace slash::scene3d {

namespace {

constexpr std::uint32_t kAllIndices = std::numeric_limits<std::uint32_t>::max();

constexpr float kDegrees = 180.0F / std::numbers::pi_v<float>;
constexpr float kRadians = std::numbers::pi_v<float> / 180.0F;

Vec3 scaled(Vec3 v, float s) {
    return {v.x * s, v.y * s, v.z * s};
}

float dot(Vec3 a, Vec3 b) {
    return (a.x * b.x) + (a.y * b.y) + (a.z * b.z);
}

Vec3 normalized(Vec3 v) {
    const float length = std::sqrt(dot(v, v));
    return length == 0.0F ? v : scaled(v, 1.0F / length);
}

std::array<float, 3> rgb(const Vec4& color) {
    return {color.x, color.y, color.z};
}

using detail::made;

bool under_virtual_texture(const world::World& world, const world::Tree3D& tree,
                           entt::entity entity) {
    for (entt::entity above = tree.parent(entity); above != entt::null;
         above = tree.parent(above)) {
        if (world.ecs().all_of<world::VirtualTexture3D>(above)) {
            return true;
        }
    }
    return false;
}

class Hash {
public:
    template <typename T>
    void add(const T& value) {
        std::array<unsigned char, sizeof(T)> bytes{};
        std::memcpy(bytes.data(), &value, sizeof(T));
        for (const unsigned char byte : bytes) {
            mix(byte);
        }
    }
    void add(const std::string& text) {
        for (const char c : text) {
            mix(static_cast<unsigned char>(c));
        }
        mix(0);
    }
    [[nodiscard]] std::uint64_t value() const { return value_; }

private:
    void mix(unsigned char byte) {
        value_ ^= byte;
        value_ *= 1099511628211ULL;
    }
    std::uint64_t value_ = 14695981039346656037ULL;
};

std::vector<std::span<const std::uint32_t>> lod_spans(const std::vector<SurfaceLod>& lods) {
    const std::size_t count = std::min<std::size_t>(lods.size(), render::kMaxMeshLods - 1U);
    std::vector<std::span<const std::uint32_t>> out;
    out.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        out.emplace_back(lods[i].indices);
    }
    return out;
}

std::vector<float> lod_distances(const std::vector<SurfaceLod>& lods) {
    const std::size_t count = std::min<std::size_t>(lods.size(), render::kMaxMeshLods - 1U);
    std::vector<float> out;
    out.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        out.push_back(lods[i].distance);
    }
    return out;
}

Bounds bounds_of(std::span<const render::Vertex3D> vertices) {
    if (vertices.empty()) {
        return {};
    }
    const auto& first = vertices.front().position;
    Bounds out{.min = {first[0], first[1], first[2]}, .max = {first[0], first[1], first[2]}};
    for (const render::Vertex3D& vertex : vertices) {
        const auto& p = vertex.position;
        out.min = {std::min<real_t>(out.min.x, p[0]), std::min<real_t>(out.min.y, p[1]),
                   std::min<real_t>(out.min.z, p[2])};
        out.max = {std::max<real_t>(out.max.x, p[0]), std::max<real_t>(out.max.y, p[1]),
                   std::max<real_t>(out.max.z, p[2])};
    }
    return out;
}

render::TextureChannel channel_of(const std::string& name) {
    if (name == "green") {
        return render::TextureChannel::Green;
    }
    if (name == "blue") {
        return render::TextureChannel::Blue;
    }
    if (name == "alpha") {
        return render::TextureChannel::Alpha;
    }
    if (name == "gray") {
        return render::TextureChannel::Gray;
    }
    return render::TextureChannel::Red;
}

render::Image multiply_projector(const render::Image& pattern, const render::Image& texture) {
    render::Image out = pattern;
    for (std::uint32_t y = 0; y < pattern.height; ++y) {
        const std::uint32_t ty = (y * texture.height) / pattern.height;
        for (std::uint32_t x = 0; x < pattern.width; ++x) {
            const std::uint32_t tx = (x * texture.width) / pattern.width;
            const std::size_t at = ((std::size_t{y} * pattern.width) + x) * 4;
            const std::size_t from = ((std::size_t{ty} * texture.width) + tx) * 4;
            for (std::size_t c = 0; c < 4; ++c) {
                const std::uint32_t product =
                    std::uint32_t{pattern.pixels[at + c]} * std::uint32_t{texture.pixels[from + c]};
                out.pixels[at + c] = static_cast<std::uint8_t>((product + 127U) / 255U);
            }
        }
    }
    return out;
}

template <typename T>
render::Light3D light_base(const T& light, render::LightType type, bool units) {
    render::Light3D out;
    out.type = type;
    out.color = rgb(light.light_color);
    out.energy = light.light_negative ? -light.light_energy : light.light_energy;
    if (units) {
        out.color = render::tint_by_temperature(out.color, light.light_temperature);
        if constexpr (std::is_same_v<T, world::SunLight3D>) {
            out.energy *= render::directional_light_units(light.light_intensity_lux);
        } else if constexpr (std::is_same_v<T, world::PointLight3D>) {
            out.energy *= render::omni_light_units(light.light_intensity_lumens);
        } else {
            out.energy *= render::spot_light_units(light.light_intensity_lumens);
        }
    }
    out.specular = light.light_specular;
    out.cull_mask = light.lit_layers;
    out.shadow = light.shadow_enabled;
    out.shadow_bias = light.shadow_bias;
    out.shadow_normal_bias = light.shadow_normal_bias;
    out.shadow_transmittance_bias = light.shadow_transmittance_bias;
    out.shadow_opacity = light.shadow_opacity;
    out.shadow_reverse_cull_face = light.shadow_reverse_cull_face;
    out.shadow_caster_mask = light.shadow_caster_mask;
    out.baked = light.light_bake_mode == "static";
    out.volumetric_fog_energy = light.light_volumetric_fog_energy;
    out.indirect_energy = light.light_bake_mode == "disabled" ? 0.0F : light.light_indirect_energy;
    return out;
}

render::DirectionalShadowMode shadow_mode_of(const std::string& name) {
    if (name == "orthogonal") {
        return render::DirectionalShadowMode::Orthogonal;
    }
    if (name == "parallel_2_splits") {
        return render::DirectionalShadowMode::Parallel2Splits;
    }
    if (name == "virtual") {
        return render::DirectionalShadowMode::Virtual;
    }
    return render::DirectionalShadowMode::Parallel4Splits;
}

render::ShadowCasting casting_of(const std::string& name) {
    if (name == "off") {
        return render::ShadowCasting::Off;
    }
    if (name == "double_sided") {
        return render::ShadowCasting::DoubleSided;
    }
    if (name == "shadows_only") {
        return render::ShadowCasting::ShadowsOnly;
    }
    return render::ShadowCasting::On;
}

std::optional<render::ShadowCasting> casting_for(const std::string& name, std::uint32_t layers,
                                                 std::uint32_t cull_mask) {
    const render::ShadowCasting casting = casting_of(name);
    if ((layers & cull_mask) == 0) {
        if (casting == render::ShadowCasting::Off) {
            return std::nullopt;
        }
        return render::ShadowCasting::ShadowsOnly;
    }
    return casting;
}

template <class Texture>
void fill_model_textures(render::Material3D& out, const ModelMaterial& from,
                         const Texture& texture) {
    out.albedo_texture = texture(from.albedo_image, true, render::MipMode::Srgb);
    out.metallic_texture = texture(from.metallic_image, false, render::MipMode::Linear);
    out.roughness_texture = from.roughness_image == from.metallic_image
                                ? out.metallic_texture
                                : texture(from.roughness_image, false, render::MipMode::Linear);
    if (from.standard.normal_enabled) {
        out.normal_texture = texture(from.normal_image, false, render::MipMode::Normal);
    }
    if (from.standard.emission_enabled) {
        out.emission_texture = texture(from.emission_image, true, render::MipMode::Srgb);
    }
    if (from.scatter_image >= 0) {
        out.skin.scatter_texture = texture(from.scatter_image, false, render::MipMode::Linear);
    }
    if (from.cavity_image >= 0) {
        out.skin.cavity_texture = texture(from.cavity_image, false, render::MipMode::Linear);
    }
}

std::vector<std::uint32_t> without_torn(const std::vector<std::uint32_t>& all,
                                        const std::vector<int>& torn_triangles) {
    std::vector<std::uint32_t> indices;
    indices.reserve(all.size());
    auto torn = torn_triangles.begin();
    for (std::size_t i = 0; i + 2 < all.size(); i += 3) {
        const auto triangle = static_cast<int>(i / 3);
        while (torn != torn_triangles.end() && *torn < triangle) {
            ++torn;
        }
        if (torn == torn_triangles.end() || *torn != triangle) {
            indices.insert(indices.end(), {all[i], all[i + 1], all[i + 2]});
        }
    }
    return indices;
}

std::vector<std::uint32_t> repeated_indices(std::size_t corners,
                                            const std::vector<std::uint32_t>& indices,
                                            std::size_t amount) {
    std::vector<std::uint32_t> all;
    const std::size_t count = indices.empty() ? corners : indices.size();
    all.reserve(count * amount);
    for (std::size_t n = 0; n < amount; ++n) {
        const auto base = static_cast<std::uint32_t>(n * corners);
        for (std::size_t k = 0; k < count; ++k) {
            all.push_back(base + (indices.empty() ? static_cast<std::uint32_t>(k) : indices[k]));
        }
    }
    return all;
}

Result<render::TextureId> upload_image(render::RenderDevice& device, const render::Image& image,
                                       render::Filter filter, bool mipmaps = false,
                                       std::uint8_t max_anisotropy = 1, bool srgb = false,
                                       render::MipMode mip_mode = render::MipMode::Srgb) {
    auto prepared = render::prepare_image_texture(image, device, filter, mipmaps, max_anisotropy,
                                                  srgb, mip_mode);
    if (!prepared) {
        return prepared.error();
    }
    return device.create_texture(prepared.value().desc, prepared.value().texels());
}

struct Shone {
    std::size_t place = 0;
    entt::entity entity = entt::null;
    render::Light3D light;
};

template <typename T>
void add_lights(const world::World& world, const world::Tree3D& tree,
                const std::function<world::Affine3D(entt::entity)>& global,
                const std::unordered_map<entt::entity, std::size_t>& order,
                std::vector<Shone>& out) {
    const bool units = physical_light_units(world);
    for (const entt::entity entity : made<T>(world)) {
        if (!tree.visible(entity)) {
            continue;
        }
        const T& light = world.ecs().get<const T>(entity);
        render::Light3D shone;
        if constexpr (std::is_same_v<T, world::SunLight3D>) {
            if (light.sky_mode == "sky_only") {
                continue;
            }
            shone = light_base(light, render::LightType::Directional, units);
            shone.shadow_mode = shadow_mode_of(light.directional_shadow_mode);
            shone.shadow_splits = {light.directional_shadow_split_1,
                                   light.directional_shadow_split_2,
                                   light.directional_shadow_split_3};
            shone.shadow_blend_splits = light.directional_shadow_blend_splits;
            shone.shadow_fade_start = light.directional_shadow_fade_start;
            shone.shadow_max_distance = light.directional_shadow_max_distance;
            shone.shadow_pancake_size = light.directional_shadow_pancake_size;
            shone.size = light.light_angular_distance;
        } else if constexpr (std::is_same_v<T, world::PointLight3D>) {
            shone = light_base(light, render::LightType::Omni, units);
            shone.size = light.light_size;
            shone.range = light.omni_range;
            shone.attenuation = light.omni_attenuation;
        } else {
            shone = light_base(light, render::LightType::Spot, units);
            shone.size = light.light_size;
            shone.range = light.spot_range;
            shone.attenuation = light.spot_attenuation;
            shone.spot_angle = light.spot_angle;
            shone.spot_attenuation = light.spot_angle_attenuation;
        }
        const world::Affine3D placed = global(entity);
        shone.position = {static_cast<float>(placed.origin.x), static_cast<float>(placed.origin.y),
                          static_cast<float>(placed.origin.z)};
        const Vec3 forward = normalized(scaled(placed.z, -1.0F));
        shone.direction = {static_cast<float>(forward.x), static_cast<float>(forward.y),
                           static_cast<float>(forward.z)};
        const Vec3 up = normalized(placed.y);
        shone.up = {static_cast<float>(up.x), static_cast<float>(up.y), static_cast<float>(up.z)};
        const auto at = order.find(entity);
        out.push_back({.place = at != order.end() ? at->second : order.size(),
                       .entity = entity,
                       .light = shone});
    }
}

std::vector<Shone> shining(const world::World& world, const world::Tree3D& tree,
                           const std::function<world::Affine3D(entt::entity)>& global) {
    std::unordered_map<entt::entity, std::size_t> order;
    for (std::size_t i = 0; i < tree.order().size(); ++i) {
        order.emplace(tree.order()[i], i);
    }
    std::vector<Shone> found;
    add_lights<world::SunLight3D>(world, tree, global, order, found);
    add_lights<world::PointLight3D>(world, tree, global, order, found);
    add_lights<world::SpotLight3D>(world, tree, global, order, found);
    std::ranges::stable_sort(found, {}, &Shone::place);
    return found;
}

std::array<float, 4> rgba(const Vec4& color) {
    return {color.x, color.y, color.z, color.w};
}

void add_sky(const world::World& world, entt::entity entity, Environment& out) {
    const auto& ecs = world.ecs();
    const auto* procedural = ecs.try_get<const world::SkyGradient>(entity);
    const auto* physical = ecs.try_get<const world::SkyScattering>(entity);
    const auto* atmosphere = ecs.try_get<const world::SkyAtmosphere>(entity);
    const auto* panorama = ecs.try_get<const world::SkyPanorama>(entity);
    const std::array<std::pair<bool, const char*>, 4> materials{{
        {procedural != nullptr, "SkyGradient"},
        {physical != nullptr, "SkyScattering"},
        {atmosphere != nullptr, "SkyAtmosphere"},
        {panorama != nullptr, "SkyPanorama"},
    }};
    bool found = false;
    for (const auto& [has, name] : materials) {
        if (has && found) {
            out.problems.push_back({entity, std::string("/components/") + name,
                                    "is a second sky material, which draws nothing: keep one of "
                                    "SkyGradient, SkyScattering, SkyAtmosphere and SkyPanorama"});
        }
        found = found || has;
    }
    if (const auto* clouds = ecs.try_get<const world::VolumetricClouds>(entity);
        clouds != nullptr) {
        render::Clouds3D& c = out.sky.clouds;
        c.enabled = true;
        c.bottom = clouds->bottom;
        c.thickness = clouds->thickness;
        c.coverage = clouds->coverage;
        c.density = clouds->density;
        c.albedo = rgb(clouds->albedo);
        c.ambient = clouds->ambient;
        c.anisotropy = clouds->anisotropy;
        c.scale = clouds->scale;
        c.detail = clouds->detail;
        c.wind = {static_cast<float>(clouds->wind.x), static_cast<float>(clouds->wind.y)};
        c.distance = clouds->distance;
        c.steps = static_cast<std::uint32_t>(std::clamp(clouds->steps, 4, 128));
        c.shadow_steps = static_cast<std::uint32_t>(std::clamp(clouds->shadow_steps, 1, 16));
    }
    render::Sky3D& sky = out.sky;
    if (procedural != nullptr ||
        (physical == nullptr && atmosphere == nullptr && panorama == nullptr)) {
        const world::SkyGradient m = procedural != nullptr ? *procedural : world::SkyGradient{};
        sky.kind = render::SkyKind::Procedural;
        render::ProceduralSky& p = sky.procedural;
        p.sky_top_color = rgb(m.sky_top_color);
        p.sky_horizon_color = rgb(m.sky_horizon_color);
        p.sky_curve = m.sky_curve;
        p.sky_energy_multiplier = m.sky_energy_multiplier;
        p.sky_cover_modulate = rgba(m.sky_cover_tint);
        p.ground_bottom_color = rgb(m.ground_bottom_color);
        p.ground_horizon_color = rgb(m.ground_horizon_color);
        p.ground_curve = m.ground_curve;
        p.ground_energy_multiplier = m.ground_energy_multiplier;
        p.sun_angle_max = m.sun_angle_max;
        p.sun_curve = m.sun_curve;
        p.use_debanding = m.use_debanding;
        p.energy_multiplier = m.energy_multiplier;
        out.sky_texture = m.sky_cover;
        out.sky_texture_field = "/components/SkyGradient/sky_cover";
    } else if (physical != nullptr) {
        const world::SkyScattering& m = *physical;
        sky.kind = render::SkyKind::Physical;
        render::PhysicalSky& p = sky.physical;
        p.rayleigh_coefficient = m.rayleigh_coefficient;
        p.rayleigh_color = rgb(m.rayleigh_color);
        p.mie_coefficient = m.mie_coefficient;
        p.mie_eccentricity = m.mie_eccentricity;
        p.mie_color = rgb(m.mie_color);
        p.turbidity = m.turbidity;
        p.sun_disk_scale = m.sun_disk_scale;
        p.ground_color = rgb(m.ground_color);
        p.energy_multiplier = m.energy_multiplier;
        p.use_debanding = m.use_debanding;
        out.sky_texture = m.night_sky;
        out.sky_texture_field = "/components/SkyScattering/night_sky";
    } else if (atmosphere != nullptr) {
        const world::SkyAtmosphere& m = *atmosphere;
        sky.kind = render::SkyKind::Atmosphere;
        render::AtmosphereSky& a = sky.atmosphere;
        a.planet_radius = m.planet_radius;
        a.atmosphere_height = m.atmosphere_height;
        a.altitude = m.altitude;
        a.rayleigh_scattering = rgb(m.rayleigh_scattering);
        a.rayleigh_scale = m.rayleigh_scale;
        a.rayleigh_height = m.rayleigh_height;
        a.mie_scattering = m.mie_scattering;
        a.mie_absorption = m.mie_absorption;
        a.mie_anisotropy = m.mie_anisotropy;
        a.mie_height = m.mie_height;
        a.ozone_absorption = rgb(m.ozone_absorption);
        a.ozone_scale = m.ozone_scale;
        a.ground_albedo = rgb(m.ground_albedo);
        a.multi_scattering = m.multi_scattering;
        a.sun_disk_scale = m.sun_disk_scale;
        a.energy_multiplier = m.energy_multiplier;
    } else {
        sky.kind = render::SkyKind::Panorama;
        sky.panorama.energy_multiplier = panorama->energy_multiplier;
        out.sky_texture = panorama->panorama;
        out.sky_filter = panorama->filter ? render::Filter::Linear : render::Filter::Nearest;
        out.sky_texture_field = "/components/SkyPanorama/panorama";
    }
}

constexpr std::string_view kNoMesh =
    "has no mesh: set mesh to a .gltf, .glb, .obj, .fbx, .blend or .model.json "
    "file, or add a BoxGeometry, SphereGeometry, "
    "CylinderGeometry, "
    "CapsuleGeometry, PlaneGeometry, QuadGeometry, PrismGeometry or TorusGeometry";
constexpr std::string_view kMeshField = "/components/Model3D/mesh";
constexpr std::string_view kMultiMeshField = "/components/ModelInstances3D/mesh";
constexpr std::string_view kNoParticleMesh =
    "has no mesh to draw at its particles: set mesh to a model file, or add a QuadGeometry or "
    "another primitive mesh";
constexpr std::string_view kNoDrawPassMesh =
    "has no mesh to draw at its particles: set mesh_1 to a model file, or add a QuadGeometry "
    "or "
    "another primitive mesh";

std::string mesh_path_problem(const world::World& world, entt::entity entity,
                              const std::string& path) {
    const bool made = asset::is_made_path(path);
    if (!made && !is_project_path(asset::file_of(path))) {
        return "expected a path inside the project folder, separated by '/', with no \".\" or "
               "\"..\" parts";
    }
    if (!made && !is_model_path(path)) {
        return "expected a .gltf, .glb, .obj, .fbx, .blend or .model.json file, or a mesh "
               "gameplay code made (\"made:<name>\")";
    }
    if (asset::file_of(path) != path && asset::subresource_of(path).empty()) {
        return "names no variant after \"::\"";
    }
    auto primitive = primitive_of(world, entity);
    if (!primitive) {
        return {};
    }
    const std::optional<Primitive>& found = primitive.value();
    if (found) {
        return "draws a model, so its " + std::string(kPrimitiveNames[found->index()]) +
               " is left out: remove one of them";
    }
    return {};
}

std::optional<Primitive> drawable(const world::World& world, entt::entity entity,
                                  std::vector<Problem>& problems) {
    auto primitive = primitive_of(world, entity);
    if (!primitive) {
        problems.push_back({entity, "/components", primitive.error().message});
        return std::nullopt;
    }
    const std::optional<Primitive>& found = primitive.value();
    if (!found) {
        problems.push_back({entity, "/components/Model3D", std::string(kNoMesh)});
        return std::nullopt;
    }
    const Primitive& mesh = *found;
    if (auto checked = check_primitive(mesh); !checked) {
        problems.push_back({entity, "/components/" + std::string(kPrimitiveNames[mesh.index()]),
                            checked.error().message});
        return std::nullopt;
    }
    return mesh;
}

template <class Problems, class Field>
void retarget_problems(Problems& problems, std::size_t from, const Field& field) {
    for (std::size_t p = from; p < problems.size(); ++p) {
        if (problems[p].path == kMeshField) {
            problems[p].path = field;
        }
    }
}

}

entt::entity current_camera(const world::World& world, const world::Tree3D& tree) {
    return world::current_camera(world, tree);
}

CameraView eye_view(const world::World& world, const world::Affine3D& eye, float left, float right,
                    float down, float up) {
    float z_near = 0.05F;
    float z_far = 4000.0F;
    const world::Tree3D tree(world);
    if (const entt::entity camera = scene3d::current_camera(world, tree); camera != entt::null) {
        const auto& lens = world.ecs().get<const world::Camera3D>(camera);
        z_near = lens.near;
        z_far = lens.far;
    }
    CameraView out;
    out.eye = orthonormalized(eye);
    out.view = out.eye.inverse().matrix();
    out.projection = render::frustum(left, right, down, up, z_near, z_far);
    return out;
}

CameraView camera_view(const world::Camera3D& camera, const world::Affine3D& global, float aspect) {
    world::Affine3D eye = orthonormalized(global);
    eye.origin = eye.origin + scaled(eye.y, camera.v_offset) + scaled(eye.x, camera.h_offset);
    CameraView out;
    out.view = eye.inverse().matrix();
    out.eye = eye;
    const bool keep_width = camera.keep_aspect == "width";
    if (camera.projection == "orthogonal") {
        const float size = keep_width ? camera.size / aspect : camera.size;
        out.projection = render::orthogonal(size, aspect, camera.near, camera.far);
    } else {
        float fov_y = camera.fov;
        if (keep_width) {
            const Vec2 half = cos_sin(camera.fov * 0.5F * kRadians);
            fov_y = atan2(half.y / half.x, aspect) * 2.0F * kDegrees;
        }
        out.projection = render::perspective(fov_y, aspect, camera.near, camera.far);
    }
    return out;
}

Vec3 render_origin_for(Vec3 eye) {
    if constexpr (std::is_same_v<real_t, double>) {
        const auto snap = [](real_t v) {
            return std::round(v / kRenderOriginGrid) * kRenderOriginGrid;
        };
        return {snap(eye.x), snap(eye.y), snap(eye.z)};
    } else {
        (void)eye;
        return {};
    }
}

namespace {
struct PhysicalLightUnits {
    bool on = false;
};
}

void set_physical_light_units(world::World& world, bool on) {
    world.ecs().ctx().insert_or_assign(PhysicalLightUnits{.on = on});
}

bool physical_light_units(const world::World& world) {
    const auto* found = world.ecs().ctx().find<PhysicalLightUnits>();
    return found != nullptr && found->on;
}

Environment world_environment(const world::World& world, render::Color clear) {
    Environment out;
    out.background = clear;
    const auto environments = made<world::Environment3D>(world);
    if (environments.empty()) {
        return out;
    }
    const auto& env = world.ecs().get<const world::Environment3D>(environments.front());
    render::Color background = clear;
    if (env.background_mode == "color") {
        background = {.r = env.background_color.x,
                      .g = env.background_color.y,
                      .b = env.background_color.z,
                      .a = env.background_color.w};
    }
    const float energy = env.background_energy_multiplier *
                         (physical_light_units(world) ? env.background_intensity : 1.0F);
    out.background = {.r = background.r * energy,
                      .g = background.g * energy,
                      .b = background.b * energy,
                      .a = background.a};
    out.entity = environments.front();
    const bool sky = env.background_mode == "sky";
    const bool sky_ambient =
        env.ambient_light_source == "sky" || (env.ambient_light_source == "background" && sky);
    const bool sky_reflections =
        env.reflected_light_source == "sky" || (env.reflected_light_source == "background" && sky);
    if (env.ambient_light_source == "background" && !sky) {
        out.ambient = {background.r, background.g, background.b};
        out.ambient_energy = energy;
    } else if (env.ambient_light_source == "color" || sky_ambient) {
        out.ambient = rgb(env.ambient_light_color);
        out.ambient_energy = env.ambient_light_energy;
    }
    if (env.fog_enabled) {
        render::Fog3D& fog = out.fog;
        fog.enabled = true;
        fog.depth = env.fog_mode == "depth";
        fog.light_color = rgb(env.fog_light_color);
        fog.light_energy = env.fog_light_energy;
        fog.sun_scatter = env.fog_sun_scatter;
        fog.density = env.fog_density;
        fog.aerial_perspective = env.fog_aerial_perspective;
        fog.sky_affect = env.fog_sky_affect;
        fog.height = env.fog_height;
        fog.height_density = env.fog_height_density;
        fog.depth_curve = env.fog_depth_curve;
        fog.depth_begin = env.fog_depth_begin;
        fog.depth_end = env.fog_depth_end;
    }
    if (env.volumetric_fog_enabled) {
        render::VolumetricFog3D& fog = out.volumetric_fog;
        fog.enabled = true;
        fog.density = env.volumetric_fog_density;
        fog.albedo = rgb(env.volumetric_fog_albedo);
        fog.emission = rgb(env.volumetric_fog_emission);
        fog.emission_energy = env.volumetric_fog_emission_energy;
        fog.anisotropy = env.volumetric_fog_anisotropy;
        fog.length = env.volumetric_fog_length;
        fog.detail_spread = env.volumetric_fog_detail_spread;
        fog.ambient_inject = env.volumetric_fog_ambient_inject;
        fog.gi_inject = env.volumetric_fog_gi_inject;
        fog.sky_affect = env.volumetric_fog_sky_affect;
        fog.temporal_reprojection = env.volumetric_fog_temporal_reprojection_enabled;
        fog.temporal_reprojection_amount = env.volumetric_fog_temporal_reprojection_amount;
    }
    if (env.field_lighting_enabled) {
        render::Sdfgi3D& gi = out.sdfgi;
        gi.enabled = true;
        gi.cascades = env.field_lighting_cascades;
        gi.min_cell_size = env.field_lighting_min_cell_size;
        gi.y_scale = 1.5F;
        if (env.field_lighting_y_scale == "50_percent") {
            gi.y_scale = 2.0F;
        } else if (env.field_lighting_y_scale == "100_percent") {
            gi.y_scale = 1.0F;
        }
        gi.use_occlusion = env.field_lighting_use_occlusion;
        gi.bounce_feedback = env.field_lighting_bounce_feedback;
        gi.read_sky_light = env.field_lighting_read_sky_light;
        gi.energy = env.field_lighting_energy;
        gi.normal_bias = env.field_lighting_normal_bias;
        gi.probe_bias = env.field_lighting_probe_bias;
    }
    if (env.ssr_enabled) {
        out.ssr = {.enabled = true,
                   .max_steps = env.ssr_max_steps,
                   .fade_in = env.ssr_fade_in,
                   .fade_out = env.ssr_fade_out,
                   .depth_tolerance = env.ssr_depth_tolerance,
                   .settings = {}};
    }
    if (env.ssao_enabled) {
        out.ssao = {.enabled = true,
                    .radius = env.ssao_radius,
                    .intensity = env.ssao_intensity,
                    .power = env.ssao_power,
                    .detail = env.ssao_detail,
                    .horizon = env.ssao_horizon,
                    .sharpness = env.ssao_sharpness,
                    .light_affect = env.ssao_light_affect,
                    .ao_channel_affect = env.ssao_ao_channel_affect};
    }
    out.sky.energy = energy;
    if (sky || sky_ambient || sky_reflections) {
        add_sky(world, out.entity, out);
        out.sky_material = out.sky.kind;
        out.sky.custom_fov = env.sky_custom_fov;
        const world::Affine3D turn = world::rotation_basis(world::quaternion(env.sky_rotation));
        const std::array<Vec3, 3> columns{turn.x, turn.y, turn.z};
        for (std::size_t row = 0; row < 3; ++row) {
            out.sky.orientation.at(row) = columns.at(row).x;
            out.sky.orientation.at(4 + row) = columns.at(row).y;
            out.sky.orientation.at(8 + row) = columns.at(row).z;
        }
    }
    if (sky_ambient || sky_reflections) {
        render::Radiance3D& radiance = out.radiance;
        radiance.kind = out.sky_material;
        radiance.ambient = sky_ambient;
        radiance.ambient_mix = env.ambient_light_sky_contribution;
        radiance.reflections = sky_reflections;
        const std::uint32_t size = env.sky_radiance_size;
        if (size >= 32 && size <= 2048 && std::has_single_bit(size)) {
            radiance.size = size;
        } else {
            out.problems.push_back({out.entity, "/components/Environment3D/sky_radiance_size",
                                    "is 32, 64, 128, 256, 512, 1024 or 2048, not " +
                                        std::to_string(size) + "; drawing it at 256"});
        }
    }
    if (!sky) {
        out.sky.kind = render::SkyKind::None;
        if (env.fog_enabled) {
            out.sky.kind = render::SkyKind::Color;
            out.sky.color = {out.background.r, out.background.g, out.background.b};
        }
    }
    for (std::size_t i = 0; i < render::kTonemapperNames.size(); ++i) {
        if (render::kTonemapperNames[i] == env.tonemap_mode) {
            out.post.tonemapper = static_cast<render::Tonemapper>(i);
        }
    }
    out.post.exposure = env.tonemap_exposure;
    out.post.white =
        out.post.tonemapper == render::Tonemapper::Agx ? env.tonemap_agx_white : env.tonemap_white;
    out.post.agx_contrast = env.tonemap_agx_contrast;
    out.post.glow = env.glow_enabled;
    out.post.glow_intensity = env.glow_intensity;
    if (env.glow_levels.size() != render::kMaxGlowLevels) {
        out.problems.push_back({out.entity, "/components/Environment3D/glow_levels",
                                "has 7 levels, not " + std::to_string(env.glow_levels.size()) +
                                    "; the missing ones are 0 and the rest are left out"});
    }
    out.post.glow_levels = {};
    float sum = 0.0F;
    for (std::size_t i = 0; i < std::min(env.glow_levels.size(), render::kMaxGlowLevels); ++i) {
        out.post.glow_levels.at(i) = env.glow_levels[i];
        sum += env.glow_levels[i];
    }
    if (env.glow_normalized && sum != 0.0F) {
        for (float& level : out.post.glow_levels) {
            level /= sum;
        }
    }
    out.post.glow_strength = env.glow_strength;
    out.post.glow_mix = env.glow_mix;
    for (std::size_t i = 0; i < render::kGlowBlendModeNames.size(); ++i) {
        if (render::kGlowBlendModeNames[i] == env.glow_blend_mode) {
            out.post.glow_blend_mode = static_cast<render::GlowBlendMode>(i);
        }
    }
    out.post.glow_bloom = env.glow_bloom;
    out.post.glow_hdr_threshold = env.glow_hdr_threshold;
    out.post.glow_hdr_scale = env.glow_hdr_scale;
    out.post.glow_hdr_luminance_cap = env.glow_hdr_luminance_cap;
    out.post.adjustments = env.adjustment_enabled;
    out.post.brightness = env.adjustment_brightness;
    out.post.contrast = env.adjustment_contrast;
    out.post.saturation = env.adjustment_saturation;
    out.color_correction = env.adjustment_color_correction;
    return out;
}

namespace {

std::atomic<std::uint64_t> exposure_versions{0};
std::atomic<std::uint64_t> hzb_origin_revisions{0};

std::uint64_t next_hzb_origin_revision() noexcept {
    return hzb_origin_revisions.fetch_add(1U, std::memory_order_relaxed) + 1U;
}

}

entt::entity camera_attributes(const world::World& world, entt::entity camera) {
    const auto& ecs = world.ecs();
    if (camera != entt::null && world.valid(camera) && ecs.all_of<world::CameraLens>(camera)) {
        return camera;
    }
    const auto environments = made<world::Environment3D>(world);
    if (!environments.empty() && ecs.all_of<world::CameraLens>(environments.front())) {
        return environments.front();
    }
    return entt::null;
}

Environment environment(const world::World& world, render::Color clear, entt::entity camera) {
    Environment out = world_environment(world, clear);
    out.attributes = camera_attributes(world, camera);
    if (out.attributes == entt::null) {
        return out;
    }
    const auto& attributes = world.ecs().get<const world::CameraLens>(out.attributes);
    out.exposure = attributes.exposure_multiplier;
    if (physical_light_units(world)) {
        out.exposure *= render::exposure_normalization(attributes.exposure_sensitivity);
    }
    out.background.r *= out.exposure;
    out.background.g *= out.exposure;
    out.background.b *= out.exposure;
    out.sky.energy *= out.exposure;
    if (out.sky.kind == render::SkyKind::Color) {
        out.sky.color = {out.background.r, out.background.g, out.background.b};
    }
    out.post.dof_far = attributes.dof_blur_far_enabled;
    out.post.dof_far_distance = attributes.dof_blur_far_distance;
    out.post.dof_far_transition = attributes.dof_blur_far_transition;
    out.post.dof_near = attributes.dof_blur_near_enabled;
    out.post.dof_near_distance = attributes.dof_blur_near_distance;
    out.post.dof_near_transition = attributes.dof_blur_near_transition;
    out.post.dof_amount = attributes.dof_blur_amount;
    out.post.chromatic_aberration = attributes.chromatic_aberration;
    out.post.lens_flare = attributes.lens_flare;
    out.post.lens_flare_ghosts = attributes.lens_flare_ghosts;
    out.post.lens_flare_dispersal = attributes.lens_flare_dispersal;
    out.post.lens_flare_halo = attributes.lens_flare_halo;
    out.post.vignette = attributes.vignette;
    out.post.film_grain = attributes.film_grain;
    out.post.motion_blur = attributes.motion_blur;
    out.post.motion_blur_max = attributes.motion_blur_max;
    if (attributes.lens_flare > 0.0F && !out.post.glow) {
        out.problems.push_back({out.attributes, "/components/CameraLens/lens_flare",
                                "needs the Environment3D's glow_enabled; drawing without it"});
    }
    if (!attributes.auto_exposure_enabled) {
        return out;
    }
    if (!std::isfinite(attributes.exposure_sensitivity) ||
        attributes.exposure_sensitivity <= 0.0F) {
        out.problems.push_back({out.attributes, "/components/CameraLens/exposure_sensitivity",
                                "is above 0 for auto exposure; drawing without it"});
        return out;
    }
    const float luminance = 0.125F / attributes.exposure_sensitivity;
    out.post.auto_exposure = true;
    out.post.auto_exposure_scale = attributes.auto_exposure_scale;
    out.post.auto_exposure_min = attributes.auto_exposure_min_sensitivity * luminance;
    out.post.auto_exposure_max = attributes.auto_exposure_max_sensitivity * luminance;
    out.post.auto_exposure_log = attributes.auto_exposure_metering == "log_average";
    return out;
}

std::vector<render::Light3D> lights(const world::World& world, const world::Tree3D& tree,
                                    const std::function<world::Affine3D(entt::entity)>& global,
                                    std::vector<entt::entity>* entities) {
    std::vector<Shone> found = shining(world, tree, global);
    std::ranges::stable_partition(found, [](const Shone& shone) {
        return shone.light.type == render::LightType::Directional;
    });
    std::vector<render::Light3D> out;
    std::size_t directional = 0;
    for (const Shone& shone : found) {
        const render::Light3D& light = shone.light;
        if (light.type == render::LightType::Directional) {
            if (directional == render::kMaxDirectionalLights3D) {
                continue;
            }
            ++directional;
        } else if (out.size() - directional == render::kMaxClusteredLights3D) {
            break;
        }
        out.push_back(light);
        if (entities != nullptr) {
            entities->push_back(shone.entity);
        }
    }
    return out;
}

std::vector<render::SkyLight>
sky_lights(const world::World& world, const world::Tree3D& tree,
           const std::function<world::Affine3D(entt::entity)>& global) {
    std::unordered_map<entt::entity, std::size_t> order;
    for (std::size_t i = 0; i < tree.order().size(); ++i) {
        order.emplace(tree.order()[i], i);
    }
    std::vector<std::pair<std::size_t, render::SkyLight>> found;
    for (const entt::entity entity : made<world::SunLight3D>(world)) {
        const auto& light = world.ecs().get<const world::SunLight3D>(entity);
        if (!tree.visible(entity) || light.sky_mode == "light_only") {
            continue;
        }
        const Vec3 forward = normalized(scaled(global(entity).z, -1.0F));
        render::SkyLight sun;
        sun.direction = {static_cast<float>(forward.x), static_cast<float>(forward.y),
                         static_cast<float>(forward.z)};
        sun.color = rgb(light.light_color);
        sun.energy = light.light_negative ? -light.light_energy : light.light_energy;
        if (physical_light_units(world)) {
            sun.color = render::tint_by_temperature(sun.color, light.light_temperature);
            sun.energy *= light.light_intensity_lux;
        }
        sun.angular_distance = light.light_angular_distance;
        const auto at = order.find(entity);
        found.emplace_back(at != order.end() ? at->second : order.size(), sun);
    }
    std::ranges::stable_sort(found, {}, &std::pair<std::size_t, render::SkyLight>::first);
    std::vector<render::SkyLight> out;
    for (auto& [place, sun] : found) {
        if (out.size() == render::kMaxSkyLights) {
            break;
        }
        out.push_back(sun);
    }
    return out;
}

namespace {

std::string override_problem(const world::World& world, const std::string& path) {
    if (path.empty()) {
        return {};
    }
    const bool standard = path.ends_with(kStandardMaterialSuffix);
    if (!is_project_path(path) || (!standard && !path.ends_with(".material.json"))) {
        return "expected a .material.json or .standard_material.json file's path inside the "
               "project folder, separated by '/'";
    }
    const world::FileReader& reader = world.file_reader();
    if (!reader) {
        return {};
    }
    auto text = reader(path);
    if (!text) {
        return "\"" + path + "\" could not be read: " + text.error().message;
    }
    if (standard) {
        return {};
    }
    auto doc = json::parse(text.value());
    const json::Value* type = doc ? doc.value().find("shader_type") : nullptr;
    if (type == nullptr || !type->is_string() || type->as_string() != "spatial") {
        const bool compositor =
            type != nullptr && type->is_string() && type->as_string() == "compositor";
        return "\"" + path + "\" is a " + (compositor ? "compositor" : "canvas") +
               R"( material; a mesh takes one with "shader_type": "spatial")";
    }
    return {};
}

}

std::vector<Problem> check_meshes(const world::World& world) {
    std::vector<Problem> problems;
    const auto check_bones = [&](entt::entity entity, const Model* model) {
        const auto* skeleton = world.ecs().try_get<const world::Skeleton3D>(entity);
        if (skeleton == nullptr) {
            return;
        }
        for (SkeletonProblem& problem : check_skeleton(*skeleton, model)) {
            problems.push_back(
                {entity, "/components/Skeleton3D" + problem.path, std::move(problem.message)});
        }
    };
    const auto check_ik = [&](entt::entity entity, const Model* model) {
        for (ModifierProblem& problem : check_modifiers(world, entity, model)) {
            problems.push_back(
                {problem.entity, std::move(problem.path), std::move(problem.message)});
        }
        for (RagdollProblem& problem : check_ragdoll(world, entity, model)) {
            problems.push_back({entity, std::move(problem.path), std::move(problem.message)});
        }
    };
    std::set<entt::entity> followed;
    {
        const world::Tree3D tree(world);
        for (const entt::entity entity : world.ecs().view<const world::BoneSocket3D>()) {
            followed.insert(attachment_skeleton(world, tree, entity));
        }
    }
    const auto report_model_error = [&](entt::entity entity, std::string_view field,
                                        const std::string& path,
                                        const json::ValidationError& error) {
        problems.push_back({entity, std::string(field),
                            "\"" + path + "\"" + (error.path.empty() ? "" : " at " + error.path) +
                                ": " + error.message});
    };
    const auto check_primitive_mesh = [&](entt::entity entity, const auto& primitive,
                                          const std::string& field, std::string_view missing) {
        if (!primitive) {
            problems.push_back({entity, field, std::string(missing)});
        } else if (auto checked = check_primitive(*primitive); !checked) {
            problems.push_back({entity,
                                "/components/" + std::string(kPrimitiveNames[primitive->index()]),
                                checked.error().message});
        }
    };
    std::map<entt::entity, Model> loaded;
    for (const entt::entity entity : made<world::Model3D>(world)) {
        if (std::string problem =
                override_problem(world, world.ecs().get<const world::Model3D>(entity).material);
            !problem.empty()) {
            problems.push_back({entity, "/components/Model3D/material", std::move(problem)});
        }
        const std::string& path = world.ecs().get<const world::Model3D>(entity).mesh;
        if (path.empty()) {
            (void)drawable(world, entity, problems);
            check_bones(entity, nullptr);
            check_ik(entity, nullptr);
            continue;
        }
        if (std::string problem = mesh_path_problem(world, entity, path); !problem.empty()) {
            problems.push_back({entity, std::string(kMeshField), std::move(problem)});
            continue;
        }
        const world::FileReader& reader = world.file_reader();
        if (!reader || asset::is_made_path(path)) {
            continue;
        }
        auto bytes = reader(asset::file_of(path));
        if (!bytes) {
            problems.push_back({entity, std::string(kMeshField),
                                "\"" + path + "\" could not be read: " + bytes.error().message});
            continue;
        }
        const std::vector<json::ValidationError> errors = check_model(bytes.value(), path, reader);
        for (const json::ValidationError& error : errors) {
            report_model_error(entity, kMeshField, path, error);
        }
        if (errors.empty() && (world.ecs().any_of<world::Skeleton3D, world::Ragdoll3D>(entity) ||
                               has_modifiers(world, entity) || followed.contains(entity))) {
            if (auto model = load_model(bytes.value(), path, reader); model) {
                check_bones(entity, &model.value());
                check_ik(entity, &model.value());
                loaded.emplace(entity, std::move(model.value()));
            }
        }
    }
    for (const entt::entity entity : made<world::ModelInstances3D>(world)) {
        const std::string& path = world.ecs().get<const world::ModelInstances3D>(entity).mesh;
        if (path.empty()) {
            problems.push_back(
                {entity, std::string(kMultiMeshField), "has no mesh: set mesh to a model file"});
            continue;
        }
        if (std::string problem = mesh_path_problem(world, entity, path); !problem.empty()) {
            problems.push_back({entity, std::string(kMultiMeshField), std::move(problem)});
            continue;
        }
        const world::FileReader& reader = world.file_reader();
        if (!reader || asset::is_made_path(path)) {
            continue;
        }
        auto bytes = reader(asset::file_of(path));
        if (!bytes) {
            problems.push_back({entity, std::string(kMultiMeshField),
                                "\"" + path + "\" could not be read: " + bytes.error().message});
            continue;
        }
        for (const json::ValidationError& error : check_model(bytes.value(), path, reader)) {
            report_model_error(entity, kMultiMeshField, path, error);
        }
    }
    for (const entt::entity entity : made<world::Emitter3D>(world)) {
        const std::string& path = world.ecs().get<const world::Emitter3D>(entity).mesh;
        if (!path.empty()) {
            if (std::string problem = mesh_path_problem(world, entity, path); !problem.empty()) {
                problems.push_back({entity, "/components/Emitter3D/mesh", std::move(problem)});
            }
            continue;
        }
        auto primitive = primitive_of(world, entity);
        if (!primitive) {
            continue;
        }
        check_primitive_mesh(entity, primitive.value(), "/components/Emitter3D/mesh",
                             kNoParticleMesh);
    }
    for (const entt::entity entity : made<world::GpuEmitter3D>(world)) {
        const auto& emitter = world.ecs().get<const world::GpuEmitter3D>(entity);
        const std::array<const std::string*, 4> passes{&emitter.mesh_1, &emitter.mesh_2,
                                                       &emitter.mesh_3, &emitter.mesh_4};
        const auto count = static_cast<std::size_t>(std::clamp(emitter.mesh_count, 1, 4));
        for (std::size_t pass = 0; pass < count; ++pass) {
            const std::string field =
                "/components/GpuEmitter3D/draw_pass_" + std::to_string(pass + 1);
            const std::string& path = *passes.at(pass);
            if (!path.empty()) {
                if (std::string problem = mesh_path_problem(world, entity, path);
                    !problem.empty()) {
                    problems.push_back({entity, field, std::move(problem)});
                }
                continue;
            }
            if (pass > 0) {
                continue;
            }
            auto primitive = primitive_of(world, entity);
            if (!primitive) {
                continue;
            }
            check_primitive_mesh(entity, primitive.value(), field, kNoDrawPassMesh);
        }
    }
    for (const entt::entity entity : made<world::ParticleFlowField3D>(world)) {
        const auto& field = world.ecs().get<const world::ParticleFlowField3D>(entity);
        const world::FileReader& reader = world.file_reader();
        if (field.texture.empty() || !reader || asset::is_made_path(field.texture)) {
            continue;
        }
        constexpr std::string_view kTextureField = "/components/ParticleFlowField3D/texture";
        auto bytes = reader(field.texture);
        if (!bytes) {
            problems.push_back(
                {entity, std::string(kTextureField),
                 "\"" + field.texture + "\" could not be read: " + bytes.error().message});
            continue;
        }
        auto image = procedural::decode_texture(field.texture, bytes.value());
        if (!image) {
            problems.push_back({entity, std::string(kTextureField),
                                "\"" + field.texture + "\": " + image.error().message});
            continue;
        }
        if (auto cut =
                particle_field(image.value(), field.slices_horizontal, field.slices_vertical);
            !cut) {
            problems.push_back({entity, std::string(kTextureField),
                                "\"" + field.texture + "\": " + cut.error().message});
        }
    }
    for (ModifierProblem& problem : check_stray_modifiers(world)) {
        problems.push_back({problem.entity, std::move(problem.path), std::move(problem.message)});
    }
    for (ModifierProblem& problem : check_attachments(world, [&](entt::entity entity) {
             const auto found = loaded.find(entity);
             return found != loaded.end() ? &found->second : nullptr;
         })) {
        problems.push_back({problem.entity, std::move(problem.path), std::move(problem.message)});
    }
    for (const entt::entity entity : made<world::Skeleton3D>(world)) {
        if (!world.ecs().all_of<world::Model3D>(entity)) {
            check_bones(entity, nullptr);
        }
    }
    std::vector<entt::entity> others;
    if (const auto* entities = world.ecs().storage<entt::entity>(); entities != nullptr) {
        for (const entt::entity entity : *entities) {
            if (world.ecs().valid(entity) && !world.ecs().all_of<world::Model3D>(entity)) {
                others.push_back(entity);
            }
        }
    }
    std::ranges::sort(others, {}, [](entt::entity entity) { return entt::to_entity(entity); });
    for (const entt::entity entity : others) {
        if (auto primitive = primitive_of(world, entity); !primitive) {
            problems.push_back({entity, "/components", primitive.error().message});
        }
    }
    for (Problem& problem : check_csg(world)) {
        problems.push_back(std::move(problem));
    }
    for (world::PathProblem& problem : world::check_paths(world)) {
        problems.push_back({problem.entity, std::move(problem.path), std::move(problem.message)});
    }
    for (Problem& problem : check_gridmaps(world)) {
        problems.push_back(std::move(problem));
    }
    for (Problem& problem : check_occluders(world)) {
        problems.push_back(std::move(problem));
    }
    for (Problem& problem : check_terrains(world)) {
        problems.push_back(std::move(problem));
    }
    for (Problem& problem : check_lightmaps(world)) {
        problems.push_back(std::move(problem));
    }
    for (Problem& problem : check_voxel_gis(world)) {
        problems.push_back(std::move(problem));
    }
    for (Problem& problem : check_particle_colliders(world)) {
        problems.push_back(std::move(problem));
    }
    for (Problem& problem : check_soft_bodies(world)) {
        problems.push_back(std::move(problem));
    }
    for (Problem& problem : check_cloths(world)) {
        problems.push_back(std::move(problem));
    }
    for (Problem& problem : check_hair(world)) {
        problems.push_back(std::move(problem));
    }
    for (Problem& problem : check_destructibles(world)) {
        problems.push_back(std::move(problem));
    }
    for (Problem& problem : check_streaming(world)) {
        problems.push_back(std::move(problem));
    }
    for (Problem& problem : check_splats(world)) {
        problems.push_back(std::move(problem));
    }
    return problems;
}

std::vector<json::ValidationError> check_meshes(const world::ComponentRegistry& components,
                                                const json::Value& scene,
                                                const world::FileReader& reader) {
    std::vector<json::ValidationError> errors;
    world::World world(components);
    world.set_file_reader(reader);
    if (!world::load_scene(world, scene)) {
        return errors;
    }
    for (Problem& problem : check_meshes(world)) {
        errors.push_back(
            {"/entities/" + json::pointer_escape(world.id_of(problem.entity)) + problem.path,
             std::move(problem.message)});
    }
    return errors;
}

render::Material3D material(const world::Surface3D& standard, const TextureSource& textures,
                            std::vector<Problem>& problems, entt::entity entity,
                            std::uint8_t max_anisotropy) {
    render::Material3D out;
    const bool nearest = standard.filter.starts_with("nearest");
    const bool mipmaps = standard.filter.ends_with("_with_mipmaps");
    const render::Filter filter = nearest ? render::Filter::Nearest : render::Filter::Linear;
    const std::uint8_t aniso = render::effective_anisotropy(
        {.filter = filter, .mipmaps = mipmaps, .max_anisotropy = max_anisotropy});
    const auto texture = [&](const std::string& path, const char* field, bool srgb,
                             render::MipMode mip_mode) -> render::MaterialTexture {
        if (path.empty()) {
            return {};
        }
        auto made = textures(path, filter, mipmaps, aniso, srgb, mip_mode);
        if (!made) {
            problems.push_back(
                {entity, std::string("/components/Surface3D/") + field, made.error().message});
            return {};
        }
        return {.texture = made.value().id, .repeat = standard.repeat};
    };
    out.albedo = {standard.albedo_color.x, standard.albedo_color.y, standard.albedo_color.z,
                  standard.albedo_color.w};
    out.albedo_texture =
        texture(standard.albedo_texture, "albedo_texture", true, render::MipMode::Srgb);
    out.vertex_color_use_as_albedo = standard.vertex_color_use_as_albedo;
    out.metallic = standard.metallic;
    out.metallic_texture =
        texture(standard.metallic_texture, "metallic_texture", false, render::MipMode::Linear);
    out.metallic_channel = channel_of(standard.metallic_texture_channel);
    out.roughness = standard.roughness;
    out.roughness_texture =
        texture(standard.roughness_texture, "roughness_texture", false, render::MipMode::Linear);
    out.roughness_channel = channel_of(standard.roughness_texture_channel);
    out.specular = standard.metallic_specular;
    if (standard.emission_enabled) {
        out.emission = rgb(standard.emission);
        out.emission_energy = standard.emission_energy_multiplier;
        out.emission_intensity = standard.emission_intensity;
        out.emission_texture =
            texture(standard.emission_texture, "emission_texture", true, render::MipMode::Srgb);
    }
    if (standard.normal_enabled) {
        out.normal_texture =
            texture(standard.normal_texture, "normal_texture", false, render::MipMode::Normal);
        out.normal_scale = standard.normal_scale;
    }
    out.unshaded = standard.shading == "unshaded";
    if (standard.transparency == "alpha") {
        out.transparency = render::Transparency::Alpha;
    } else if (standard.transparency == "alpha_scissor") {
        out.transparency = render::Transparency::AlphaScissor;
    } else if (standard.transparency == "alpha_hash") {
        out.transparency = render::Transparency::AlphaHash;
    }
    out.alpha_scissor_threshold = standard.alpha_scissor_threshold;
    out.alpha_hash_scale = standard.alpha_hash_scale;
    out.blend = render::parse_blend_mode(standard.blend_mode).value_or(render::BlendMode::Mix);
    if (standard.cull_mode == "front") {
        out.cull = render::CullMode::Front;
    } else if (standard.cull_mode == "disabled") {
        out.cull = render::CullMode::Disabled;
    }
    out.uv1_scale = {static_cast<float>(standard.uv_scale.x),
                     static_cast<float>(standard.uv_scale.y)};
    out.uv1_offset = {static_cast<float>(standard.uv_offset.x),
                      static_cast<float>(standard.uv_offset.y)};
    out.disable_fog = standard.disable_fog;
    if (standard.rim_enabled) {
        out.rim = standard.rim;
        out.rim_tint = standard.rim_tint;
    }
    if (standard.clearcoat_enabled) {
        out.clearcoat = standard.clearcoat;
        out.clearcoat_roughness = standard.clearcoat_roughness;
    }
    if (standard.anisotropy_enabled) {
        out.anisotropy = standard.anisotropy;
    }
    if (standard.look == "skin") {
        out.look = render::SurfaceLook::Skin;
    } else if (standard.look == "eye") {
        out.look = render::SurfaceLook::Eye;
    } else if (standard.look == "enamel") {
        out.look = render::SurfaceLook::Enamel;
    } else {
        out.look = render::SurfaceLook::Standard;
    }
    out.eye.ior = standard.eye_ior;
    out.eye.iris_radius_mm = standard.eye_iris_radius_mm;
    out.eye.iris_depth_mm = standard.eye_iris_depth_mm;
    out.eye.pupil = standard.eye_pupil;
    out.eye.limbus_mm = standard.eye_limbus_mm;
    out.eye.radius_mm = standard.eye_radius_mm;
    out.eye.iris_surface = standard.eye_ior <= 1.0F;
    out.skin.roughness_2 = standard.skin_roughness_2;
    out.skin.lobe_mix = standard.skin_lobe_mix;
    out.skin.scatter_distance_mm = standard.scatter_distance_mm;
    out.skin.scatter_texture =
        texture(standard.scatter_texture, "scatter_texture", false, render::MipMode::Linear);
    out.skin.cavity_texture =
        texture(standard.cavity_texture, "cavity_texture", false, render::MipMode::Linear);
    out.skin.cavity_strength = standard.cavity_strength;
    out.skin.detail_normal_texture = texture(
        standard.detail_normal_texture, "detail_normal_texture", false, render::MipMode::Normal);
    out.skin.detail_normal_scale = standard.detail_normal_scale;
    out.skin.detail_uv_scale = standard.detail_uv_scale;
    out.skin.detail_fade_m = standard.detail_fade_m;
    if (standard.subsurface_enabled) {
        out.subsurface = standard.subsurface_strength;
        if (out.look == render::SurfaceLook::Skin && out.subsurface <= 0.0F &&
            out.skin.scatter_distance_mm > 0.0F) {
            out.subsurface = 1.0F;
        }
        out.subsurface_skin = standard.subsurface_skin_mode;
        out.transmittance = standard.subsurface_transmittance_enabled;
        const Vec4& through = standard.subsurface_transmittance_color;
        out.transmittance_color = {static_cast<float>(through.x), static_cast<float>(through.y),
                                   static_cast<float>(through.z), static_cast<float>(through.w)};
        out.transmittance_depth = standard.subsurface_transmittance_depth;
        out.transmittance_boost = standard.subsurface_transmittance_boost;
    }
    return out;
}

std::optional<render::Material3D> Renderer::override_material(const world::World& world,
                                                              entt::entity entity,
                                                              const world::Model3D& instance,
                                                              bool& shadows_disabled) {
    shadows_disabled = false;
    const auto* standard = world.ecs().try_get<world::Surface3D>(entity);
    if (instance.material.empty()) {
        if (standard == nullptr) {
            return std::nullopt;
        }
        return material(*standard, textures_, problems_, entity,
                        static_cast<std::uint8_t>(max_anisotropy_));
    }
    const std::string field = "/components/Model3D/material";
    if (!override_materials_) {
        problems_.push_back({entity, field, "material overrides can't load here"});
        return std::nullopt;
    }
    auto loaded = override_materials_(instance.material, instance.material_params, capture_time_);
    if (!loaded) {
        const std::string& message = loaded.error().message;
        if (message.starts_with("material_params/")) {
            const std::size_t end = message.find(": ");
            problems_.push_back({entity, "/components/Model3D/" + message.substr(0, end),
                                 end == std::string::npos ? message : message.substr(end + 2)});
        } else {
            problems_.push_back({entity, field, message});
        }
        return std::nullopt;
    }
    const OverrideMaterial& found = loaded.value();
    if (found.standard) {
        return material(*found.standard, textures_, problems_, entity,
                        static_cast<std::uint8_t>(max_anisotropy_));
    }
    if (found.type != render::ShaderType::Spatial) {
        problems_.push_back({entity, field,
                             "\"" + instance.material +
                                 "\" is a compositor material; a mesh takes one with "
                                 "\"shader_type\": \"spatial\""});
        return std::nullopt;
    }
    render::Material3D out;
    out.shader = found.shader;
    out.shader_constants = found.constants;
    for (std::size_t slot = 0; slot < found.textures.size(); ++slot) {
        const OverrideMaterial::Texture& texture = found.textures.at(slot);
        if (texture.path.empty()) {
            continue;
        }
        const render::Filter filter =
            texture.filter == "nearest" ? render::Filter::Nearest : render::Filter::Linear;
        auto made = textures_(texture.path, filter, false, 1, false, render::MipMode::Linear);
        if (!made) {
            problems_.push_back(
                {entity, field,
                 "\"" + instance.material + "\"'s texture: " + made.error().message});
            continue;
        }
        out.shader_textures.at(slot) = {.texture = made.value().id, .repeat = texture.repeat};
    }
    out.blend = found.blend;
    out.cull = found.cull;
    out.unshaded = found.unshaded;
    out.disable_fog = found.fog_disabled;
    out.transparency = found.transparency;
    shadows_disabled = found.shadows_disabled;
    return out;
}

bool Renderer::pipeline_pass_disabled(const world::World& world, std::string_view pass) {
    const world::Tree3D tree(world);
    const entt::entity camera = scene3d::current_camera(world, tree);
    if (camera == entt::null) {
        return false;
    }
    const std::shared_ptr<const PipelineFile> file = load_pipeline(world, camera, false);
    return file != nullptr && pipeline_pass_off(file->passes, pass);
}

std::shared_ptr<const PipelineFile>
Renderer::load_pipeline(const world::World& world, entt::entity camera, bool record_problems) {
    const PipelineChoice choice = pipeline_of(world, camera);
    if (choice.path.empty()) {
        pipelines_.clear();
        return nullptr;
    }
    const auto problem = [&](std::string message) {
        if (record_problems) {
            problems_.push_back({choice.entity, choice.at, std::move(message)});
        }
    };
    if (!is_pipeline_path(choice.path)) {
        problem("\"" + choice.path + "\" isn't a .pipeline.json file");
        return nullptr;
    }
    if (asset::Assets* assets = asset::assets_of(world.ecs()); assets != nullptr) {
        auto doc = assets->load<json::Value>(choice.path);
        if (!doc) {
            pipelines_.erase(choice.path);
            problem(doc.error().message);
            return nullptr;
        }
        KeptPipeline& kept = pipelines_[choice.path];
        if (kept.asset.identity() != doc.value().identity() ||
            kept.version != doc.value().version()) {
            auto parsed = parse_pipeline(*doc.value());
            kept.asset = doc.value();
            kept.version = doc.value().version();
            if (!parsed) {
                kept.file.reset();
                kept.error = parsed.error().message;
                problem("\"" + choice.path + "\": " + kept.error);
                return nullptr;
            }
            kept.error.clear();
            kept.file = std::make_shared<const PipelineFile>(std::move(parsed).value());
        }
        if (kept.file == nullptr) {
            problem("\"" + choice.path + "\": " + kept.error);
            return nullptr;
        }
        return kept.file;
    }
    const world::FileReader& reader = world.file_reader();
    if (!reader) {
        problem("pipeline files can't load here");
        return nullptr;
    }
    auto bytes = reader(choice.path);
    if (!bytes) {
        problem(bytes.error().message);
        return nullptr;
    }
    auto doc = json::parse(bytes.value());
    if (!doc) {
        problem("\"" + choice.path + "\": " + doc.error().message);
        return nullptr;
    }
    auto parsed = parse_pipeline(doc.value());
    if (!parsed) {
        problem("\"" + choice.path + "\": " + parsed.error().message);
        return nullptr;
    }
    return std::make_shared<const PipelineFile>(std::move(parsed).value());
}

Renderer::EffectLayers Renderer::add_effects(const world::World& world, entt::entity camera,
                                             const std::shared_ptr<const PipelineFile>& file,
                                             render::RenderMethod /*method*/, Frame3D& frame) {
    EffectLayers result;
    frame.scene.effects.clear();
    frame.scene.mesh_passes.clear();
    if (file == nullptr) {
        return result;
    }
    constexpr float kScaleEpsilon = 1e-6F;
    const PipelineChoice choice = pipeline_of(world, camera);
    const auto problem = [&](std::string message) {
        problems_.push_back({choice.entity, choice.at, std::move(message)});
    };
    const auto has_depth_point = [](render::EffectCallback callback) {
        return callback != render::EffectCallback::PostUpscale &&
               callback != render::EffectCallback::PostTonemap;
    };
    std::map<std::string, std::int32_t, std::less<>> named_index;
    frame.scene.effect_textures.clear();
    frame.scene.effect_textures.reserve(file->textures.size());
    for (const PipelineTexture& tex : file->textures) {
        const auto index = static_cast<std::int32_t>(frame.scene.effect_textures.size());
        named_index.emplace(tex.name, index);
        frame.scene.effect_textures.push_back({.name = tex.name,
                                               .format = tex.format,
                                               .size_space = tex.size_space,
                                               .filter = tex.filter,
                                               .scale = tex.scale,
                                               .width = tex.width,
                                               .height = tex.height,
                                               .history = tex.history});
    }
    const auto outputs_compatible = [&](std::int32_t a, std::int32_t b,
                                        render::EffectCallback callback) {
        struct Extent {
            bool fixed = false;
            std::uint32_t width = 0;
            std::uint32_t height = 0;
            render::CompositorSizeSpace size_space = render::CompositorSizeSpace::Scene;
            float scale = 1.0F;
        };
        const auto extent_of = [&](std::int32_t target) {
            if (target == render::kCompositorOutputScreen) {
                return Extent{.fixed = false,
                              .size_space = has_depth_point(callback)
                                                ? render::CompositorSizeSpace::Scene
                                                : render::CompositorSizeSpace::Output,
                              .scale = 1.0F};
            }
            const render::CompositorTextureDesc& desc =
                frame.scene.effect_textures.at(static_cast<std::size_t>(target));
            if (desc.width > 0 && desc.height > 0) {
                return Extent{.fixed = true, .width = desc.width, .height = desc.height};
            }
            return Extent{.fixed = false, .size_space = desc.size_space, .scale = desc.scale};
        };
        const Extent ea = extent_of(a);
        const Extent eb = extent_of(b);
        if (ea.fixed != eb.fixed) {
            return false;
        }
        if (ea.fixed) {
            return ea.width == eb.width && ea.height == eb.height;
        }
        return ea.size_space == eb.size_space && ea.scale == eb.scale;
    };
    struct Candidate {
        PipelineEffectKind kind = PipelineEffectKind::Screen;
        std::string named;
        std::string material;
        render::EffectCallback callback = render::EffectCallback::PostTransparent;
        std::uint32_t order = 0;
        render::CompositorEffect3D effect{};
        render::MeshPass3D mesh_pass{};
        std::array<OverrideMaterial::Texture, render::kSpatialShaderTextures> textures{};
    };
    std::vector<Candidate> candidates;
    candidates.reserve(file->effects.size());
    std::uint32_t next_order = 0;
    for (const PipelineEffect& written : file->effects) {
        PipelineEffect effect = written;
        const std::string named = "effects/" + written.name + ": ";
        if (!written.code.empty()) {
            const CompositorCode code = compositor_code(written.code);
            if (!code) {
                problem(named + "no compositor code is named \"" + written.code +
                        "\"; the game's code registers it with scene3d::add_compositor_code");
                continue;
            }
            code(world, effect);
        }
        if (!effect.enabled) {
            continue;
        }
        if (effect.kind == PipelineEffectKind::MeshPass) {
            bool failed = false;
            if (!has_depth_point(effect.callback)) {
                problem(named + "a mesh pass requires a depth-bearing callback point");
                failed = true;
            }
            if (effect.layer_mask == 0 || (effect.layer_mask & ~render::kRenderLayers) != 0) {
                problem(named + "layer_mask must be in 1.." +
                        std::to_string(render::kRenderLayers));
                failed = true;
            }
            if (!effect.inputs.empty()) {
                problem(named + "a mesh pass cannot declare inputs");
                failed = true;
            }
            if (effect.needs_normal_roughness) {
                problem(named + "a mesh pass cannot request normal/roughness");
                failed = true;
            }
            if (!std::isfinite(effect.clear_color.r) || !std::isfinite(effect.clear_color.g) ||
                !std::isfinite(effect.clear_color.b) || !std::isfinite(effect.clear_color.a)) {
                problem(named + "clear_color channels must be finite");
                failed = true;
            }
            render::MeshPass3D out_pass;
            out_pass.callback = effect.callback;
            out_pass.order = next_order;
            out_pass.layer_mask = effect.layer_mask;
            out_pass.queue = effect.queue;
            out_pass.clear_output = effect.clear_output;
            out_pass.clear_color = effect.clear_color;
            out_pass.depth_test = effect.depth_test;
            out_pass.depth_write = effect.depth_write;
            out_pass.depth_compare = effect.depth_compare;
            out_pass.override_cull = effect.override_cull;
            if (effect.outputs.empty()) {
                out_pass.output = render::kCompositorOutputScreen;
            } else if (effect.outputs.size() != 1) {
                problem(named + "a mesh pass must specify exactly 1 output target");
                failed = true;
            } else {
                const std::string& target_name = effect.outputs[0];
                if (target_name == "screen") {
                    out_pass.output = render::kCompositorOutputScreen;
                } else {
                    const auto found_tex = named_index.find(target_name);
                    if (found_tex == named_index.end()) {
                        std::string message = named;
                        message += "outputs/0: unknown pipeline texture \"";
                        message += target_name;
                        message += '"';
                        problem(std::move(message));
                        failed = true;
                    } else {
                        const render::CompositorTextureDesc& desc = frame.scene.effect_textures.at(
                            static_cast<std::size_t>(found_tex->second));
                        if (desc.size_space != render::CompositorSizeSpace::Scene) {
                            std::string message = named;
                            message += "outputs/0: mesh pass output \"";
                            message += target_name;
                            message += "\" must use scene size_space";
                            problem(std::move(message));
                            failed = true;
                        } else if ((out_pass.depth_test || out_pass.depth_write) &&
                                   (desc.width != 0 || desc.height != 0 ||
                                    std::abs(desc.scale - 1.0F) > kScaleEpsilon)) {
                            std::string message = named;
                            message += "outputs/0: mesh pass output \"";
                            message += target_name;
                            message += "\" must match full scene resolution when depth_test or "
                                       "depth_write is enabled";
                            problem(std::move(message));
                            failed = true;
                        } else {
                            out_pass.output = found_tex->second;
                        }
                    }
                }
            }
            if (!failed && !effect.material.empty()) {
                if (!override_materials_) {
                    problem(named + "override materials can't load here");
                    failed = true;
                } else {
                    auto loaded =
                        override_materials_(effect.material, effect.material_params, capture_time_);
                    if (!loaded) {
                        problem(named + loaded.error().message);
                        failed = true;
                    } else {
                        const OverrideMaterial& found = loaded.value();
                        if (found.standard) {
                            out_pass.override_material =
                                material(*found.standard, textures_, problems_, choice.entity,
                                         static_cast<std::uint8_t>(max_anisotropy_));
                        } else if (found.type == render::ShaderType::Spatial) {
                            render::Material3D override_mat;
                            override_mat.shader = found.shader;
                            override_mat.shader_constants = found.constants;
                            for (std::size_t slot = 0; slot < found.textures.size(); ++slot) {
                                const OverrideMaterial::Texture& texture = found.textures.at(slot);
                                if (texture.path.empty()) {
                                    continue;
                                }
                                const render::Filter filter = texture.filter == "nearest"
                                                                  ? render::Filter::Nearest
                                                                  : render::Filter::Linear;
                                auto made = textures_(texture.path, filter, false, 1, false,
                                                      render::MipMode::Linear);
                                if (!made) {
                                    problem(named + "\"" + effect.material +
                                            "\"'s texture: " + made.error().message);
                                    continue;
                                }
                                override_mat.shader_textures.at(slot) = {.texture = made.value().id,
                                                                         .repeat = texture.repeat};
                            }
                            override_mat.blend = found.blend;
                            override_mat.cull = found.cull;
                            override_mat.unshaded = found.unshaded;
                            override_mat.disable_fog = found.fog_disabled;
                            override_mat.transparency = found.transparency;
                            out_pass.override_material = override_mat;
                        } else {
                            problem(named + "\"" + effect.material +
                                    "\" isn't a spatial or standard material; a mesh pass takes "
                                    "a .standard_material.json or spatial .material.json");
                            failed = true;
                        }
                    }
                }
            }
            if (failed) {
                continue;
            }
            ++next_order;
            candidates.push_back({.kind = PipelineEffectKind::MeshPass,
                                  .named = named,
                                  .material = effect.material,
                                  .callback = out_pass.callback,
                                  .order = out_pass.order,
                                  .effect = {},
                                  .mesh_pass = out_pass});
            continue;
        }
        if (!override_materials_) {
            problem(named + "compositor materials can't load here");
            continue;
        }
        auto loaded = override_materials_(effect.material, effect.material_params, capture_time_);
        if (!loaded) {
            problem(named + loaded.error().message);
            continue;
        }
        const OverrideMaterial& found = loaded.value();
        if (found.standard || found.type != render::ShaderType::Compositor) {
            problem(named + "\"" + effect.material +
                    "\" isn't a compositor material; an effect takes one with "
                    "\"shader_type\": \"compositor\"");
            continue;
        }
        render::CompositorEffect3D out;
        out.shader = found.shader;
        out.callback = effect.callback;
        out.constants = found.constants;
        out.normal_roughness = effect.needs_normal_roughness;
        out.order = next_order;
        bool failed = false;
        for (const auto& [param_name, tex_name] : effect.inputs) {
            std::size_t matched_slot = render::kCompositorTextures;
            for (std::size_t slot = 0; slot < render::kCompositorTextures; ++slot) {
                if (found.textures.at(slot).name == param_name) {
                    matched_slot = slot;
                    break;
                }
            }
            if (matched_slot == render::kCompositorTextures) {
                std::string message = named;
                message += '"';
                message += effect.material;
                message += "\" has no texture param \"";
                message += param_name;
                message += '"';
                problem(std::move(message));
                failed = true;
                continue;
            }
            const auto found_tex = named_index.find(tex_name);
            if (found_tex == named_index.end()) {
                std::string message = named;
                message += "inputs/";
                message += param_name;
                message += ": unknown pipeline texture \"";
                message += tex_name;
                message += '"';
                problem(std::move(message));
                failed = true;
                continue;
            }
            out.named_textures.at(matched_slot) = found_tex->second;
        }
        if (effect.outputs.empty()) {
            out.output_count = 1;
            out.outputs.at(0) = render::kCompositorOutputScreen;
        } else if (effect.outputs.size() > render::kMaxCompositorOutputs) {
            problem(named + "supports at most " + std::to_string(render::kMaxCompositorOutputs) +
                    " outputs");
            failed = true;
        } else {
            out.output_count = static_cast<std::uint32_t>(effect.outputs.size());
            std::set<std::int32_t> seen_outputs;
            bool has_first_target = false;
            std::int32_t first_target = 0;
            for (std::size_t o = 0; o < effect.outputs.size(); ++o) {
                const std::string& target_name = effect.outputs[o];
                std::int32_t target = render::kCompositorOutputScreen;
                if (target_name != "screen") {
                    const auto found_tex = named_index.find(target_name);
                    if (found_tex == named_index.end()) {
                        std::string message = named;
                        message += "outputs/";
                        message += std::to_string(o);
                        message += ": unknown pipeline texture \"";
                        message += target_name;
                        message += '"';
                        problem(std::move(message));
                        failed = true;
                        continue;
                    }
                    target = found_tex->second;
                }
                if (!seen_outputs.insert(target).second) {
                    std::string message = named;
                    message += "outputs/";
                    message += std::to_string(o);
                    message += ": duplicate output target \"";
                    message += target_name;
                    message += '"';
                    problem(std::move(message));
                    failed = true;
                    continue;
                }
                if (!has_first_target) {
                    has_first_target = true;
                    first_target = target;
                } else if (!outputs_compatible(first_target, target, out.callback)) {
                    std::string message = named;
                    message += "outputs/";
                    message += std::to_string(o);
                    message += ": output \"";
                    message += target_name;
                    message += "\" dimensions don't match output 0";
                    problem(std::move(message));
                    failed = true;
                    continue;
                }
                out.outputs.at(o) = target;
            }
        }
        if (!failed && out.output_count != found.compositor_outputs) {
            problem(named + "has " + std::to_string(out.output_count) +
                    " output(s), but its shader writes " +
                    std::to_string(found.compositor_outputs));
            failed = true;
        }
        if (failed) {
            continue;
        }
        ++next_order;
        candidates.push_back({.kind = PipelineEffectKind::Screen,
                              .named = named,
                              .material = effect.material,
                              .callback = out.callback,
                              .order = out.order,
                              .effect = out,
                              .mesh_pass = {},
                              .textures = found.textures});
    }
    std::vector<bool> written(frame.scene.effect_textures.size(), false);
    std::vector<bool> keep(candidates.size(), true);
    std::vector<std::size_t> step_order(candidates.size());
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        step_order[i] = i;
    }
    std::ranges::stable_sort(step_order, [&](std::size_t a, std::size_t b) {
        const Candidate& ca = candidates[a];
        const Candidate& cb = candidates[b];
        if (ca.callback != cb.callback) {
            return static_cast<std::uint8_t>(ca.callback) < static_cast<std::uint8_t>(cb.callback);
        }
        if (ca.order != cb.order) {
            return ca.order < cb.order;
        }
        if (ca.kind != cb.kind) {
            return ca.kind == PipelineEffectKind::MeshPass;
        }
        return a < b;
    });
    for (const std::size_t i : step_order) {
        Candidate& candidate = candidates[i];
        if (candidate.kind == PipelineEffectKind::MeshPass) {
            if (candidate.mesh_pass.output >= 0) {
                written[static_cast<std::size_t>(candidate.mesh_pass.output)] = true;
            }
            continue;
        }
        bool ok = true;
        for (const std::int32_t target : candidate.effect.named_textures) {
            if (target < 0) {
                continue;
            }
            const auto index = static_cast<std::size_t>(target);
            const render::CompositorTextureDesc& desc = frame.scene.effect_textures[index];
            if (desc.history) {
                continue;
            }
            bool self_rw = false;
            for (std::uint32_t o = 0; o < candidate.effect.output_count; ++o) {
                if (candidate.effect.outputs.at(o) == target) {
                    self_rw = true;
                    break;
                }
            }
            if (self_rw) {
                problem(candidate.named + "reads and writes non-history texture \"" + desc.name +
                        "\"");
                ok = false;
                continue;
            }
            if (!written[index]) {
                problem(candidate.named + "reads non-history texture \"" + desc.name +
                        "\" before any active effect writes it");
                ok = false;
            }
        }
        if (!ok) {
            keep[i] = false;
            continue;
        }
        for (std::uint32_t o = 0; o < candidate.effect.output_count; ++o) {
            const std::int32_t target = candidate.effect.outputs.at(o);
            if (target >= 0) {
                written[static_cast<std::size_t>(target)] = true;
            }
        }
    }
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        if (!keep[i]) {
            continue;
        }
        Candidate& candidate = candidates[i];
        if (candidate.kind == PipelineEffectKind::MeshPass) {
            if (frame.scene.mesh_passes.size() >= render::kMaxMeshPasses) {
                problem(candidate.named + "a frame draws up to " +
                        std::to_string(render::kMaxMeshPasses) + " mesh passes");
                continue;
            }
            result.mesh_pass |= candidate.mesh_pass.layer_mask;
            if (candidate.mesh_pass.callback == render::EffectCallback::PreOpaque ||
                !candidate.mesh_pass.depth_test ||
                (candidate.mesh_pass.depth_compare != render::DepthCompare::Less &&
                 candidate.mesh_pass.depth_compare != render::DepthCompare::LessEqual &&
                 candidate.mesh_pass.depth_compare != render::DepthCompare::Never)) {
                result.non_less_depth |= candidate.mesh_pass.layer_mask;
            }
            if (candidate.mesh_pass.override_cull.has_value()) {
                if (*candidate.mesh_pass.override_cull != render::CullMode::Back) {
                    result.keep_all_faces |= candidate.mesh_pass.layer_mask;
                }
            } else if (candidate.mesh_pass.override_material.has_value() &&
                       candidate.mesh_pass.override_material->cull != render::CullMode::Back) {
                result.keep_all_faces |= candidate.mesh_pass.layer_mask;
            }
            if (candidate.mesh_pass.override_material.has_value() &&
                candidate.mesh_pass.override_material->shader != render::ShaderId::None) {
                result.keep_all_clusters |= candidate.mesh_pass.layer_mask;
            }
            frame.scene.mesh_passes.push_back(candidate.mesh_pass);
            continue;
        }
        if (frame.scene.effects.size() >= render::kMaxCompositorEffects) {
            problem(candidate.named + "a frame draws up to " +
                    std::to_string(render::kMaxCompositorEffects) + " compositor effects");
            continue;
        }
        for (std::size_t slot = 0; slot < render::kCompositorTextures; ++slot) {
            if (candidate.effect.named_textures.at(slot) >= 0) {
                continue;
            }
            const OverrideMaterial::Texture& texture = candidate.textures.at(slot);
            if (texture.path.empty()) {
                continue;
            }
            const render::Filter filter =
                texture.filter == "nearest" ? render::Filter::Nearest : render::Filter::Linear;
            auto made = textures_(texture.path, filter, false, 1, false, render::MipMode::Linear);
            if (!made) {
                problem(candidate.named + "\"" + candidate.material +
                        "\"'s texture: " + made.error().message);
                continue;
            }
            candidate.effect.textures.at(slot) = made.value().id;
        }
        frame.scene.effects.push_back(candidate.effect);
    }
    return result;
}

Renderer::Renderer(render::RenderDevice& device, TextureSource textures, ModelSource models,
                   LightmapSource lightmaps, VoxelGISource voxel_gis, ImageSource images)
    : device_(&device), textures_(std::move(textures)), models_(std::move(models)),
      lightmaps_(std::move(lightmaps)), voxel_gi_source_(std::move(voxel_gis)),
      images_(std::move(images)), hzb_origin_revision_(next_hzb_origin_revision()) {}

Renderer::~Renderer() {
    clear_persistent_draws();
    for (const auto& [key, shared] : shared_) {
        device_->destroy_mesh(shared.id);
    }
    for (const auto& [key, skinned] : skinned_) {
        device_->destroy_mesh(skinned.id);
        device_->destroy_skin(skinned.skin);
    }
    for (const auto& [key, kept] : particle_meshes_) {
        device_->destroy_mesh(kept.id);
    }
    for (const auto& [entity, system] : gpu_particles_) {
        device_->destroy_particles_3d(system.id);
    }
    for (const auto& [key, texture] : embedded_) {
        device_->destroy_texture(texture.id);
    }
    destroy_cuts(false);
    destroy_lightmaps(false);
    destroy_voxel_gis();
    if (atlas_ != render::TextureId::None) {
        device_->destroy_texture(atlas_);
        atlas_ = render::TextureId::None;
    }
    atlas_size_ = 0;
    atlas_cubes_ = 0;
    probe_slots_.clear();
}

void Renderer::destroy_cuts(bool unused_only) {
    for (auto it = cuts_.begin(); it != cuts_.end();) {
        if (unused_only && it->second.used == frame_) {
            ++it;
            continue;
        }
        if (it->second.id != render::MeshId::None) {
            device_->destroy_mesh(it->second.id);
        }
        if (it->second.seen_id != render::MeshId::None) {
            device_->destroy_mesh(it->second.seen_id);
        }
        it = cuts_.erase(it);
    }
    for (auto it = clustered_.begin(); it != clustered_.end();) {
        if (unused_only && it->second.used == frame_) {
            ++it;
            continue;
        }
        if (it->second.gpu_mesh != render::ClusterMeshId::None) {
            device_->destroy_cluster_mesh(it->second.gpu_mesh);
            it->second.gpu_mesh = render::ClusterMeshId::None;
        }
        if (it->second.stream_id != ClusterStreamSurfaceId::None) {
            stream_pool_.remove_surface(it->second.stream_id);
            it->second.stream_id = ClusterStreamSurfaceId::None;
        }
        it = clustered_.erase(it);
    }
}

void Renderer::destroy_lightmaps(bool unused_only) {
    for (auto it = kept_lightmaps_.begin(); it != kept_lightmaps_.end();) {
        if (unused_only && it->second.used == frame_) {
            ++it;
            continue;
        }
        if (it->second.texture != render::TextureId::None) {
            device_->destroy_texture(it->second.texture);
        }
        it = kept_lightmaps_.erase(it);
    }
    std::erase_if(mesh_hashes_,
                  [&](const auto& entry) { return !unused_only || entry.second.used != frame_; });
}

void Renderer::find_lightmaps(const world::World& world, float exposure,
                              const std::function<world::Affine3D(entt::entity)>& global) {
    lit_.clear();
    probe_sources_.clear();
    for (const entt::entity entity : made<world::BakedLighting3D>(world)) {
        const auto& gi = world.ecs().get<const world::BakedLighting3D>(entity);
        if (gi.light_data.empty()) {
            continue;
        }
        const std::string field = "/components/BakedLighting3D/light_data";
        if (!lightmaps_) {
            problems_.push_back({entity, field, "lightmaps can't load here"});
            continue;
        }
        auto loaded = lightmaps_(gi.light_data);
        if (!loaded) {
            problems_.push_back({entity, field, loaded.error().message});
            continue;
        }
        KeptLightmap& kept = kept_lightmaps_[gi.light_data];
        if (kept.source.data != loaded.value().data ||
            kept.source.texels != loaded.value().texels) {
            if (kept.texture != render::TextureId::None) {
                device_->destroy_texture(kept.texture);
            }
            kept = KeptLightmap{.source = loaded.value(),
                                .texture = render::TextureId::None,
                                .problem = {},
                                .version = ++lightmap_versions_,
                                .used = 0};
            const LightmapData& data = *kept.source.data;
            const render::HdrImage& texels = *kept.source.texels;
            if (texels.width != data.width || texels.height != data.height * data.slices) {
                kept.problem = "its texture \"" + data.texture + "\" is " +
                               std::to_string(texels.width) + "x" + std::to_string(texels.height) +
                               ", not the " + std::to_string(data.width) + "x" +
                               std::to_string(data.height * data.slices) +
                               " its slices take: bake it again";
            } else {
                std::vector<std::uint8_t> bytes(std::size_t{texels.width} * texels.height * 8);
                for (std::size_t i = 0; i < std::size_t{texels.width} * texels.height; ++i) {
                    const std::array<std::uint16_t, 4> half{
                        render::float_to_half(texels.rgb[i * 3]),
                        render::float_to_half(texels.rgb[(i * 3) + 1]),
                        render::float_to_half(texels.rgb[(i * 3) + 2]),
                        render::float_to_half(1.0F)};
                    for (std::size_t c = 0; c < 4; ++c) {
                        bytes[(i * 8) + (c * 2)] = static_cast<std::uint8_t>(half.at(c) & 0xFFU);
                        bytes[(i * 8) + (c * 2) + 1] = static_cast<std::uint8_t>(half.at(c) >> 8U);
                    }
                }
                auto made = device_->create_texture({.width = texels.width,
                                                     .height = texels.height,
                                                     .filter = render::Filter::Linear,
                                                     .render_target = false,
                                                     .format = render::TextureFormat::Rgba16F},
                                                    bytes);
                if (!made) {
                    kept.problem = "its texture \"" + data.texture + "\": " + made.error().message;
                } else {
                    kept.texture = made.value();
                }
            }
        }
        kept.used = frame_;
        if (!kept.problem.empty()) {
            problems_.push_back({entity, field, kept.problem});
            continue;
        }
        const LightmapData& data = *kept.source.data;
        if (!data.probes.points.empty()) {
            probe_sources_.push_back({.data = kept.source.data,
                                      .transform = global(entity),
                                      .exposure = exposure / data.baked_exposure});
        }
        const auto slices = static_cast<float>(std::max(data.slices, 1U));
        for (const LightmapUser& user : data.users) {
            const entt::entity lit = world.find(user.entity);
            if (lit == entt::null) {
                problems_.push_back(
                    {entity, field,
                     "lights \"" + user.entity + "\", which isn't in the world: bake it again"});
                continue;
            }
            const auto unwrap = data.meshes.find(user.mesh);
            if (unwrap == data.meshes.end()) {
                continue;
            }
            Lit place{
                .data = kept.source.data,
                .unwrap = &unwrap->second,
                .mesh = user.mesh,
                .key = gi.light_data + "@" + std::to_string(kept.version),
                .shading = {.texture = kept.texture,
                            .uv_rect = {user.uv_rect[0],
                                        (static_cast<float>(user.slice) + user.uv_rect[1]) / slices,
                                        user.uv_rect[2], user.uv_rect[3] / slices},
                            .exposure = exposure / data.baked_exposure,
                            .bicubic = true},
                .reported = false};
            lit_.emplace(std::pair{lit, user.part}, std::move(place));
        }
    }
}

render::LightmapCapture Renderer::capture(entt::entity entity, const Vec3& center) {
    render::LightmapCapture out;
    if (probe_sources_.empty()) {
        return out;
    }
    std::vector<LightmapCaptureSource> sources;
    sources.reserve(probe_sources_.size());
    for (const ProbeSource& source : probe_sources_) {
        sources.push_back({.probes = &source.data->probes,
                           .transform = source.transform,
                           .exposure = source.exposure});
    }
    const std::optional<LightmapSh> taken =
        lightmap_capture(sources, {static_cast<float>(center.x), static_cast<float>(center.y),
                                   static_cast<float>(center.z)});
    if (!taken) {
        captured_.erase(entity);
        return out;
    }
    const LightmapSh& target = *taken;
    auto [found, made] = captured_.try_emplace(entity);
    Captured& captured = found->second;
    if (made || captured.used + 1 != frame_ || capture_time_ < captured.time) {
        captured.sh = target;
    } else {
        const auto weight = static_cast<float>(
            std::min(1.0, probe_update_speed_ * (capture_time_ - captured.time)));
        for (std::size_t j = 0; j < 9; ++j) {
            for (std::size_t c = 0; c < 3; ++c) {
                float& value = captured.sh.at(j).at(c);
                value += (target.at(j).at(c) - value) * weight;
            }
        }
    }
    captured.time = capture_time_;
    captured.used = frame_;
    out.enabled = true;
    out.sh = captured.sh;
    return out;
}

const render::LightmapShading* Renderer::lit_surface(entt::entity entity, std::uint32_t part,
                                                     const LitSource& source, std::uint32_t first,
                                                     std::uint32_t count, render::MeshId& mesh,
                                                     bool with_lods,
                                                     const std::vector<SurfaceLod>** lods) {
    const auto found = lit_.find({entity, part});
    if (found == lit_.end()) {
        return nullptr;
    }
    Lit& lit = found->second;
    std::vector<render::Vertex3D> vertices;
    std::vector<std::uint32_t> indices;
    bool made = false;
    MeshHash& hash = mesh_hashes_[source.key];
    if (hash.hash.empty()) {
        source.make(vertices, indices);
        made = true;
        hash.hash = lightmap_mesh_hash(vertices, indices);
    }
    hash.used = frame_;
    if (hash.hash != lit.mesh) {
        if (!lit.reported) {
            lit.reported = true;
            problems_.push_back({entity, "/components/Model3D",
                                 "has changed since its BakedLighting3D baked it, so it is drawn "
                                 "without its lightmap: bake it again"});
        }
        return nullptr;
    }
    const std::string key = "lightmap:" + lit.key + ":" + lit.mesh + ":" + std::to_string(first) +
                            "+" + std::to_string(count);
    Shared& shared = shared_[key];
    if (shared.id == render::MeshId::None) {
        if (!made) {
            source.make(vertices, indices);
        }
        const LightmapUnwrap& unwrap = *lit.unwrap;
        if (count == kAllIndices) {
            count = static_cast<std::uint32_t>(unwrap.indices.size()) -
                    std::min(first, static_cast<std::uint32_t>(unwrap.indices.size()));
        }
        std::vector<render::Vertex3D> lit_vertices;
        std::vector<std::uint32_t> lit_indices;
        std::unordered_map<std::uint32_t, std::uint32_t> remap;
        bool fits = std::size_t{first} + count <= unwrap.indices.size();
        for (std::uint32_t i = first; fits && i < first + count; ++i) {
            const std::uint32_t v = unwrap.indices[i];
            const auto [at, added] =
                remap.try_emplace(v, static_cast<std::uint32_t>(lit_vertices.size()));
            if (added) {
                if (unwrap.xref[v] >= vertices.size()) {
                    fits = false;
                    break;
                }
                render::Vertex3D vertex = vertices[unwrap.xref[v]];
                vertex.uv2 = unwrap.uv2[v];
                lit_vertices.push_back(vertex);
            }
            lit_indices.push_back(at->second);
        }
        ModelSurface unwrapped;
        if (fits && with_lods) {
            unwrapped.vertices = lit_vertices;
            unwrapped.indices = lit_indices;
            generate_lods(unwrapped);
        }
        auto created =
            fits ? device_->create_mesh(lit_vertices, lit_indices, lod_spans(unwrapped.lods),
                                        lod_distances(unwrapped.lods))
                 : Result<render::MeshId>(
                       make_error(ErrorCode::InvalidArgument,
                                  "its lightmap's unwrap doesn't fit its mesh: bake it again"));
        if (!created) {
            shared_.erase(key);
            problems_.push_back({entity, "/components/Model3D", created.error().message});
            return nullptr;
        }
        shared.id = created.value();
        shared.box = bounds_of(lit_vertices);
        shared.lods = std::move(unwrapped.lods);
    }
    shared.used = frame_;
    mesh = shared.id;
    if (lods != nullptr) {
        *lods = &shared.lods;
    }
    return &lit.shading;
}

void Renderer::before_tick(const world::World& world) {
    before_.clear();
    const auto view = world.ecs().view<const world::Transform3D>();
    for (const entt::entity entity : view) {
        const auto& transform = view.get<const world::Transform3D>(entity);
        before_.emplace(entity, Local{.position = transform.position,
                                      .rotation = world::quaternion(transform.rotation),
                                      .scale = transform.scale});
    }
    before_poses_.clear();
    for (const entt::entity entity : world.ecs().view<const world::Model3D>()) {
        if (world.ecs().get<const world::Model3D>(entity).mesh.empty()) {
            continue;
        }
        PoseKey key{.clips = clips(world, entity), .skeleton = std::nullopt};
        if (const auto* skeleton = world.ecs().try_get<const world::Skeleton3D>(entity);
            skeleton != nullptr) {
            key.skeleton = *skeleton;
        }
        if (!key.clips.empty() || key.skeleton) {
            before_poses_.emplace(entity, std::move(key));
        }
    }
}

Result<render::MeshId> Renderer::mesh_for(const world::World& world, entt::entity entity,
                                          const Primitive& primitive) {
    auto cached = cached_.find(entity);
    if (cached == cached_.end() || !(cached->second.primitive == primitive)) {
        const std::string key =
            std::string(kPrimitiveNames[primitive.index()]) +
            std::visit(
                [&](const auto& mesh) {
                    return json::write(world::to_json(world, mesh), json::Style::Compact);
                },
                primitive);
        cached = cached_.insert_or_assign(entity, Cached{.primitive = primitive, .key = key}).first;
    }
    Shared& shared = shared_[cached->second.key];
    if (shared.id == render::MeshId::None) {
        auto data = make_mesh(primitive);
        if (!data) {
            shared_.erase(cached->second.key);
            return data.error();
        }
        auto made = device_->create_mesh(data.value().vertices, data.value().indices);
        if (!made) {
            shared_.erase(cached->second.key);
            return made.error();
        }
        shared.id = made.value();
        shared.box = bounds_of(data.value().vertices);
        shared.center = scaled(shared.box.min + shared.box.max, 0.5F);
    }
    shared.used = frame_;
    return shared.id;
}

Result<render::MeshId> Renderer::kept_mesh(const std::string& key,
                                           const std::vector<render::Vertex3D>& vertices,
                                           const std::vector<std::uint32_t>& indices,
                                           const std::vector<SurfaceLod>& lods) {
    Shared& shared = shared_[key];
    if (shared.id == render::MeshId::None) {
        auto made = device_->create_mesh(vertices, indices, lod_spans(lods), lod_distances(lods));
        if (!made) {
            shared_.erase(key);
            return made.error();
        }
        shared.id = made.value();
        shared.box = bounds_of(vertices);
        shared.lods = lods;
    }
    shared.used = frame_;
    return shared.id;
}

Result<render::MeshId> Renderer::soft_mesh(const std::string& key, const Primitive& primitive,
                                           std::shared_ptr<const SoftBodyPose> pose) {
    Skinned& soft = skinned_[key];
    soft.used = frame_;
    if (soft.id != render::MeshId::None && soft.soft == pose) {
        return soft.id;
    }
    auto data = make_mesh(primitive);
    std::vector<render::Vertex3D>* vertices_made = data ? &data.value().vertices : nullptr;
    if (vertices_made == nullptr || pose->positions.size() != vertices_made->size() ||
        pose->normals.size() != vertices_made->size()) {
        if (soft.id == render::MeshId::None) {
            skinned_.erase(key);
        }
        if (!data) {
            return data.error();
        }
        return make_error(ErrorCode::InvalidArgument,
                          "the soft body's points don't match its mesh's vertices");
    }
    std::vector<render::Vertex3D>& vertices = *vertices_made;
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        const Vec3 position = pose->positions[i];
        const Vec3 normal = pose->normals[i];
        vertices[i].position = {static_cast<float>(position.x), static_cast<float>(position.y),
                                static_cast<float>(position.z)};
        vertices[i].normal = {static_cast<float>(normal.x), static_cast<float>(normal.y),
                              static_cast<float>(normal.z)};
    }
    if (soft.id != render::MeshId::None && soft.torn != pose->torn) {
        device_->destroy_mesh(soft.id);
        soft.id = render::MeshId::None;
    }
    if (soft.id == render::MeshId::None) {
        const std::vector<std::uint32_t> indices = without_torn(data.value().indices, pose->torn);
        if (indices.empty()) {
            skinned_.erase(key);
            return render::MeshId::None;
        }
        auto made = device_->create_mesh(vertices, indices);
        if (!made) {
            skinned_.erase(key);
            return made.error();
        }
        soft.id = made.value();
        soft.torn = pose->torn;
    } else if (auto updated = device_->update_mesh(soft.id, vertices); !updated) {
        return updated.error();
    }
    soft.soft = std::move(pose);
    soft.box = bounds_of(vertices);
    return soft.id;
}

Result<render::MeshId> Renderer::cloth_mesh(const std::string& key, const ModelSurface& surface,
                                            const std::shared_ptr<const SoftBodyPose>& pose,
                                            std::size_t moved) {
    Skinned& cloth = skinned_[key];
    cloth.used = frame_;
    if (cloth.id != render::MeshId::None && cloth.soft == pose) {
        return cloth.id;
    }
    const SoftBodyPose::Surface& where = pose->surfaces[moved];
    if (where.positions.size() != surface.vertices.size() ||
        where.normals.size() != surface.vertices.size()) {
        if (cloth.id == render::MeshId::None) {
            skinned_.erase(key);
        }
        return make_error(ErrorCode::InvalidArgument,
                          "the cloth's points don't match its surface's vertices");
    }
    skinned_vertices_ = surface.vertices;
    for (std::size_t i = 0; i < skinned_vertices_.size(); ++i) {
        const Vec3 position = where.positions[i];
        const Vec3 normal = where.normals[i];
        skinned_vertices_[i].position = {static_cast<float>(position.x),
                                         static_cast<float>(position.y),
                                         static_cast<float>(position.z)};
        skinned_vertices_[i].normal = {static_cast<float>(normal.x), static_cast<float>(normal.y),
                                       static_cast<float>(normal.z)};
    }
    if (cloth.id != render::MeshId::None && cloth.torn != where.torn) {
        device_->destroy_mesh(cloth.id);
        cloth.id = render::MeshId::None;
    }
    if (cloth.id == render::MeshId::None) {
        const std::vector<std::uint32_t> indices = without_torn(surface.indices, where.torn);
        if (indices.empty()) {
            skinned_.erase(key);
            return render::MeshId::None;
        }
        auto made = device_->create_mesh(skinned_vertices_, indices);
        if (!made) {
            skinned_.erase(key);
            return made.error();
        }
        cloth.id = made.value();
        cloth.torn = where.torn;
    } else if (auto updated = device_->update_mesh(cloth.id, skinned_vertices_); !updated) {
        return updated.error();
    }
    cloth.soft = pose;
    cloth.joints.clear();
    cloth.box = bounds_of(skinned_vertices_);
    return cloth.id;
}

namespace {

constexpr float kNoShapeWeight = 0.0001F;

Result<render::SkinId> make_skin(render::RenderDevice& device, const ModelSurface& surface) {
    std::vector<render::SkinWeights> weights(surface.weights.size());
    for (std::size_t i = 0; i < weights.size(); ++i) {
        weights[i] = {.joints = surface.weights[i].joints, .weights = surface.weights[i].weights};
    }
    std::vector<render::SkinShape> shapes(surface.blend_shapes.size());
    for (std::size_t k = 0; k < shapes.size(); ++k) {
        const SurfaceBlendShape& shape = surface.blend_shapes[k];
        shapes[k] = {
            .positions = shape.positions, .normals = shape.normals, .tangents = shape.tangents};
    }
    return device.create_skin({.vertices = surface.vertices, .weights = weights, .shapes = shapes});
}

Bounds empty_box() {
    constexpr real_t kFar = std::numeric_limits<float>::max();
    return {.min = {kFar, kFar, kFar}, .max = {-kFar, -kFar, -kFar}};
}

void add_box(Bounds& out, const Bounds& box, Vec3 grow, const world::Affine3D* joint) {
    if (box.min.x > box.max.x) {
        return;
    }
    const Bounds grown{.min = box.min - grow, .max = box.max + grow};
    for (int corner = 0; corner < 8; ++corner) {
        const Vec3 p{(corner & 1) != 0 ? grown.max.x : grown.min.x,
                     (corner & 2) != 0 ? grown.max.y : grown.min.y,
                     (corner & 4) != 0 ? grown.max.z : grown.min.z};
        detail::grow(out, joint != nullptr ? joint->apply(p) : p);
    }
}

}

Result<render::MeshId> Renderer::skinned_mesh(const std::string& key, const ModelSurface& surface,
                                              const std::vector<world::Affine3D>& joints,
                                              const std::vector<float>& shape_weights,
                                              const std::shared_ptr<const FleshPose>& flesh,
                                              std::size_t flesh_surface, float flesh_at) {
    Skinned& skinned = skinned_[key];
    skinned.used = frame_;
    if (skinned.id != render::MeshId::None && skinned.joints == joints &&
        skinned.shape_weights == shape_weights && skinned.flesh == flesh &&
        (flesh == nullptr || skinned.flesh_at == flesh_at)) {
        return skinned.id;
    }
    if (device_->gpu_skinning() && flesh == nullptr && !skinned.on_cpu) {
        if (skinned.skin == render::SkinId::None) {
            auto made = make_skin(*device_, surface);
            if (made) {
                skinned.skin = made.value();
                measure_skin(skinned, surface);
            } else {
                skinned.on_cpu = true;
            }
        }
        if (skinned.skin != render::SkinId::None) {
            return skin_on_device(key, skinned, surface, joints, shape_weights);
        }
    }
    if (skinned.skin != render::SkinId::None) {
        device_->destroy_skin(skinned.skin);
        skinned.skin = render::SkinId::None;
    }
    if (any_blend(shape_weights)) {
        blend_vertices(surface, shape_weights, skinned_vertices_);
        if (!joints.empty()) {
            skin_vertices(skinned_vertices_, surface.weights, joints, skinned_vertices_);
        }
    } else if (!joints.empty()) {
        skin_vertices(surface, joints, skinned_vertices_);
    } else {
        skinned_vertices_ = surface.vertices;
    }
    if (flesh != nullptr && flesh_surface < flesh->surfaces.size()) {
        const FleshPose::Surface& moved = flesh->surfaces[flesh_surface];
        const std::size_t count = std::min(moved.now.size(), skinned_vertices_.size());
        for (std::size_t i = 0; i < count; ++i) {
            const Vec3 by = i < moved.before.size()
                                ? moved.before[i] + ((moved.now[i] - moved.before[i]) * flesh_at)
                                : moved.now[i];
            auto& position = skinned_vertices_[i].position;
            position = {position[0] + static_cast<float>(by.x),
                        position[1] + static_cast<float>(by.y),
                        position[2] + static_cast<float>(by.z)};
        }
    }
    if (skinned.id == render::MeshId::None) {
        auto made = device_->create_mesh(skinned_vertices_, surface.indices,
                                         lod_spans(surface.lods), lod_distances(surface.lods));
        if (!made) {
            skinned_.erase(key);
            return made.error();
        }
        skinned.id = made.value();
        skinned.lods = surface.lods;
    } else if (auto updated = device_->update_mesh(skinned.id, skinned_vertices_); !updated) {
        return updated.error();
    }
    skinned.joints = joints;
    skinned.shape_weights = shape_weights;
    skinned.flesh = flesh;
    skinned.flesh_at = flesh_at;
    skinned.box = bounds_of(skinned_vertices_);
    return skinned.id;
}

void Renderer::measure_skin(Skinned& skinned, const ModelSurface& surface) {
    skinned.joint_boxes.clear();
    skinned.unweighed = empty_box();
    skinned.has_unweighed = false;
    for (std::size_t i = 0; i < surface.vertices.size(); ++i) {
        const auto& at = surface.vertices[i].position;
        const Vec3 p{at[0], at[1], at[2]};
        bool weighed = false;
        if (i < surface.weights.size()) {
            const VertexWeights& w = surface.weights[i];
            for (std::size_t k = 0; k < w.weights.size(); ++k) {
                if (w.weights.at(k) == 0.0F) {
                    continue;
                }
                const std::size_t joint = w.joints.at(k);
                if (joint >= skinned.joint_boxes.size()) {
                    skinned.joint_boxes.resize(joint + 1, empty_box());
                }
                detail::grow(skinned.joint_boxes[joint], p);
                weighed = true;
            }
        }
        if (!weighed) {
            detail::grow(skinned.unweighed, p);
            skinned.has_unweighed = true;
        }
    }
    skinned.reach.assign(surface.blend_shapes.size(), {});
    for (std::size_t k = 0; k < surface.blend_shapes.size(); ++k) {
        Vec3& reach = skinned.reach[k];
        for (const auto& offset : surface.blend_shapes[k].positions) {
            reach = {std::max<real_t>(reach.x, std::abs(offset[0])),
                     std::max<real_t>(reach.y, std::abs(offset[1])),
                     std::max<real_t>(reach.z, std::abs(offset[2]))};
        }
    }
}

Result<render::MeshId> Renderer::skin_on_device(const std::string& key, Skinned& skinned,
                                                const ModelSurface& surface,
                                                const std::vector<world::Affine3D>& joints,
                                                const std::vector<float>& shape_weights) {
    if (skinned.id == render::MeshId::None) {
        auto made = device_->create_mesh(surface.vertices, surface.indices, lod_spans(surface.lods),
                                         lod_distances(surface.lods));
        if (!made) {
            device_->destroy_skin(skinned.skin);
            skinned_.erase(key);
            return made.error();
        }
        skinned.id = made.value();
        skinned.lods = surface.lods;
    }
    std::vector<render::SkinJoint> moved(joints.size());
    for (std::size_t j = 0; j < joints.size(); ++j) {
        const world::Affine3D& joint = joints[j];
        const auto words = [](Vec3 v) {
            return std::array<float, 3>{static_cast<float>(v.x), static_cast<float>(v.y),
                                        static_cast<float>(v.z)};
        };
        moved[j] = {.x = words(joint.x),
                    .y = words(joint.y),
                    .z = words(joint.z),
                    .origin = words(joint.origin)};
    }
    std::vector<float> weights(shape_weights);
    Vec3 grow;
    for (std::size_t k = 0; k < weights.size(); ++k) {
        if (std::abs(weights[k]) <= kNoShapeWeight) {
            weights[k] = 0.0F;
        } else if (k < skinned.reach.size()) {
            grow = grow + (skinned.reach[k] * std::abs(weights[k]));
        }
    }
    Bounds box = empty_box();
    if (joints.empty() || surface.weights.empty()) {
        add_box(box, bounds_of(surface.vertices), grow, nullptr);
    } else {
        for (std::size_t j = 0; j < skinned.joint_boxes.size(); ++j) {
            add_box(box, skinned.joint_boxes[j], grow, j < joints.size() ? &joints[j] : nullptr);
        }
        if (skinned.has_unweighed) {
            add_box(box, skinned.unweighed, grow, nullptr);
        }
    }
    if (box.min.x > box.max.x) {
        box = {};
    }
    const auto low =
        std::array<float, 3>{static_cast<float>(box.min.x), static_cast<float>(box.min.y),
                             static_cast<float>(box.min.z)};
    const auto high =
        std::array<float, 3>{static_cast<float>(box.max.x), static_cast<float>(box.max.y),
                             static_cast<float>(box.max.z)};
    if (auto skinned_now = device_->skin_mesh(skinned.id, skinned.skin, moved, weights, low, high);
        !skinned_now) {
        return skinned_now.error();
    }
    skinned.joints = joints;
    skinned.shape_weights = shape_weights;
    skinned.flesh = nullptr;
    skinned.flesh_at = 0.0F;
    skinned.box = box;
    return skinned.id;
}

render::MaterialTexture Renderer::model_texture(const std::string& path, const SourceModel& source,
                                                int image, const world::Surface3D& standard,
                                                entt::entity entity, const std::string& field,
                                                bool srgb, render::MipMode mip_mode) {
    if (image < 0 || static_cast<std::size_t>(image) >= source.model->images.size()) {
        return {};
    }
    const bool nearest = standard.filter.starts_with("nearest");
    const bool mipmaps = standard.filter.ends_with("_with_mipmaps");
    const render::Filter filter = nearest ? render::Filter::Nearest : render::Filter::Linear;
    const std::uint8_t aniso = render::effective_anisotropy(
        {.filter = filter,
         .mipmaps = mipmaps,
         .max_anisotropy = static_cast<std::uint8_t>(max_anisotropy_)});
    const ModelImage& found = source.model->images[static_cast<std::size_t>(image)];
    if (!found.path.empty()) {
        auto made = textures_(found.path, filter, mipmaps, aniso, srgb, mip_mode);
        if (!made) {
            problems_.push_back(
                {entity, field, "\"" + path + "\"'s texture: " + made.error().message});
            return {};
        }
        return {.texture = made.value().id, .repeat = standard.repeat};
    }
    std::string mode_tag;
    if (mipmaps && !srgb) {
        mode_tag = mip_mode == render::MipMode::Normal ? "N" : "L";
    }
    const std::string key = path + "@" + std::to_string(source.version) + "#" +
                            std::to_string(image) + (nearest ? "n" : "l") +
                            (mipmaps ? "m" + std::to_string(aniso) : "") + (srgb ? "s" : "u") +
                            mode_tag;
    Embedded& embedded = embedded_[key];
    if (embedded.id == render::TextureId::None) {
        auto made = upload_image(*device_, found.image, filter, mipmaps, aniso, srgb, mip_mode);
        if (!made) {
            embedded_.erase(key);
            problems_.push_back({entity, field,
                                 "\"" + path + "\"'s image " + std::to_string(image) + ": " +
                                     made.error().message});
            return {};
        }
        embedded.id = made.value();
    }
    embedded.used = frame_;
    return {.texture = embedded.id, .repeat = standard.repeat};
}

void Renderer::add_model(const world::World& world, entt::entity entity,
                         const world::Model3D& instance, const world::Affine3D& place,
                         const std::function<world::Affine3D(entt::entity)>& global,
                         render::ShadowCasting casting, float interpolation) {
    if (std::string problem = mesh_path_problem(world, entity, instance.mesh); !problem.empty()) {
        problems_.push_back({entity, std::string(kMeshField), std::move(problem)});
        return;
    }
    if (!models_) {
        problems_.push_back({entity, std::string(kMeshField), "models can't load here"});
        return;
    }
    auto source = models_(instance.mesh);
    if (!source) {
        problems_.push_back({entity, std::string(kMeshField), source.error().message});
        return;
    }
    const Model& model = *source.value().model;
    bool shadows_disabled = false;
    const std::optional<render::Material3D> override =
        override_material(world, entity, instance, shadows_disabled);
    if (shadows_disabled && casting == render::ShadowCasting::On) {
        casting = render::ShadowCasting::Off;
    }
    std::vector<std::optional<render::Material3D>> materials(model.materials.size());
    const std::string prefix =
        "model:" + instance.mesh + "@" + std::to_string(source.value().version) + "#";

    PoseKey now{.clips = clips(world, entity), .skeleton = std::nullopt};
    if (const auto* skeleton = world.ecs().try_get<const world::Skeleton3D>(entity);
        skeleton != nullptr) {
        now.skeleton = *skeleton;
    }
    std::vector<world::Affine3D> globals;
    const bool modified = has_modifiers(world, entity);
    const ModelLoader load =
        [this](const std::string& path) -> Result<std::shared_ptr<const Model>> {
        auto loaded = models_(path);
        if (!loaded) {
            return loaded.error();
        }
        return loaded.value().model;
    };
    std::map<std::string, float> shape_weights;
    if (std::ranges::any_of(model.meshes,
                            [](const ModelMesh& mesh) { return !mesh.blend_shapes.empty(); })) {
        shape_weights = blend_shape_weights(model, now.clips, instance.blend_shapes, load);
        if (const auto was = before_poses_.find(entity);
            interpolation < 1.0F && was != before_poses_.end() && !(was->second == now)) {
            const std::map<std::string, float> before =
                blend_shape_weights(model, was->second.clips, instance.blend_shapes, load);
            for (auto& [name, weight] : shape_weights) {
                if (const auto found = before.find(name); found != before.end()) {
                    weight = found->second + ((weight - found->second) * interpolation);
                }
            }
        }
    }
    if (!model.nodes.empty() &&
        (!model.skins.empty() || !now.clips.empty() || now.skeleton || modified)) {
        const auto skeleton_of = [](const std::optional<world::Skeleton3D>& skeleton) {
            return skeleton.has_value() ? &skeleton.value() : nullptr;
        };
        std::vector<NodePose> pose = pose_of(model, now.clips, skeleton_of(now.skeleton), load);
        if (const auto was = before_poses_.find(entity);
            interpolation < 1.0F && was != before_poses_.end() && !(was->second == now)) {
            const std::vector<NodePose> before =
                pose_of(model, was->second.clips, skeleton_of(was->second.skeleton), load);
            pose = blend_poses(before, pose, interpolation);
        }
        if (modified) {
            apply_modifiers(world, entity, model, place, global, pose);
        }
        globals = node_globals(model, pose);
    }
    const std::string skin_prefix =
        "skin:" + std::to_string(entt::to_integral(entity)) + ":" + prefix;
    render::LightmapCapture captured;
    if (instance.lighting_mode == "dynamic") {
        auto center = model_centers_.find(prefix);
        if (center == model_centers_.end()) {
            const Bounds box = bounds(model);
            center =
                model_centers_.emplace(prefix, std::pair{scaled(box.min + box.max, 0.5F), 0}).first;
        }
        center->second.second = frame_;
        captured = capture(entity, place.apply(center->second.first));
    }
    std::shared_ptr<const SoftBodyPose> cloth;
    if (world.ecs().all_of<world::Cloth3D>(entity)) {
        cloth = soft_body_pose(world, entity);
    }
    std::shared_ptr<const FleshPose> flesh;
    if (world.ecs().all_of<world::Flesh3D>(entity)) {
        flesh = flesh_pose(world, entity);
    }
    for (std::size_t p = 0; p < model.parts.size(); ++p) {
        const ModelPart& part = model.parts[p];
        const bool posed = !globals.empty() && part.node_index >= 0 &&
                           static_cast<std::size_t>(part.node_index) < globals.size();
        const world::Affine3D part_place =
            place * (posed ? globals[static_cast<std::size_t>(part.node_index)] : part.transform);
        const std::array<float, 16> transform = part_place.matrix();
        std::vector<world::Affine3D> joints;
        if (!globals.empty() && part.skin >= 0) {
            joints = joint_transforms(model.skins[static_cast<std::size_t>(part.skin)], globals);
        }
        const ModelMesh& mesh = model.meshes[part.mesh];
        const LitSource lit_source{.key = prefix + "part" + std::to_string(part.mesh),
                                   .make = [&mesh](std::vector<render::Vertex3D>& vertices,
                                                   std::vector<std::uint32_t>& indices) {
                                       for (const ModelSurface& surface : mesh.surfaces) {
                                           const auto base =
                                               static_cast<std::uint32_t>(vertices.size());
                                           vertices.insert(vertices.end(), surface.vertices.begin(),
                                                           surface.vertices.end());
                                           for (const std::uint32_t index : surface.indices) {
                                               indices.push_back(base + index);
                                           }
                                       }
                                   }};
        std::uint32_t first_index = 0;
        for (std::size_t i = 0; i < mesh.surfaces.size(); ++i) {
            const ModelSurface& surface = mesh.surfaces[i];
            const std::uint32_t first = first_index;
            first_index += static_cast<std::uint32_t>(surface.indices.size());
            const bool skinned = !joints.empty() && !surface.weights.empty();
            std::vector<float> surface_weights;
            if (!surface.blend_shapes.empty()) {
                surface_weights = mesh_weights(mesh, shape_weights);
            }
            const bool morphed = any_blend(surface_weights);
            std::size_t moved = 0;
            while (cloth != nullptr && moved < cloth->surfaces.size() &&
                   (cloth->surfaces[moved].part != p || cloth->surfaces[moved].surface != i)) {
                ++moved;
            }
            const bool simulated = cloth != nullptr && moved < cloth->surfaces.size();
            const bool deformed = skinned || morphed || simulated;
            const std::string mesh_key =
                prefix + std::to_string(part.mesh) + "/" + std::to_string(i);
            const std::string deformed_key =
                skin_prefix + std::to_string(p) + "/" + std::to_string(i) + (simulated ? "c" : "");
            const auto reset_cuts = [&](const std::string& key) {
                for (auto& [cut_key, existing] : cuts_) {
                    if (existing.clustered != key) {
                        continue;
                    }
                    if (existing.id != render::MeshId::None) {
                        device_->destroy_mesh(existing.id);
                        existing.id = render::MeshId::None;
                    }
                    if (existing.seen_id != render::MeshId::None) {
                        device_->destroy_mesh(existing.seen_id);
                        existing.seen_id = render::MeshId::None;
                    }
                    existing.clusters.clear();
                    existing.seen.clear();
                    std::vector<render::Vertex3D>().swap(existing.vertices);
                    existing.cluster_bases.clear();
                    existing.triangles = 0;
                    existing.seen_triangles = 0;
                    existing.has_cut = false;
                    existing.last_gpu_view.reset();
                }
            };
            const bool streaming = cluster_streaming_.pool_bytes > 0;
            const bool can_stream_virtual =
                instance.virtualized && !deformed && streaming &&
                (instance.lighting_mode != "static" || part.skin >= 0 ||
                 !lit_.contains({entity, static_cast<std::uint32_t>(p)}));
            bool using_streamer = false;
            bool clusters_prepared = false;
            if (can_stream_virtual) {
                Clustered& clustered = clustered_[mesh_key];
                const bool changed_mode = (clustered.hierarchy != nullptr ||
                                           clustered.stream_id != ClusterStreamSurfaceId::None) &&
                                          clustered.stream_id == ClusterStreamSurfaceId::None;
                if (changed_mode) {
                    reset_cuts(mesh_key);
                }
                if ((clustered.hierarchy == nullptr &&
                     clustered.stream_id == ClusterStreamSurfaceId::None) ||
                    changed_mode) {
                    clustered.box = bounds_of(surface.vertices);
                    clustered.vertices = surface.vertices;
                    keep_clusters(clustered, entity, build_cluster_hierarchy(surface), true);
                }
                clusters_prepared = true;
                if (clustered.stream_id != ClusterStreamSurfaceId::None) {
                    clustered.used = frame_;
                    using_streamer = true;
                }
            }
            Result<render::MeshId> made = render::MeshId::None;
            if (simulated) {
                made = cloth_mesh(deformed_key, surface, cloth, moved);
            } else if (deformed) {
                std::size_t fleshed = 0;
                while (
                    flesh != nullptr && skinned && fleshed < flesh->surfaces.size() &&
                    (flesh->surfaces[fleshed].part != p || flesh->surfaces[fleshed].surface != i)) {
                    ++fleshed;
                }
                const bool moved_by_flesh =
                    flesh != nullptr && skinned && fleshed < flesh->surfaces.size();
                made = skinned_mesh(deformed_key, surface,
                                    skinned ? joints : std::vector<world::Affine3D>{},
                                    morphed ? surface_weights : std::vector<float>{},
                                    moved_by_flesh ? flesh : nullptr, fleshed,
                                    std::clamp(interpolation, 0.0F, 1.0F));
            } else if (!using_streamer) {
                made = kept_mesh(mesh_key, surface.vertices, surface.indices, surface.lods);
            }
            if (!made) {
                problems_.push_back({entity, std::string(kMeshField), made.error().message});
                continue;
            }
            if (!using_streamer && made.value() == render::MeshId::None) {
                continue;
            }
            Draw draw;
            draw.mesh = made.value();
            draw.entity = entity;
            draw.transform = skinned || simulated ? place.matrix() : transform;
            if (using_streamer) {
                draw.lods = nullptr;
                draw.box = clustered_.at(mesh_key).box;
            } else if (deformed) {
                const Skinned& kept = skinned_.at(deformed_key);
                draw.lods = &kept.lods;
                draw.box = kept.box;
            } else {
                const Shared& kept = shared_.at(mesh_key);
                draw.lods = &kept.lods;
                draw.box = kept.box;
            }
            draw.lod_bias = instance.lod_bias;
            if (override) {
                draw.material = *override;
                if (!deformed && instance.material.empty()) {
                    face_camera(world.ecs().get<const world::Surface3D>(entity), part_place, draw);
                }
            } else if (surface.material >= 0) {
                const auto index = static_cast<std::size_t>(surface.material);
                std::optional<render::Material3D>& made_material = materials[index];
                if (!made_material) {
                    const ModelMaterial& from = model.materials[index];
                    render::Material3D out = material(from.standard, textures_, problems_, entity,
                                                      static_cast<std::uint8_t>(max_anisotropy_));
                    fill_model_textures(
                        out, from, [&](int image, bool srgb, render::MipMode mip_mode) {
                            return model_texture(instance.mesh, source.value(), image,
                                                 from.standard, entity, std::string(kMeshField),
                                                 srgb, mip_mode);
                        });
                    made_material = out;
                }
                draw.material = *made_material;
                apply_eye_shape_weights(model.materials[index].name, shape_weights, draw.material);
            }
            render::MeshId lit = render::MeshId::None;
            if (instance.lighting_mode != "static" || deformed || part.skin >= 0) {
                draw.material.capture = captured;
            } else if (const render::LightmapShading* lightmap =
                           lit_surface(entity, static_cast<std::uint32_t>(p), lit_source, first,
                                       static_cast<std::uint32_t>(surface.indices.size()), lit,
                                       !surface.lods.empty(), &draw.lods)) {
                draw.mesh = lit;
                draw.material.lightmap = *lightmap;
            }
            if (instance.virtualized && !deformed &&
                (using_streamer || draw.mesh == made.value())) {
                Clustered& clustered = clustered_[mesh_key];
                if (!clusters_prepared) {
                    const bool changed_mode =
                        (clustered.hierarchy != nullptr ||
                         clustered.stream_id != ClusterStreamSurfaceId::None) &&
                        streaming != (clustered.stream_id != ClusterStreamSurfaceId::None);
                    if (changed_mode) {
                        reset_cuts(mesh_key);
                    }
                    if ((clustered.hierarchy == nullptr &&
                         clustered.stream_id == ClusterStreamSurfaceId::None) ||
                        changed_mode) {
                        clustered.box = bounds_of(surface.vertices);
                        clustered.vertices = surface.vertices;
                        keep_clusters(clustered, entity, build_cluster_hierarchy(surface),
                                      streaming);
                    }
                }
                clustered.used = frame_;
                draw.cut = mesh_key + "@" + std::to_string(entt::to_integral(entity)) + "/" +
                           std::to_string(p);
                Cut& cut = cuts_[draw.cut];
                cut.clustered = mesh_key;
                cut.place = part_place;
                cut.box = draw.box;
                cut.used = frame_;
                cut.ignore_occlusion = instance.skip_occlusion;
                if (cut.id != render::MeshId::None) {
                    draw.mesh = cut.id;
                }
                draw.lods = nullptr;
            }
            draw.key = {entity, DrawKind::Model, static_cast<std::uint32_t>(p),
                        static_cast<std::uint32_t>(i), 0};
            draw.layers = instance.layers;
            draw.shadows = casting;
            draws_.push_back(draw);
        }
    }
}

render::Material3D Renderer::surface_material(const SurfaceMaterial& from, entt::entity entity,
                                              const std::string& model_field) {
    if (from.standard) {
        return material(*from.standard, textures_, problems_, entity,
                        static_cast<std::uint8_t>(max_anisotropy_));
    }
    if (from.model == nullptr || from.model_material < 0 ||
        static_cast<std::size_t>(from.model_material) >= from.model->materials.size()) {
        return {};
    }
    const ModelMaterial& model_material =
        from.model->materials[static_cast<std::size_t>(from.model_material)];
    render::Material3D out = material(model_material.standard, textures_, problems_, from.entity,
                                      static_cast<std::uint8_t>(max_anisotropy_));
    SourceModel source{.model = from.model, .version = 0};
    if (models_) {
        if (auto loaded = models_(from.model_path); loaded && loaded.value().model == from.model) {
            source.version = loaded.value().version;
        }
    }
    fill_model_textures(out, model_material, [&](int image, bool srgb, render::MipMode mip_mode) {
        return model_texture(from.model_path, source, image, model_material.standard, from.entity,
                             model_field, srgb, mip_mode);
    });
    return out;
}

void Renderer::face_camera(const world::Surface3D& standard, const world::Affine3D& place,
                           Draw& draw) const {
    const Billboard mode = billboard_of(standard.billboard);
    if (mode == Billboard::Disabled) {
        return;
    }
    draw.transform =
        billboard(place, camera_place_, mode, standard.billboard_keep_scale, 0.0F).matrix();
    if (mode == Billboard::Particles) {
        const float h = static_cast<float>(std::max(standard.particles_anim_h_frames, 1));
        const float v = static_cast<float>(std::max(standard.particles_anim_v_frames, 1));
        draw.material.uv1_scale = {draw.material.uv1_scale[0] / h, draw.material.uv1_scale[1] / v};
        draw.material.uv1_offset = {draw.material.uv1_offset[0] / h,
                                    draw.material.uv1_offset[1] / v};
    }
}

void Renderer::add_piece(const world::World& world, entt::entity entity,
                         const world::Model3D& instance, const world::Affine3D& place,
                         render::ShadowCasting casting) {
    auto damaged = damaged_piece_of(world, entity);
    if (!damaged) {
        std::string path = "/components/Model3D";
        if (const auto* piece = world.ecs().try_get<const world::FracturePiece3D>(entity);
            piece != nullptr && damaged.error().message.starts_with("its mesh breaks into")) {
            path = piece->cuts.empty() ? "/components/FracturePiece3D/index"
                                       : "/components/FracturePiece3D/cuts";
        }
        problems_.push_back({entity, std::move(path), damaged.error().message});
        return;
    }
    const CsgMesh& mesh = damaged.value()->mesh;
    const std::array<float, 16> transform = place.matrix();
    const std::string prefix = "piece:" + std::to_string(mesh.version) + "/";
    for (std::size_t i = 0; i < mesh.surfaces.size(); ++i) {
        const MeshSurface& surface = mesh.surfaces[i];
        auto made = kept_mesh(prefix + std::to_string(i), surface.vertices, surface.indices);
        if (!made) {
            problems_.push_back({entity, "/components/Model3D", made.error().message});
            continue;
        }
        Draw draw;
        draw.key = {entity, DrawKind::Piece, 0, static_cast<std::uint32_t>(i), 0};
        draw.mesh = made.value();
        draw.transform = transform;
        draw.entity = entity;
        draw.material = surface_material(surface.material, entity, "/components/Model3D");
        draw.layers = instance.layers;
        draw.shadows = casting;
        draws_.push_back(draw);
    }
}

void Renderer::add_csg(const world::World& world, const world::Tree3D& tree, entt::entity root,
                       const world::Affine3D& place, std::uint32_t cull_mask) {
    const std::optional<CsgShape> shape = csg_shape_of(world, root);
    if (!shape) {
        return;
    }
    const CsgSettings settings = csg_settings(*shape);
    const std::optional<render::ShadowCasting> cast =
        casting_for(settings.cast_shadow, settings.layers, cull_mask);
    if (!cast) {
        return;
    }
    const render::ShadowCasting casting = *cast;
    const std::shared_ptr<const CsgMesh> mesh = csg_mesh(world, tree, root);
    problems_.insert(problems_.end(), mesh->problems.begin(), mesh->problems.end());
    const std::array<float, 16> transform = place.matrix();
    const std::string prefix = "csg:" + std::to_string(mesh->version) + "/";
    for (std::size_t i = 0; i < mesh->surfaces.size(); ++i) {
        const MeshSurface& surface = mesh->surfaces[i];
        auto made = kept_mesh(prefix + std::to_string(i), surface.vertices, surface.indices);
        if (!made) {
            problems_.push_back({root, "/components", made.error().message});
            continue;
        }
        Draw draw;
        draw.key = {root, DrawKind::Csg, 0, static_cast<std::uint32_t>(i), 0};
        draw.mesh = made.value();
        draw.transform = transform;
        draw.entity = root;
        draw.material = surface_material(surface.material, root, "/components/SolidMesh3D/mesh");
        draw.layers = settings.layers;
        draw.shadows = casting;
        draws_.push_back(draw);
    }
}

void Renderer::add_multimesh(const world::World& world, entt::entity entity,
                             const world::Affine3D& place,
                             const std::function<world::Affine3D(entt::entity)>& global,
                             std::uint32_t cull_mask, float interpolation) {
    const auto& multimesh = world.ecs().get<const world::ModelInstances3D>(entity);
    if (multimesh.mesh.empty()) {
        problems_.push_back(
            {entity, std::string(kMultiMeshField), "has no mesh: set mesh to a model file"});
        return;
    }
    const std::optional<render::ShadowCasting> cast =
        casting_for(multimesh.cast_shadow, multimesh.layers, cull_mask);
    if (!cast) {
        return;
    }
    const std::size_t count =
        multimesh.visible_instance_count < 0
            ? multimesh.instances.size()
            : std::min(multimesh.instances.size(),
                       static_cast<std::size_t>(multimesh.visible_instance_count));
    if (count == 0) {
        return;
    }
    if (std::string problem = mesh_path_problem(world, entity, multimesh.mesh); !problem.empty()) {
        problems_.push_back({entity, std::string(kMultiMeshField), std::move(problem)});
        return;
    }
    if (!models_) {
        problems_.push_back({entity, std::string(kMultiMeshField), "models can't load here"});
        return;
    }
    auto source = models_(multimesh.mesh);
    if (!source) {
        problems_.push_back({entity, std::string(kMultiMeshField), source.error().message});
        return;
    }
    const Model& model = *source.value().model;
    world::Model3D instance;
    instance.mesh = multimesh.mesh;
    instance.layers = multimesh.layers;
    instance.cast_shadow = multimesh.cast_shadow;
    instance.lighting_mode = "disabled";
    instance.lod_bias = multimesh.lod_bias;
    render::ShadowCasting casting = *cast;
    bool shadows_disabled = false;
    const std::size_t problems_before = problems_.size();
    const std::optional<render::Material3D> override =
        override_material(world, entity, instance, shadows_disabled);
    if (problems_.size() > problems_before) {
        retarget_problems(problems_, problems_before, kMultiMeshField);
    }
    if (shadows_disabled && casting == render::ShadowCasting::On) {
        casting = render::ShadowCasting::Off;
    }
    std::vector<std::optional<render::Material3D>> materials(model.materials.size());
    const std::string prefix =
        "model:" + multimesh.mesh + "@" + std::to_string(source.value().version) + "#";

    PoseKey now{.clips = clips(world, entity), .skeleton = std::nullopt};
    if (const auto* skeleton = world.ecs().try_get<const world::Skeleton3D>(entity);
        skeleton != nullptr) {
        now.skeleton = *skeleton;
    }
    std::vector<world::Affine3D> globals;
    const bool modified = has_modifiers(world, entity);
    const ModelLoader load =
        [this](const std::string& path) -> Result<std::shared_ptr<const Model>> {
        auto loaded = models_(path);
        if (!loaded) {
            return loaded.error();
        }
        return loaded.value().model;
    };
    std::map<std::string, float> shape_weights;
    if (std::ranges::any_of(model.meshes,
                            [](const ModelMesh& mesh) { return !mesh.blend_shapes.empty(); })) {
        shape_weights = blend_shape_weights(model, now.clips, instance.blend_shapes, load);
        if (const auto was = before_poses_.find(entity);
            interpolation < 1.0F && was != before_poses_.end() && !(was->second == now)) {
            const std::map<std::string, float> before =
                blend_shape_weights(model, was->second.clips, instance.blend_shapes, load);
            for (auto& [name, weight] : shape_weights) {
                if (const auto found = before.find(name); found != before.end()) {
                    weight = found->second + ((weight - found->second) * interpolation);
                }
            }
        }
    }
    if (!model.nodes.empty() &&
        (!model.skins.empty() || !now.clips.empty() || now.skeleton || modified)) {
        const auto skeleton_of = [](const std::optional<world::Skeleton3D>& skeleton) {
            return skeleton.has_value() ? &skeleton.value() : nullptr;
        };
        std::vector<NodePose> pose = pose_of(model, now.clips, skeleton_of(now.skeleton), load);
        if (const auto was = before_poses_.find(entity);
            interpolation < 1.0F && was != before_poses_.end() && !(was->second == now)) {
            const std::vector<NodePose> before =
                pose_of(model, was->second.clips, skeleton_of(was->second.skeleton), load);
            pose = blend_poses(before, pose, interpolation);
        }
        if (modified) {
            apply_modifiers(world, entity, model, place, global, pose);
        }
        globals = node_globals(model, pose);
    }
    const std::string skin_prefix =
        "skin:" + std::to_string(entt::to_integral(entity)) + ":" + prefix;
    std::shared_ptr<const SoftBodyPose> cloth;
    if (world.ecs().all_of<world::Cloth3D>(entity)) {
        cloth = soft_body_pose(world, entity);
    }
    std::shared_ptr<const FleshPose> flesh;
    if (world.ecs().all_of<world::Flesh3D>(entity)) {
        flesh = flesh_pose(world, entity);
    }
    std::vector<world::Affine3D> instance_places;
    instance_places.reserve(count);
    for (std::size_t k = 0; k < count; ++k) {
        const world::MultiMeshInstance& each = multimesh.instances[k];
        world::Transform3D local;
        local.position = each.position;
        local.rotation = each.rotation;
        local.scale = each.scale;
        instance_places.push_back(place * world::affine(local));
    }
    for (std::size_t p = 0; p < model.parts.size(); ++p) {
        const ModelPart& part = model.parts[p];
        const bool posed = !globals.empty() && part.node_index >= 0 &&
                           static_cast<std::size_t>(part.node_index) < globals.size();
        const world::Affine3D part_offset =
            posed ? globals[static_cast<std::size_t>(part.node_index)] : part.transform;
        std::vector<world::Affine3D> joints;
        if (!globals.empty() && part.skin >= 0) {
            joints = joint_transforms(model.skins[static_cast<std::size_t>(part.skin)], globals);
        }
        const ModelMesh& mesh = model.meshes[part.mesh];
        for (std::size_t i = 0; i < mesh.surfaces.size(); ++i) {
            const ModelSurface& surface = mesh.surfaces[i];
            const bool skinned = !joints.empty() && !surface.weights.empty();
            std::vector<float> surface_weights;
            if (!surface.blend_shapes.empty()) {
                surface_weights = mesh_weights(mesh, shape_weights);
            }
            const bool morphed = any_blend(surface_weights);
            std::size_t moved = 0;
            while (cloth != nullptr && moved < cloth->surfaces.size() &&
                   (cloth->surfaces[moved].part != p || cloth->surfaces[moved].surface != i)) {
                ++moved;
            }
            const bool simulated = cloth != nullptr && moved < cloth->surfaces.size();
            const bool deformed = skinned || morphed || simulated;
            const std::string mesh_key =
                prefix + std::to_string(part.mesh) + "/" + std::to_string(i);
            const std::string deformed_key =
                skin_prefix + std::to_string(p) + "/" + std::to_string(i) + (simulated ? "c" : "");
            Result<render::MeshId> made = render::MeshId::None;
            if (simulated) {
                made = cloth_mesh(deformed_key, surface, cloth, moved);
            } else if (deformed) {
                std::size_t fleshed = 0;
                while (
                    flesh != nullptr && skinned && fleshed < flesh->surfaces.size() &&
                    (flesh->surfaces[fleshed].part != p || flesh->surfaces[fleshed].surface != i)) {
                    ++fleshed;
                }
                const bool moved_by_flesh =
                    flesh != nullptr && skinned && fleshed < flesh->surfaces.size();
                made = skinned_mesh(deformed_key, surface,
                                    skinned ? joints : std::vector<world::Affine3D>{},
                                    morphed ? surface_weights : std::vector<float>{},
                                    moved_by_flesh ? flesh : nullptr, fleshed,
                                    std::clamp(interpolation, 0.0F, 1.0F));
            } else {
                made = kept_mesh(mesh_key, surface.vertices, surface.indices, surface.lods);
            }
            if (!made) {
                problems_.push_back({entity, std::string(kMultiMeshField), made.error().message});
                return;
            }
            if (made.value() == render::MeshId::None) {
                continue;
            }
            Draw draw;
            draw.key = {entity, DrawKind::MultiMesh, static_cast<std::uint32_t>(p),
                        static_cast<std::uint32_t>(i), 0};
            draw.mesh = made.value();
            draw.entity = entity;
            draw.multi = true;
            draw.transforms.reserve(count);
            for (const world::Affine3D& inst_place : instance_places) {
                draw.transforms.push_back(
                    (skinned || simulated ? inst_place : (inst_place * part_offset)).matrix());
            }
            draw.transform = draw.transforms.front();
            if (deformed) {
                const Skinned& kept = skinned_.at(deformed_key);
                draw.lods = &kept.lods;
                draw.box = kept.box;
            } else {
                const Shared& kept = shared_.at(mesh_key);
                draw.lods = &kept.lods;
                draw.box = kept.box;
            }
            draw.lod_bias = multimesh.lod_bias;
            if (override) {
                draw.material = *override;
            } else if (surface.material >= 0) {
                const auto index = static_cast<std::size_t>(surface.material);
                std::optional<render::Material3D>& made_material = materials[index];
                if (!made_material) {
                    const std::size_t mat_problems = problems_.size();
                    const ModelMaterial& from = model.materials[index];
                    render::Material3D out = material(from.standard, textures_, problems_, entity,
                                                      static_cast<std::uint8_t>(max_anisotropy_));
                    fill_model_textures(
                        out, from, [&](int image, bool srgb, render::MipMode mip_mode) {
                            return model_texture(multimesh.mesh, source.value(), image,
                                                 from.standard, entity,
                                                 std::string(kMultiMeshField), srgb, mip_mode);
                        });
                    if (problems_.size() > mat_problems) {
                        retarget_problems(problems_, mat_problems, kMultiMeshField);
                    }
                    made_material = out;
                }
                draw.material = *made_material;
                apply_eye_shape_weights(model.materials[index].name, shape_weights, draw.material);
            }
            draw.layers = multimesh.layers;
            draw.shadows = casting;
            draws_.push_back(std::move(draw));
        }
    }
}

void Renderer::add_spline_mesh(const world::World& world, entt::entity entity,
                               const std::function<world::Affine3D(entt::entity)>& global,
                               std::uint32_t cull_mask) {
    const auto& spline = world.ecs().get<const world::SplineMesh3D>(entity);
    const std::optional<render::ShadowCasting> cast =
        casting_for(spline.cast_shadow, spline.layers, cull_mask);
    if (!cast) {
        return;
    }
    const render::ShadowCasting casting = *cast;
    const std::string field = "/components/SplineMesh3D/mesh";
    if (spline.mesh.empty()) {
        problems_.push_back({entity, field, "has no mesh: set mesh to a model file"});
        return;
    }
    if (std::string problem = mesh_path_problem(world, entity, spline.mesh); !problem.empty()) {
        problems_.push_back({entity, field, std::move(problem)});
        return;
    }
    const entt::entity path = spline_mesh_path(world, entity);
    if (path == entt::null) {
        problems_.push_back({entity, "/components/SplineMesh3D/path",
                             spline.path != entt::null
                                 ? "names an entity with no Spline3D"
                                 : "has no path: it has no Spline3D, nor its parent"});
        return;
    }
    if (!models_) {
        problems_.push_back({entity, field, "models can't load here"});
        return;
    }
    auto source = models_(spline.mesh);
    if (!source) {
        problems_.push_back({entity, field, source.error().message});
        return;
    }
    const std::string from =
        spline.mesh + "@" + std::to_string(source.value().version) + "|" +
        json::write(world::to_json(world, world.ecs().get<const world::Spline3D>(path)),
                    json::Style::Compact) +
        "|" + json::write(world::to_json(world, spline), json::Style::Compact);
    Bent& kept = bent_[entity];
    if (kept.mesh == nullptr || kept.from != from) {
        const std::shared_ptr<const world::Curve3D> curve = world::curve_3d(world, path);
        if (curve == nullptr) {
            problems_.push_back({entity, "/components/SplineMesh3D/path", "has no curve"});
            return;
        }
        auto bent = bend_mesh(source.value().model, spline.mesh, *curve, spline, entity);
        if (!bent) {
            bent_.erase(entity);
            problems_.push_back({entity, "/components/SplineMesh3D", bent.error().message});
            return;
        }
        kept = {.from = from,
                .mesh = std::make_shared<const BentMesh>(std::move(bent).value()),
                .version = ++bent_version_};
    }
    kept.used = frame_;
    const auto* standard = world.ecs().try_get<const world::Surface3D>(entity);
    const std::array<float, 16> transform = global(path).matrix();
    const std::string prefix = "spline:" + std::to_string(kept.version) + "/";
    for (std::size_t i = 0; i < kept.mesh->surfaces.size(); ++i) {
        const MeshSurface& surface = kept.mesh->surfaces[i];
        auto made = kept_mesh(prefix + std::to_string(i), surface.vertices, surface.indices);
        if (!made) {
            problems_.push_back({entity, field, made.error().message});
            continue;
        }
        Draw draw;
        draw.key = {entity, DrawKind::Spline, 0, static_cast<std::uint32_t>(i), 0};
        draw.mesh = made.value();
        draw.transform = transform;
        draw.entity = entity;
        draw.material = standard != nullptr ? material(*standard, textures_, problems_, entity,
                                                       static_cast<std::uint8_t>(max_anisotropy_))
                                            : surface_material(surface.material, entity, field);
        draw.layers = spline.layers;
        draw.shadows = casting;
        draws_.push_back(draw);
    }
}

void Renderer::add_gridmap(const world::World& world, entt::entity entity,
                           const world::Affine3D& place, std::uint32_t cull_mask) {
    constexpr std::uint32_t kLayers = 1;
    const std::shared_ptr<const GridMesh> mesh = grid_mesh(world, entity);
    problems_.insert(problems_.end(), mesh->problems.begin(), mesh->problems.end());
    const std::array<float, 16> transform = place.matrix();
    for (std::size_t oct = 0; oct < mesh->octants.size(); ++oct) {
        const std::shared_ptr<const GridOctant>& octant = mesh->octants[oct];
        const std::string prefix = "grid:" + std::to_string(octant->version) + "/";
        for (std::size_t i = 0; i < octant->surfaces.size(); ++i) {
            const GridSurface& surface = octant->surfaces[i];
            const std::optional<render::ShadowCasting> cast =
                casting_for(surface.cast_shadow, kLayers, cull_mask);
            if (!cast) {
                continue;
            }
            const render::ShadowCasting casting = *cast;
            auto made =
                kept_mesh(prefix + std::to_string(i), surface.mesh.vertices, surface.mesh.indices);
            if (!made) {
                problems_.push_back({entity, "/components/BlockMap3D", made.error().message});
                continue;
            }
            Draw draw;
            draw.key = {entity, DrawKind::GridMap, static_cast<std::uint32_t>(oct),
                        static_cast<std::uint32_t>(i), 0};
            draw.mesh = made.value();
            draw.entity = entity;
            draw.transform = transform;
            draw.material =
                surface_material(surface.mesh.material, entity, "/components/BlockMap3D/blocks");
            draw.layers = kLayers;
            draw.shadows = casting;
            draws_.push_back(draw);
        }
    }
}

void Renderer::add_foliage(const world::World& world, entt::entity entity,
                           const world::Affine3D& place,
                           const std::function<world::Affine3D(entt::entity)>& global,
                           const world::Affine3D& camera, std::uint32_t cull_mask,
                           float interpolation) {
    const auto& foliage = world.ecs().get<const world::Foliage3D>(entity);
    const world::Tree3D tree(world);
    const world::WindField wind(world, tree);
    for (std::size_t g = 0; g < foliage.groups.size(); ++g) {
        const world::FoliageGroup3D& group = foliage.groups[g];
        const std::string field = "/components/Foliage3D/groups/" + std::to_string(g) + "/type";
        std::string problem;
        const auto type = procedural::foliage_type(world, group.type, &problem);
        if (type == nullptr) {
            problems_.push_back({entity, field, problem});
            continue;
        }
        if (type->space != "3d") {
            problems_.push_back({entity, field, "is a 2D type: a Foliage3D draws 3D ones"});
            continue;
        }
        const std::optional<render::ShadowCasting> cast =
            casting_for(type->cast_shadow, foliage.layers, cull_mask);
        if (!cast) {
            continue;
        }
        const render::ShadowCasting casting = *cast;
        world::Model3D instance;
        instance.mesh = type->mesh;
        instance.layers = foliage.layers;
        instance.cast_shadow = type->cast_shadow;
        instance.lighting_mode = "disabled";
        std::optional<Bounds> impostor_box;
        if (!type->impostor.empty() && type->impostor_distance > 0.0F && models_) {
            if (auto source = models_(type->mesh)) {
                impostor_box = bounds(*source.value().model);
            }
        }
        const std::size_t count = procedural::foliage_count(group);
        for (std::size_t i = 0; i < count; ++i) {
            const procedural::FoliagePlace3D each = procedural::foliage_place(group, i);
            world::Transform3D local;
            local.position = each.position;
            local.rotation = each.rotation;
            local.scale = {each.scale, each.scale, each.scale};
            const world::Affine3D placed = place * world::affine(local);
            const Vec3 base = placed.origin;
            const Vec3 to_camera = camera.origin - base;
            const float distance =
                std::sqrt((to_camera.x * to_camera.x) + (to_camera.y * to_camera.y) +
                          (to_camera.z * to_camera.z));
            float fade = 1.0F;
            if (type->cull_distance.y > 0.0F) {
                if (distance >= type->cull_distance.y) {
                    continue;
                }
                if (distance > type->cull_distance.x &&
                    type->cull_distance.y > type->cull_distance.x) {
                    fade = (type->cull_distance.y - distance) /
                           (type->cull_distance.y - type->cull_distance.x);
                }
            }
            const bool far = type->impostor_distance > 0.0F && distance >= type->impostor_distance;
            const std::size_t before = draws_.size();
            const std::size_t problems_before = problems_.size();
            if (far && impostor_box) {
                add_impostor(entity, *type, *impostor_box, placed, camera, foliage.layers, casting);
            } else {
                const Vec2 lean = procedural::foliage_lean_3d(
                    world, entity, g, i, *type, base + render_origin_,
                    wind.at(base + render_origin_, world::wind_time(world)));
                world::Affine3D bend;
                const float amount = std::sqrt((lean.x * lean.x) + (lean.y * lean.y));
                if (amount > 1e-5F) {
                    const Vec2f turn = cos_sin(amount);
                    bend.y = {lean.x / amount * turn.y, turn.x, lean.y / amount * turn.y};
                    bend.origin = base - bend.basis(base);
                }
                instance.lod_bias = far ? 0.001F : foliage.lod_bias;
                add_model(world, entity, instance, bend * placed, global, casting, interpolation);
            }
            if (problems_.size() > problems_before) {
                retarget_problems(problems_, problems_before, field);
                break;
            }
            for (std::size_t d = before; d < draws_.size(); ++d) {
                draws_[d].key = {entity, DrawKind::Foliage, static_cast<std::uint32_t>(g),
                                 static_cast<std::uint32_t>(i),
                                 static_cast<std::uint32_t>(d - before)};
                if (fade < 1.0F) {
                    draws_[d].material.transparency = render::Transparency::AlphaHash;
                    draws_[d].material.albedo[3] *= fade;
                }
            }
        }
    }
}

void Renderer::add_impostor(entt::entity entity, const world::FoliageType& type, const Bounds& box,
                            const world::Affine3D& placed, const world::Affine3D& camera,
                            std::uint32_t layers, render::ShadowCasting casting) {
    static const std::vector<render::Vertex3D> kQuad = [] {
        std::vector<render::Vertex3D> out(4);
        const std::array<std::array<float, 2>, 4> corners{
            {{-0.5F, 0.0F}, {0.5F, 0.0F}, {0.5F, 1.0F}, {-0.5F, 1.0F}}};
        for (std::size_t i = 0; i < 4; ++i) {
            out[i].position = {corners[i][0], corners[i][1], 0.0F};
            out[i].normal = {0.0F, 0.0F, 1.0F};
            out[i].tangent = {1.0F, 0.0F, 0.0F, 1.0F};
            out[i].uv = {corners[i][0] + 0.5F, 1.0F - corners[i][1]};
        }
        return out;
    }();
    static const std::vector<std::uint32_t> kIndices{0, 2, 1, 0, 3, 2};
    auto made = kept_mesh("foliage:impostor", kQuad, kIndices);
    if (!made) {
        problems_.push_back({entity, "/components/Foliage3D", made.error().message});
        return;
    }
    const float scale = std::sqrt((placed.y.x * placed.y.x) + (placed.y.y * placed.y.y) +
                                  (placed.y.z * placed.y.z));
    const float width = std::max(box.max.x - box.min.x, box.max.z - box.min.z) * scale;
    const float height = (box.max.y - std::min<real_t>(box.min.y, 0.0F)) * scale;
    Vec3 facing = camera.origin - placed.origin;
    facing.y = 0.0F;
    const float length = std::sqrt((facing.x * facing.x) + (facing.z * facing.z));
    facing =
        length > 1e-5F ? Vec3{facing.x / length, 0.0F, facing.z / length} : Vec3{0.0F, 0.0F, 1.0F};
    world::Affine3D quad;
    quad.x = Vec3{facing.z, 0.0F, -facing.x} * width;
    quad.y = Vec3{0.0F, height, 0.0F};
    quad.z = facing;
    quad.origin = placed.origin;
    world::Surface3D standard;
    standard.albedo_texture = type.impostor;
    standard.transparency = "alpha_scissor";
    standard.cull_mode = "disabled";
    Draw draw;
    draw.key = {entity, DrawKind::Impostor, 0, 0, 0};
    draw.mesh = made.value();
    draw.transform = quad.matrix();
    draw.entity = entity;
    draw.material = material(standard, textures_, problems_, entity,
                             static_cast<std::uint8_t>(max_anisotropy_));
    draw.layers = layers;
    draw.shadows = casting;
    draws_.push_back(draw);
}

bool Renderer::particle_pieces(const world::World& world, entt::entity entity,
                               const std::string& path, std::string_view field,
                               std::vector<ParticlePiece>& pieces,
                               std::shared_ptr<const Model>& model, std::string_view no_mesh) {
    const auto* standard = world.ecs().try_get<const world::Surface3D>(entity);
    if (!path.empty()) {
        if (std::string problem = mesh_path_problem(world, entity, path); !problem.empty()) {
            problems_.push_back({entity, std::string(field), std::move(problem)});
            return false;
        }
        if (!models_) {
            problems_.push_back({entity, std::string(field), "models can't load here"});
            return false;
        }
        auto source = models_(path);
        if (!source) {
            problems_.push_back({entity, std::string(field), source.error().message});
            return false;
        }
        model = source.value().model;
        for (const ModelPart& part : model->parts) {
            for (const ModelSurface& surface : model->meshes[part.mesh].surfaces) {
                ParticlePiece piece;
                piece.surface = &surface;
                piece.place = part.transform;
                if (standard != nullptr) {
                    piece.material.standard = *standard;
                } else {
                    piece.material = {.standard = std::nullopt,
                                      .model_path = path,
                                      .model = model,
                                      .model_material = surface.material,
                                      .entity = entity};
                }
                pieces.push_back(std::move(piece));
            }
        }
    } else {
        auto primitive = primitive_of(world, entity);
        if (!primitive) {
            problems_.push_back({entity, "/components", primitive.error().message});
            return false;
        }
        const auto& found = primitive.value();
        if (!found) {
            problems_.push_back({entity, std::string(field), std::string(no_mesh)});
            return false;
        }
        const Primitive& shape = *found;
        if (auto checked = check_primitive(shape); !checked) {
            problems_.push_back({entity,
                                 "/components/" + std::string(kPrimitiveNames[shape.index()]),
                                 checked.error().message});
            return false;
        }
        const std::string key =
            std::string(kPrimitiveNames[shape.index()]) +
            std::visit(
                [&](const auto& mesh) {
                    return json::write(world::to_json(world, mesh), json::Style::Compact);
                },
                shape);
        auto kept = particle_shapes_.find(key);
        if (kept == particle_shapes_.end()) {
            auto made = make_mesh(shape);
            if (!made) {
                problems_.push_back({entity,
                                     "/components/" + std::string(kPrimitiveNames[shape.index()]),
                                     made.error().message});
                return false;
            }
            kept = particle_shapes_.emplace(key, std::pair{std::move(made.value()), frame_}).first;
        }
        kept->second.second = frame_;
        ParticlePiece piece;
        piece.mesh = &kept->second.first;
        if (standard != nullptr) {
            piece.material.standard = *standard;
        }
        pieces.push_back(std::move(piece));
    }

    return true;
}

void Renderer::add_particles(const world::World& world, entt::entity entity,
                             const world::Affine3D& place, const world::Affine3D& camera,
                             std::uint32_t cull_mask, float interpolation) {
    const auto& emitter = world.ecs().get<const world::Emitter3D>(entity);
    const std::optional<render::ShadowCasting> cast =
        casting_for(emitter.cast_shadow, emitter.layers, cull_mask);
    if (!cast) {
        return;
    }
    const render::ShadowCasting casting = *cast;
    constexpr std::string_view kField = "/components/Emitter3D/mesh";
    std::vector<ParticlePiece> pieces;
    std::shared_ptr<const Model> model;
    if (!particle_pieces(world, entity, emitter.mesh, kField, pieces, model, kNoParticleMesh)) {
        return;
    }
    std::vector<Particle3D> particles = particles_3d(world, entity);
    const std::size_t amount = static_cast<std::size_t>(std::clamp(emitter.amount, 1, 65536));
    if (emitter.draw_order == "view_depth") {
        Vec3 z = camera.z;
        if (emitter.local_space) {
            z = place.inverse().basis(z);
        }
        sort_by_depth(particles, normalized(z));
    }
    const std::string prefix = "particles:" + std::to_string(entt::to_integral(entity)) + "/";
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        const ParticlePiece& piece = pieces[i];
        const std::vector<render::Vertex3D>& vertices =
            piece.mesh != nullptr ? piece.mesh->vertices : piece.surface->vertices;
        const std::vector<std::uint32_t>& indices =
            piece.mesh != nullptr ? piece.mesh->indices : piece.surface->indices;
        if (vertices.empty()) {
            continue;
        }
        if (vertices.size() * amount > render::kMaxMeshVertices ||
            (indices.empty() ? vertices.size() : indices.size()) * amount >
                render::kMaxMeshIndices) {
            problems_.push_back(
                {entity, "/components/Emitter3D/amount",
                 "its mesh has too many corners to draw " + std::to_string(amount) + " of them"});
            continue;
        }
        render::Material3D made = surface_material(piece.material, entity, std::string(kField));
        const world::Surface3D* look =
            piece.material.standard ? &*piece.material.standard : nullptr;
        if (look == nullptr && model != nullptr && piece.surface->material >= 0) {
            look = &model->materials[static_cast<std::size_t>(piece.surface->material)].standard;
        }
        const Billboard mode =
            look != nullptr ? billboard_of(look->billboard) : Billboard::Disabled;
        const bool keep_scale = look != nullptr && look->billboard_keep_scale;
        const std::array<float, 2> uv_scale = made.uv1_scale;
        const std::array<float, 2> uv_offset = made.uv1_offset;
        made.uv1_scale = {1.0F, 1.0F};
        made.uv1_offset = {0.0F, 0.0F};

        particle_vertices_.assign(vertices.size() * amount, render::Vertex3D{});
        std::size_t at = 0;
        for (const Particle3D& p : particles) {
            if (at + vertices.size() > particle_vertices_.size()) {
                break;
            }
            world::Affine3D model_place = p.transform;
            model_place.origin =
                p.previous + scaled(p.transform.origin - p.previous, interpolation);
            if (emitter.local_space) {
                model_place = place * model_place;
            } else {
                model_place.origin = model_place.origin - render_origin_;
            }
            const world::Affine3D placed =
                billboard(model_place * piece.place, camera, mode, keep_scale, p.angle);
            const world::Affine3D inverse = placed.inverse();
            const auto normal_of = [&](Vec3 n) {
                return mode != Billboard::Disabled
                           ? normalized(placed.basis(n))
                           : normalized(
                                 Vec3{dot(inverse.x, n), dot(inverse.y, n), dot(inverse.z, n)});
            };
            const std::array<float, 4> tint{
                std::clamp(p.color.x, 0.0F, 1.0F), std::clamp(p.color.y, 0.0F, 1.0F),
                std::clamp(p.color.z, 0.0F, 1.0F), std::clamp(p.color.w, 0.0F, 1.0F)};
            for (const render::Vertex3D& from : vertices) {
                render::Vertex3D& out = particle_vertices_[at++];
                out = from;
                const Vec3 position =
                    placed.apply({from.position[0], from.position[1], from.position[2]});
                out.position = {static_cast<float>(position.x), static_cast<float>(position.y),
                                static_cast<float>(position.z)};
                const Vec3 normal = normal_of({from.normal[0], from.normal[1], from.normal[2]});
                out.normal = {static_cast<float>(normal.x), static_cast<float>(normal.y),
                              static_cast<float>(normal.z)};
                const Vec3 tangent =
                    normalized(placed.basis({from.tangent[0], from.tangent[1], from.tangent[2]}));
                out.tangent = {static_cast<float>(tangent.x), static_cast<float>(tangent.y),
                               static_cast<float>(tangent.z), from.tangent[3]};
                Vec2 uv{(from.uv[0] * uv_scale[0]) + uv_offset[0],
                        (from.uv[1] * uv_scale[1]) + uv_offset[1]};
                if (mode == Billboard::Particles) {
                    uv =
                        particle_frame_uv(uv, p.frame, look->particles_anim_h_frames,
                                          look->particles_anim_v_frames, look->particles_anim_loop);
                }
                out.uv = {static_cast<float>(uv.x), static_cast<float>(uv.y)};
                for (std::size_t c = 0; c < 4; ++c) {
                    out.rgba.at(c) = static_cast<std::uint8_t>(
                        std::lround(static_cast<float>(from.rgba.at(c)) * tint.at(c)));
                }
            }
        }
        const Bounds box = bounds_of(std::span(particle_vertices_).first(at));
        const std::string key = prefix + std::to_string(i);
        ParticleMesh& kept = particle_meshes_[key];
        kept.used = frame_;
        if (kept.id != render::MeshId::None && kept.vertices != particle_vertices_.size()) {
            device_->destroy_mesh(kept.id);
            kept.id = render::MeshId::None;
        }
        if (kept.id == render::MeshId::None) {
            const std::vector<std::uint32_t> all =
                repeated_indices(vertices.size(), indices, amount);
            auto created = device_->create_mesh(particle_vertices_, all);
            if (!created) {
                problems_.push_back({entity, std::string(kField), created.error().message});
                particle_meshes_.erase(key);
                continue;
            }
            kept.id = created.value();
            kept.vertices = particle_vertices_.size();
        } else if (auto updated = device_->update_mesh(kept.id, particle_vertices_); !updated) {
            problems_.push_back({entity, std::string(kField), updated.error().message});
            continue;
        }
        if (particles.empty()) {
            continue;
        }
        Draw draw;
        draw.key = {entity, DrawKind::Particle, 0, 0, 0};
        draw.mesh = kept.id;
        draw.entity = entity;
        draw.transform = world::Affine3D{}.matrix();
        draw.material = made;
        draw.layers = emitter.layers;
        draw.shadows = casting;
        draw.box = box;
        draws_.push_back(draw);
    }
}

namespace {

world::Affine3D mixed(const world::Affine3D& a, const world::Affine3D& b, float t) {
    world::Affine3D out;
    out.x = a.x + ((b.x - a.x) * t);
    out.y = a.y + ((b.y - a.y) * t);
    out.z = a.z + ((b.z - a.z) * t);
    out.origin = a.origin + ((b.origin - a.origin) * t);
    return out;
}

constexpr std::string_view kHairShells = "made:hair/shells";

void ensure_disc_texture(const world::World& world) {
    if (asset::Assets* assets = asset::assets_of(world.ecs());
        assets != nullptr && !assets->load<render::Image>(kFluidDisc)) {
        render::Image image = fluid_disc_image();
        const std::size_t bytes = image.pixels.size();
        (void)assets->put(kFluidDisc, std::move(image), bytes);
    }
}

Vec3f unit_vector(Vec3f v) {
    const float n = std::sqrt((v.x * v.x) + (v.y * v.y) + (v.z * v.z));
    return n > 1e-9F ? v * (1.0F / n) : v;
}

}

void Renderer::hair_mesh(const std::string& key, entt::entity entity,
                         std::span<const render::Vertex3D> vertices,
                         std::span<const std::uint32_t> indices, const render::Material3D& material,
                         std::uint32_t layers, render::ShadowCasting casting,
                         std::string_view where) {
    if (vertices.empty() || indices.empty()) {
        return;
    }
    if (vertices.size() > render::kMaxMeshVertices || indices.size() > render::kMaxMeshIndices) {
        problems_.push_back({entity, std::string(where),
                             where.starts_with("/components/Hair3D")
                                 ? "the groom makes too many corners to draw; lower its density, "
                                   "max_strands, segments or shell_count"
                                 : "too many corners to draw"});
        return;
    }
    ParticleMesh& kept = particle_meshes_[key];
    kept.used = frame_;
    if (kept.id != render::MeshId::None && kept.vertices != vertices.size()) {
        device_->destroy_mesh(kept.id);
        kept.id = render::MeshId::None;
    }
    if (kept.id == render::MeshId::None) {
        auto created = device_->create_mesh(vertices, indices);
        if (!created) {
            problems_.push_back({entity, std::string(where), created.error().message});
            particle_meshes_.erase(key);
            return;
        }
        kept.id = created.value();
        kept.vertices = vertices.size();
    } else if (auto updated = device_->update_mesh(kept.id, vertices); !updated) {
        problems_.push_back({entity, std::string(where), updated.error().message});
        return;
    }
    Draw draw;
    draw.key = {entity, DrawKind::Hair, 0, 0, 0};
    draw.mesh = kept.id;
    draw.entity = entity;
    draw.transform = world::Affine3D{}.matrix();
    draw.material = material;
    draw.layers = layers;
    draw.shadows = casting;
    draw.box = bounds_of(vertices);
    draws_.push_back(draw);
}

void Renderer::add_hair(const world::World& world, const world::Tree3D& tree, entt::entity entity,
                        std::uint32_t cull_mask, float interpolation) {
    const auto& hair = world.ecs().get<const world::Hair3D>(entity);
    if (!hair.visible) {
        return;
    }
    const auto* instance = world.ecs().try_get<const world::Model3D>(entity);
    const std::uint32_t layers = instance != nullptr ? instance->layers : 1U;
    const std::optional<render::ShadowCasting> cast =
        casting_for(hair.cast_shadow, layers, cull_mask);
    if (!cast) {
        return;
    }
    const render::ShadowCasting casting = *cast;
    auto grown = hair_growth(world, entity);
    if (!grown) {
        return;
    }
    const HairGrowth3D& growth = *grown.value();
    const world::Groom& groom = *growth.groom;
    std::vector<world::Affine3D> frames;
    std::vector<Vec3> guides;
    const world::HairStrands* simulated = world::hair_strands_3d(world, entity);
    if (simulated != nullptr && simulated->points == growth.points &&
        simulated->current.size() == growth.rest.size() &&
        simulated->previous.size() == growth.rest.size() &&
        simulated->frames.size() == growth.guides.size() &&
        simulated->previous_frames.size() == growth.guides.size()) {
        for (std::size_t g = 0; g < simulated->frames.size(); ++g) {
            frames.push_back(
                mixed(simulated->previous_frames[g], simulated->frames[g], interpolation));
        }
        guides.reserve(simulated->current.size());
        for (std::size_t i = 0; i < simulated->current.size(); ++i) {
            guides.push_back(simulated->previous[i] +
                             ((simulated->current[i] - simulated->previous[i]) * interpolation));
        }
    } else {
        frames = hair_frames(world, tree, entity, growth);
        guides = hair_targets(growth, frames);
    }
    for (world::Affine3D& frame : frames) {
        frame.origin = frame.origin - render_origin_;
    }
    for (Vec3& point : guides) {
        point = point - render_origin_;
    }
    world::Surface3D look;
    look.vertex_color_use_as_albedo = true;
    look.roughness = groom.roughness;
    look.metallic_specular = groom.specular;
    look.anisotropy_enabled = groom.anisotropy != 0.0F;
    look.anisotropy = groom.anisotropy;
    look.cull_mode = "disabled";
    const std::string prefix = "hair:" + std::to_string(entt::to_integral(entity)) + "/" +
                               std::to_string(std::hash<std::string>{}(growth.key)) + "/";
    if (groom.render != "shells") {
        if (groom.render == "cards" && !groom.texture.empty()) {
            look.albedo_texture = groom.texture;
            look.transparency = "alpha_scissor";
        }
        const render::Material3D made = material(look, textures_, problems_, entity,
                                                 static_cast<std::uint8_t>(max_anisotropy_));
        std::vector<render::Vertex3D> vertices;
        std::vector<std::uint32_t> indices;
        hair_ribbons(growth, guides, frames, camera_place_.origin, vertices, indices);
        hair_mesh(prefix + "0", entity, vertices, indices, made, layers, casting);
        return;
    }
    if (asset::Assets* assets = asset::assets_of(world.ecs());
        assets != nullptr && !assets->load<render::Image>(kHairShells)) {
        render::Image image = hair_shell_image();
        const std::size_t bytes = image.pixels.size();
        (void)assets->put(kHairShells, std::move(image), bytes);
    }
    const std::vector<Vec3> targets = hair_targets(growth, frames);
    std::vector<Vec3> positions;
    std::vector<Vec3> normals;
    hair_skin(world, tree, entity, growth, positions, normals);
    for (Vec3& point : positions) {
        point = point - render_origin_;
    }
    look.albedo_texture = std::string(kHairShells);
    look.filter = "linear";
    look.transparency = "alpha_scissor";
    const int count = std::clamp(groom.shell_count, 1, 64);
    std::vector<render::Vertex3D> vertices;
    for (int layer = 0; layer < count; ++layer) {
        look.alpha_scissor_threshold =
            static_cast<float>(layer + 1) / static_cast<float>(count + 1);
        const render::Material3D made = material(look, textures_, problems_, entity,
                                                 static_cast<std::uint8_t>(max_anisotropy_));
        hair_shell(growth, positions, normals, guides, targets, layer, vertices);
        hair_mesh(prefix + std::to_string(layer), entity, vertices, growth.section->indices, made,
                  layers, casting);
    }
}

void Renderer::add_fluid(const world::World& world, entt::entity entity, std::uint32_t cull_mask,
                         const render::Scene3D& scene) {
    const auto& fluid = world.ecs().get<const world::Fluid3D>(entity);
    if (!fluid.visible || (fluid.layers & cull_mask) == 0) {
        return;
    }
    const world::FluidParticles* particles = world::fluid_particles(world, entity);
    if (particles == nullptr || particles->size() == 0) {
        return;
    }
    auto loaded = world::load_fluid(world, fluid.recipe, fluid.overrides);
    if (!loaded) {
        return;
    }
    const world::FluidRecipe& recipe = *loaded.value();
    ensure_disc_texture(world);
    const Vec3f right = to_float(camera_place_.x);
    const Vec3f up = to_float(camera_place_.y);
    const Vec3f shift = to_float(Vec3{} - render_origin_);
    const std::string key = "fluid:" + std::to_string(entt::to_integral(entity));
    std::vector<render::Vertex3D> vertices;
    std::vector<std::uint32_t> indices;
    if (!recipe.gas && recipe.surface) {
        fluid_surface(recipe, *particles,
                      FluidEye{.eye = camera_place_, .projection = scene.projection}, shift,
                      vertices, indices);
        world::Surface3D look;
        look.vertex_color_use_as_albedo = true;
        look.cull_mode = "disabled";
        look.transparency = "alpha";
        look.roughness = 0.06F;
        look.metallic_specular = 0.8F;
        const render::Material3D made = material(look, textures_, problems_, entity,
                                                 static_cast<std::uint8_t>(max_anisotropy_));
        hair_mesh(key + ":surface", entity, vertices, indices, made, fluid.layers,
                  render::ShadowCasting::Off, "/components/Fluid3D");
        fluid_quads(recipe, *particles, unit_vector(right), unit_vector(up), shift, vertices,
                    indices,
                    [&](std::size_t i) { return world::fluid_is_spray(recipe, *particles, i); });
    } else if (recipe.gas) {
        Vec3f toward;
        float energy = 0.0F;
        for (const render::Light3D& light : scene.lights) {
            if (light.type == render::LightType::Directional && light.energy > 0.0F) {
                toward = {-light.direction[0], -light.direction[1], -light.direction[2]};
                energy = std::min(light.energy, 2.0F);
                break;
            }
        }
        std::vector<float> light = world::fluid_transmittance(recipe, *particles, toward);
        const float ambient = std::clamp(scene.ambient_energy * 0.5F, 0.25F, 0.8F);
        for (float& seen : light) {
            seen = energy > 0.0F ? std::min(ambient + (energy * 0.75F * seen), 1.0F) : 1.0F;
        }
        fluid_quads(recipe, *particles, unit_vector(right), unit_vector(up), shift, vertices,
                    indices, {}, light);
    } else {
        fluid_quads(recipe, *particles, unit_vector(right), unit_vector(up), shift, vertices,
                    indices);
    }
    world::Surface3D look;
    look.vertex_color_use_as_albedo = true;
    look.albedo_texture = std::string(kFluidDisc);
    look.filter = "linear";
    look.cull_mode = "disabled";
    render::ShadowCasting casting = render::ShadowCasting::Off;
    if (recipe.gas) {
        look.transparency = "alpha";
        look.shading = "unshaded";
    } else {
        look.transparency = "alpha_scissor";
        look.alpha_scissor_threshold = 0.5F;
        look.roughness = 0.12F;
        look.metallic_specular = 0.6F;
        casting = casting_of(fluid.cast_shadow);
    }
    const render::Material3D made =
        material(look, textures_, problems_, entity, static_cast<std::uint8_t>(max_anisotropy_));
    hair_mesh(key, entity, vertices, indices, made, fluid.layers, casting, "/components/Fluid3D");
}

void Renderer::add_grains(const world::World& world, entt::entity entity, std::uint32_t cull_mask) {
    const auto& body = world.ecs().get<const world::Grains3D>(entity);
    if (!body.visible || (body.layers & cull_mask) == 0) {
        return;
    }
    const world::Grains* grains = world::grains_of(world, entity);
    if (grains == nullptr || grains->size() == 0) {
        return;
    }
    auto loaded = world::load_grains(world, body.recipe, body.overrides);
    if (!loaded) {
        return;
    }
    ensure_disc_texture(world);
    std::vector<render::Vertex3D> vertices;
    std::vector<std::uint32_t> indices;
    const std::string key = "grains:" + std::to_string(entt::to_integral(entity));
    const world::GrainsRecipe& recipe = *loaded.value();
    if (recipe.surface) {
        grain_surface(recipe, *grains, to_float(Vec3{} - render_origin_), vertices, indices);
        world::Surface3D look;
        look.vertex_color_use_as_albedo = true;
        look.cull_mode = "disabled";
        look.roughness = 0.7F;
        render::Material3D made = material(look, textures_, problems_, entity,
                                           static_cast<std::uint8_t>(max_anisotropy_));
        if (body.shape == "model" && !body.model.empty()) {
            if (auto source = models_(body.model)) {
                for (const ModelMesh& mesh : source.value().model->meshes) {
                    const auto with = std::ranges::find_if(
                        mesh.surfaces, [](const auto& surface) { return surface.material >= 0; });
                    if (with == mesh.surfaces.end()) {
                        continue;
                    }
                    const ModelMaterial& from =
                        source.value().model->materials[static_cast<std::size_t>(with->material)];
                    made.albedo_texture = model_texture(
                        body.model, source.value(), from.albedo_image, from.standard, entity,
                        "/components/Grains3D/model", true, render::MipMode::Srgb);
                    break;
                }
            }
        }
        hair_mesh(key, entity, vertices, indices, made, body.layers, casting_of(body.cast_shadow),
                  "/components/Grains3D");
        return;
    }
    grain_quads(recipe, *grains, unit_vector(to_float(camera_place_.x)),
                unit_vector(to_float(camera_place_.y)), to_float(Vec3{} - render_origin_), vertices,
                indices);
    world::Surface3D look;
    look.vertex_color_use_as_albedo = true;
    look.albedo_texture = std::string(kFluidDisc);
    look.filter = "linear";
    look.cull_mode = "disabled";
    look.transparency = "alpha_scissor";
    look.alpha_scissor_threshold = 0.5F;
    look.roughness = 0.85F;
    look.metallic_specular = 0.3F;
    const render::Material3D made =
        material(look, textures_, problems_, entity, static_cast<std::uint8_t>(max_anisotropy_));
    hair_mesh(key, entity, vertices, indices, made, body.layers, casting_of(body.cast_shadow),
              "/components/Grains3D");
}

void Renderer::add_water(const world::WaterBody& body, std::uint32_t cull_mask, double time) {
    if (!body.visible || (body.layers & cull_mask) == 0 || body.recipe == nullptr) {
        return;
    }
    const world::WaterRecipe& recipe = *body.recipe;
    const Vec3f shift = to_float(Vec3{} - render_origin_);
    std::vector<render::Vertex3D> vertices;
    std::vector<std::uint32_t> indices;
    const auto byte = [](float v) {
        return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0F, 1.0F) * 255.0F));
    };
    const auto corner = [&](Vec3f rest) {
        const world::WaterSample at = world::displace_water(body, rest, time);
        const Vec4 color = world::water_color(recipe, at.depth, at.foam);
        render::Vertex3D v;
        v.position = {at.position.x + shift.x, at.position.y + shift.y, at.position.z + shift.z};
        v.normal = {at.normal.x, at.normal.y, at.normal.z};
        v.uv = {rest.x * 0.1F, rest.z * 0.1F};
        v.rgba = {byte(color.x), byte(color.y), byte(color.z), byte(color.w)};
        vertices.push_back(v);
    };
    int columns = 0;
    int rows = 0;
    if (recipe.kind == world::WaterRecipe::Kind::River) {
        const std::size_t count = body.river.size();
        columns = std::clamp(static_cast<int>(std::ceil(body.width / recipe.spacing)), 1, 32);
        const float along_step = std::max(recipe.spacing, 0.25F);
        std::vector<std::size_t> picked;
        float last = -along_step;
        for (std::size_t i = 0; i < count; ++i) {
            if (body.river_along[i] - last >= along_step || i + 1 == count) {
                picked.push_back(i);
                last = body.river_along[i];
            }
        }
        rows = static_cast<int>(picked.size()) - 1;
        for (const std::size_t i : picked) {
            const Vec3f a = body.river[i == 0 ? 0 : i - 1];
            const Vec3f b = body.river[std::min(i + 1, count - 1)];
            const float dx = b.x - a.x;
            const float dz = b.z - a.z;
            const float n = std::sqrt((dx * dx) + (dz * dz));
            const Vec3f side = n > 1e-6F ? Vec3f{dz / n, 0.0F, -dx / n} : Vec3f{1.0F, 0.0F, 0.0F};
            for (int c = 0; c <= columns; ++c) {
                const float across =
                    body.width * ((static_cast<float>(c) / static_cast<float>(columns)) - 0.5F);
                corner(body.river[i] + (side * across));
            }
        }
    } else {
        Vec2f center;
        Vec2f half = body.half;
        if (!body.bounded) {
            const Vec3 eye = body.inverse.apply(camera_place_.origin + render_origin_);
            center = to_float(Vec2{eye.x, eye.z});
            half = {recipe.view, recipe.view};
        }
        const float cell = std::max(recipe.spacing, std::max(half.x, half.y) * 2.0F / 128.0F);
        if (!body.bounded) {
            center = {std::round(center.x / cell) * cell, std::round(center.y / cell) * cell};
        }
        columns = std::clamp(static_cast<int>(std::ceil(half.x * 2.0F / cell)), 1, 128);
        rows = std::clamp(static_cast<int>(std::ceil(half.y * 2.0F / cell)), 1, 128);
        for (int j = 0; j <= rows; ++j) {
            for (int i = 0; i <= columns; ++i) {
                const float lx =
                    center.x - half.x +
                    (half.x * 2.0F * static_cast<float>(i) / static_cast<float>(columns));
                const float lz = center.y - half.y +
                                 (half.y * 2.0F * static_cast<float>(j) / static_cast<float>(rows));
                corner(to_float(body.place.apply(Vec3{lx, 0.0F, lz})));
            }
        }
    }
    if (rows < 1 || columns < 1) {
        return;
    }
    const auto stride = static_cast<std::uint32_t>(columns + 1);
    for (int j = 0; j < rows; ++j) {
        for (int i = 0; i < columns; ++i) {
            const std::uint32_t a =
                (static_cast<std::uint32_t>(j) * stride) + static_cast<std::uint32_t>(i);
            const std::uint32_t b = a + 1;
            const std::uint32_t c = a + stride;
            const std::uint32_t d = c + 1;
            indices.insert(indices.end(), {a, b, c, b, d, c});
        }
    }
    world::Surface3D look;
    look.vertex_color_use_as_albedo = true;
    look.cull_mode = "disabled";
    look.transparency = "alpha";
    look.roughness = recipe.roughness;
    look.metallic_specular = 0.7F;
    const render::Material3D made = material(look, textures_, problems_, body.entity,
                                             static_cast<std::uint8_t>(max_anisotropy_));
    hair_mesh("water:" + std::to_string(entt::to_integral(body.entity)), body.entity, vertices,
              indices, made, body.layers, render::ShadowCasting::Off, "/components/Water3D");
}

namespace {

Bounds placed_bounds(const Bounds& box, const std::array<float, 16>& m);

bool out_of_view(const Bounds& box, const CameraView& view) {
    std::array<int, 5> beyond{};
    for (int corner = 0; corner < 8; ++corner) {
        const float x = (corner & 1) != 0 ? box.max.x : box.min.x;
        const float y = (corner & 2) != 0 ? box.max.y : box.min.y;
        const float z = (corner & 4) != 0 ? box.max.z : box.min.z;
        const std::array<float, 16>& v = view.view;
        const std::array<float, 4> eye{(v[0] * x) + (v[4] * y) + (v[8] * z) + v[12],
                                       (v[1] * x) + (v[5] * y) + (v[9] * z) + v[13],
                                       (v[2] * x) + (v[6] * y) + (v[10] * z) + v[14], 1.0F};
        const std::array<float, 16>& p = view.projection;
        std::array<float, 4> clip{};
        for (std::size_t row = 0; row < 4; ++row) {
            clip.at(row) = (p.at(row) * eye[0]) + (p.at(4 + row) * eye[1]) +
                           (p.at(8 + row) * eye[2]) + (p.at(12 + row) * eye[3]);
        }
        beyond[0] += clip[0] < -clip[3] ? 1 : 0;
        beyond[1] += clip[0] > clip[3] ? 1 : 0;
        beyond[2] += clip[1] < -clip[3] ? 1 : 0;
        beyond[3] += clip[1] > clip[3] ? 1 : 0;
        beyond[4] += clip[3] <= 0.0F ? 1 : 0;
    }
    return std::ranges::any_of(beyond, [](int count) { return count == 8; });
}

}

void Renderer::add_gpu_particles(const world::World& world, entt::entity entity,
                                 const world::Affine3D& place, const CameraView& view,
                                 std::uint32_t cull_mask, float interpolation) {
    const auto& emitter = world.ecs().get<const world::GpuEmitter3D>(entity);
    const std::optional<render::ShadowCasting> cast =
        casting_for(emitter.cast_shadow, emitter.layers, cull_mask);
    if (!cast) {
        return;
    }
    const render::ShadowCasting casting = *cast;
    const Vec3 corner = emitter.visibility_aabb_position;
    const Vec3 size = emitter.visibility_aabb_size;
    const Bounds box = placed_bounds({.min = corner, .max = corner + size}, place.matrix());
    if (casting != render::ShadowCasting::ShadowsOnly && out_of_view(box, view)) {
        return;
    }
    struct Pass {
        std::vector<ParticlePiece> pieces;
        std::shared_ptr<const Model> model;
    };
    std::vector<Pass> passes;
    const std::array<const std::string*, 4> paths{&emitter.mesh_1, &emitter.mesh_2, &emitter.mesh_3,
                                                  &emitter.mesh_4};
    const auto pass_count = static_cast<std::size_t>(std::clamp(emitter.mesh_count, 1, 4));
    for (std::size_t pass = 0; pass < pass_count; ++pass) {
        Pass& made = passes.emplace_back();
        if (pass > 0 && paths.at(pass)->empty()) {
            continue;
        }
        const std::string field = "/components/GpuEmitter3D/draw_pass_" + std::to_string(pass + 1);
        if (!particle_pieces(world, entity, *paths.at(pass), field, made.pieces, made.model,
                             kNoDrawPassMesh)) {
            made.pieces.clear();
        }
    }
    const std::optional<ParticleSteps3D> kept = particle_steps_3d(world, entity);
    if (!kept || kept->steps.empty()) {
        return;
    }
    static const render::ParticleProcess3D kStill{};
    std::shared_ptr<const render::ParticleProcess3D> process;
    if (!emitter.particle_rules.empty()) {
        constexpr std::string_view kProcessField = "/components/GpuEmitter3D/particle_rules";
        if (!processes_) {
            problems_.push_back(
                {entity, std::string(kProcessField), "process materials can't load here"});
            return;
        }
        auto loaded = processes_(emitter.particle_rules);
        if (!loaded) {
            problems_.push_back({entity, std::string(kProcessField), loaded.error().message});
            return;
        }
        process = std::move(loaded).value();
    }
    const render::ParticleProcess3D& rules = process ? *process : kStill;

    GpuParticles3D& system = gpu_particles_[entity];
    system.used = frame_;
    const std::uint64_t end = kept->first + kept->steps.size();
    constexpr std::string_view kAmountField = "/components/GpuEmitter3D/amount";
    if (system.id == render::Particles3DId::None || system.serial != kept->serial ||
        system.amount != kept->amount || system.next < kept->first) {
        if (system.id != render::Particles3DId::None) {
            device_->destroy_particles_3d(system.id);
            system.id = render::Particles3DId::None;
        }
        auto made = device_->create_particles_3d(kept->amount);
        if (!made) {
            problems_.push_back({entity, std::string(kAmountField), made.error().message});
            gpu_particles_.erase(entity);
            return;
        }
        system.id = made.value();
        system.serial = kept->serial;
        system.amount = kept->amount;
        std::vector<render::ParticleStep3D> steps(kept->steps.begin(), kept->steps.end());
        steps.front().clear = true;
        if (auto ran = device_->process_particles_3d(system.id, rules, steps); !ran) {
            problems_.push_back({entity, std::string(kAmountField), ran.error().message});
            return;
        }
    } else if (system.next < end) {
        const auto from = static_cast<std::size_t>(system.next - kept->first);
        if (auto ran = device_->process_particles_3d(system.id, rules, kept->steps.subspan(from));
            !ran) {
            problems_.push_back({entity, std::string(kAmountField), ran.error().message});
            return;
        }
    }
    system.next = end;

    render::ParticleMeshDraw3D look;
    look.order = particle_order_3d(emitter.draw_order);
    look.lifetime_split =
        render::particle_lifetime_split(kept->amount, kept->steps.back().system_phase);
    look.align = particle_align(emitter.transform_align);
    if (emitter.local_space) {
        look.transform = particle_transform(place);
    }
    const world::Affine3D& camera = view.eye;
    Vec3 sort = camera.z;
    if (emitter.local_space) {
        sort = place.inverse().basis(sort);
    }
    look.sort_direction = to_float(normalized(sort));
    look.align_up = to_float(normalized(camera.y));
    const Vec3 shift = emitter.local_space ? Vec3{} : render_origin_;
    world::Affine3D eye = camera;
    eye.origin = eye.origin + shift;
    look.camera = particle_transform(eye);
    const Vec3 low = box.min + shift;
    const Vec3 high = box.max + shift;
    look.box_low = {static_cast<float>(low.x), static_cast<float>(low.y),
                    static_cast<float>(low.z)};
    look.box_high = {static_cast<float>(high.x), static_cast<float>(high.y),
                     static_cast<float>(high.z)};
    if (emitter.interpolate) {
        const double behind = (1.0 - std::clamp(static_cast<double>(interpolation), 0.0, 1.0)) *
                              tick_seconds_ * std::max(emitter.speed_scale, 0.0F);
        look.remainder = kept->remainder - static_cast<float>(behind);
    }

    const std::size_t amount = kept->amount;
    for (std::size_t pass = 0; pass < passes.size(); ++pass) {
        const std::string field = "/components/GpuEmitter3D/draw_pass_" + std::to_string(pass + 1);
        const std::vector<ParticlePiece>& pieces = passes[pass].pieces;
        const std::shared_ptr<const Model>& model = passes[pass].model;
        for (std::size_t i = 0; i < pieces.size(); ++i) {
            const ParticlePiece& piece = pieces[i];
            const std::vector<render::Vertex3D>& vertices =
                piece.mesh != nullptr ? piece.mesh->vertices : piece.surface->vertices;
            const std::vector<std::uint32_t>& indices =
                piece.mesh != nullptr ? piece.mesh->indices : piece.surface->indices;
            if (vertices.empty()) {
                continue;
            }
            if (vertices.size() * amount > render::kMaxMeshVertices ||
                (indices.empty() ? vertices.size() : indices.size()) * amount >
                    render::kMaxMeshIndices) {
                problems_.push_back({entity, std::string(kAmountField),
                                     "its mesh has too many corners to draw " +
                                         std::to_string(amount) + " of them"});
                continue;
            }
            std::vector<render::Vertex3D> source(vertices.begin(), vertices.end());
            if (piece.surface != nullptr) {
                const world::Affine3D& at = piece.place;
                const world::Affine3D inverse = at.inverse();
                for (render::Vertex3D& v : source) {
                    const Vec3 p = at.apply({v.position[0], v.position[1], v.position[2]});
                    v.position = {static_cast<float>(p.x), static_cast<float>(p.y),
                                  static_cast<float>(p.z)};
                    const Vec3 n{v.normal[0], v.normal[1], v.normal[2]};
                    const Vec3 turned =
                        normalized(Vec3{dot(inverse.x, n), dot(inverse.y, n), dot(inverse.z, n)});
                    v.normal = {static_cast<float>(turned.x), static_cast<float>(turned.y),
                                static_cast<float>(turned.z)};
                    const Vec3 t = normalized(at.basis({v.tangent[0], v.tangent[1], v.tangent[2]}));
                    v.tangent = {static_cast<float>(t.x), static_cast<float>(t.y),
                                 static_cast<float>(t.z), v.tangent[3]};
                }
            }
            render::Material3D made = surface_material(piece.material, entity, field);
            const world::Surface3D* standard = nullptr;
            if (const auto& own = piece.material.standard; own.has_value()) {
                standard = &*own;
            }
            if (standard == nullptr && model != nullptr && piece.surface->material >= 0) {
                standard =
                    &model->materials[static_cast<std::size_t>(piece.surface->material)].standard;
            }
            render::ParticleMeshDraw3D at = look;
            if (standard != nullptr) {
                switch (billboard_of(standard->billboard)) {
                case Billboard::Disabled:
                    at.billboard = render::ParticleBillboard::Disabled;
                    break;
                case Billboard::Enabled:
                    at.billboard = render::ParticleBillboard::Enabled;
                    break;
                case Billboard::FixedY:
                    at.billboard = render::ParticleBillboard::FixedY;
                    break;
                case Billboard::Particles:
                    at.billboard = render::ParticleBillboard::Particles;
                    break;
                }
                at.keep_scale = standard->billboard_keep_scale;
                at.h_frames =
                    static_cast<std::uint32_t>(std::max(standard->particles_anim_h_frames, 1));
                at.v_frames =
                    static_cast<std::uint32_t>(std::max(standard->particles_anim_v_frames, 1));
                at.anim_loop = standard->particles_anim_loop;
            }
            at.uv_scale = made.uv1_scale;
            at.uv_offset = made.uv1_offset;
            made.uv1_scale = {1.0F, 1.0F};
            made.uv1_offset = {0.0F, 0.0F};

            const std::string key = "gpu_particles:" + std::to_string(entt::to_integral(entity)) +
                                    "/" + std::to_string(pass) + "/" + std::to_string(i);
            ParticleMesh& mesh = particle_meshes_[key];
            mesh.used = frame_;
            const std::size_t count = source.size() * amount;
            if (mesh.id != render::MeshId::None && mesh.vertices != count) {
                device_->destroy_mesh(mesh.id);
                mesh.id = render::MeshId::None;
            }
            if (mesh.id == render::MeshId::None) {
                const std::vector<std::uint32_t> all =
                    repeated_indices(source.size(), indices, amount);
                particle_vertices_.assign(count, render::Vertex3D{});
                auto created = device_->create_mesh(particle_vertices_, all);
                if (!created) {
                    problems_.push_back({entity, field, created.error().message});
                    particle_meshes_.erase(key);
                    continue;
                }
                mesh.id = created.value();
                mesh.vertices = count;
            }
            if (auto filled = device_->fill_particle_mesh(system.id, mesh.id, source, at);
                !filled) {
                problems_.push_back({entity, field, filled.error().message});
                continue;
            }
            Draw draw;
            draw.key = {entity, DrawKind::GpuParticle, static_cast<std::uint32_t>(pass),
                        static_cast<std::uint32_t>(i), 0};
            draw.mesh = mesh.id;
            draw.entity = entity;
            draw.transform = world::Affine3D{.origin = Vec3{} - shift}.matrix();
            draw.material = made;
            draw.layers = emitter.layers;
            draw.shadows = casting;
            draw.box = box;
            draws_.push_back(draw);
        }
    }
}

namespace {

std::optional<Vec3> terrain_hit(const TerrainData& data, const world::Affine3D& to_cells,
                                const world::Affine3D& camera, float far, float step) {
    constexpr int kMaxSteps = 1 << 14;
    const Vec3 forward = normalized(scaled(camera.z, -1.0F));
    const float limit = far * 1.2F;
    step = std::max(step, limit / static_cast<float>(kMaxSteps));
    if (!(step > 0.0F)) {
        return std::nullopt;
    }
    const auto edge = static_cast<float>(data.resolution - 1);
    const auto steps = static_cast<int>(limit / step);
    for (int i = 0; i <= steps; ++i) {
        const float t = static_cast<float>(i) * step;
        const Vec3 cell = to_cells.apply(camera.origin + scaled(forward, t));
        if (cell.x < 0.0F || cell.z < 0.0F || cell.x > edge || cell.z > edge) {
            continue;
        }
        const float h = data.interpolated_height(cell.x, cell.z);
        if (cell.y <= h) {
            return Vec3{cell.x, h, cell.z};
        }
    }
    return std::nullopt;
}

}

render::MaterialTexture Renderer::kept_texture(const std::string& key, const render::Image& image) {
    Embedded& embedded = embedded_[key];
    if (embedded.id == render::TextureId::None) {
        auto made = upload_image(*device_, image, render::Filter::Linear);
        if (!made) {
            embedded_.erase(key);
            return {};
        }
        embedded.id = made.value();
    }
    embedded.used = frame_;
    return {.texture = embedded.id, .repeat = false};
}

void Renderer::add_terrain(const world::World& world, entt::entity entity,
                           const world::Affine3D& place, const world::Affine3D& camera,
                           const world::Camera3D& lens) {
    const auto& terrain = world.ecs().get<const world::Terrain3D>(entity);
    if (const auto* surf = world.ecs().try_get<world::Surface3D>(entity);
        surf != nullptr && surf->look != "standard") {
        problems_.push_back({entity, "/components/Surface3D/look",
                             "terrain meshes only support look \"standard\""});
    }
    const std::shared_ptr<const TerrainData> data = terrain_data(world, entity);
    problems_.insert(problems_.end(), data->problems.begin(), data->problems.end());
    if (data->empty()) {
        return;
    }
    const int chunk_size = terrain.chunk_size;
    if (chunk_size != 16 && chunk_size != 32 && chunk_size != 64) {
        problems_.push_back({entity, "/components/Terrain3D/chunk_size",
                             "is 16, 32 or 64, not " + std::to_string(chunk_size)});
        return;
    }
    const std::optional<render::ShadowCasting> cast =
        casting_for(terrain.cast_shadow, terrain.render_layers, lens.layer_filter);
    if (!cast) {
        return;
    }
    const render::ShadowCasting casting = *cast;
    const world::Affine3D cells = terrain_transform(terrain, data->resolution, place);
    const world::Affine3D to_cells = cells.inverse();
    Vec3 viewer = to_cells.apply(camera.origin);
    if (lens.projection == "orthogonal") {
        const float step =
            0.5F * std::min(std::abs(terrain.map_scale.x), std::abs(terrain.map_scale.z));
        if (const std::optional<Vec3> hit = terrain_hit(*data, to_cells, camera, lens.far, step);
            hit) {
            viewer = *hit;
        }
    }

    render::Material3D material;
    material.specular = terrain.specular;
    render::TerrainShading& shading = material.terrain;
    shading.enabled = true;
    shading.resolution = static_cast<std::uint32_t>(data->resolution);
    shading.depth_blending = terrain.depth_blending;
    const auto map = [&](const std::string& path, bool present, const char* field,
                         const char* fallback, std::array<std::uint8_t, 4> rgba) {
        if (present && textures_) {
            auto made =
                textures_(path, render::Filter::Linear, false, 1, false, render::MipMode::Linear);
            if (made) {
                return render::MaterialTexture{.texture = made.value().id, .repeat = false};
            }
            problems_.push_back(
                {entity, std::string("/components/Terrain3D/") + field, made.error().message});
        }
        render::Image pixel;
        pixel.width = 1;
        pixel.height = 1;
        pixel.pixels = {rgba[0], rgba[1], rgba[2], rgba[3]};
        return kept_texture(fallback, pixel);
    };
    shading.colormap = map(terrain.colormap, data->colormap != nullptr, "colormap", "terrain:white",
                           {255, 255, 255, 255});
    shading.splatmap = map(terrain.splatmap, data->splatmap != nullptr, "splatmap", "terrain:first",
                           {255, 0, 0, 0});
    const std::string normals_key = "terrain-normals:" + std::to_string(data->version) + "@" +
                                    std::to_string(terrain.map_scale.x) + "," +
                                    std::to_string(terrain.map_scale.y) + "," +
                                    std::to_string(terrain.map_scale.z);
    if (const auto found = embedded_.find(normals_key); found != embedded_.end()) {
        found->second.used = frame_;
        shading.normalmap = {.texture = found->second.id, .repeat = false};
    } else {
        shading.normalmap = kept_texture(normals_key, terrain_normals(*data, terrain.map_scale));
    }
    for (std::size_t i = 0; i < terrain.textures.size() && i < shading.layers.size(); ++i) {
        const world::TerrainTexture& ground = terrain.textures[i];
        render::TerrainLayer& layer = shading.layers.at(i);
        const std::string at = "/components/Terrain3D/textures/" + std::to_string(i) + "/";
        const auto texture = [&](const std::string& path, const char* field, bool srgb) {
            if (path.empty() || !textures_) {
                return render::MaterialTexture{};
            }
            auto made = textures_(path, render::Filter::Linear, false, 1, srgb,
                                  srgb ? render::MipMode::Srgb : render::MipMode::Linear);
            if (!made) {
                problems_.push_back({entity, at + field, made.error().message});
                return render::MaterialTexture{};
            }
            return render::MaterialTexture{.texture = made.value().id, .repeat = true};
        };
        layer.albedo_bump = texture(ground.albedo_bump, "albedo_bump", true);
        layer.normal_roughness = texture(ground.normal_roughness, "normal_roughness", false);
        layer.uv_scale = ground.uv_scale;
        layer.colormap_opacity = ground.colormap_opacity;
    }

    const std::array<float, 16> transform = cells.matrix();
    const std::string prefix =
        "terrain:" + std::to_string(data->version) + "/" + std::to_string(chunk_size) + "/";
    FrameVirtualTexture* virtual_frame = nullptr;
    const bool unturned = cells.x.x != 0 && cells.z.z != 0 && cells.x.y == 0 && cells.x.z == 0 &&
                          cells.z.x == 0 && cells.z.y == 0;
    for (FrameVirtualTexture& frame : frame_virtual_textures_) {
        if (unturned && (frame.settings.layers & terrain.render_layers) != 0) {
            virtual_frame = &frame;
            break;
        }
    }
    VirtualGround ground;
    VirtualTextureTiles* tiles = nullptr;
    std::string tile_prefix;
    if (virtual_frame != nullptr) {
        ground.data = data.get();
        ground.terrain = &terrain;
        ground.cells = cells;
        ground.decals = virtual_frame->decals;
        Hash hash;
        hash.add(data->version);
        hash.add(terrain.depth_blending);
        const Vec2 corner = virtual_frame->layout.min;
        hash.add(cells.origin.x - corner.x);
        hash.add(cells.origin.y);
        hash.add(cells.origin.z - corner.y);
        hash.add(cells.x.x);
        hash.add(cells.y.y);
        hash.add(cells.z.z);
        hash.add(virtual_frame->layout.size.x);
        hash.add(virtual_frame->layout.size.y);
        hash.add(virtual_frame->layout.levels);
        hash.add(virtual_frame->layout.tile_size);
        for (std::size_t i = 0; i < terrain.textures.size() && i < 4; ++i) {
            const world::TerrainTexture& texture = terrain.textures[i];
            const auto image =
                [&](const std::string& path) -> std::shared_ptr<const render::Image> {
                if (path.empty() || !images_) {
                    return nullptr;
                }
                auto read = images_(path);
                return read ? read.value() : nullptr;
            };
            ground.albedo_bump.at(i) = image(texture.albedo_bump);
            ground.normal_roughness.at(i) = image(texture.normal_roughness);
            hash.add(texture.uv_scale);
            hash.add(texture.colormap_opacity);
            hash.add(reinterpret_cast<std::uintptr_t>(ground.albedo_bump.at(i).get()));
            hash.add(reinterpret_cast<std::uintptr_t>(ground.normal_roughness.at(i).get()));
        }
        for (const VirtualDecal& decal : ground.decals) {
            const world::Affine3D& at = decal.place;
            for (const Vec3& axis : {at.x, at.y, at.z}) {
                hash.add(axis.x);
                hash.add(axis.y);
                hash.add(axis.z);
            }
            hash.add(at.origin.x - corner.x);
            hash.add(at.origin.y);
            hash.add(at.origin.z - corner.y);
            const world::Decal& d = decal.decal;
            for (const float value :
                 {static_cast<float>(d.size.x), static_cast<float>(d.size.y),
                  static_cast<float>(d.size.z), static_cast<float>(d.tint.x),
                  static_cast<float>(d.tint.y), static_cast<float>(d.tint.z),
                  static_cast<float>(d.tint.w), d.albedo_mix, d.upper_fade, d.lower_fade}) {
                hash.add(value);
            }
            hash.add(reinterpret_cast<std::uintptr_t>(decal.albedo.get()));
            hash.add(reinterpret_cast<std::uintptr_t>(decal.normal.get()));
            hash.add(reinterpret_cast<std::uintptr_t>(decal.orm.get()));
        }
        tiles = &virtual_texture_tiles_[{virtual_frame->entity, entity}];
        tiles->seen = frame_;
        if (tiles->content != hash.value() || tiles->generation == 0) {
            tiles->tiles.clear();
            tiles->content = hash.value();
            ++tiles->generation;
        }
        tile_prefix = "virtual:" + std::to_string(entt::to_integral(virtual_frame->entity)) + "/" +
                      std::to_string(entt::to_integral(entity)) + "/" +
                      std::to_string(tiles->generation) + "/";
    }
    const auto r = static_cast<real_t>(data->resolution);
    const auto draw_from_tile = [&](const TerrainChunk& chunk, render::Material3D& drawn) {
        const VirtualTextureLayout& layout = virtual_frame->layout;
        const int span = chunk_size << chunk.lod;
        const Vec3 a = cells.apply(
            {static_cast<real_t>(chunk.x * span), 0.0F, static_cast<real_t>(chunk.z * span)});
        const Vec3 b = cells.apply({static_cast<real_t>((chunk.x + 1) * span), 0.0F,
                                    static_cast<real_t>((chunk.z + 1) * span)});
        const Vec2 lo{std::min(a.x, b.x), std::min(a.z, b.z)};
        const Vec2 hi{std::max(a.x, b.x), std::max(a.z, b.z)};
        const int level =
            virtual_level_for(layout, static_cast<float>(std::max(hi.x - lo.x, hi.y - lo.y)));
        const std::optional<VirtualTile> want = virtual_tile_for(layout, lo, hi, level);
        if (!want) {
            return;
        }
        const VirtualTile tile = resident_tile(*virtual_frame, *tiles, *want, ground);
        const VirtualTileImages& images = tiles->tiles.at(tile).images;
        const std::string key = tile_prefix + std::to_string(tile.level) + "/" +
                                std::to_string(tile.x) + "," + std::to_string(tile.z);
        drawn.terrain.virtual_ground = kept_texture(key + "/ground", images.albedo);
        drawn.terrain.virtual_normal = kept_texture(key + "/normal", images.normal);
        const Vec2 corner = layout.corner(tile);
        const Vec2 extent = layout.extent(tile.level);
        drawn.terrain.virtual_rect = {
            static_cast<float>(cells.x.x * r / extent.x),
            static_cast<float>(cells.z.z * r / extent.y),
            static_cast<float>((cells.origin.x - (0.5F * cells.x.x) - corner.x) / extent.x),
            static_cast<float>((cells.origin.z - (0.5F * cells.z.z) - corner.y) / extent.y)};
        drawn_tiles_.emplace(virtual_frame->entity, entity, tile);
    };
    for (const TerrainChunk& chunk : terrain_chunks(*data, chunk_size, terrain.lod_scale, viewer)) {
        const std::string key = prefix + std::to_string(chunk.x) + "," + std::to_string(chunk.z) +
                                "," + std::to_string(chunk.lod) + "," + std::to_string(chunk.seams);
        const auto found = shared_.find(key);
        auto made = found != shared_.end() && found->second.id != render::MeshId::None
                        ? kept_mesh(key, {}, {})
                        : kept_mesh(key, terrain_chunk_vertices(*data, chunk_size, chunk),
                                    terrain_indices(chunk_size, chunk_size, chunk.seams));
        if (!made) {
            problems_.push_back({entity, "/components/Terrain3D", made.error().message});
            return;
        }
        Draw draw;
        draw.key = {entity, DrawKind::Terrain, static_cast<std::uint32_t>(chunk.x),
                    static_cast<std::uint32_t>(chunk.z), static_cast<std::uint32_t>(chunk.lod)};
        draw.mesh = made.value();
        draw.entity = entity;
        draw.transform = transform;
        draw.material = material;
        if (virtual_frame != nullptr) {
            draw_from_tile(chunk, draw.material);
        }
        draw.layers = terrain.render_layers;
        draw.shadows = casting;
        draws_.push_back(draw);
    }
}

void Renderer::prepare_virtual_textures(
    const world::World& world, const world::Tree3D& tree,
    const std::function<world::Affine3D(entt::entity)>& global) {
    frame_virtual_textures_.clear();
    std::erase_if(virtual_texture_tiles_,
                  [&](const auto& entry) { return entry.second.seen + 1 < frame_; });
    const auto& ecs = world.ecs();
    for (const entt::entity entity : made<world::VirtualTexture3D>(world)) {
        if (!tree.visible(entity)) {
            continue;
        }
        const auto& settings = ecs.get<const world::VirtualTexture3D>(entity);
        auto layout = virtual_texture_layout(settings, global(entity).origin);
        if (!layout) {
            problems_.push_back({entity, "/components/VirtualTexture3D", layout.error().message});
            continue;
        }
        FrameVirtualTexture frame{
            .entity = entity, .settings = settings, .layout = layout.value(), .decals = {}};
        for (const entt::entity decal : made<world::Decal>(world)) {
            if (!tree.visible(decal)) {
                continue;
            }
            bool under = false;
            for (entt::entity above = tree.parent(decal); above != entt::null;
                 above = tree.parent(above)) {
                if (above == entity) {
                    under = true;
                    break;
                }
            }
            if (!under) {
                continue;
            }
            VirtualDecal drawn{.place = global(decal),
                               .decal = ecs.get<const world::Decal>(decal),
                               .albedo = nullptr,
                               .normal = nullptr,
                               .orm = nullptr};
            const auto image = [&](const std::string& path,
                                   const char* field) -> std::shared_ptr<const render::Image> {
                if (path.empty() || !images_) {
                    return nullptr;
                }
                auto read = images_(path);
                if (!read) {
                    problems_.push_back(
                        {decal, std::string("/components/Decal/") + field, read.error().message});
                    return nullptr;
                }
                return read.value();
            };
            drawn.albedo = image(drawn.decal.texture_albedo, "texture_albedo");
            drawn.normal = image(drawn.decal.texture_normal, "texture_normal");
            drawn.orm = image(drawn.decal.texture_orm, "texture_orm");
            frame.decals.push_back(std::move(drawn));
        }
        frame_virtual_textures_.push_back(std::move(frame));
    }
}

VirtualTile Renderer::resident_tile(FrameVirtualTexture& frame, VirtualTextureTiles& tiles,
                                    VirtualTile want, const VirtualGround& ground) {
    std::vector<VirtualTile> chain{want};
    while (chain.back().level > 0) {
        const VirtualTile& finer = chain.back();
        chain.push_back({.level = finer.level - 1, .x = finer.x / 2, .z = finer.z / 2});
    }
    std::size_t at = chain.size() - 1;
    for (std::size_t i = 0; i < chain.size(); ++i) {
        if (tiles.tiles.contains(chain[i])) {
            at = i;
            break;
        }
    }
    const auto bake = [&](const VirtualTile& tile) {
        VirtualTextureTiles::Tile& baked = tiles.tiles[tile];
        baked.images = bake_virtual_tile(frame.layout, tile, ground);
        baked.used = frame_;
        ++frame.baked;
        ++virtual_tiles_baked_;
    };
    if (!tiles.tiles.contains(chain[at])) {
        bake(chain[at]);
    }
    const int budget = frame.settings.tiles_per_frame;
    while (at > 0 && (budget <= 0 || frame.baked < budget)) {
        --at;
        bake(chain[at]);
    }
    const VirtualTile tile = chain[at];
    tiles.tiles.at(tile).used = frame_;
    while (std::cmp_greater(tiles.tiles.size(), std::max(frame.settings.max_tiles, 1))) {
        auto oldest = tiles.tiles.end();
        for (auto it = tiles.tiles.begin(); it != tiles.tiles.end(); ++it) {
            if (it->second.used != frame_ &&
                (oldest == tiles.tiles.end() || it->second.used < oldest->second.used)) {
                oldest = it;
            }
        }
        if (oldest == tiles.tiles.end()) {
            break;
        }
        tiles.tiles.erase(oldest);
    }
    return tile;
}

namespace {

constexpr std::size_t kMaxVoxelGILights = 32;

Bounds placed_bounds(const Bounds& box, const std::array<float, 16>& m) {
    Bounds out{.min = {std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                       std::numeric_limits<float>::max()},
               .max = {std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(),
                       std::numeric_limits<float>::lowest()}};
    for (int corner = 0; corner < 8; ++corner) {
        const float x = (corner & 1) != 0 ? box.max.x : box.min.x;
        const float y = (corner & 2) != 0 ? box.max.y : box.min.y;
        const float z = (corner & 4) != 0 ? box.max.z : box.min.z;
        const Vec3 p{(m[0] * x) + (m[4] * y) + (m[8] * z) + m[12],
                     (m[1] * x) + (m[5] * y) + (m[9] * z) + m[13],
                     (m[2] * x) + (m[6] * y) + (m[10] * z) + m[14]};
        out.min = {std::min(out.min.x, p.x), std::min(out.min.y, p.y), std::min(out.min.z, p.z)};
        out.max = {std::max(out.max.x, p.x), std::max(out.max.y, p.y), std::max(out.max.z, p.z)};
    }
    return out;
}

bool touches(const Bounds& a, const Bounds& b) {
    return a.min.x < b.max.x && b.min.x < a.max.x && a.min.y < b.max.y && b.min.y < a.max.y &&
           a.min.z < b.max.z && b.min.z < a.max.z;
}

Bounds light_bounds(const render::Light3D& light) {
    const Vec3 at{light.position[0], light.position[1], light.position[2]};
    const float range = light.range;
    if (light.type == render::LightType::Omni || light.spot_angle >= 90.0F) {
        return {.min = {at.x - range, at.y - range, at.z - range},
                .max = {at.x + range, at.y + range, at.z + range}};
    }
    const float size = std::tan(light.spot_angle * kRadians) * range;
    const Vec3 back = normalized({-light.direction[0], -light.direction[1], -light.direction[2]});
    const Vec3 up = normalized({light.up[0], light.up[1], light.up[2]});
    const Vec3 right{(up.y * back.z) - (up.z * back.y), (up.z * back.x) - (up.x * back.z),
                     (up.x * back.y) - (up.y * back.x)};
    const std::array<float, 16> place{static_cast<float>(right.x), static_cast<float>(right.y),
                                      static_cast<float>(right.z), 0.0F,
                                      static_cast<float>(up.x),    static_cast<float>(up.y),
                                      static_cast<float>(up.z),    0.0F,
                                      static_cast<float>(back.x),  static_cast<float>(back.y),
                                      static_cast<float>(back.z),  0.0F,
                                      static_cast<float>(at.x),    static_cast<float>(at.y),
                                      static_cast<float>(at.z),    1.0F};
    return placed_bounds({.min = {-size, -size, -range}, .max = {size, size, 0.0F}}, place);
}

std::pair<float, std::string_view> indirect_of(const world::World& world, const Shone& shone) {
    const auto& ecs = world.ecs();
    if (shone.light.type == render::LightType::Directional) {
        const auto& light = ecs.get<const world::SunLight3D>(shone.entity);
        return {light.light_indirect_energy, light.light_bake_mode};
    }
    if (shone.light.type == render::LightType::Omni) {
        const auto& light = ecs.get<const world::PointLight3D>(shone.entity);
        return {light.light_indirect_energy, light.light_bake_mode};
    }
    const auto& light = ecs.get<const world::SpotLight3D>(shone.entity);
    return {light.light_indirect_energy, light.light_bake_mode};
}

std::vector<VoxelGILight> voxel_gi_lights(const world::World& world, std::span<const Shone> shone,
                                          const VoxelGIData& data, const world::Affine3D& place,
                                          const Bounds& box) {
    std::vector<VoxelGILight> out;
    const auto add = [&](const Shone& light) {
        if (out.size() < kMaxVoxelGILights) {
            out.push_back(
                voxel_gi_light(light.light, indirect_of(world, light).first, data, place));
        }
    };
    for (const Shone& light : shone) {
        if (light.light.type != render::LightType::Directional &&
            indirect_of(world, light).second != "disabled" &&
            touches(light_bounds(light.light), box)) {
            add(light);
        }
    }
    for (const Shone& light : shone) {
        if (light.light.type == render::LightType::Directional) {
            add(light);
        }
    }
    return out;
}

}

struct PlottedObject {
    entt::entity entity = entt::null;
    std::uint64_t version = 0;
    std::size_t mesh = 0;
    world::Affine3D to_space;

    friend bool operator==(const PlottedObject&, const PlottedObject&) = default;
};

struct Renderer::KeptVoxelGI {
    std::shared_ptr<const VoxelGIData> data;
    VoxelGIOctree octree;
    bool lit = false;
    std::vector<VoxelGILight> lights;
    VoxelGISettings settings;
    VoxelGITexture texture;
    std::vector<PlottedObject> plotted;
    VoxelGIAtlas atlas;
    std::string problem;
    std::uint64_t version = 0;
};

struct Renderer::VoxelObject {
    world::Model3D instance;
    std::optional<Primitive> primitive;
    std::optional<world::Surface3D> standard;
    std::uint64_t model_version = 0;
    std::vector<std::pair<std::string, std::shared_ptr<const render::Image>>> images;
    std::vector<VoxelGIMesh> meshes;
    std::vector<Bounds> boxes;
    std::uint64_t version = 0;
    std::uint64_t used = 0;
};

const Renderer::VoxelObject& Renderer::voxel_object(const world::World& world,
                                                    entt::entity entity) {
    const auto& ecs = world.ecs();
    const auto& instance = ecs.get<const world::Model3D>(entity);
    std::optional<Primitive> primitive;
    std::uint64_t model_version = 0;
    if (instance.mesh.empty()) {
        if (auto found = primitive_of(world, entity)) {
            primitive = found.value();
        }
    } else if (models_) {
        if (auto source = models_(instance.mesh)) {
            model_version = source.value().version;
        }
    }
    const auto* standard = ecs.try_get<const world::Surface3D>(entity);
    const auto image = [this](const std::string& path) -> std::shared_ptr<const render::Image> {
        if (!images_) {
            return nullptr;
        }
        auto loaded = images_(path);
        return loaded ? loaded.value() : nullptr;
    };
    std::unique_ptr<VoxelObject>& kept = voxel_objects_[entity];
    bool fresh = kept && kept->instance == instance && kept->primitive == primitive &&
                 kept->model_version == model_version &&
                 (standard == nullptr ? !kept->standard.has_value() : kept->standard == *standard);
    for (std::size_t i = 0; fresh && i < kept->images.size(); ++i) {
        fresh = image(kept->images[i].first) == kept->images[i].second;
    }
    if (!fresh) {
        auto made = std::make_unique<VoxelObject>();
        made->instance = instance;
        made->primitive = primitive;
        if (standard != nullptr) {
            made->standard = *standard;
        }
        made->model_version = model_version;
        LightmapSources sources;
        sources.images =
            [&](const std::string& path) -> Result<std::shared_ptr<const render::Image>> {
            std::shared_ptr<const render::Image> loaded = image(path);
            made->images.emplace_back(path, loaded);
            if (!loaded) {
                return make_error(ErrorCode::NotFound, "no image \"" + path + "\"");
            }
            return loaded;
        };
        if (models_) {
            sources.models =
                [this](const std::string& path) -> Result<std::shared_ptr<const Model>> {
                auto loaded = models_(path);
                if (!loaded) {
                    return loaded.error();
                }
                return loaded.value().model;
            };
        }
        std::vector<Problem> unread;
        made->meshes = voxel_gi_meshes(world, entity, sources, 1.0F, unread);
        for (const VoxelGIMesh& mesh : made->meshes) {
            made->boxes.push_back(bounds_of(mesh.vertices));
        }
        made->version = ++voxel_gi_versions_;
        kept = std::move(made);
    }
    kept->used = frame_;
    return *kept;
}

void Renderer::destroy_voxel_gis() {
    if (voxel_atlas_ != render::TextureId::None) {
        device_->destroy_texture(voxel_atlas_);
    }
    voxel_atlas_ = render::TextureId::None;
    voxel_atlas_width_ = 0;
    voxel_atlas_height_ = 0;
    voxel_atlas_key_.clear();
}

void Renderer::trace_voxel_gis(const world::World& world, const world::Tree3D& tree,
                               const std::function<world::Affine3D(entt::entity)>& global,
                               const Environment& env, render::VolumetricFog3D& fog) {
    const auto& ecs = world.ecs();
    struct Traced {
        entt::entity entity = entt::null;
        const KeptVoxelGI* kept = nullptr;
        const world::VoxelLighting3D* component = nullptr;
        world::Affine3D place;
        Bounds box;
    };
    std::vector<Traced> traced;
    std::vector<entt::entity> seen;
    std::optional<std::vector<Shone>> shone;
    struct Moving {
        entt::entity entity = entt::null;
        const VoxelObject* object = nullptr;
        world::Affine3D place;
    };
    std::optional<std::vector<Moving>> moving;
    for (const entt::entity entity : made<world::VoxelLighting3D>(world)) {
        const auto& gi = ecs.get<const world::VoxelLighting3D>(entity);
        if (gi.data.empty() || !tree.visible(entity)) {
            continue;
        }
        const std::string field = "/components/VoxelLighting3D/data";
        if (!voxel_gi_source_) {
            problems_.push_back({entity, field, "VoxelGIs can't load here"});
            continue;
        }
        auto loaded = voxel_gi_source_(gi.data);
        if (!loaded) {
            problems_.push_back({entity, field, loaded.error().message});
            continue;
        }
        seen.push_back(entity);
        std::unique_ptr<KeptVoxelGI>& kept = voxel_gis_[entity];
        if (!kept) {
            kept = std::make_unique<KeptVoxelGI>();
        }
        if (kept->data != loaded.value()) {
            kept->data = loaded.value();
            kept->octree = voxel_gi_octree(*kept->data, &world.pool());
            kept->lit = false;
        }
        const VoxelGIData& data = *kept->data;
        const world::Affine3D place = global(entity);
        const Vec3 low{data.bounds_position[0], data.bounds_position[1], data.bounds_position[2]};
        const Bounds box = placed_bounds(
            {.min = low,
             .max = low + Vec3{data.bounds_size[0], data.bounds_size[1], data.bounds_size[2]}},
            place.matrix());
        if (!shone) {
            shone = shining(world, tree, global);
        }
        std::vector<VoxelGILight> lights = voxel_gi_lights(world, *shone, data, place, box);
        const VoxelGISettings settings{.dynamic_range = gi.dynamic_range,
                                       .propagation = gi.propagation,
                                       .use_two_bounces = gi.use_two_bounces};
        const bool relit = !kept->lit || lights != kept->lights || settings != kept->settings;
        if (relit) {
            kept->texture = light_voxel_gi(data, kept->octree, lights, settings, &world.pool());
            kept->lit = true;
            kept->lights = std::move(lights);
            kept->settings = settings;
        }
        if (!moving) {
            moving.emplace();
            for (const entt::entity object : made<world::Model3D>(world)) {
                if (ecs.get<const world::Model3D>(object).lighting_mode == "dynamic" &&
                    tree.visible(object)) {
                    moving->push_back({.entity = object,
                                       .object = &voxel_object(world, object),
                                       .place = global(object)});
                }
            }
        }
        std::vector<PlottedObject> plotted;
        const world::Affine3D to_space = place.inverse();
        for (const Moving& m : *moving) {
            for (std::size_t i = 0; i < m.object->meshes.size(); ++i) {
                const world::Affine3D at = m.place * m.object->meshes[i].transform;
                if (touches(placed_bounds(m.object->boxes[i], at.matrix()), box)) {
                    plotted.push_back({.entity = m.entity,
                                       .version = m.object->version,
                                       .mesh = i,
                                       .to_space = to_space * at});
                }
            }
        }
        if (relit || plotted != kept->plotted) {
            auto atlas = [&]() -> Result<VoxelGIAtlas> {
                if (plotted.empty()) {
                    return voxel_gi_atlas(kept->texture);
                }
                std::vector<VoxelGIMesh> objects;
                objects.reserve(plotted.size());
                for (const PlottedObject& p : plotted) {
                    const auto found = std::ranges::find_if(
                        *moving, [&p](const Moving& m) { return m.entity == p.entity; });
                    objects.push_back(found->object->meshes[p.mesh]);
                    objects.back().transform = p.to_space;
                }
                VoxelGITexture texture = kept->texture;
                plot_voxel_gi_objects(texture, data, kept->octree, objects, kept->lights,
                                      kept->settings, &world.pool());
                return voxel_gi_atlas(texture);
            }();
            kept->plotted = std::move(plotted);
            kept->version = ++voxel_gi_versions_;
            kept->problem = atlas ? std::string() : atlas.error().message;
            kept->atlas = atlas ? std::move(atlas).value() : VoxelGIAtlas{};
        }
        if (!kept->problem.empty()) {
            problems_.push_back({entity, field, kept->problem});
            continue;
        }
        traced.push_back(
            {.entity = entity, .kept = kept.get(), .component = &gi, .place = place, .box = box});
    }
    std::erase_if(voxel_gis_, [&](const auto& entry) {
        return std::ranges::find(seen, entry.first) == seen.end();
    });
    std::erase_if(voxel_objects_, [&](const auto& entry) { return entry.second->used != frame_; });

    std::vector<std::uint32_t> tops;
    std::vector<std::pair<entt::entity, std::uint64_t>> key;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    for (auto it = traced.begin(); it != traced.end();) {
        const render::Image& image = it->kept->atlas.image;
        if (height + image.height > render::kMaxTextureSize) {
            problems_.push_back({it->entity, "/components/VoxelLighting3D/subdiv",
                                 "leaves its light no room in the atlas it shares with the "
                                 "VoxelGIs made before it: lower its subdiv, or theirs"});
            it = traced.erase(it);
            continue;
        }
        tops.push_back(height);
        key.emplace_back(it->entity, it->kept->version);
        height += image.height;
        width = std::max(width, image.width);
        ++it;
    }
    if (traced.empty()) {
        destroy_voxel_gis();
        return;
    }
    if (key != voxel_atlas_key_) {
        std::vector<std::uint8_t> pixels(std::size_t{width} * height * 4, 0);
        for (std::size_t i = 0; i < traced.size(); ++i) {
            const render::Image& image = traced[i].kept->atlas.image;
            const std::size_t row = std::size_t{image.width} * 4;
            for (std::uint32_t y = 0; y < image.height; ++y) {
                std::copy_n(image.pixels.begin() + static_cast<std::ptrdiff_t>(y * row), row,
                            pixels.begin() +
                                static_cast<std::ptrdiff_t>((std::size_t{tops[i]} + y) *
                                                            std::size_t{width} * 4));
            }
        }
        Result<void> made;
        if (voxel_atlas_ != render::TextureId::None && width == voxel_atlas_width_ &&
            height == voxel_atlas_height_) {
            made = device_->update_texture(voxel_atlas_, pixels);
        } else {
            destroy_voxel_gis();
            auto created = device_->create_texture(
                {.width = width, .height = height, .filter = render::Filter::Linear}, pixels);
            if (created) {
                voxel_atlas_ = created.value();
                voxel_atlas_width_ = width;
                voxel_atlas_height_ = height;
            } else {
                made = created.error();
            }
        }
        if (!made) {
            problems_.push_back({traced.front().entity, "/components/VoxelLighting3D/data",
                                 "its light's atlas: " + made.error().message});
            destroy_voxel_gis();
            return;
        }
        voxel_atlas_key_ = std::move(key);
    }

    std::vector<render::VoxelGIProbe> probes;
    probes.reserve(traced.size());
    for (std::size_t i = 0; i < traced.size(); ++i) {
        const Traced& t = traced[i];
        const float normalization =
            env.attributes != entt::null ? env.exposure / t.kept->data->baked_exposure : 1.0F;
        render::VoxelGIProbe probe =
            voxel_gi_probe(*t.component, *t.kept->data, t.kept->atlas, t.place, normalization);
        for (std::uint32_t level = 0; level < probe.levels; ++level) {
            probe.placement.at(level)[1] += tops[i];
        }
        probes.push_back(probe);
    }
    const std::unordered_map<render::MeshId, Bounds> boxes = mesh_boxes();
    for (Draw& draw : draws_) {
        const render::Material3D& material = draw.material;
        if (draw.shadows == render::ShadowCasting::ShadowsOnly || material.terrain.enabled ||
            material.lightmap.texture != render::TextureId::None || material.capture.enabled) {
            continue;
        }
        const Bounds* draw_bounds = nullptr;
        if (!draw.cut.empty()) {
            draw_bounds = &draw.box;
        } else if (const auto box = boxes.find(draw.mesh); box != boxes.end()) {
            draw_bounds = &box->second;
        }
        if (draw_bounds == nullptr) {
            continue;
        }
        Bounds placed = placed_bounds(*draw_bounds, draw.transform);
        if (draw.multi && !draw.transforms.empty()) {
            placed = placed_bounds(*draw_bounds, draw.transforms.front());
            for (std::size_t i = 1; i < draw.transforms.size(); ++i) {
                const Bounds next = placed_bounds(*draw_bounds, draw.transforms[i]);
                placed.min.x = std::min(placed.min.x, next.min.x);
                placed.min.y = std::min(placed.min.y, next.min.y);
                placed.min.z = std::min(placed.min.z, next.min.z);
                placed.max.x = std::max(placed.max.x, next.max.x);
                placed.max.y = std::max(placed.max.y, next.max.y);
                placed.max.z = std::max(placed.max.z, next.max.z);
            }
        }
        render::VoxelGIShading shading{.atlas = voxel_atlas_, .probes = {}, .count = 0};
        for (std::size_t i = 0; i < traced.size() && shading.count < shading.probes.size(); ++i) {
            if (touches(placed, traced[i].box)) {
                shading.probes.at(shading.count++) = probes[i];
            }
        }
        if (shading.count > 0) {
            draw.material.voxel_gi = shading;
        }
    }
    if (fog.enabled) {
        fog.voxel_gi_atlas = voxel_atlas_;
        fog.voxel_gis.assign(
            probes.begin(), probes.begin() + static_cast<std::ptrdiff_t>(
                                                 std::min(probes.size(), render::kMaxFogVoxelGIs)));
    }
}

std::optional<Frame3D> Renderer::prepare(
    const world::World& world, float width, float height, double interpolation, render::Color clear,
    const render::ShadowSettings& shadows, double time,
    const render::DepthOfFieldSettings& depth_of_field, const render::SsaoSettings& ssao,
    const render::SsrSettings& ssr, const render::ReflectionAtlasSettings& reflection_atlas,
    render::RenderMethod method, bool voxel_gi_high_quality, bool use_taa,
    const std::optional<render::Fsr2Scaling>& fsr2, render::DecalFilter decal_filter,
    const render::VolumetricFogSettings& volumetric_fog, float mesh_lod_threshold,
    const render::OcclusionCulling& occlusion, const render::RayTracing3D& ray_tracing,
    bool path_traced, const std::optional<render::MeshBlendSettings>& mesh_blend) {
    ++frame_;
    draws_.clear();
    problems_.clear();
    lights_ = 0;
    occluded_ = 0;
    out_of_range_ = 0;
    virtual_tiles_ = 0;
    virtual_tiles_baked_ = 0;
    drawn_tiles_.clear();
    clusters_culled_ = 0;
    const auto& ecs = world.ecs();
    const world::Tree3D tree(world);
    const entt::entity camera = scene3d::current_camera(world, tree);
    if (camera == entt::null) {
        clear_persistent_draws();
        for (auto it = shared_.begin(); it != shared_.end();) {
            device_->destroy_mesh(it->second.id);
            it = shared_.erase(it);
        }
        for (const auto& [key, texture] : embedded_) {
            device_->destroy_texture(texture.id);
        }
        embedded_.clear();
        cached_.clear();
        for (const auto& [key, skinned] : skinned_) {
            device_->destroy_mesh(skinned.id);
            device_->destroy_skin(skinned.skin);
        }
        skinned_.clear();
        destroy_cuts(false);
        for (const auto& [key, kept] : particle_meshes_) {
            device_->destroy_mesh(kept.id);
        }
        particle_meshes_.clear();
        particle_shapes_.clear();
        for (const auto& [entity, system] : gpu_particles_) {
            device_->destroy_particles_3d(system.id);
        }
        gpu_particles_.clear();
        lit_.clear();
        destroy_lightmaps(false);
        probe_sources_.clear();
        captured_.clear();
        model_centers_.clear();
        voxel_gis_.clear();
        voxel_objects_.clear();
        destroy_voxel_gis();
        exposure_version_ = 0;
        drawn_.clear();
        drawn_multi_.clear();
        hzb_origin_revision_ = next_hzb_origin_revision();
        return std::nullopt;
    }

    world::Tree3D::Locals locals;
    const auto t = static_cast<float>(std::clamp(interpolation, 0.0, 1.0));
    if (t < 1.0F) {
        for (const auto& [entity, was] : before_) {
            const auto* now =
                world.valid(entity) ? ecs.try_get<world::Transform3D>(entity) : nullptr;
            if (now == nullptr) {
                continue;
            }
            const Quat rotation = world::quaternion(now->rotation);
            if (was.position == now->position && was.rotation == rotation &&
                was.scale == now->scale) {
                continue;
            }
            world::Affine3D local = world::rotation_basis(world::nlerp(was.rotation, rotation, t));
            const Vec3 scale = was.scale + scaled(now->scale - was.scale, t);
            local.x = scaled(local.x, scale.x);
            local.y = scaled(local.y, scale.y);
            local.z = scaled(local.z, scale.z);
            local.origin = was.position + scaled(now->position - was.position, t);
            locals.emplace(entity, local);
        }
    }
    render_origin_ =
        render_origin_for(view_ ? view_->eye.origin : tree.global(camera, locals).origin);
    const auto global = [&](entt::entity entity) {
        world::Affine3D placed = tree.global(entity, locals);
        placed.origin = placed.origin - render_origin_;
        return placed;
    };

    Frame3D frame;
    frame.camera = camera;
    const std::shared_ptr<const PipelineFile> pipeline_file = load_pipeline(world, camera);
    if (pipeline_file != nullptr) {
        frame.pipeline_passes = pipeline_file->passes;
        frame.scene.pipeline_order = pipeline_file->order;
    }
    const bool shadows_off = pipeline_pass_off(frame.pipeline_passes, "shadows");
    const bool sky_off = pipeline_pass_off(frame.pipeline_passes, "sky");
    const bool probes_off = pipeline_pass_off(frame.pipeline_passes, "probes");
    const bool ray_tracing_off = pipeline_pass_off(frame.pipeline_passes, "ray_tracing");
    const bool motion_blur_off = pipeline_pass_off(frame.pipeline_passes, "motion_blur");
    const bool scaling_off = pipeline_pass_off(frame.pipeline_passes, "scaling");
    const auto& lens = ecs.get<const world::Camera3D>(camera);
    const float aspect = width > 0.0F && height > 0.0F ? width / height : 1.0F;
    CameraView view = view_ ? *view_ : camera_view(lens, global(camera), aspect);
    if (view_ && render_origin_ != Vec3{}) {
        view.eye.origin = view.eye.origin - render_origin_;
        view.view = view.eye.inverse().matrix();
    }
    const world::Affine3D camera_global = view_ ? view.eye : global(camera);
    camera_place_ = camera_global;
    frame.scene.camera = view.view;
    frame.scene.projection = view.projection;
    const Environment env = environment(world, clear, camera);
    frame.clear = env.background;
    frame.scene.ambient = env.ambient;
    frame.scene.ambient_energy = env.ambient_energy;
    frame.scene.post = env.post;
    if (env.post.auto_exposure) {
        if (exposure_version_ == 0 || env.attributes != exposure_entity_ || time < exposure_time_) {
            exposure_version_ = ++exposure_versions;
            exposure_entity_ = env.attributes;
            exposure_time_ = time;
        }
        const float speed = ecs.get<const world::CameraLens>(env.attributes).auto_exposure_speed;
        frame.scene.post.auto_exposure_adjust = speed * static_cast<float>(time - exposure_time_);
        frame.scene.post.auto_exposure_version = exposure_version_;
        exposure_time_ = time;
    } else {
        exposure_version_ = 0;
    }
    frame.scene.post.depth_of_field = depth_of_field;
    frame.scene.ssao = env.ssao;
    frame.scene.ssao.settings = ssao;
    frame.scene.ssr = env.ssr;
    frame.scene.ssr.settings = ssr;
    frame.scene.volumetric_fog = env.volumetric_fog;
    frame.scene.sdfgi = env.sdfgi;
    frame.scene.volumetric_fog.settings = volumetric_fog;
    if (frame.scene.post.film_grain > 0.0F) {
        frame.scene.post.film_grain_seed = static_cast<std::uint32_t>(
            static_cast<std::int64_t>(std::floor(time * 60.0)) & 0xFFFFFF);
    }
    if (depth_of_field.use_jitter) {
        frame.scene.post.dof_jitter_seed = static_cast<float>(time - std::floor(time)) * 1000.0F;
    }
    if (env.post.adjustments && !env.color_correction.empty()) {
        auto lut = textures_(env.color_correction, render::Filter::Linear, false, 1, false,
                             render::MipMode::Linear);
        const char* const field = "/components/Environment3D/adjustment_color_correction";
        if (!lut) {
            problems_.push_back({env.entity, field, lut.error().message});
        } else if (lut.value().height != 1 &&
                   lut.value().width != lut.value().height * lut.value().height) {
            problems_.push_back(
                {env.entity, field,
                 "a color correction texture is 1 pixel tall, or as wide as its height squared, "
                 "not " +
                     std::to_string(lut.value().width) + "x" + std::to_string(lut.value().height)});
        } else {
            frame.scene.post.color_correction = lut.value().id;
        }
    }
    frame.scene.sky = env.sky;
    if (sky_off) {
        frame.scene.sky.kind = render::SkyKind::None;
    }
    if (env.sky.clouds.enabled && !sky_off) {
        frame.scene.sky.time = static_cast<float>(time);
    }
    frame.scene.sky.origin = {static_cast<float>(render_origin_.x),
                              static_cast<float>(render_origin_.y),
                              static_cast<float>(render_origin_.z)};
    frame.scene.fog = env.fog;
    frame.scene.fog.height -= static_cast<float>(render_origin_.y);
    frame.scene.radiance = env.radiance;
    frame.scene.radiance.ggx_samples = ggx_samples_;
    problems_.insert(problems_.end(), env.problems.begin(), env.problems.end());
    const bool needs_sky_data =
        frame.scene.sky.kind != render::SkyKind::None || env.radiance.kind != render::SkyKind::None;
    if (needs_sky_data) {
        frame.scene.sky.lights = sky_lights(world, tree, global);
        for (render::SkyLight& sun : frame.scene.sky.lights) {
            sun.energy *= env.exposure;
        }
    }
    if (needs_sky_data && !env.sky_texture.empty()) {
        auto texture =
            textures_(env.sky_texture, env.sky_filter, false, 1, false, render::MipMode::Linear);
        if (!texture) {
            problems_.push_back({env.entity, env.sky_texture_field, texture.error().message});
        } else if (env.sky_material == render::SkyKind::Procedural) {
            frame.scene.sky.procedural.sky_cover = texture.value().id;
        } else if (env.sky_material == render::SkyKind::Physical) {
            frame.scene.sky.physical.night_sky = texture.value().id;
        } else {
            frame.scene.sky.panorama.panorama = texture.value().id;
        }
    }
    std::vector<entt::entity> light_entities;
    frame.scene.lights = scene3d::lights(world, tree, global, &light_entities);
    for (render::Light3D& light : frame.scene.lights) {
        light.energy *= env.exposure;
        if (shadows_off) {
            light.shadow = false;
        }
    }
    add_projectors(world, light_entities, time, frame.scene.lights);
    frame.scene.shadows = shadows;
    frame.scene.voxel_gi_high_quality = voxel_gi_high_quality;
    frame.scene.camera_layer_mask = lens.layer_filter;
    capture_time_ = time;
    const EffectLayers effect_layers = add_effects(world, camera, pipeline_file, method, frame);
    const std::uint32_t gather_layers = lens.layer_filter | effect_layers.mesh_pass;
    world::Camera3D gather_lens = lens;
    gather_lens.layer_filter = gather_layers;
    const bool taa_on = use_taa && !pipeline_pass_off(frame.pipeline_passes, "taa");
    const render::RayTracing3D active_ray_tracing =
        ray_tracing_off ? render::RayTracing3D{} : ray_tracing;
    const bool active_path_traced = !ray_tracing_off && path_traced;
    const bool active_fsr2 = !scaling_off && fsr2.has_value();
    frame.scene.use_taa = taa_on;
    frame.scene.mesh_lod_threshold = active_path_traced ? 0.0F : mesh_lod_threshold;
    frame.scene.frame_generation = !scaling_off && frame_generation_;
    frame.scene.frame_generator = scaling_off ? std::string{} : frame_generator_;
    frame.scene.ray_tracing = active_ray_tracing;
    frame.scene.fsr2 = scaling_off ? std::nullopt : fsr2;
    if (motion_blur_off) {
        frame.scene.post.motion_blur = 0.0F;
    }
    lights_ = frame.scene.lights.size();
    find_lightmaps(world, env.exposure, global);
    frame.scene.decals.filter = decal_filter;
    if (method == render::RenderMethod::ForwardPlus) {
        if (!pipeline_pass_off(frame.pipeline_passes, "decals")) {
            add_decals(world, tree, global, lens.layer_filter, env.exposure, frame.scene.decals);
        }
        add_splats(world, tree, global, lens.layer_filter, frame.scene.splats);
    }
    if (method == render::RenderMethod::ForwardPlus && frame.scene.volumetric_fog.enabled &&
        !pipeline_pass_off(frame.pipeline_passes, "volumetric_fog")) {
        add_fog_volumes(world, tree, global, lens.layer_filter, frame.scene.volumetric_fog.volumes);
    }

    for (const entt::entity entity : made<world::Model3D>(world)) {
        const auto& instance = ecs.get<const world::Model3D>(entity);
        if (!tree.visible(entity)) {
            continue;
        }
        const std::optional<render::ShadowCasting> cast =
            casting_for(instance.cast_shadow, instance.layers, gather_layers);
        if (!cast) {
            continue;
        }
        render::ShadowCasting casting = *cast;
        if (draws_damaged(world, entity)) {
            add_piece(world, entity, instance, global(entity), casting);
            continue;
        }
        if (!instance.mesh.empty()) {
            add_model(world, entity, instance, global(entity), global, casting, t);
            continue;
        }
        const std::optional<Primitive> primitive = drawable(world, entity, problems_);
        if (!primitive) {
            continue;
        }
        auto mesh = mesh_for(world, entity, *primitive);
        if (!mesh) {
            const std::string name(kPrimitiveNames[primitive->index()]);
            problems_.push_back({entity, "/components/" + name, mesh.error().message});
            continue;
        }
        Draw draw;
        draw.key = {entity, DrawKind::Shape, 0, 0, 0};
        draw.mesh = mesh.value();
        draw.transform = global(entity).matrix();
        draw.entity = entity;
        std::shared_ptr<const SoftBodyPose> soft;
        if (ecs.all_of<world::SoftBody3D>(entity)) {
            soft = soft_body_pose(world, entity);
        }
        if (soft != nullptr) {
            auto moved = soft_mesh("soft:" + std::string(world.id_of(entity)), *primitive, soft);
            if (!moved) {
                problems_.push_back({entity, "/components/SoftBody3D", moved.error().message});
                continue;
            }
            if (moved.value() == render::MeshId::None) {
                continue;
            }
            draw.mesh = moved.value();
            draw.transform = world::Affine3D{.origin = Vec3{} - render_origin_}.matrix();
        }
        bool shadows_disabled = false;
        if (auto override = override_material(world, entity, instance, shadows_disabled)) {
            draw.material = *override;
        }
        if (const auto* standard = ecs.try_get<world::Surface3D>(entity);
            standard != nullptr && instance.material.empty() && soft == nullptr) {
            face_camera(*standard, global(entity), draw);
        }
        if (shadows_disabled && casting == render::ShadowCasting::On) {
            casting = render::ShadowCasting::Off;
        }
        if (instance.lighting_mode == "dynamic") {
            const Shared& shared = shared_.at(cached_.at(entity).key);
            draw.material.capture = capture(entity, global(entity).apply(shared.center));
        } else if (instance.lighting_mode == "static" && soft == nullptr) {
            const LitSource source{.key = "primitive:" + cached_.at(entity).key,
                                   .make = [&primitive](std::vector<render::Vertex3D>& vertices,
                                                        std::vector<std::uint32_t>& indices) {
                                       if (auto data = make_mesh(*primitive)) {
                                           vertices = std::move(data.value().vertices);
                                           indices = std::move(data.value().indices);
                                       }
                                   }};
            render::MeshId lit = render::MeshId::None;
            if (const render::LightmapShading* lightmap =
                    lit_surface(entity, 0, source, 0, kAllIndices, lit)) {
                draw.mesh = lit;
                draw.material.lightmap = *lightmap;
            }
        }
        draw.layers = instance.layers;
        draw.shadows = casting;
        draws_.push_back(draw);
    }
    for (const entt::entity entity : made<world::ModelInstances3D>(world)) {
        if (tree.visible(entity)) {
            add_multimesh(world, entity, global(entity), global, gather_layers, t);
        }
    }
    for (const entt::entity entity : made<world::Foliage3D>(world)) {
        if (tree.visible(entity)) {
            add_foliage(world, entity, global(entity), global, camera_global, gather_layers, t);
        }
    }
    for (const entt::entity root : csg_roots(world, tree)) {
        if (tree.visible(root)) {
            add_csg(world, tree, root, global(root), gather_layers);
        }
    }
    for (const entt::entity entity : made<world::SplineMesh3D>(world)) {
        if (tree.visible(entity)) {
            add_spline_mesh(world, entity, global, gather_layers);
        }
    }
    for (const entt::entity entity : made<world::BlockMap3D>(world)) {
        if (tree.visible(entity)) {
            add_gridmap(world, entity, global(entity), gather_layers);
        }
    }
    for (const entt::entity entity : made<world::Emitter3D>(world)) {
        if (tree.visible(entity)) {
            add_particles(world, entity, global(entity), camera_global, gather_layers, t);
        }
    }
    for (const entt::entity entity : made<world::Hair3D>(world)) {
        if (tree.visible(entity)) {
            add_hair(world, tree, entity, gather_layers, t);
        }
    }
    for (const entt::entity entity : made<world::Fluid3D>(world)) {
        if (tree.visible(entity)) {
            add_fluid(world, entity, gather_layers, frame.scene);
        }
    }
    for (const entt::entity entity : made<world::Grains3D>(world)) {
        if (tree.visible(entity)) {
            add_grains(world, entity, gather_layers);
        }
    }
    if (!ecs.view<const world::Water3D>().empty()) {
        const double water_time = world::water_time(world, t);
        for (const world::WaterBody& body : world::water_bodies(world, false)) {
            if (tree.visible(body.entity)) {
                add_water(body, gather_layers, water_time);
            }
        }
    }
    for (const entt::entity entity : made<world::GpuEmitter3D>(world)) {
        if (tree.visible(entity)) {
            add_gpu_particles(world, entity, global(entity), view, gather_layers, t);
        }
    }
    prepare_virtual_textures(world, tree, global);
    for (const entt::entity entity : made<world::Terrain3D>(world)) {
        if (tree.visible(entity)) {
            add_terrain(world, entity, global(entity), camera_global, gather_lens);
        }
    }
    virtual_tiles_ = drawn_tiles_.size();
    if (method == render::RenderMethod::ForwardPlus) {
        trace_voxel_gis(world, tree, global, env, frame.scene.volumetric_fog);
    } else {
        voxel_gis_.clear();
        voxel_objects_.clear();
        destroy_voxel_gis();
    }
    if (env.exposure != 1.0F || physical_light_units(world)) {
        const bool units = physical_light_units(world);
        for (Draw& draw : draws_) {
            draw.material.emission_energy *=
                env.exposure * (units ? draw.material.emission_intensity : 1.0F);
        }
        for (render::MeshPass3D& pass : frame.scene.mesh_passes) {
            if (pass.override_material.has_value()) {
                pass.override_material->emission_energy *=
                    env.exposure * (units ? pass.override_material->emission_intensity : 1.0F);
            }
        }
    }
    disambiguate_draw_keys();
    std::map<std::pair<entt::entity, std::size_t>, std::array<float, 16>> drawn;
    std::unordered_map<DrawKey, std::vector<render::Mat4>, DrawKeyHash> drawn_multi;
    const bool has_cuts =
        std::ranges::any_of(draws_, [](const Draw& draw) { return !draw.cut.empty(); });
    const bool moving = taa_on || active_fsr2 || frame.scene.frame_generation ||
                        frame.scene.post.motion_blur > 0.0F;
    const bool track_hzb = !active_path_traced && !frame.scene.capture.has_value();
    if ((moving && method == render::RenderMethod::ForwardPlus) || has_cuts || track_hzb) {
        std::map<entt::entity, std::size_t> counts;
        for (Draw& draw : draws_) {
            if (draw.multi) {
                if (!moving && !track_hzb) {
                    continue;
                }
                if (const auto found = drawn_multi_.find(draw.key); found != drawn_multi_.end()) {
                    const std::vector<render::Mat4>& prev = found->second;
                    std::vector<render::Mat4> previous(draw.transforms.size());
                    bool any_moved = false;
                    const Vec3 shift = drawn_origin_ - render_origin_;
                    const bool shifted = drawn_origin_ != render_origin_;
                    for (std::size_t i = 0; i < draw.transforms.size(); ++i) {
                        if (i < prev.size()) {
                            render::Mat4 before = prev[i];
                            if (shifted) {
                                before[12] += static_cast<float>(shift.x);
                                before[13] += static_cast<float>(shift.y);
                                before[14] += static_cast<float>(shift.z);
                            }
                            previous[i] = before;
                            if (before != draw.transforms[i]) {
                                any_moved = true;
                            }
                        } else {
                            previous[i] = draw.transforms[i];
                        }
                    }
                    if (any_moved) {
                        draw.previous_transforms = std::move(previous);
                    }
                }
                drawn_multi.emplace(draw.key, draw.transforms);
                continue;
            }
            const std::pair key{draw.entity, counts[draw.entity]++};
            if (!moving && draw.cut.empty() && !track_hzb) {
                continue;
            }
            if (const auto found = drawn_.find(key); found != drawn_.end()) {
                std::array<float, 16> before = found->second;
                if (drawn_origin_ != render_origin_) {
                    const Vec3 shift = drawn_origin_ - render_origin_;
                    before[12] += static_cast<float>(shift.x);
                    before[13] += static_cast<float>(shift.y);
                    before[14] += static_cast<float>(shift.z);
                }
                if (before != draw.transform) {
                    draw.previous = before;
                }
            }
            drawn.emplace(key, draw.transform);
        }
    }
    if (drawn_origin_ != render_origin_) {
        hzb_origin_revision_ = next_hzb_origin_revision();
    }
    frame.scene.hzb_origin_revision = hzb_origin_revision_;
    drawn_ = std::move(drawn);
    drawn_multi_ = std::move(drawn_multi);
    drawn_origin_ = render_origin_;
    const double step = moving && drawn_time_ && *drawn_time_ <= time ? time - *drawn_time_ : 0.0;
    const world::WindField wind(world, tree);
    const double wind_time = world::wind_time(world);
    for (Draw& draw : draws_) {
        if (draw.material.shader != render::ShaderId::None) {
            auto& clock = draw.material.shader_constants.at(render::kShaderTimeConstant);
            clock[1] = clock[0] - static_cast<float>(step);
            Vec3 blowing;
            if (!wind.empty()) {
                const Vec3 at = render_origin_ +
                                Vec3{draw.transform[12], draw.transform[13], draw.transform[14]};
                blowing = wind.at(at, wind_time);
            }
            draw.material.shader_constants.at(render::kShaderWindConstant) = {
                static_cast<float>(blowing.x), static_cast<float>(blowing.y),
                static_cast<float>(blowing.z), 0.0F};
        }
    }
    for (render::MeshPass3D& pass : frame.scene.mesh_passes) {
        if (pass.override_material.has_value() &&
            pass.override_material->shader != render::ShaderId::None) {
            auto& clock = pass.override_material->shader_constants.at(render::kShaderTimeConstant);
            clock[1] = clock[0] - static_cast<float>(step);
            Vec3 blowing;
            if (!wind.empty()) {
                blowing = wind.at(render_origin_, wind_time);
            }
            pass.override_material->shader_constants.at(render::kShaderWindConstant) = {
                static_cast<float>(blowing.x), static_cast<float>(blowing.y),
                static_cast<float>(blowing.z), 0.0F};
        }
    }
    drawn_time_ = time;
    hide_out_of_range(world, camera_global.origin,
                      [&](entt::entity entity) { return global(entity).origin; });
    if (mesh_blend.has_value() && !pipeline_pass_off(frame.pipeline_passes, "mesh_blend")) {
        apply_mesh_blend(world, *mesh_blend, false);
    }
    sync_persistent_draws(false, true);
    for (auto it = shared_.begin(); it != shared_.end();) {
        if (it->second.used != frame_) {
            device_->destroy_mesh(it->second.id);
            it = shared_.erase(it);
        } else {
            ++it;
        }
    }
    std::erase_if(cached_, [&](const auto& entry) { return !shared_.contains(entry.second.key); });
    destroy_cuts(true);
    for (auto it = skinned_.begin(); it != skinned_.end();) {
        if (it->second.used != frame_) {
            device_->destroy_mesh(it->second.id);
            device_->destroy_skin(it->second.skin);
            it = skinned_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = particle_meshes_.begin(); it != particle_meshes_.end();) {
        if (it->second.used != frame_) {
            device_->destroy_mesh(it->second.id);
            it = particle_meshes_.erase(it);
        } else {
            ++it;
        }
    }
    std::erase_if(particle_shapes_,
                  [&](const auto& entry) { return entry.second.second != frame_; });
    for (auto it = gpu_particles_.begin(); it != gpu_particles_.end();) {
        if (it->second.used != frame_) {
            device_->destroy_particles_3d(it->second.id);
            it = gpu_particles_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = embedded_.begin(); it != embedded_.end();) {
        if (it->second.used != frame_) {
            device_->destroy_texture(it->second.id);
            it = embedded_.erase(it);
        } else {
            ++it;
        }
    }
    destroy_lightmaps(true);
    std::erase_if(captured_, [&](const auto& entry) { return entry.second.used != frame_; });
    std::erase_if(model_centers_, [&](const auto& entry) { return entry.second.second != frame_; });
    std::erase_if(bent_, [&](const auto& entry) { return entry.second.used != frame_; });
    const bool rays = active_path_traced || active_ray_tracing.shadows ||
                      active_ray_tracing.ambient_occlusion || active_ray_tracing.reflections ||
                      active_ray_tracing.global_illumination;
    const bool allow_gpu_clusters = !rays && !frame.scene.sdfgi.enabled;
    if (!probes_off) {
        if (auto reflected =
                reflect(world, frame, clear, reflection_atlas, method, !allow_gpu_clusters);
            !reflected) {
            problems_.push_back({.entity = camera,
                                 .path = "ReflectionProbe",
                                 .message = reflected.error().message});
        }
    }
    cull_occluded(world, tree, view, lens, width, height, occlusion, effect_layers.non_less_depth);
    const bool cull_clusters =
        cluster_culling_ && allow_gpu_clusters && lens.projection != "orthogonal";
    pick_lods(camera_global.origin, frame.scene.camera, view.projection, width,
              frame.scene.mesh_lod_threshold, mesh_lod_threshold, true,
              cull_clusters ? &view : nullptr, allow_gpu_clusters, effect_layers.non_less_depth,
              effect_layers.keep_all_faces, effect_layers.keep_all_clusters);
    frame.scene.sync_cluster_feedback = !cluster_streaming_.async_reads || sync_cluster_streaming_;
    sync_persistent_draws(true, true);
    return frame;
}

void Renderer::add_projectors(const world::World& world, const std::vector<entt::entity>& entities,
                              double time, std::vector<render::Light3D>& lights) {
    for (Projector& projector : projectors_) {
        projector.used = false;
    }
    for (std::size_t i = 0; i < lights.size() && i < entities.size(); ++i) {
        render::Light3D& light = lights[i];
        const entt::entity entity = entities[i];
        const std::string* texture_path = nullptr;
        const std::string* ies_path = nullptr;
        Vec2 scroll;
        std::string component;
        if (const auto* omni = world.ecs().try_get<const world::PointLight3D>(entity);
            omni != nullptr && light.type == render::LightType::Omni) {
            texture_path = &omni->light_projector;
            ies_path = &omni->light_ies;
            scroll = omni->light_projector_scroll;
            component = "PointLight3D";
        } else if (const auto* spot = world.ecs().try_get<const world::SpotLight3D>(entity);
                   spot != nullptr && light.type == render::LightType::Spot) {
            texture_path = &spot->light_projector;
            ies_path = &spot->light_ies;
            scroll = spot->light_projector_scroll;
            component = "SpotLight3D";
        }
        if (texture_path == nullptr || (texture_path->empty() && ies_path->empty())) {
            continue;
        }
        const std::string at = "/components/" + component + "/";
        std::shared_ptr<const render::Image> texture;
        if (!texture_path->empty()) {
            Result<std::shared_ptr<const render::Image>> read =
                make_error(ErrorCode::NotFound, "this renderer reads no images for projectors");
            if (images_) {
                read = images_(*texture_path);
            }
            if (!read) {
                problems_.push_back({.entity = entity,
                                     .path = at + "light_projector",
                                     .message = read.error().message});
                continue;
            }
            texture = read.value();
            if (texture == nullptr || texture->width == 0 || texture->height == 0 ||
                texture->width > render::kMaxTextureSize ||
                texture->height > render::kMaxTextureSize ||
                texture->pixels.size() != std::size_t{texture->width} * texture->height * 4) {
                problems_.push_back({.entity = entity,
                                     .path = at + "light_projector",
                                     .message = "is not RGBA8 pixels, 1 to " +
                                                std::to_string(render::kMaxTextureSize) +
                                                " texels across"});
                continue;
            }
        }
        std::shared_ptr<const render::IesProfile> ies;
        if (!ies_path->empty()) {
            Result<std::shared_ptr<const render::IesProfile>> read =
                make_error(ErrorCode::NotFound, "this renderer reads no IES profiles");
            if (ies_) {
                read = ies_(*ies_path);
            }
            if (!read) {
                problems_.push_back(
                    {.entity = entity, .path = at + "light_ies", .message = read.error().message});
                continue;
            }
            ies = read.value();
        }
        if (ies == nullptr) {
            light.projector = texture;
        } else {
            const float angle = light.type == render::LightType::Spot ? light.spot_angle : 0.0F;
            auto found = std::ranges::find_if(projectors_, [&](const Projector& p) {
                return p.texture == texture && p.ies == ies && p.spot_angle == angle;
            });
            if (found == projectors_.end()) {
                constexpr std::uint32_t kIesSize = 64;
                render::Image baked = light.type == render::LightType::Spot
                                          ? render::bake_ies_spot(*ies, angle, kIesSize)
                                          : render::bake_ies_omni(*ies, kIesSize);
                if (texture != nullptr) {
                    baked = multiply_projector(baked, *texture);
                }
                projectors_.push_back(
                    {.texture = texture,
                     .ies = ies,
                     .spot_angle = angle,
                     .image = std::make_shared<const render::Image>(std::move(baked)),
                     .used = false});
                found = projectors_.end() - 1;
            }
            found->used = true;
            light.projector = found->image;
        }
        for (std::size_t k = 0; k < 2; ++k) {
            const double rate = k == 0 ? double{scroll.x} : double{scroll.y};
            const double moved = rate * time;
            light.projector_offset.at(k) = static_cast<float>(moved - std::floor(moved));
        }
    }
    std::erase_if(projectors_, [](const Projector& p) { return !p.used; });
}

void Renderer::add_decals(const world::World& world, const world::Tree3D& tree,
                          const std::function<world::Affine3D(entt::entity)>& global,
                          std::uint32_t cull_mask, float exposure, render::Decals3D& out) {
    std::vector<entt::entity> entities;
    for (const entt::entity entity : made<world::Decal>(world)) {
        const auto& decal = world.ecs().get<const world::Decal>(entity);
        if (!tree.visible(entity) || (decal.layers & cull_mask) == 0 ||
            under_virtual_texture(world, tree, entity)) {
            continue;
        }
        bool loaded = true;
        const auto image = [&](const char* field,
                               const std::string& path) -> std::shared_ptr<const render::Image> {
            if (path.empty()) {
                return nullptr;
            }
            Result<std::shared_ptr<const render::Image>> read =
                make_error(ErrorCode::NotFound, "this renderer reads no images for decals");
            if (images_) {
                read = images_(path);
            }
            if (!read) {
                problems_.push_back({.entity = entity,
                                     .path = std::string("/components/Decal/") + field,
                                     .message = read.error().message});
                loaded = false;
                return nullptr;
            }
            return read.value();
        };
        render::Decal3D d;
        d.transform = global(entity).matrix();
        d.size = {static_cast<float>(decal.size.x), static_cast<float>(decal.size.y),
                  static_cast<float>(decal.size.z)};
        d.albedo = image("texture_albedo", decal.texture_albedo);
        d.normal = image("texture_normal", decal.texture_normal);
        d.orm = image("texture_orm", decal.texture_orm);
        d.emission = image("texture_emission", decal.texture_emission);
        d.emission_energy = decal.emission_energy * exposure;
        d.modulate = {decal.tint.x, decal.tint.y, decal.tint.z, decal.tint.w};
        d.albedo_mix = decal.albedo_mix;
        d.normal_fade = std::clamp(decal.normal_fade, 0.0F, 1.0F);
        d.upper_fade = std::max(decal.upper_fade, 0.0F);
        d.lower_fade = std::max(decal.lower_fade, 0.0F);
        d.distance_fade = decal.distance_fade_enabled;
        d.distance_fade_begin = decal.distance_fade_begin;
        d.distance_fade_length = std::max(decal.distance_fade_length, 0.0F);
        d.cull_mask = decal.layer_filter;
        d.sorting_offset = decal.sorting_offset;
        if (!loaded) {
            continue;
        }
        if (auto checked = render::check_decal(d); !checked) {
            problems_.push_back({.entity = entity,
                                 .path = "/components/Decal",
                                 .message = checked.error().message});
            continue;
        }
        out.decals.push_back(std::move(d));
        entities.push_back(entity);
    }
    if (render::check_decals(out)) {
        return;
    }
    render::Decals3D kept{.decals = {}, .filter = out.filter};
    for (std::size_t i = 0; i < out.decals.size(); ++i) {
        kept.decals.push_back(std::move(out.decals[i]));
        if (auto checked = render::check_decals(kept); !checked) {
            kept.decals.pop_back();
            problems_.push_back({.entity = entities[i],
                                 .path = "/components/Decal",
                                 .message = checked.error().message});
        }
    }
    out = std::move(kept);
}

namespace {

render::FogVolumeShape fog_volume_shape(const std::string& shape) {
    if (shape == "ellipsoid") {
        return render::FogVolumeShape::Ellipsoid;
    }
    if (shape == "cone") {
        return render::FogVolumeShape::Cone;
    }
    if (shape == "cylinder") {
        return render::FogVolumeShape::Cylinder;
    }
    return shape == "world" ? render::FogVolumeShape::World : render::FogVolumeShape::Box;
}

}

void Renderer::add_fog_volumes(const world::World& world, const world::Tree3D& tree,
                               const std::function<world::Affine3D(entt::entity)>& global,
                               std::uint32_t cull_mask, std::vector<render::FogVolume3D>& out) {
    const entt::registry& ecs = world.ecs();
    for (const entt::entity entity : made<world::FogVolume>(world)) {
        const auto& volume = ecs.get<const world::FogVolume>(entity);
        if (!tree.visible(entity) || (volume.layers & cull_mask) == 0) {
            continue;
        }
        if (out.size() == render::kMaxFogVolumes) {
            problems_.push_back({.entity = entity,
                                 .path = "/components/FogVolume",
                                 .message = "a frame draws at most " +
                                            std::to_string(render::kMaxFogVolumes) +
                                            " fog volumes; this one is left out"});
            continue;
        }
        render::FogVolume3D v;
        v.transform = global(entity).matrix();
        v.size = {static_cast<float>(std::max<real_t>(volume.size.x, 0.0F)),
                  static_cast<float>(std::max<real_t>(volume.size.y, 0.0F)),
                  static_cast<float>(std::max<real_t>(volume.size.z, 0.0F))};
        v.shape = fog_volume_shape(volume.shape);
        if (const auto* material = ecs.try_get<const world::FogVolumeLook>(entity)) {
            v.material = true;
            v.density = material->density;
            v.albedo = {material->albedo.x, material->albedo.y, material->albedo.z};
            v.emission = {material->emission.x, material->emission.y, material->emission.z};
            v.height_falloff = std::max(material->height_falloff, 0.0F);
            v.edge_fade = std::max(material->edge_fade, 0.0F);
        }
        out.push_back(v);
    }
}

namespace {

render::ReflectionAmbient reflection_ambient(const std::string& mode) {
    if (mode == "color") {
        return render::ReflectionAmbient::Color;
    }
    return mode == "disabled" ? render::ReflectionAmbient::Disabled
                              : render::ReflectionAmbient::Environment;
}

}

Result<void> Renderer::reflect(const world::World& world, Frame3D& frame, render::Color clear,
                               const render::ReflectionAtlasSettings& settings,
                               render::RenderMethod method, bool force_cpu_cuts) {
    const auto& ecs = world.ecs();
    const world::Tree3D tree(world);
    const auto relative = [this](world::Affine3D placed) {
        placed.origin = placed.origin - render_origin_;
        return placed;
    };
    struct Found {
        entt::entity entity;
        const world::ReflectionProbe* probe;
        world::Affine3D place;
        float extent;
    };
    std::vector<Found> found;
    if (method == render::RenderMethod::ForwardPlus) {
        for (const auto [entity, probe] : ecs.view<const world::ReflectionProbe>().each()) {
            if (!ecs.all_of<world::Transform3D>(entity) || !tree.visible(entity)) {
                continue;
            }
            const Vec3 half = scaled(probe.size, 0.5F);
            found.push_back({.entity = entity,
                             .probe = &probe,
                             .place = relative(orthonormalized(tree.global(entity))),
                             .extent = to_float(std::sqrt((half.x * half.x) + (half.y * half.y) +
                                                          (half.z * half.z)))});
        }
    }
    std::ranges::sort(found, [](const Found& a, const Found& b) {
        return a.extent != b.extent ? a.extent > b.extent
                                    : entt::to_integral(a.entity) < entt::to_integral(b.entity);
    });
    const std::uint32_t most = std::min(settings.reflection_count, render::kMaxReflectionCubes);
    const auto wanted = static_cast<std::uint32_t>(std::min<std::size_t>(found.size(), most));
    const std::uint32_t cubes = wanted == 0 ? 0 : std::min(std::bit_ceil(wanted), most);
    if (cubes != atlas_cubes_ || (cubes > 0 && settings.reflection_size != atlas_size_)) {
        if (atlas_ != render::TextureId::None) {
            device_->destroy_texture(atlas_);
        }
        atlas_ = render::TextureId::None;
        atlas_cubes_ = 0;
        probe_slots_.clear();
        if (cubes > 0) {
            auto made = device_->create_texture({.width = settings.reflection_size,
                                                 .height = settings.reflection_size,
                                                 .cubes = cubes},
                                                {});
            if (!made) {
                return made.error();
            }
            atlas_ = made.value();
            atlas_size_ = settings.reflection_size;
            atlas_cubes_ = cubes;
        }
    }
    std::erase_if(probe_slots_, [&](const auto& entry) {
        return std::ranges::none_of(found, [&](const Found& f) { return f.entity == entry.first; });
    });
    std::vector<bool> taken(atlas_cubes_, false);
    for (const auto& [entity, slot] : probe_slots_) {
        taken.at(slot.cube) = true;
    }
    for (const Found& f : found) {
        if (probe_slots_.contains(f.entity)) {
            continue;
        }
        const auto free = std::ranges::find(taken, false);
        if (free == taken.end()) {
            continue;
        }
        *free = true;
        probe_slots_[f.entity] = {
            .cube = static_cast<std::uint32_t>(std::distance(taken.begin(), free)), .drawn = {}};
    }

    render::Reflections3D& reflections = frame.scene.reflections;
    reflections = {.atlas = atlas_, .probes = {}, .exposure = 1.0F};
    for (const Found& f : found) {
        const auto slot = probe_slots_.find(f.entity);
        if (slot == probe_slots_.end()) {
            continue;
        }
        const world::ReflectionProbe& p = *f.probe;
        const std::array<float, 16> transform = f.place.matrix();
        const ProbeKey key{.transform = transform,
                           .size = p.size,
                           .origin_offset = p.origin_offset,
                           .max_distance = p.max_distance,
                           .cull_mask = p.layer_filter,
                           .interior = p.interior,
                           .enable_shadows = p.enable_shadows};
        if (p.update_mode == "always" || slot->second.drawn != key) {
            render::Scene3D scene = frame.scene;
            scene.method = render::RenderMethod::ForwardPlus;
            scene.camera_layer_mask = p.layer_filter;
            scene.effects.clear();
            scene.effect_textures.clear();
            scene.mesh_passes.clear();
            scene.ssao.enabled = false;
            scene.ssr.enabled = false;
            scene.reflections = {};
            scene.post = {};
            scene.mesh_lod_threshold = p.mesh_lod_threshold;
            for (render::Light3D& light : scene.lights) {
                light.shadow = light.shadow && p.enable_shadows;
            }
            render::Color background = frame.clear;
            if (p.interior) {
                scene.sky = {};
                scene.fog = {};
                scene.radiance = {};
                scene.ambient = {0.0F, 0.0F, 0.0F};
                background = clear;
            }
            const std::array<float, 3> size{static_cast<float>(p.size.x),
                                            static_cast<float>(p.size.y),
                                            static_cast<float>(p.size.z)};
            const std::array<float, 3> offset{static_cast<float>(p.origin_offset.x),
                                              static_cast<float>(p.origin_offset.y),
                                              static_cast<float>(p.origin_offset.z)};
            const std::array<float, 16> probe_projection =
                render::probe_face_projection(size, offset, p.max_distance, 0);
            const Vec3 probe_origin = f.place.apply(p.origin_offset);
            for (const Draw& draw : draws_) {
                if ((draw.layers & p.layer_filter) == 0 || draw.cut.empty()) {
                    continue;
                }
                const auto cut_it = cuts_.find(draw.cut);
                if (cut_it == cuts_.end()) {
                    continue;
                }
                const bool need_initial_cut = draw.mesh == render::MeshId::None &&
                                              cut_it->second.id == render::MeshId::None &&
                                              !cut_it->second.last_gpu_view.has_value();
                if (!need_initial_cut &&
                    (!force_cpu_cuts || !cut_it->second.last_gpu_view.has_value())) {
                    continue;
                }
                const auto cl_it = clustered_.find(cut_it->second.clustered);
                if (cl_it == clustered_.end() ||
                    (cl_it->second.hierarchy == nullptr &&
                     cl_it->second.stream_id == ClusterStreamSurfaceId::None)) {
                    cut_it->second.last_gpu_view.reset();
                    continue;
                }
                ClusterView sv{};
                if (cut_it->second.last_gpu_view.has_value()) {
                    const render::ClusterDrawView last = *cut_it->second.last_gpu_view;
                    sv = {.camera = {last.camera[0], last.camera[1], last.camera[2]},
                          .projection = last.projection,
                          .height = last.height,
                          .near = last.near,
                          .threshold = last.threshold,
                          .scale = last.scale};
                } else {
                    const std::array<float, 16>& m = draw.transform;
                    const float scale =
                        std::max({std::sqrt((m[0] * m[0]) + (m[1] * m[1]) + (m[2] * m[2])),
                                  std::sqrt((m[4] * m[4]) + (m[5] * m[5]) + (m[6] * m[6])),
                                  std::sqrt((m[8] * m[8]) + (m[9] * m[9]) + (m[10] * m[10]))});
                    sv = {.camera = to_float(cut_it->second.place.inverse().apply(probe_origin)),
                          .projection = probe_projection[0] * 0.5F *
                                        static_cast<float>(settings.reflection_size),
                          .height = 2.0F,
                          .near = 0.05F,
                          .threshold = p.mesh_lod_threshold,
                          .scale = scale};
                }
                std::vector<std::uint32_t> chosen =
                    cl_it->second.stream_id != ClusterStreamSurfaceId::None
                        ? stream_pool_.select(cl_it->second.stream_id, sv)
                        : select_clusters(*cl_it->second.hierarchy, sv);
                if (cut_it->second.id == render::MeshId::None ||
                    chosen != cut_it->second.clusters) {
                    const bool paged = cl_it->second.stream_id != ClusterStreamSurfaceId::None &&
                                       stream_pool_.paged_vertices(cl_it->second.stream_id);
                    if (paged) {
                        auto replaced = replace_paged_cut(
                            cut_it->second, active_hierarchy(cl_it->second), std::move(chosen));
                        if (!replaced) {
                            return replaced.error();
                        }
                        continue;
                    }
                    const std::vector<std::uint32_t> indices =
                        cluster_indices(active_hierarchy(cl_it->second), chosen);
                    if (indices.empty()) {
                        cut_it->second.clusters = std::move(chosen);
                        cut_it->second.triangles = 0;
                        cut_it->second.has_cut = true;
                        cut_it->second.last_gpu_view.reset();
                        continue;
                    }
                    Result<void> made;
                    if (cut_it->second.id == render::MeshId::None) {
                        auto created = device_->create_mesh(cl_it->second.vertices, indices);
                        if (created) {
                            cut_it->second.id = created.value();
                        } else {
                            made = created.error();
                        }
                    } else {
                        made = device_->update_mesh_indices(cut_it->second.id, indices);
                    }
                    if (!made) {
                        return made;
                    }
                    cut_it->second.clusters = std::move(chosen);
                    cut_it->second.triangles = indices.size() / 3;
                }
                cut_it->second.has_cut = true;
                cut_it->second.last_gpu_view.reset();
            }
            for (Draw& draw : draws_) {
                if ((draw.layers & p.layer_filter) == 0 || !draw.cut.empty() ||
                    draw.mesh == render::MeshId::None) {
                    continue;
                }
                sync_persistent_draw(draw, false);
            }
            for (std::uint32_t face = 0; face < 6; ++face) {
                scene.camera = render::probe_face_view(transform, offset, face);
                scene.projection =
                    render::probe_face_projection(size, offset, p.max_distance, face);
                scene.capture = render::ProbeCapture{.atlas = atlas_,
                                                     .cube = slot->second.cube,
                                                     .face = face,
                                                     .ggx_samples = ggx_samples_};
                render::Frame capture;
                capture.clear = background;
                capture.scene = scene;
                auto began = device_->begin_frame(capture);
                if (!began) {
                    return began.error();
                }
                for (const Draw& draw : draws_) {
                    if ((draw.layers & p.layer_filter) == 0) {
                        continue;
                    }
                    Result<void> drawn;
                    if (!draw.cut.empty()) {
                        const auto cut_it = cuts_.find(draw.cut);
                        if (cut_it != cuts_.end()) {
                            if (!force_cpu_cuts && cut_it->second.last_gpu_view.has_value()) {
                                const auto cl_it = clustered_.find(cut_it->second.clustered);
                                if (cl_it != clustered_.end() &&
                                    cl_it->second.gpu_mesh != render::ClusterMeshId::None) {
                                    render::ClusterDrawView probe_view =
                                        *cut_it->second.last_gpu_view;
                                    probe_view.enable_culling = false;
                                    probe_view.cull_back_faces = false;
                                    probe_view.plane_count = 0;
                                    drawn = device_->draw_cluster_mesh(
                                        cl_it->second.gpu_mesh, draw.transform, draw.material,
                                        probe_view, draw.layers, draw.shadows, std::nullopt);
                                    if (!drawn) {
                                        (void)device_->end_frame();
                                        return drawn;
                                    }
                                    continue;
                                }
                            }
                            if (cut_it->second.has_cut &&
                                !cut_it->second.last_gpu_view.has_value() &&
                                cut_it->second.triangles == 0) {
                                continue;
                            }
                            if ((force_cpu_cuts || draw.mesh == render::MeshId::None) &&
                                cut_it->second.has_cut) {
                                if (cut_it->second.id != render::MeshId::None &&
                                    cut_it->second.triangles > 0) {
                                    drawn = device_->draw_mesh(cut_it->second.id, draw.transform,
                                                               draw.material, draw.layers,
                                                               draw.shadows, std::nullopt, 0);
                                    if (!drawn) {
                                        (void)device_->end_frame();
                                        return drawn;
                                    }
                                }
                                continue;
                            }
                        }
                    }
                    if (draw.mesh == render::MeshId::None) {
                        continue;
                    }
                    if (draw.cut.empty() && draw.persistent != render::MeshInstanceId::None) {
                        render::MeshInstanceDraw probe_draw{.ignore_previous = true};
                        if (const auto pit = persistent_draws_.find(draw.key);
                            pit != persistent_draws_.end() && pit->second.shadows != draw.shadows) {
                            probe_draw.shadows = draw.shadows;
                        }
                        drawn = device_->draw_mesh_instance(draw.persistent, probe_draw);
                    } else if (draw.multi) {
                        const std::uint32_t requested_lod =
                            (draw.cut.empty() && draw.lods != nullptr && !draw.lods->empty())
                                ? render::kAutoLod
                                : 0U;
                        for (const render::Mat4& m : draw.transforms) {
                            drawn = device_->draw_mesh(draw.mesh, m, draw.material, draw.layers,
                                                       draw.shadows, std::nullopt, requested_lod,
                                                       draw.lod_bias);
                            if (!drawn) {
                                break;
                            }
                        }
                    } else {
                        const std::uint32_t requested_lod =
                            (draw.cut.empty() && draw.lods != nullptr && !draw.lods->empty())
                                ? render::kAutoLod
                                : 0U;
                        drawn = device_->draw_mesh(draw.mesh, draw.transform, draw.material,
                                                   draw.layers, draw.shadows, std::nullopt,
                                                   requested_lod, draw.lod_bias);
                    }
                    if (!drawn) {
                        (void)device_->end_frame();
                        return drawn;
                    }
                }
                if (auto ended = device_->end_frame(); !ended) {
                    return ended;
                }
            }
            slot->second.drawn = key;
        }
        reflections.probes.push_back(
            {.transform = transform,
             .size = {static_cast<float>(p.size.x), static_cast<float>(p.size.y),
                      static_cast<float>(p.size.z)},
             .origin_offset = {static_cast<float>(p.origin_offset.x),
                               static_cast<float>(p.origin_offset.y),
                               static_cast<float>(p.origin_offset.z)},
             .intensity = p.intensity,
             .blend_distance = p.blend_distance,
             .box_projection = p.box_projection,
             .reflection_mask = p.reflection_mask,
             .ambient_mode = reflection_ambient(p.ambient_mode),
             .ambient_color = {p.ambient_color.x, p.ambient_color.y, p.ambient_color.z},
             .ambient_color_energy = p.ambient_color_energy,
             .cube = slot->second.cube});
    }
    return {};
}

void Renderer::pick_lods(const Vec3& camera_position, const std::array<float, 16>& camera,
                         const std::array<float, 16>& projection, float width,
                         float threshold_pixels, float cluster_threshold_pixels, bool cut,
                         const CameraView* culled, bool allow_gpu_clusters,
                         std::uint32_t non_less_depth_layers, std::uint32_t keep_all_faces_layers,
                         std::uint32_t keep_all_clusters_layers) {
    const render::LodView lod_view =
        render::make_lod_view(camera, projection, width, threshold_pixels);
    lods_drawn_ = 0;
    if (cut) {
        clusters_drawn_ = 0;
        cluster_triangles_drawn_ = 0;
        clusters_culled_ = 0;
        any_gpu_feedback_drawn_ = false;
        for (auto& [key, clustered] : clustered_) {
            clustered.gpu_feedback_drawn = false;
        }
    }
    std::array<float, render::kMaxMeshLods> dist_scratch{};
    for (Draw& draw : draws_) {
        draw.lod = 0;
        if (!draw.cut.empty()) {
            if (cut) {
                cut_clusters(draw, camera_position,
                             lod_view.orthogonal ? 1.0F : projection[0] * 0.5F * width,
                             lod_view.orthogonal ? 0.0F : cluster_threshold_pixels, culled,
                             allow_gpu_clusters, non_less_depth_layers, keep_all_faces_layers,
                             keep_all_clusters_layers);
            }
            continue;
        }
        if (lod_view.lod_scale <= 0.0F || draw.lods == nullptr || draw.lods->empty()) {
            continue;
        }
        const std::size_t dist_count =
            std::min<std::size_t>(draw.lods->size(), render::kMaxMeshLods - 1U);
        for (std::size_t i = 0; i < dist_count; ++i) {
            dist_scratch.at(i) = (*draw.lods)[i].distance;
        }
        const std::span<const float> distances(dist_scratch.data(), dist_count);
        const std::array<float, 3> low{static_cast<float>(draw.box.min.x),
                                       static_cast<float>(draw.box.min.y),
                                       static_cast<float>(draw.box.min.z)};
        const std::array<float, 3> high{static_cast<float>(draw.box.max.x),
                                        static_cast<float>(draw.box.max.y),
                                        static_cast<float>(draw.box.max.z)};
        const auto lod_count = static_cast<std::uint32_t>(dist_count + 1U);
        if (draw.multi) {
            for (const render::Mat4& m : draw.transforms) {
                const std::uint32_t picked = render::pick_mesh_lod(
                    lod_view, m, low, high, distances, draw.lod_bias, render::kAutoLod, lod_count);
                if (picked > 0U) {
                    ++lods_drawn_;
                }
            }
            continue;
        }
        const std::uint32_t picked =
            render::pick_mesh_lod(lod_view, draw.transform, low, high, distances, draw.lod_bias,
                                  render::kAutoLod, lod_count);
        if (picked > 0U) {
            ++lods_drawn_;
        }
    }
    std::erase_if(draws_, [](const Draw& draw) { return draw.hidden; });
    if (cut && !any_gpu_feedback_drawn_) {
        stream_clusters();
    }
}

namespace {

struct PagedClusterMeshData {
    std::vector<render::Vertex3D> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<render::ClusterGroupDesc> groups;
    std::vector<render::ClusterDesc> clusters;
    std::vector<render::ClusterIndexRange> ranges;
    std::vector<std::uint8_t> group_resident;
};

PagedClusterMeshData build_paged_cluster_mesh_data(const ClusterHierarchy& hierarchy,
                                                   const ClusterStreamPool& pool,
                                                   ClusterStreamSurfaceId stream_id,
                                                   bool include_descs) {
    PagedClusterMeshData out;
    const std::size_t group_count = hierarchy.groups.size();
    const std::size_t cluster_count = hierarchy.clusters.size();
    out.group_resident.resize(group_count, 0U);
    if (include_descs) {
        out.groups.reserve(group_count);
    }
    for (std::size_t g = 0; g < group_count; ++g) {
        const bool is_resident = pool.resident(stream_id, g);
        out.group_resident[g] = is_resident ? 1U : 0U;
        if (include_descs) {
            const ClusterGroup& group = hierarchy.groups[g];
            out.groups.push_back({.center = {group.simplified.center.x, group.simplified.center.y,
                                             group.simplified.center.z},
                                  .radius = group.simplified.radius,
                                  .error = group.simplified.error,
                                  .resident = is_resident});
        }
    }
    std::size_t total_vertices = 0;
    std::size_t total_indices = 0;
    for (const Cluster& cluster : hierarchy.clusters) {
        if (cluster.group < 0 || static_cast<std::size_t>(cluster.group) >= group_count ||
            out.group_resident[static_cast<std::size_t>(cluster.group)] == 0U) {
            continue;
        }
        total_vertices += cluster.vertices.size();
        total_indices += cluster.indices.size();
    }
    out.vertices.reserve(total_vertices);
    out.indices.reserve(total_indices);
    out.ranges.reserve(cluster_count);
    if (include_descs) {
        out.clusters.reserve(cluster_count);
    }
    for (const Cluster& cluster : hierarchy.clusters) {
        std::uint32_t first = 0U;
        std::uint32_t count = 0U;
        const bool is_resident = cluster.group >= 0 &&
                                 static_cast<std::size_t>(cluster.group) < group_count &&
                                 out.group_resident[static_cast<std::size_t>(cluster.group)] != 0U;
        if (is_resident && !cluster.indices.empty()) {
            const auto v_base = static_cast<std::uint32_t>(out.vertices.size());
            first = static_cast<std::uint32_t>(out.indices.size());
            count = static_cast<std::uint32_t>(cluster.indices.size());
            out.vertices.insert(out.vertices.end(), cluster.vertices.begin(),
                                cluster.vertices.end());
            for (const std::uint32_t local_idx : cluster.indices) {
                out.indices.push_back(v_base + local_idx);
            }
        }
        out.ranges.push_back({.first_index = first, .index_count = count});
        if (include_descs) {
            out.clusters.push_back(
                {.first_index = first,
                 .index_count = count,
                 .center = {cluster.bounds.center.x, cluster.bounds.center.y,
                            cluster.bounds.center.z},
                 .radius = cluster.bounds.radius,
                 .cone_apex = {cluster.cone.apex.x, cluster.cone.apex.y, cluster.cone.apex.z},
                 .cone_axis = {cluster.cone.axis.x, cluster.cone.axis.y, cluster.cone.axis.z},
                 .cone_cutoff = cluster.cone.cutoff,
                 .refined = cluster.refined,
                 .group = cluster.group});
        }
    }
    return out;
}

}

const ClusterHierarchy& Renderer::active_hierarchy(const Clustered& clustered) const {
    if (clustered.stream_id != ClusterStreamSurfaceId::None) {
        if (const ClusterHierarchy* h = stream_pool_.hierarchy(clustered.stream_id); h != nullptr) {
            return *h;
        }
    }
    return *clustered.hierarchy;
}

bool Renderer::ensure_paged_cluster_mesh(Clustered& clustered, entt::entity entity) {
    if (clustered.stream_id == ClusterStreamSurfaceId::None ||
        !stream_pool_.paged_vertices(clustered.stream_id) || clustered.gpu_upload_failed) {
        return false;
    }
    const ClusterHierarchy* hierarchy = stream_pool_.hierarchy(clustered.stream_id);
    if (hierarchy == nullptr) {
        return false;
    }
    const std::uint64_t rev = stream_pool_.residency_revision(clustered.stream_id);
    if (clustered.gpu_mesh == render::ClusterMeshId::None) {
        const PagedClusterMeshData data =
            build_paged_cluster_mesh_data(*hierarchy, stream_pool_, clustered.stream_id, true);
        const render::ClusterMeshDesc desc{.vertices = data.vertices,
                                           .indices = data.indices,
                                           .groups = data.groups,
                                           .clusters = data.clusters,
                                           .low = {static_cast<float>(clustered.box.min.x),
                                                   static_cast<float>(clustered.box.min.y),
                                                   static_cast<float>(clustered.box.min.z)},
                                           .high = {static_cast<float>(clustered.box.max.x),
                                                    static_cast<float>(clustered.box.max.y),
                                                    static_cast<float>(clustered.box.max.z)}};
        auto created = device_->create_cluster_mesh(desc);
        if (!created) {
            clustered.gpu_upload_failed = true;
            problems_.push_back({entity, std::string(kMeshField), created.error().message});
            return false;
        }
        clustered.gpu_mesh = created.value();
        clustered.uploaded_revision = rev;
        return true;
    }
    if (clustered.uploaded_revision != rev) {
        const PagedClusterMeshData data =
            build_paged_cluster_mesh_data(*hierarchy, stream_pool_, clustered.stream_id, false);
        const render::ClusterMeshPageUpdate update{.vertices = data.vertices,
                                                   .indices = data.indices,
                                                   .cluster_ranges = data.ranges,
                                                   .group_resident = data.group_resident};
        if (auto updated = device_->update_cluster_mesh_pages(clustered.gpu_mesh, update);
            !updated) {
            log::warn("updating paged cluster mesh failed", {{"error", updated.error().message}});
            return false;
        }
        clustered.uploaded_revision = rev;
    }
    return true;
}

void Renderer::keep_clusters(Clustered& clustered, entt::entity entity, ClusterHierarchy hierarchy,
                             bool streaming) {
    if (clustered.gpu_mesh != render::ClusterMeshId::None) {
        device_->destroy_cluster_mesh(clustered.gpu_mesh);
        clustered.gpu_mesh = render::ClusterMeshId::None;
    }
    if (clustered.stream_id != ClusterStreamSurfaceId::None) {
        stream_pool_.remove_surface(clustered.stream_id);
        clustered.stream_id = ClusterStreamSurfaceId::None;
    }
    clustered.uploaded_revision = 0;
    clustered.gpu_feedback_drawn = false;
    clustered.gpu_upload_failed = false;
    clustered.hierarchy = nullptr;
    if (streaming) {
        auto file = std::make_shared<const std::vector<std::uint8_t>>(
            write_cluster_pages(hierarchy, clustered.vertices));
        auto opened = stream_pool_.add_surface(cluster_pages_in_memory(std::move(file)));
        if (opened) {
            clustered.stream_id = opened.value();
            std::vector<render::Vertex3D>().swap(clustered.vertices);
            return;
        }
        problems_.push_back({entity, std::string(kMeshField), opened.error().message});
    }
    if (device_->gpu_cluster_culling() && !streaming && !clustered.vertices.empty()) {
        std::vector<std::uint32_t> indices;
        std::vector<render::ClusterGroupDesc> groups;
        std::vector<render::ClusterDesc> clusters;
        groups.reserve(hierarchy.groups.size());
        for (const ClusterGroup& group : hierarchy.groups) {
            groups.push_back({.center = {group.simplified.center.x, group.simplified.center.y,
                                         group.simplified.center.z},
                              .radius = group.simplified.radius,
                              .error = group.simplified.error});
        }
        clusters.reserve(hierarchy.clusters.size());
        std::size_t total_indices = 0;
        for (const Cluster& cluster : hierarchy.clusters) {
            total_indices += cluster.indices.size();
        }
        indices.reserve(total_indices);
        for (const Cluster& cluster : hierarchy.clusters) {
            const auto first = static_cast<std::uint32_t>(indices.size());
            const auto count = static_cast<std::uint32_t>(cluster.indices.size());
            indices.insert(indices.end(), cluster.indices.begin(), cluster.indices.end());
            clusters.push_back(
                {.first_index = first,
                 .index_count = count,
                 .center = {cluster.bounds.center.x, cluster.bounds.center.y,
                            cluster.bounds.center.z},
                 .radius = cluster.bounds.radius,
                 .cone_apex = {cluster.cone.apex.x, cluster.cone.apex.y, cluster.cone.apex.z},
                 .cone_axis = {cluster.cone.axis.x, cluster.cone.axis.y, cluster.cone.axis.z},
                 .cone_cutoff = cluster.cone.cutoff,
                 .refined = cluster.refined,
                 .group = cluster.group});
        }
        const render::ClusterMeshDesc desc{.vertices = clustered.vertices,
                                           .indices = indices,
                                           .groups = groups,
                                           .clusters = clusters};
        auto created = device_->create_cluster_mesh(desc);
        if (created) {
            clustered.gpu_mesh = created.value();
        } else {
            problems_.push_back({entity, std::string(kMeshField), created.error().message});
        }
    }
    clustered.hierarchy = std::make_shared<const ClusterHierarchy>(std::move(hierarchy));
}

Result<bool> Renderer::replace_paged_cut(Cut& cut, const ClusterHierarchy& active,
                                         std::vector<std::uint32_t> chosen) {
    ClusterGeometry geom = cluster_geometry(active, chosen);
    if (geom.indices.empty()) {
        if (cut.id != render::MeshId::None) {
            device_->destroy_mesh(cut.id);
            cut.id = render::MeshId::None;
        }
        if (cut.seen_id != render::MeshId::None) {
            device_->destroy_mesh(cut.seen_id);
            cut.seen_id = render::MeshId::None;
        }
        cut.clusters = std::move(chosen);
        std::vector<render::Vertex3D>().swap(cut.vertices);
        cut.cluster_bases.clear();
        cut.seen.clear();
        cut.seen_triangles = 0;
        cut.triangles = 0;
        cut.has_cut = true;
        cut.last_gpu_view.reset();
        return false;
    }
    auto created = device_->create_mesh(geom.vertices, geom.indices);
    if (!created) {
        return created.error();
    }
    if (cut.id != render::MeshId::None) {
        device_->destroy_mesh(cut.id);
    }
    if (cut.seen_id != render::MeshId::None) {
        device_->destroy_mesh(cut.seen_id);
        cut.seen_id = render::MeshId::None;
    }
    cut.cluster_bases.clear();
    cut.cluster_bases.reserve(chosen.size());
    for (std::size_t idx = 0; idx < chosen.size(); ++idx) {
        cut.cluster_bases.emplace(chosen[idx], geom.bases[idx]);
    }
    cut.id = created.value();
    cut.vertices = std::move(geom.vertices);
    cut.seen.clear();
    cut.seen_triangles = 0;
    cut.clusters = std::move(chosen);
    cut.triangles = geom.indices.size() / 3;
    cut.has_cut = true;
    cut.last_gpu_view.reset();
    return true;
}

void Renderer::refresh_stream_stats() noexcept {
    const ClusterStreamingStats stats = stream_pool_.stats();
    cluster_pages_ = stats.resident_pages;
    cluster_pages_pending_ = stats.pending_pages;
}

void Renderer::stream_clusters() {
    if (auto updated = stream_pool_.update(); !updated) {
        log::warn("a cluster page didn't load", {{"error", updated.error().message}});
    }
    refresh_stream_stats();
}

void Renderer::after_frame() {
    if (!any_gpu_feedback_drawn_) {
        return;
    }
    any_gpu_feedback_drawn_ = false;
    for (auto& [key, clustered] : clustered_) {
        if (!clustered.gpu_feedback_drawn) {
            continue;
        }
        clustered.gpu_feedback_drawn = false;
        if (clustered.stream_id == ClusterStreamSurfaceId::None ||
            clustered.gpu_mesh == render::ClusterMeshId::None) {
            continue;
        }
        auto feedback = device_->read_cluster_feedback(clustered.gpu_mesh);
        if (!feedback) {
            log::warn("reading cluster feedback failed",
                      {{"surface", key}, {"error", feedback.error().message}});
            continue;
        }
        stream_pool_.apply_feedback(clustered.stream_id, feedback.value());
    }
    stream_clusters();
}

namespace {

ClusterCulling build_cluster_culling(const world::Affine3D& place,
                                     const render::Material3D& material, const CameraView& camera) {
    const std::array<float, 16>& p = camera.projection;
    const std::array<float, 16>& v = camera.view;
    std::array<float, 16> clip{};
    for (std::size_t column = 0; column < 4; ++column) {
        for (std::size_t row = 0; row < 4; ++row) {
            float sum = 0.0F;
            for (std::size_t k = 0; k < 4; ++k) {
                sum += p.at((k * 4) + row) * v.at((column * 4) + k);
            }
            clip.at((column * 4) + row) = sum;
        }
    }
    const auto row_of = [&](std::size_t row) {
        return std::array<float, 4>{clip.at(row), clip.at(4 + row), clip.at(8 + row),
                                    clip.at(12 + row)};
    };
    const std::array<float, 4> x = row_of(0);
    const std::array<float, 4> y = row_of(1);
    const std::array<float, 4> w = row_of(3);
    const std::array<std::array<float, 4>, 5> world_planes{{
        {w[0] + x[0], w[1] + x[1], w[2] + x[2], w[3] + x[3]},
        {w[0] - x[0], w[1] - x[1], w[2] - x[2], w[3] - x[3]},
        {w[0] + y[0], w[1] + y[1], w[2] + y[2], w[3] + y[3]},
        {w[0] - y[0], w[1] - y[1], w[2] - y[2], w[3] - y[3]},
        w,
    }};
    const std::array<float, 16> m = place.matrix();
    ClusterCulling culling;
    for (const std::array<float, 4>& plane : world_planes) {
        const float length =
            std::sqrt((plane[0] * plane[0]) + (plane[1] * plane[1]) + (plane[2] * plane[2]));
        if (length <= 0.0F) {
            continue;
        }
        std::array<float, 4> local{};
        for (std::size_t column = 0; column < 4; ++column) {
            local.at(column) =
                ((m.at(column * 4) * plane[0]) + (m.at((column * 4) + 1) * plane[1]) +
                 (m.at((column * 4) + 2) * plane[2]) + (m.at((column * 4) + 3) * plane[3])) /
                length;
        }
        culling.planes.push_back(local);
    }
    const float determinant = (m[0] * ((m[5] * m[10]) - (m[9] * m[6]))) -
                              (m[4] * ((m[1] * m[10]) - (m[9] * m[2]))) +
                              (m[8] * ((m[1] * m[6]) - (m[5] * m[2])));
    culling.back_faces = material.cull == render::CullMode::Back && determinant > 0.0F;
    return culling;
}

}

void Renderer::cut_clusters(Draw& draw, const Vec3& camera_position, float pixels_per_unit,
                            float threshold_pixels, const CameraView* culled,
                            bool allow_gpu_clusters, std::uint32_t non_less_depth_layers,
                            std::uint32_t keep_all_faces_layers,
                            std::uint32_t keep_all_clusters_layers) {
    Cut& cut = cuts_.at(draw.cut);
    Clustered& clustered = clustered_.at(cut.clustered);
    const std::array<float, 16>& m = draw.transform;
    const float scale = std::max({std::sqrt((m[0] * m[0]) + (m[1] * m[1]) + (m[2] * m[2])),
                                  std::sqrt((m[4] * m[4]) + (m[5] * m[5]) + (m[6] * m[6])),
                                  std::sqrt((m[8] * m[8]) + (m[9] * m[9]) + (m[10] * m[10]))});
    const ClusterView view{.camera = to_float(cut.place.inverse().apply(camera_position)),
                           .projection = pixels_per_unit,
                           .height = 2.0F,
                           .near = 0.05F,
                           .threshold = pixels_per_unit > 0.0F ? threshold_pixels : 0.0F,
                           .scale = scale};
    const bool use_gpu_static = allow_gpu_clusters && device_->gpu_cluster_culling() &&
                                clustered.gpu_mesh != render::ClusterMeshId::None &&
                                clustered.stream_id == ClusterStreamSurfaceId::None &&
                                (occlusion_buffer_.empty() || cut.ignore_occlusion);
    const bool use_gpu_streaming = allow_gpu_clusters && device_->gpu_cluster_culling() &&
                                   clustered.stream_id != ClusterStreamSurfaceId::None &&
                                   stream_pool_.paged_vertices(clustered.stream_id) &&
                                   (occlusion_buffer_.empty() || cut.ignore_occlusion) &&
                                   ensure_paged_cluster_mesh(clustered, draw.entity);
    if (use_gpu_static || use_gpu_streaming) {
        render::ClusterDrawView draw_view{.camera = {view.camera.x, view.camera.y, view.camera.z},
                                          .projection = view.projection,
                                          .height = view.height,
                                          .near = view.near,
                                          .threshold = view.threshold,
                                          .scale = view.scale};
        if (culled != nullptr && draw.material.shader == render::ShaderId::None &&
            draw.shadows != render::ShadowCasting::ShadowsOnly &&
            draw.shadows != render::ShadowCasting::DoubleSided &&
            (draw.layers & keep_all_clusters_layers) == 0) {
            const ClusterCulling culling = build_cluster_culling(cut.place, draw.material, *culled);
            const std::size_t count = std::min<std::size_t>(culling.planes.size(), 6);
            for (std::size_t p = 0; p < count; ++p) {
                draw_view.planes.at(p) = culling.planes[p];
            }
            draw_view.plane_count = static_cast<std::uint32_t>(count);
            draw_view.cull_back_faces =
                culling.back_faces && (draw.layers & keep_all_faces_layers) == 0;
            draw_view.enable_culling = true;
        }
        if (use_gpu_streaming) {
            clustered.gpu_feedback_drawn = true;
            any_gpu_feedback_drawn_ = true;
        }
        draw.cluster_mesh = clustered.gpu_mesh;
        draw.cluster_view = draw_view;
        cut.last_gpu_view = draw_view;
        cut.has_cut = true;
        return;
    }
    draw.cluster_mesh = render::ClusterMeshId::None;
    const bool paged = clustered.stream_id != ClusterStreamSurfaceId::None &&
                       stream_pool_.paged_vertices(clustered.stream_id);
    std::vector<std::uint32_t> chosen = clustered.stream_id != ClusterStreamSurfaceId::None
                                            ? stream_pool_.select(clustered.stream_id, view)
                                            : select_clusters(*clustered.hierarchy, view);
    bool replacement_failed = false;
    if (cut.id == render::MeshId::None || chosen != cut.clusters) {
        if (paged) {
            auto replaced = replace_paged_cut(cut, active_hierarchy(clustered), std::move(chosen));
            if (replaced) {
                if (!replaced.value()) {
                    draw.hidden = true;
                    return;
                }
            } else {
                replacement_failed = true;
                problems_.push_back(
                    {draw.entity, std::string(kMeshField), replaced.error().message});
            }
        } else {
            const std::vector<std::uint32_t> indices =
                cluster_indices(active_hierarchy(clustered), chosen);
            if (indices.empty()) {
                cut.clusters = std::move(chosen);
                cut.triangles = 0;
                cut.has_cut = true;
                cut.last_gpu_view.reset();
                draw.hidden = true;
                return;
            }
            Result<void> made;
            if (cut.id == render::MeshId::None) {
                auto created = device_->create_mesh(clustered.vertices, indices);
                if (created) {
                    cut.id = created.value();
                } else {
                    made = created.error();
                }
            } else {
                made = device_->update_mesh_indices(cut.id, indices);
            }
            if (made) {
                cut.clusters = std::move(chosen);
                cut.triangles = indices.size() / 3;
                cut.has_cut = true;
                cut.last_gpu_view.reset();
            } else {
                problems_.push_back({draw.entity, std::string(kMeshField), made.error().message});
            }
        }
    } else {
        cut.has_cut = true;
        cut.last_gpu_view.reset();
    }
    if (cut.id == render::MeshId::None) {
        if (draw.mesh == render::MeshId::None) {
            draw.hidden = true;
        }
        return;
    }
    if (cut.triangles == 0) {
        draw.hidden = true;
        return;
    }
    draw.mesh = cut.id;
    if (replacement_failed) {
        clusters_drawn_ += cut.clusters.size();
        cluster_triangles_drawn_ += cut.triangles;
        return;
    }
    if (culled != nullptr) {
        cull_clusters(draw, cut, view, *culled, (draw.layers & non_less_depth_layers) != 0,
                      (draw.layers & keep_all_faces_layers) != 0,
                      (draw.layers & keep_all_clusters_layers) != 0);
        return;
    }
    clusters_drawn_ += cut.clusters.size();
    cluster_triangles_drawn_ += cut.triangles;
}

void Renderer::cull_clusters(Draw& draw, Cut& cut, const ClusterView& cluster_view,
                             const CameraView& camera, bool skip_occlusion, bool keep_all_faces,
                             bool keep_all_clusters) {
    const ClusterHierarchy& hierarchy = active_hierarchy(clustered_.at(cut.clustered));
    const auto keep_all = [&] {
        clusters_drawn_ += cut.clusters.size();
        cluster_triangles_drawn_ += cut.triangles;
    };
    if (draw.material.shader != render::ShaderId::None || keep_all_clusters ||
        draw.shadows == render::ShadowCasting::ShadowsOnly ||
        draw.shadows == render::ShadowCasting::DoubleSided) {
        keep_all();
        return;
    }
    ClusterCulling culling = build_cluster_culling(cut.place, draw.material, camera);
    if (keep_all_faces) {
        culling.back_faces = false;
    }

    const ClusterCullParams cull_params = prepare_cluster_culling(hierarchy, cluster_view, culling);
    std::vector<std::uint32_t> seen;
    seen.reserve(cut.clusters.size());
    std::unordered_map<std::uint32_t, std::uint64_t> timeouts;
    for (const std::uint32_t c : cut.clusters) {
        const Cluster& cluster = hierarchy.clusters.at(c);
        if (cluster_culled(cluster, cull_params)) {
            continue;
        }
        if (!occlusion_buffer_.empty() && !cut.ignore_occlusion && !skip_occlusion) {
            const ClusterBounds& sphere = cluster.bounds;
            const Vec3 center =
                cut.place.apply(Vec3{sphere.center.x, sphere.center.y, sphere.center.z});
            const real_t radius = sphere.radius * cluster_view.scale;
            std::uint64_t timeout = 0;
            if (const auto found = cut.timeouts.find(c); found != cut.timeouts.end()) {
                timeout = found->second;
            }
            const bool hidden =
                occlusion_buffer_.occluded({.min = center - Vec3{radius, radius, radius},
                                            .max = center + Vec3{radius, radius, radius}},
                                           timeout);
            timeouts.emplace(c, timeout);
            if (hidden) {
                continue;
            }
        }
        seen.push_back(c);
    }
    cut.timeouts = std::move(timeouts);
    clusters_culled_ += cut.clusters.size() - seen.size();
    if (seen.size() == cut.clusters.size()) {
        keep_all();
        return;
    }
    const bool casts = draw.shadows == render::ShadowCasting::On;
    if (seen.empty()) {
        if (casts) {
            draw.shadows = render::ShadowCasting::ShadowsOnly;
        } else {
            draw.hidden = true;
        }
        return;
    }
    if (cut.seen_id == render::MeshId::None || seen != cut.seen) {
        const Clustered& clustered = clustered_.at(cut.clustered);
        const bool paged = clustered.stream_id != ClusterStreamSurfaceId::None &&
                           stream_pool_.paged_vertices(clustered.stream_id);
        std::vector<std::uint32_t> indices;
        if (paged) {
            for (const std::uint32_t c : seen) {
                const int group = hierarchy.clusters.at(c).group;
                if (group < 0 ||
                    !stream_pool_.resident(clustered.stream_id, static_cast<std::size_t>(group))) {
                    keep_all();
                    return;
                }
            }
            std::size_t total = 0;
            for (const std::uint32_t c : seen) {
                total += hierarchy.clusters.at(c).indices.size();
            }
            indices.reserve(total);
            for (const std::uint32_t c : seen) {
                const auto base = cut.cluster_bases.at(c);
                for (const std::uint32_t local_idx : hierarchy.clusters.at(c).indices) {
                    indices.push_back(base + local_idx);
                }
            }
        } else {
            indices = cluster_indices(hierarchy, seen);
        }
        Result<void> made;
        if (cut.seen_id == render::MeshId::None) {
            auto created = device_->create_mesh(paged ? cut.vertices : clustered.vertices, indices);
            if (created) {
                cut.seen_id = created.value();
            } else {
                made = created.error();
            }
        } else {
            made = device_->update_mesh_indices(cut.seen_id, indices);
        }
        if (!made) {
            problems_.push_back({draw.entity, std::string(kMeshField), made.error().message});
            keep_all();
            return;
        }
        cut.seen = std::move(seen);
        cut.seen_triangles = indices.size() / 3;
    }
    clusters_drawn_ += cut.seen.size();
    cluster_triangles_drawn_ += cut.seen_triangles;
    draw.mesh = cut.seen_id;
    if (casts) {
        draw.shadows = render::ShadowCasting::Off;
        draw.shadow_mesh = cut.id;
    }
}

std::unordered_map<render::MeshId, Bounds> Renderer::mesh_boxes() const {
    std::unordered_map<render::MeshId, Bounds> out;
    for (const auto& [key, cut] : cuts_) {
        if (cut.used == frame_ && cut.id != render::MeshId::None) {
            out.emplace(cut.id, cut.box);
        }
        if (cut.used == frame_ && cut.seen_id != render::MeshId::None) {
            out.emplace(cut.seen_id, cut.box);
        }
    }
    for (const auto& [mesh_key, shared] : shared_) {
        if (shared.used == frame_) {
            out.emplace(shared.id, shared.box);
        }
    }
    for (const auto& [mesh_key, skinned] : skinned_) {
        if (skinned.used == frame_) {
            out.emplace(skinned.id, skinned.box);
        }
    }
    return out;
}

void Renderer::hide_out_of_range(const world::World& world, const Vec3& camera_position,
                                 const std::function<Vec3(entt::entity)>& origin) {
    out_of_range_ = 0;
    const auto& ecs = world.ecs();
    if (ecs.view<const world::VisibilityRange3D>().empty()) {
        return;
    }
    const auto distance = [&](entt::entity entity) {
        const Vec3 d = origin(entity) - camera_position;
        return std::sqrt((d.x * d.x) + (d.y * d.y) + (d.z * d.z));
    };
    std::unordered_map<entt::entity, bool> shown;
    const auto in_range = [&](entt::entity entity) {
        if (const auto found = shown.find(entity); found != shown.end()) {
            return found->second;
        }
        bool in = true;
        if (const auto* range = ecs.try_get<const world::VisibilityRange3D>(entity);
            range != nullptr) {
            const real_t d = distance(entity);
            in = d >= range->begin && (range->end <= 0.0F || d < range->end);
            if (in && range->parent != entt::null && ecs.valid(range->parent)) {
                if (const auto* parent = ecs.try_get<const world::VisibilityRange3D>(range->parent);
                    parent != nullptr) {
                    in = distance(range->parent) < parent->begin;
                }
            }
        }
        shown.emplace(entity, in);
        return in;
    };
    out_of_range_ = std::erase_if(draws_, [&](const Draw& draw) { return !in_range(draw.entity); });
}

void Renderer::apply_mesh_blend(const world::World& world,
                                const render::MeshBlendSettings& settings) {
    apply_mesh_blend(world, settings, true);
}

void Renderer::apply_mesh_blend(const world::World& world,
                                const render::MeshBlendSettings& settings, bool sync_materials) {
    const auto& ecs = world.ecs();
    const bool enabled = settings.quality != render::MeshBlendQuality::Disabled &&
                         !ecs.view<const world::MeshBlend3D>().empty();
    if (!enabled) {
        for (Draw& draw : draws_) {
            if (draw.material.mesh_blend != render::MeshBlendShading{}) {
                draw.material.mesh_blend = {};
                if (sync_materials) {
                    sync_persistent_material(draw);
                }
            }
        }
        return;
    }
    const auto shading_of = [&](entt::entity entity) -> std::optional<render::MeshBlendShading> {
        const auto* blend = ecs.try_get<const world::MeshBlend3D>(entity);
        if (blend == nullptr || !blend->enabled) {
            return std::nullopt;
        }
        const render::MeshBlendProfile* profile = settings.profile(blend->profile);
        if (profile == nullptr) {
            problems_.push_back({.entity = entity,
                                 .path = "/components/MeshBlend3D/profile",
                                 .message = "rendering.mesh_blend has no profile named \"" +
                                            blend->profile + "\""});
            return std::nullopt;
        }
        constexpr std::uint32_t kGroup = 0x80000000U;
        const std::uint32_t id =
            blend->group != 0
                ? kGroup | (blend->group & ~kGroup)
                : (static_cast<std::uint32_t>(entt::to_entity(entity)) + 1U) & ~kGroup;
        return render::MeshBlendShading{
            .enabled = true,
            .id = id,
            .layers = blend->blend_layers,
            .mask = blend->blend_mask,
            .size = blend->size > 0.0F ? blend->size : profile->size,
            .sharpness = blend->sharpness > 0.0F ? blend->sharpness : profile->sharpness,
            .noise = blend->noise >= 0.0F ? std::min(blend->noise, 1.0F) : profile->noise,
            .bias = std::clamp(profile->bias + blend->bias, -1.0F, 1.0F),
            .strength = std::clamp(profile->strength * blend->strength, 0.0F, 1.0F)};
    };
    std::unordered_map<entt::entity, std::optional<render::MeshBlendShading>> shading;
    for (Draw& draw : draws_) {
        auto [found, added] = shading.try_emplace(draw.entity);
        std::optional<render::MeshBlendShading>& blend = found->second;
        if (added) {
            blend = shading_of(draw.entity);
        }
        const render::MeshBlendShading target = blend.value_or(render::MeshBlendShading{});
        if (draw.material.mesh_blend != target) {
            draw.material.mesh_blend = target;
            if (sync_materials) {
                sync_persistent_material(draw);
            }
        }
    }
}

void Renderer::cull_occluded(const world::World& world, const world::Tree3D& tree,
                             const CameraView& view, const world::Camera3D& lens, float width,
                             float height, const render::OcclusionCulling& settings,
                             std::uint32_t non_less_depth_layers) {
    occluded_ = 0;
    if (!settings.enabled) {
        occlusion_buffer_.resize(0, 0);
        occluder_scene_.build({});
        occlusion_timeouts_.clear();
        return;
    }
    const std::array<int, 2> size = OcclusionBuffer::size_for(
        static_cast<int>(width), static_cast<int>(height), settings.rays_per_thread);
    occlusion_buffer_.resize(size[0], size[1]);
    std::vector<std::array<Vec3, 3>> triangles = occluder_triangles(world, tree);
    for (std::array<Vec3, 3>& triangle : triangles) {
        for (Vec3& corner : triangle) {
            corner = corner - render_origin_;
        }
    }
    occluder_scene_.build(std::move(triangles));
    occlusion_buffer_.update(occluder_scene_,
                             {.transform = view.eye,
                              .projection = view.projection,
                              .near = lens.near,
                              .far = lens.far,
                              .orthogonal = lens.projection == "orthogonal"},
                             frame_, settings.jitter);
    const auto& ecs = world.ecs();
    const std::unordered_map<render::MeshId, Bounds> boxes = mesh_boxes();
    std::map<std::pair<entt::entity, std::size_t>, std::uint64_t> timeouts;
    std::map<entt::entity, std::size_t> counts;
    std::vector<Draw> kept;
    kept.reserve(draws_.size());
    for (Draw& draw : draws_) {
        const std::pair key{draw.entity, counts[draw.entity]++};
        const auto* instance = ecs.try_get<const world::Model3D>(draw.entity);
        const Bounds* draw_bounds = nullptr;
        if (!draw.cut.empty()) {
            draw_bounds = &draw.box;
        } else if (const auto box = boxes.find(draw.mesh); box != boxes.end()) {
            draw_bounds = &box->second;
        }
        bool hidden = false;
        if (draw.shadows != render::ShadowCasting::ShadowsOnly &&
            draw.shadows != render::ShadowCasting::DoubleSided && draw_bounds != nullptr &&
            (draw.layers & non_less_depth_layers) == 0 &&
            (instance == nullptr || !instance->skip_occlusion)) {
            std::uint64_t timeout = 0;
            if (const auto found = occlusion_timeouts_.find(key);
                found != occlusion_timeouts_.end()) {
                timeout = found->second;
            }
            if (draw.multi) {
                hidden = !draw.transforms.empty();
                for (const render::Mat4& m : draw.transforms) {
                    std::uint64_t t = timeout;
                    if (!occlusion_buffer_.occluded(placed_bounds(*draw_bounds, m), t)) {
                        hidden = false;
                        timeout = t;
                        break;
                    }
                    timeout = std::max(timeout, t);
                }
            } else {
                hidden = occlusion_buffer_.occluded(placed_bounds(*draw_bounds, draw.transform),
                                                    timeout);
            }
            timeouts.emplace(key, timeout);
        }
        if (!hidden) {
            kept.push_back(draw);
            continue;
        }
        ++occluded_;
        if (draw.shadows == render::ShadowCasting::On) {
            draw.shadows = render::ShadowCasting::ShadowsOnly;
            kept.push_back(draw);
        }
    }
    draws_ = std::move(kept);
    occlusion_timeouts_ = std::move(timeouts);
}

void Renderer::destroy_shadow_persistent(PersistentDraw& entry) {
    if (entry.shadow_instance_id != render::MeshInstanceId::None) {
        device_->destroy_mesh_instance(entry.shadow_instance_id);
        entry.shadow_instance_id = render::MeshInstanceId::None;
    }
    entry.shadow_mesh = render::MeshId::None;
    entry.shadow_previous.reset();
    entry.shadow_had_previous = false;
}

void Renderer::destroy_persistent_draw(PersistentDraw& entry) {
    destroy_shadow_persistent(entry);
    if (entry.instance_id != render::MeshInstanceId::None) {
        device_->destroy_mesh_instance(entry.instance_id);
        entry.instance_id = render::MeshInstanceId::None;
    }
    if (entry.material_id != render::MaterialId::None) {
        device_->destroy_material(entry.material_id);
        entry.material_id = render::MaterialId::None;
    }
}

void Renderer::clear_persistent_draws() {
    for (auto& [key, entry] : persistent_draws_) {
        destroy_persistent_draw(entry);
    }
    persistent_draws_.clear();
}

void Renderer::disambiguate_draw_keys() {
    std::unordered_set<DrawKey, DrawKeyHash> seen;
    seen.reserve(draws_.size());
    for (Draw& draw : draws_) {
        while (!seen.insert(draw.key).second) {
            ++draw.key.extra;
        }
    }
}

void Renderer::sync_persistent_draw(Draw& draw, bool sync_final_state) {
    draw.persistent = render::MeshInstanceId::None;
    draw.shadow_persistent = render::MeshInstanceId::None;
    if (!persistent_supported_ || draw.cluster_mesh != render::ClusterMeshId::None ||
        draw.mesh == render::MeshId::None) {
        if (const auto it = persistent_draws_.find(draw.key); it != persistent_draws_.end()) {
            destroy_persistent_draw(it->second);
            persistent_draws_.erase(it);
        }
        return;
    }
    if (draw.multi && draw.transforms.empty()) {
        if (const auto it = persistent_draws_.find(draw.key); it != persistent_draws_.end()) {
            destroy_persistent_draw(it->second);
            persistent_draws_.erase(it);
        }
        return;
    }
    auto [it, inserted] = persistent_draws_.try_emplace(draw.key);
    PersistentDraw& entry = it->second;
    const auto unsupported = [](const Error& error) {
        return error.code == ErrorCode::PlatformFailure &&
               error.message.find("doesn't support persistent") != std::string::npos;
    };
    bool mat_id_changed = false;
    if (entry.material_id == render::MaterialId::None) {
        auto made = device_->create_material(draw.material);
        if (!made) {
            if (unsupported(made.error())) {
                persistent_supported_ = false;
                clear_persistent_draws();
            } else {
                persistent_draws_.erase(it);
            }
            return;
        }
        entry.material_id = made.value();
        entry.material = draw.material;
        mat_id_changed = true;
    } else if (entry.material != draw.material) {
        if (auto updated = device_->update_material(entry.material_id, draw.material); !updated) {
            if (unsupported(updated.error())) {
                persistent_supported_ = false;
                clear_persistent_draws();
            }
            return;
        }
        entry.material = draw.material;
    }
    const render::ShadowCasting target_shadows =
        (sync_final_state || entry.instance_id == render::MeshInstanceId::None) ? draw.shadows
                                                                                : entry.shadows;
    const std::uint32_t target_lod =
        (draw.cut.empty() && draw.lods != nullptr && !draw.lods->empty()) ? render::kAutoLod : 0U;
    if (entry.instance_id != render::MeshInstanceId::None && entry.multi != draw.multi) {
        device_->destroy_mesh_instance(entry.instance_id);
        entry.instance_id = render::MeshInstanceId::None;
    }
    if (draw.multi) {
        const bool has_prev = !draw.previous_transforms.empty();
        const bool inst_changed =
            entry.instance_id == render::MeshInstanceId::None || mat_id_changed ||
            entry.mesh != draw.mesh || entry.transforms != draw.transforms ||
            entry.had_previous != has_prev ||
            (has_prev && entry.previous_transforms != draw.previous_transforms) ||
            entry.layers != draw.layers || entry.shadows != target_shadows ||
            entry.lod != target_lod || entry.lod_bias != draw.lod_bias;
        if (inst_changed) {
            const render::MultiMeshInstanceDesc desc{
                .mesh = draw.mesh,
                .material = entry.material_id,
                .transforms = draw.transforms,
                .previous_transforms = draw.previous_transforms,
                .layers = draw.layers,
                .shadows = target_shadows,
                .lod = target_lod,
                .lod_bias = draw.lod_bias,
            };
            if (entry.instance_id == render::MeshInstanceId::None) {
                auto made = device_->create_mesh_instances(desc);
                if (!made) {
                    if (unsupported(made.error())) {
                        persistent_supported_ = false;
                        clear_persistent_draws();
                    } else {
                        destroy_persistent_draw(entry);
                        persistent_draws_.erase(it);
                    }
                    return;
                }
                entry.instance_id = made.value();
            } else if (auto updated = device_->update_mesh_instances(entry.instance_id, desc);
                       !updated) {
                if (unsupported(updated.error())) {
                    persistent_supported_ = false;
                    clear_persistent_draws();
                }
                return;
            }
            entry.multi = true;
            entry.mesh = draw.mesh;
            entry.transforms = draw.transforms;
            entry.previous_transforms = draw.previous_transforms;
            entry.had_previous = has_prev;
            entry.layers = draw.layers;
            entry.shadows = target_shadows;
            entry.lod = target_lod;
            entry.lod_bias = draw.lod_bias;
        }
    } else {
        const bool has_prev = draw.previous.has_value();
        const bool inst_changed =
            entry.instance_id == render::MeshInstanceId::None || mat_id_changed ||
            entry.mesh != draw.mesh || entry.transform != draw.transform ||
            entry.had_previous != has_prev || (has_prev && entry.previous != draw.previous) ||
            entry.layers != draw.layers || entry.shadows != target_shadows ||
            entry.lod != target_lod || entry.lod_bias != draw.lod_bias;
        if (inst_changed) {
            const render::MeshInstanceDesc desc{
                .mesh = draw.mesh,
                .material = entry.material_id,
                .transform = draw.transform,
                .previous = draw.previous,
                .layers = draw.layers,
                .shadows = target_shadows,
                .lod = target_lod,
                .lod_bias = draw.lod_bias,
            };
            if (entry.instance_id == render::MeshInstanceId::None) {
                auto made = device_->create_mesh_instance(desc);
                if (!made) {
                    if (unsupported(made.error())) {
                        persistent_supported_ = false;
                        clear_persistent_draws();
                    } else {
                        destroy_persistent_draw(entry);
                        persistent_draws_.erase(it);
                    }
                    return;
                }
                entry.instance_id = made.value();
            } else if (auto updated = device_->update_mesh_instance(entry.instance_id, desc);
                       !updated) {
                if (unsupported(updated.error())) {
                    persistent_supported_ = false;
                    clear_persistent_draws();
                }
                return;
            }
            entry.multi = false;
            entry.mesh = draw.mesh;
            entry.transform = draw.transform;
            entry.previous = draw.previous;
            entry.had_previous = has_prev;
            entry.layers = draw.layers;
            entry.shadows = target_shadows;
            entry.lod = target_lod;
            entry.lod_bias = draw.lod_bias;
        }
    }
    draw.persistent = entry.instance_id;
    if (sync_final_state) {
        if (draw.shadow_mesh != render::MeshId::None) {
            const bool has_prev = draw.previous.has_value();
            const bool shadow_changed =
                entry.shadow_instance_id == render::MeshInstanceId::None || mat_id_changed ||
                entry.shadow_mesh != draw.shadow_mesh || entry.shadow_transform != draw.transform ||
                entry.shadow_had_previous != has_prev ||
                (has_prev && entry.shadow_previous != draw.previous) ||
                entry.shadow_layers != draw.layers || entry.shadow_lod != target_lod ||
                entry.shadow_lod_bias != draw.lod_bias;
            if (shadow_changed) {
                const render::MeshInstanceDesc desc{
                    .mesh = draw.shadow_mesh,
                    .material = entry.material_id,
                    .transform = draw.transform,
                    .previous = draw.previous,
                    .layers = draw.layers,
                    .shadows = render::ShadowCasting::ShadowsOnly,
                    .lod = target_lod,
                    .lod_bias = draw.lod_bias,
                };
                if (entry.shadow_instance_id == render::MeshInstanceId::None) {
                    auto made = device_->create_mesh_instance(desc);
                    if (!made) {
                        return;
                    }
                    entry.shadow_instance_id = made.value();
                } else if (auto updated =
                               device_->update_mesh_instance(entry.shadow_instance_id, desc);
                           !updated) {
                    return;
                }
                entry.shadow_mesh = draw.shadow_mesh;
                entry.shadow_transform = draw.transform;
                entry.shadow_previous = draw.previous;
                entry.shadow_had_previous = has_prev;
                entry.shadow_layers = draw.layers;
                entry.shadow_lod = target_lod;
                entry.shadow_lod_bias = draw.lod_bias;
            }
            draw.shadow_persistent = entry.shadow_instance_id;
        } else {
            destroy_shadow_persistent(entry);
        }
    }
}

void Renderer::sync_persistent_draws(bool sync_final_state, bool prune) {
    if (!persistent_supported_) {
        return;
    }
    if (prune) {
        std::unordered_set<DrawKey, DrawKeyHash> seen;
        seen.reserve(draws_.size());
        for (const Draw& draw : draws_) {
            if (draw.cluster_mesh == render::ClusterMeshId::None &&
                draw.mesh != render::MeshId::None && (!draw.multi || !draw.transforms.empty())) {
                seen.insert(draw.key);
            }
        }
        for (auto it = persistent_draws_.begin(); it != persistent_draws_.end();) {
            if (!seen.contains(it->first)) {
                destroy_persistent_draw(it->second);
                it = persistent_draws_.erase(it);
            } else {
                ++it;
            }
        }
    }
    if (!sync_final_state) {
        for (Draw& draw : draws_) {
            const auto it = persistent_draws_.find(draw.key);
            if (it == persistent_draws_.end()) {
                continue;
            }
            const PersistentDraw& entry = it->second;
            const auto cut_it = draw.cut.empty() ? cuts_.end() : cuts_.find(draw.cut);
            const bool live_cut = cut_it != cuts_.end() && cut_it->second.used == frame_;
            const bool live_cut_mesh =
                live_cut && (entry.mesh == cut_it->second.id ||
                             (cut_it->second.seen_id != render::MeshId::None &&
                              entry.mesh == cut_it->second.seen_id));
            const bool live_cut_shadow =
                live_cut && (entry.shadow_mesh == cut_it->second.id ||
                             (cut_it->second.seen_id != render::MeshId::None &&
                              entry.shadow_mesh == cut_it->second.seen_id));
            if (live_cut_mesh && entry.multi == draw.multi) {
                draw.persistent = entry.instance_id;
                if (entry.material != draw.material) {
                    sync_persistent_material(draw);
                }
            } else if (entry.mesh != draw.mesh || entry.material != draw.material ||
                       entry.multi != draw.multi) {
                sync_persistent_draw(draw, false);
            } else {
                draw.persistent = entry.instance_id;
            }
            if (!live_cut_shadow && entry.shadow_instance_id != render::MeshInstanceId::None &&
                entry.shadow_mesh != draw.shadow_mesh) {
                destroy_shadow_persistent(it->second);
            }
        }
        return;
    }
    for (Draw& draw : draws_) {
        sync_persistent_draw(draw, true);
        if (!persistent_supported_) {
            break;
        }
    }
}

void Renderer::sync_persistent_material(const Draw& draw) {
    if (!persistent_supported_ || draw.persistent == render::MeshInstanceId::None) {
        return;
    }
    const auto it = persistent_draws_.find(draw.key);
    if (it == persistent_draws_.end() || it->second.material_id == render::MaterialId::None ||
        it->second.material == draw.material) {
        return;
    }
    if (auto updated = device_->update_material(it->second.material_id, draw.material); updated) {
        it->second.material = draw.material;
    }
}

Result<void> Renderer::draw() {
    for (const Draw& draw : draws_) {
        if (draw.cluster_mesh != render::ClusterMeshId::None) {
            if (auto drawn = device_->draw_cluster_mesh(draw.cluster_mesh, draw.transform,
                                                        draw.material, draw.cluster_view,
                                                        draw.layers, draw.shadows, draw.previous);
                !drawn) {
                return drawn;
            }
            continue;
        }
        const std::uint32_t requested_lod =
            (draw.cut.empty() && draw.lods != nullptr && !draw.lods->empty()) ? render::kAutoLod
                                                                              : 0U;
        if (draw.persistent != render::MeshInstanceId::None) {
            if (auto drawn = device_->draw_mesh_instance(draw.persistent); !drawn) {
                return drawn;
            }
            if (draw.shadow_persistent != render::MeshInstanceId::None) {
                if (auto drawn = device_->draw_mesh_instance(draw.shadow_persistent); !drawn) {
                    return drawn;
                }
            } else if (draw.shadow_mesh != render::MeshId::None) {
                if (auto drawn = device_->draw_mesh(draw.shadow_mesh, draw.transform, draw.material,
                                                    draw.layers, render::ShadowCasting::ShadowsOnly,
                                                    draw.previous, requested_lod, draw.lod_bias);
                    !drawn) {
                    return drawn;
                }
            }
            continue;
        }
        if (draw.multi) {
            for (std::size_t i = 0; i < draw.transforms.size(); ++i) {
                const std::optional<render::Mat4> previous =
                    i < draw.previous_transforms.size()
                        ? std::optional<render::Mat4>{draw.previous_transforms[i]}
                        : std::nullopt;
                if (auto drawn = device_->draw_mesh(draw.mesh, draw.transforms[i], draw.material,
                                                    draw.layers, draw.shadows, previous,
                                                    requested_lod, draw.lod_bias);
                    !drawn) {
                    return drawn;
                }
            }
        } else if (auto drawn = device_->draw_mesh(draw.mesh, draw.transform, draw.material,
                                                   draw.layers, draw.shadows, draw.previous,
                                                   requested_lod, draw.lod_bias);
                   !drawn) {
            return drawn;
        }
        if (draw.shadow_mesh != render::MeshId::None) {
            if (auto drawn = device_->draw_mesh(draw.shadow_mesh, draw.transform, draw.material,
                                                draw.layers, render::ShadowCasting::ShadowsOnly,
                                                draw.previous, requested_lod, draw.lod_bias);
                !drawn) {
                return drawn;
            }
        }
    }
    return {};
}

}
