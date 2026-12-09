// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#include "slash/canvas/canvas.hpp"
#include "slash/canvas/debug_draw.hpp"
#include "slash/canvas/distortion.hpp"
#include "slash/canvas/gpu_particles.hpp"
#include "slash/canvas/particles.hpp"
#include "slash/core/log.hpp"
#include "slash/core/profile.hpp"
#include "slash/procedural/foliage.hpp"
#include "slash/procedural/texture.hpp"
#include "slash/procedural/texture_graph.hpp"
#include "slash/render/frame_generator.hpp"
#include "slash/scene3d/fluid.hpp"
#include "slash/scene3d/material.hpp"
#include "slash/ui/ui.hpp"
#include "slash/video/video.hpp"
#include "slash/world/cloth2d.hpp"
#include "slash/world/flesh.hpp"
#include "slash/world/fluid.hpp"
#include "slash/world/grains.hpp"
#include "slash/world/hair.hpp"
#include "slash/world/skeleton2d.hpp"
#include "slash/world/water.hpp"
#include "slash/world/wind.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace slash::canvas {
namespace {

std::uint8_t to_byte(float channel) {
    return static_cast<std::uint8_t>(std::lround(std::clamp(channel, 0.0F, 1.0F) * 255.0F));
}

std::string number(float value) {
    std::string text = std::to_string(value);
    text.erase(text.find_last_not_of('0') + 1);
    if (text.ends_with('.')) {
        text.pop_back();
    }
    return text;
}

render::Filter resolve_filter(std::string_view filter, render::Filter fallback) {
    if (filter == "nearest") {
        return render::Filter::Nearest;
    }
    if (filter == "linear") {
        return render::Filter::Linear;
    }
    return fallback;
}

// A canvas transform as the matrix a draw's material moves its positions by.
render::Mat4 matrix(const world::Affine2D& t) {
    return render::Mat4{static_cast<float>(t.x.x),
                        static_cast<float>(t.x.y),
                        0.0F,
                        0.0F,
                        static_cast<float>(t.y.x),
                        static_cast<float>(t.y.y),
                        0.0F,
                        0.0F,
                        0.0F,
                        0.0F,
                        1.0F,
                        0.0F,
                        static_cast<float>(t.origin.x),
                        static_cast<float>(t.origin.y),
                        0.0F,
                        1.0F};
}

// Where a Parallax2D's repeat draws its children, as offsets in their canvas's pixels for a
// Parallax2D whose global transform is global, in the order they are drawn, the first place
// included; empty when it doesn't repeat.
std::vector<Vec2> repeat_offsets(const world::Parallax2D& parallax, const world::Affine2D& global) {
    const Vec2 size{std::max<real_t>(parallax.repeat_size.x, 0.0F),
                    std::max<real_t>(parallax.repeat_size.y, 0.0F)};
    if (size.x == 0.0F && size.y == 0.0F) {
        return {};
    }
    const int times = std::max(parallax.repeat_times, 1);
    const int before = times / 2; // copies before the first place, rounded down
    const Vec2 start = size * static_cast<float>(-before);
    const int times_x = size.x != 0.0F ? times : 0;
    const int times_y = size.y != 0.0F ? times : 0;
    std::vector<Vec2> out;
    for (int ry = 0; ry <= times_y; ++ry) {
        const float oy = start.y + (static_cast<float>(ry) * size.y);
        for (int rx = 0; rx <= times_x; ++rx) {
            const float ox = start.x + (static_cast<float>(rx) * size.x);
            // final_transform.basis_xform(offset).
            out.push_back(
                {(global.x.x * ox) + (global.y.x * oy), (global.x.y * ox) + (global.y.y * oy)});
        }
    }
    return out;
}

// The live particles of a system with trails of trail particles (1 without), copies not counted.
std::size_t live_count(std::span<const render::Particle> particles, std::uint32_t trail) {
    return static_cast<std::size_t>(
        std::ranges::count_if(particles.first(particles.size() / std::max(trail, 1U)),
                              [](const render::Particle& p) { return p.active(); }));
}

// Adds a GpuEmitter2D's live particles' quads, or its trails' segments, as the device draws
// them: one not live has no area.
void append_live_quads(std::span<const render::Particle> particles, const render::ParticleDraw& at,
                       std::uint32_t trail, std::vector<render::Vertex2D>& vertices) {
    std::vector<render::Vertex2D> quads;
    render::particle_vertices(particles, at, quads, trail);
    for (std::size_t q = 0; q + 6 <= quads.size(); q += 6) {
        const auto quad = std::span(quads).subspan(q, 6);
        if (std::ranges::any_of(quad, [](const render::Vertex2D& v) {
                return v.rgba != std::array<std::uint8_t, 4>{};
            })) {
            vertices.insert(vertices.end(), quad.begin(), quad.end());
        }
    }
}

// A sprite, or a run of a layer's tiles with one texture: vertices from first, in order.
struct Item {
    std::size_t canvas = 0; // in canvases.all()
    int z_index = 0;
    std::uint64_t order = 0; // Tree2D::draw_key
    std::uint32_t part = 0;
    render::TextureId texture = render::TextureId::None;
    std::size_t first = 0;
    std::size_t count = 0;
    render::Material material;
    // For FrameContents.
    entt::entity entity = entt::null;
    FrameItem::Kind kind = FrameItem::Kind::Sprite;
    const render::Image* image = nullptr; // white when null
    std::string_view path;                // the image's project path
    std::size_t drawn = 0;                // tiles or particles
    // A GpuEmitter2D's particles, which the device draws instead of the vertices.
    render::ParticlesId particles = render::ParticlesId::None;
    render::ParticleDraw look;
};

// A Reflection2D's pass, drawn into its target before the frame: what its canvas draws before
// it, through view, which turns the screen upside down about its mirror line and puts its rect
// at the target's corner.
struct ReflectionPass {
    std::size_t canvas = 0;
    int z_index = 0;
    std::uint64_t order = 0;
    render::TextureId target = render::TextureId::None;
    render::Mat4 view{};
};

// Whether an item draws before a reflection, in its canvas, so the reflection shows it.
bool reflected(const Item& item, const ReflectionPass& pass) {
    if (item.canvas != pass.canvas || item.kind == FrameItem::Kind::Reflection ||
        item.particles != render::ParticlesId::None) {
        return false;
    }
    return item.z_index != pass.z_index ? item.z_index < pass.z_index : item.order < pass.order;
}

} // namespace

Vec2 to_world(const world::World& world, Vec2 point, entt::entity in) {
    const world::Tree2D tree(world);
    const world::Canvases canvases = world::canvases(world, tree, ui::settings(world).viewport);
    return world::screen_transform(world, canvases, in).inverse().apply(point);
}

Vec2 to_screen(const world::World& world, Vec2 point, entt::entity in) {
    const world::Tree2D tree(world);
    const world::Canvases canvases = world::canvases(world, tree, ui::settings(world).viewport);
    return world::screen_transform(world, canvases, in).apply(point);
}

Result<std::array<render::Vertex2D, 6>> sprite_quad(const world::Sprite2D& sprite,
                                                    const world::Transform2D& transform,
                                                    std::uint32_t texture_width,
                                                    std::uint32_t texture_height) {
    if (texture_width == 0 || texture_height == 0) {
        return make_error(ErrorCode::InvalidArgument, "the texture is empty");
    }
    const auto width = static_cast<float>(texture_width);
    const auto height = static_cast<float>(texture_height);
    // The part of the texture to split into frames.
    float rx = 0.0F;
    float ry = 0.0F;
    float rw = width;
    float rh = height;
    if (sprite.region.z > 0.0F && sprite.region.w > 0.0F) {
        rx = sprite.region.x;
        ry = sprite.region.y;
        rw = sprite.region.z;
        rh = sprite.region.w;
        if (rx < 0.0F || ry < 0.0F || rx + rw > width || ry + rh > height) {
            return make_error(ErrorCode::InvalidArgument,
                              "region [" + number(rx) + ", " + number(ry) + ", " + number(rw) +
                                  ", " + number(rh) + "] goes outside the " +
                                  std::to_string(texture_width) + "x" +
                                  std::to_string(texture_height) + " texture");
        }
    }
    if (sprite.columns < 1 || sprite.rows < 1) {
        return make_error(ErrorCode::InvalidArgument, "hframes and vframes must be at least 1");
    }
    const int count = sprite.columns * sprite.rows;
    if (sprite.frame < 0 || sprite.frame >= count) {
        return make_error(ErrorCode::InvalidArgument,
                          "frame " + std::to_string(sprite.frame) + " is outside the sheet's " +
                              std::to_string(count) + " frames, numbered from 0");
    }
    const float cell_w = rw / static_cast<float>(sprite.columns);
    const float cell_h = rh / static_cast<float>(sprite.rows);
    const int column = sprite.frame % sprite.columns;
    const int row = sprite.frame / sprite.columns;
    const float cell_x = rx + (static_cast<float>(column) * cell_w);
    const float cell_y = ry + (static_cast<float>(row) * cell_h);

    float u0 = cell_x / width;
    float u1 = (cell_x + cell_w) / width;
    float v0 = cell_y / height;
    float v1 = (cell_y + cell_h) / height;
    // Flipping mirrors the texture in place; the rectangle stays where it is.
    if (sprite.flip_h) {
        std::swap(u0, u1);
    }
    if (sprite.flip_v) {
        std::swap(v0, v1);
    }

    const float x0 = sprite.offset.x - (sprite.centered ? cell_w / 2.0F : 0.0F);
    const float y0 = sprite.offset.y - (sprite.centered ? cell_h / 2.0F : 0.0F);
    const float x1 = x0 + cell_w;
    const float y1 = y0 + cell_h;
    const float cos_r = std::cos(transform.rotation);
    const float sin_r = std::sin(transform.rotation);
    // The y axis's angle: skew leans it from square.
    const float cos_k =
        transform.skew == 0.0F ? cos_r : std::cos(transform.rotation + transform.skew);
    const float sin_k =
        transform.skew == 0.0F ? sin_r : std::sin(transform.rotation + transform.skew);
    const std::array<std::uint8_t, 4> rgba{to_byte(sprite.tint.x), to_byte(sprite.tint.y),
                                           to_byte(sprite.tint.z), to_byte(sprite.tint.w)};
    const auto corner = [&](float x, float y, float u, float v) {
        const float sx = x * transform.scale.x;
        const float sy = y * transform.scale.y;
        return render::Vertex2D{.x = to_float(transform.position.x + (sx * cos_r) - (sy * sin_k)),
                                .y = to_float(transform.position.y + (sx * sin_r) + (sy * cos_k)),
                                .u = u,
                                .v = v,
                                .rgba = rgba};
    };
    const render::Vertex2D top_left = corner(x0, y0, u0, v0);
    const render::Vertex2D top_right = corner(x1, y0, u1, v0);
    const render::Vertex2D bottom_left = corner(x0, y1, u0, v1);
    const render::Vertex2D bottom_right = corner(x1, y1, u1, v1);
    return std::array<render::Vertex2D, 6>{top_left,  top_right,    bottom_left,
                                           top_right, bottom_right, bottom_left};
}

world::Transform2D interpolate(const world::Transform2D& from, const world::Transform2D& to,
                               double alpha) {
    const auto t = static_cast<float>(std::clamp(alpha, 0.0, 1.0));
    const auto lerp = [t](float a, float b) { return a + ((b - a) * t); };
    constexpr float kTwoPi = 2.0F * std::numbers::pi_v<float>;
    // The turn from one rotation to the other, between -pi and pi.
    float turn = std::fmod(to.rotation - from.rotation, kTwoPi);
    if (turn > std::numbers::pi_v<float>) {
        turn -= kTwoPi;
    } else if (turn < -std::numbers::pi_v<float>) {
        turn += kTwoPi;
    }
    world::Transform2D out;
    out.position = {lerp(from.position.x, to.position.x), lerp(from.position.y, to.position.y)};
    out.rotation = t >= 1.0F ? to.rotation : from.rotation + (turn * t);
    out.scale = {lerp(from.scale.x, to.scale.x), lerp(from.scale.y, to.scale.y)};
    out.skew = lerp(from.skew, to.skew);
    return out;
}

Inherited inherited(const world::World& world, const world::Tree2D& tree, entt::entity entity) {
    Inherited out;
    const auto& ecs = world.ecs();
    const auto top_level = [&](entt::entity of) {
        const auto* transform = ecs.try_get<world::Transform2D>(of);
        return transform != nullptr && transform->top_level;
    };
    // Top-level items hang from the canvas, not their parents: no z_index or tint comes past one,
    // though hiding a parent still hides it.
    bool add_z = !top_level(entity);
    bool add_tint = add_z;
    for (entt::entity up = tree.parent(entity); up != entt::null; up = tree.parent(up)) {
        const auto take = [&](int z, bool relative, bool visible, const Vec4* modulate) {
            if (add_z) {
                out.z_index += z;
                add_z = relative;
            }
            out.visible = out.visible && visible;
            if (add_tint && modulate != nullptr) {
                out.modulate = {out.modulate.x * modulate->x, out.modulate.y * modulate->y,
                                out.modulate.z * modulate->z, out.modulate.w * modulate->w};
            }
        };
        if (const auto* sprite = ecs.try_get<world::Sprite2D>(up); sprite != nullptr) {
            take(sprite->sort_order, sprite->sort_order_relative, sprite->visible, &sprite->tint);
        } else if (const auto* layer = ecs.try_get<world::TileLayer2D>(up); layer != nullptr) {
            take(layer->sort_order, layer->sort_order_relative, layer->visible, &layer->tint);
        } else if (const auto* emitter = ecs.try_get<world::Emitter2D>(up); emitter != nullptr) {
            take(emitter->sort_order, emitter->sort_order_relative, emitter->visible, nullptr);
        } else if (const auto* gpu = ecs.try_get<world::GpuEmitter2D>(up); gpu != nullptr) {
            take(gpu->sort_order, gpu->sort_order_relative, gpu->visible, nullptr);
        }
        if (top_level(up)) {
            add_z = false;
            add_tint = false;
        }
    }
    return out;
}

int z_index(int own, bool relative, const Inherited& from_parents) {
    constexpr int kZLimit = 4096;
    return std::clamp(relative ? own + from_parents.z_index : own, -kZLimit, kZLimit);
}

namespace {

// An entity's ID, or "entity <n>" for one without, for warnings.
std::string entity_name(const world::World& world, entt::entity entity) {
    const std::string_view id = world.id_of(entity);
    return id.empty() ? "entity " + std::to_string(entt::to_entity(entity)) : std::string(id);
}

// The wind at each node, as the wind system blows it, which canvas shaders read as WIND.
class NodeWind {
public:
    NodeWind(const world::World& world, const world::Tree2D& tree)
        : tree_(tree), field_(world, tree), time_(world::wind_time(world)) {}

    [[nodiscard]] Vec2 at(entt::entity entity) const {
        return field_.empty() ? Vec2{} : field_.at(tree_.global(entity).position, time_);
    }

private:
    const world::Tree2D& tree_;
    world::WindField2D field_;
    double time_;
};

// Whether a texture is a video's frame that isn't decoded yet, which draws nothing until it is.
bool awaits_video_frame(const world::World& world, std::string_view texture) {
    if (!texture.starts_with(video::kTexturePrefix)) {
        return false;
    }
    const video::Shown shown = video::shown(world, texture.substr(video::kTexturePrefix.size()));
    return shown.player && shown.image == nullptr && shown.error.empty();
}

// What the project's settings say about how a frame's meshes are lit and drawn.
void apply_settings(render::Scene3D& scene, const Settings& project) {
    scene.method = project.rendering_method;
    scene.subsurface = project.subsurface;
    scene.mesh_blend = project.mesh_blend;
    scene.sdfgi.ray_count = project.sdfgi.probe_ray_count;
    scene.sdfgi.frames_to_converge = project.sdfgi.frames_to_converge;
    scene.sdfgi.frames_to_update_light = project.sdfgi.frames_to_update_lights;
}

} // namespace

double material_time(std::uint64_t tick, double tick_seconds, double interpolation) {
    return std::max(static_cast<double>(tick) - 1.0 + std::clamp(interpolation, 0.0, 1.0), 0.0) *
           tick_seconds;
}

CanvasRenderer::CanvasRenderer(render::RenderDevice& device, asset::Assets& assets)
    : device_(&device), assets_(&assets),
      scene3d_(
          device,
          [this](const std::string& path, render::Filter filter) -> Result<scene3d::SourceTexture> {
              auto made = texture(path, filter);
              if (!made) {
                  return made.error();
              }
              return scene3d::SourceTexture{.id = made.value()->id,
                                            .width = made.value()->width,
                                            .height = made.value()->height};
          },
          [this](const std::string& path) -> Result<scene3d::SourceModel> {
              auto it = models_.find(path);
              if (it == models_.end()) {
                  auto loaded = assets_->load<scene3d::Model>(path);
                  if (!loaded) {
                      return loaded.error();
                  }
                  it = models_.emplace(path, std::move(loaded).value()).first;
              }
              return scene3d::SourceModel{.model = it->second.share(),
                                          .version = it->second.version()};
          },
          [this](const std::string& path) -> Result<scene3d::SourceLightmap> {
              LightmapEntry& entry = lightmaps_[path];
              if (!entry.data) {
                  auto loaded = assets_->load<scene3d::LightmapData>(path);
                  if (!loaded) {
                      lightmaps_.erase(path);
                      return loaded.error();
                  }
                  entry.data = std::move(loaded).value();
              }
              // Its texels' file, again when a reload names another.
              const std::string& texture = entry.data->texture;
              if (!entry.texels || entry.texels.path() != texture) {
                  auto loaded = assets_->load<render::HdrImage>(texture);
                  if (!loaded) {
                      return make_error(loaded.error().code, "its texture \"" + texture +
                                                                 "\": " + loaded.error().message);
                  }
                  entry.texels = std::move(loaded).value();
              }
              return scene3d::SourceLightmap{.data = entry.data.share(),
                                             .texels = entry.texels.share()};
          },
          [this](const std::string& path) -> Result<std::shared_ptr<const scene3d::VoxelGIData>> {
              auto it = voxel_gis_.find(path);
              if (it == voxel_gis_.end()) {
                  auto loaded = assets_->load<scene3d::VoxelGIData>(path);
                  if (!loaded) {
                      return loaded.error();
                  }
                  it = voxel_gis_.emplace(path, std::move(loaded).value()).first;
              }
              return it->second.share();
          },
          [this](const std::string& path) -> Result<std::shared_ptr<const render::Image>> {
              auto loaded = light_image(path);
              if (!loaded) {
                  return loaded.error();
              }
              return light_images_.at(path).share();
          }) {
    scene3d_.set_particle_processes(
        [this](
            const std::string& path) -> Result<std::shared_ptr<const render::ParticleProcess3D>> {
            auto it = processes_.find(path);
            if (it == processes_.end()) {
                auto loaded = assets_->load<ProcessMaterial>(path);
                if (!loaded) {
                    return loaded.error();
                }
                it = processes_.emplace(path, std::move(loaded).value()).first;
            }
            std::shared_ptr<const ProcessMaterial> material = it->second.share();
            const render::ParticleProcess3D* space = &material->space;
            return std::shared_ptr<const render::ParticleProcess3D>(std::move(material), space);
        });
    scene3d_.set_override_materials(
        [this](const std::string& path, const std::map<std::string, json::Value>& params,
               double time) { return override_material(path, params, time); });
    scene3d_.set_splats(
        [this](const std::string& path) -> Result<std::shared_ptr<const render::GaussianSplats>> {
            auto it = splats_.find(path);
            if (it == splats_.end()) {
                auto loaded = assets_->load<render::GaussianSplats>(path);
                if (!loaded) {
                    return loaded.error();
                }
                it = splats_.emplace(path, std::move(loaded).value()).first;
            }
            return it->second.share();
        });
    scene3d_.set_ies(
        [this](const std::string& path) -> Result<std::shared_ptr<const render::IesProfile>> {
            auto it = ies_.find(path);
            if (it == ies_.end()) {
                auto loaded = assets_->load<render::IesProfile>(path);
                if (!loaded) {
                    return loaded.error();
                }
                it = ies_.emplace(path, std::move(loaded).value()).first;
            }
            return it->second.share();
        });
    // Texture graphs loaded from now on bake on this device's GPU where it has one.
    if (device.gpu_texture_graphs()) {
        bakes_graphs_ = true;
        previous_graph_device_ = procedural::graph_device();
        procedural::set_graph_device(&device);
    }
}

Result<scene3d::OverrideMaterial>
CanvasRenderer::override_material(const std::string& path,
                                  const std::map<std::string, json::Value>& params, double time) {
    scene3d::OverrideMaterial out;
    if (path.ends_with(scene3d::kStandardMaterialSuffix)) {
        auto doc = assets_->load<json::Value>(path);
        if (!doc) {
            return doc.error();
        }
        auto standard = scene3d::parse_standard_material(*doc.value());
        if (!standard) {
            return standard.error();
        }
        out.standard = std::move(standard).value();
        return out;
    }
    auto entry = material_entry(path);
    if (!entry) {
        return entry.error();
    }
    const MaterialEntry& found = *entry.value();
    if (found.material->shader_type == render::ShaderType::Canvas) {
        return make_error(ErrorCode::InvalidArgument,
                          "\"" + path +
                              "\" is a canvas material; a mesh takes one with \"shader_type\": "
                              "\"spatial\", and a compositor effect one with \"compositor\"");
    }
    std::string failed;
    auto instance = instantiate(*found.material, params, time, &failed);
    if (!instance) {
        return make_error(instance.error().code,
                          "material_params/" + failed + ": " + instance.error().message);
    }
    const MaterialInstance& made = instance.value();
    out.type = found.material->shader_type;
    out.shader = found.shader;
    std::copy(made.program.constants.begin(),
              made.program.constants.begin() +
                  static_cast<std::ptrdiff_t>(
                      std::min(made.program.constants.size(), out.constants.size())),
              out.constants.begin());
    for (std::size_t slot = 0; slot < out.textures.size(); ++slot) {
        const MaterialTextureRef& texture = made.spatial_textures.at(slot);
        out.textures.at(slot) = {
            .path = texture.path, .repeat = texture.repeat, .filter = texture.filter};
    }
    out.blend = made.modes.blend;
    out.cull = made.modes.cull;
    out.unshaded = made.modes.unshaded;
    out.fog_disabled = made.modes.fog_disabled;
    out.shadows_disabled = made.modes.shadows_disabled;
    if (found.compiled && found.compiled->alpha_scissor_used) {
        out.transparency = render::Transparency::AlphaScissor;
    } else if (found.compiled && found.compiled->alpha_used) {
        out.transparency = render::Transparency::Alpha;
    }
    return out;
}

CanvasRenderer::~CanvasRenderer() {
    if (bakes_graphs_ && procedural::graph_device() == device_) {
        procedural::set_graph_device(previous_graph_device_);
    }
    for (const auto& [key, texture] : textures_) {
        device_->destroy_texture(texture.id);
    }
    for (const auto& [texture, version] : pages_) {
        device_->destroy_texture(texture);
    }
    for (const render::TextureId texture : {atlas_, shadow_map_}) {
        if (texture != render::TextureId::None) {
            device_->destroy_texture(texture);
        }
    }
    for (const auto& [path, entry] : materials_) {
        if (entry.shader != render::ShaderId::None) {
            device_->destroy_shader(entry.shader);
        }
    }
    for (const auto& [entity, system] : gpu_systems_) {
        if (system.id != render::ParticlesId::None) {
            device_->destroy_particles(system.id);
        }
    }
    if (upscaler_ != nullptr) {
        upscaler_->release(*device_);
    }
    release_generation_targets();
    if (distortion_target_ != render::TextureId::None) {
        device_->destroy_texture(distortion_target_);
    }
    for (const auto& [entity, target] : reflection_targets_) {
        device_->destroy_texture(target.id);
    }
}

void CanvasRenderer::release_generation_targets() {
    for (render::TextureId& target : generation_targets_) {
        if (target != render::TextureId::None) {
            device_->destroy_texture(std::exchange(target, render::TextureId::None));
        }
    }
    generation_size_ = {};
}

void CanvasRenderer::before_tick(const world::World& world) {
    scene3d_.before_tick(world);
    previous_.clear();
    const auto& ecs = world.ecs();
    const world::Tree2D tree(world);
    // Where each thing that draws is, after its parents.
    const auto keep = [&](auto view) {
        for (const entt::entity entity : view) {
            previous_.emplace(entity, tree.global(entity));
        }
    };
    keep(ecs.view<const world::Transform2D, const world::Sprite2D>());
    keep(ecs.view<const world::Transform2D, const world::TileLayer2D>());
    keep(ecs.view<const world::Transform2D, const world::PointLight2D>());
    keep(ecs.view<const world::Transform2D, const world::SunLight2D>());
    keep(ecs.view<const world::Transform2D, const world::Occluder2D>());
    keep(ecs.view<const world::Transform2D, const world::Emitter2D>());
    keep(ecs.view<const world::Transform2D, const world::GpuEmitter2D>());
    keep(ecs.view<const world::Transform2D, const world::Collider2D>());
    keep(ecs.view<const world::Transform2D, const world::PolygonCollider2D>());
    previous_parallax_.clear();
    for (const auto [entity, parallax, transform] :
         ecs.view<const world::Parallax2D, const world::Transform2D>().each()) {
        previous_parallax_.emplace(entity, transform.position);
    }
    previous_view_ = world::camera_view(world, tree, ui::settings(world).viewport);
}

void CanvasRenderer::warn_once(const std::string& key, std::string_view message,
                               std::string_view what, std::string_view event) {
    // Code makes made assets as the game runs, often after the first frame.
    if (asset::not_made_yet(message)) {
        return;
    }
    if (warned_.insert(key + "\n" + std::string(message)).second) {
        log::warn(event, {{what, key}, {"error", message}});
    }
}

Result<const TileSet*> CanvasRenderer::tile_set(const std::string& path) {
    auto it = tile_sets_.find(path);
    if (it == tile_sets_.end()) {
        auto loaded = assets_->load<TileSet>(path);
        if (!loaded) {
            return loaded.error();
        }
        it = tile_sets_.emplace(path, std::move(loaded).value()).first;
    }
    return it->second.get();
}

Result<const render::ParticleProcess*> CanvasRenderer::process_material(const std::string& path) {
    auto it = processes_.find(path);
    if (it == processes_.end()) {
        auto loaded = assets_->load<ProcessMaterial>(path);
        if (!loaded) {
            return loaded.error();
        }
        it = processes_.emplace(path, std::move(loaded).value()).first;
    }
    return &it->second->flat;
}

namespace {

// The steps before steps[from] that a system runs again with those after, for its trails' copies
// to run behind: as many as the trails of the steps after span, or all there are.
std::size_t trail_history(std::span<const render::ParticleStep> steps, std::size_t from) {
    std::uint32_t span = 1;
    for (std::size_t i = from; i < steps.size(); ++i) {
        span = std::max(span, steps[i].trail_steps);
    }
    return std::min<std::size_t>(from, span - 1);
}

} // namespace

Result<std::optional<CanvasRenderer::ParticleJob>>
CanvasRenderer::particle_job(GpuSystem& system, const ParticleSteps& kept,
                             const render::ParticleProcess* process) {
    const std::uint64_t end = kept.first + kept.steps.size();
    std::optional<ParticleJob> job;
    if (system.id == render::ParticlesId::None || system.serial != kept.serial ||
        system.amount != kept.amount || system.trail != kept.trail || system.next < kept.first) {
        if (system.id != render::ParticlesId::None) {
            device_->destroy_particles(system.id);
            system.id = render::ParticlesId::None;
        }
        auto made = device_->create_particles(kept.amount, kept.trail);
        if (!made) {
            return made.error();
        }
        system.id = made.value();
        system.serial = kept.serial;
        system.amount = kept.amount;
        system.trail = kept.trail;
        render::ParticleStep first = kept.steps.front();
        first.clear = true;
        job = ParticleJob{.particles = system.id,
                          .process = process,
                          .first = first,
                          .rest = kept.steps,
                          .history = 1,
                          .shapes = kept.shapes};
    } else if (system.next < end) {
        const auto from = static_cast<std::size_t>(system.next - kept.first);
        const std::size_t history = trail_history(kept.steps, from);
        job = ParticleJob{.particles = system.id,
                          .process = process,
                          .first = std::nullopt,
                          .rest = kept.steps.subspan(from - history),
                          .history = history,
                          .shapes = kept.shapes};
    }
    system.next = end;
    return job;
}

Result<void> CanvasRenderer::chain_jobs(std::span<const ParticleChainMember> chain,
                                        std::span<const render::ParticleProcess* const> processes,
                                        std::vector<ParticleJob>& jobs) {
    const ParticleSteps& root = chain.front().steps;
    const std::uint64_t end = root.first + root.steps.size();
    std::vector<GpuSystem*> systems;
    for (const ParticleChainMember& member : chain) {
        systems.push_back(&gpu_systems_[member.entity]);
    }
    const std::uint64_t next = systems.front()->next;
    const bool remake = std::ranges::any_of(chain, [&](const ParticleChainMember& member) {
        const GpuSystem& system = gpu_systems_[member.entity];
        return system.id == render::ParticlesId::None || system.serial != member.steps.serial ||
               system.amount != member.steps.amount || system.trail != member.steps.trail ||
               system.next < root.first || system.next != next;
    });
    if (remake) {
        for (std::size_t k = 0; k < chain.size(); ++k) {
            GpuSystem& system = *systems[k];
            if (system.id != render::ParticlesId::None) {
                device_->destroy_particles(system.id);
                system.id = render::ParticlesId::None;
            }
            auto made = device_->create_particles(chain[k].steps.amount, chain[k].steps.trail);
            if (!made) {
                return made.error();
            }
            system.id = made.value();
            system.serial = chain[k].steps.serial;
            system.amount = chain[k].steps.amount;
            system.trail = chain[k].steps.trail;
        }
    }
    if (remake || next < end) {
        // The links run as many steps each, after as much history as any needs.
        const auto from = static_cast<std::size_t>(next - root.first);
        std::size_t history = 1;
        if (!remake) {
            history = 0;
            for (const ParticleChainMember& member : chain) {
                history = std::max(history, trail_history(member.steps.steps, from));
            }
        }
        for (std::size_t k = 0; k < chain.size(); ++k) {
            const ParticleSteps& kept = chain[k].steps;
            ParticleJob job{.particles = systems[k]->id,
                            .process = processes[k],
                            .first = std::nullopt,
                            .rest = kept.steps,
                            .history = history,
                            .shapes = kept.shapes,
                            .links = k == 0 ? chain.size() : 1};
            if (remake) {
                job.first = kept.steps.front();
                job.first->clear = true;
            } else {
                job.rest = kept.steps.subspan(from - history);
            }
            jobs.push_back(job);
        }
    }
    for (GpuSystem* system : systems) {
        system->next = end;
    }
    return {};
}

void CanvasRenderer::mirror_chain(std::span<const ParticleChainMember> chain,
                                  std::span<const render::ParticleProcess* const> processes) {
    const ParticleSteps& root = chain.front().steps;
    const std::uint64_t end = root.first + root.steps.size();
    std::vector<GpuSystem*> systems;
    for (const ParticleChainMember& member : chain) {
        systems.push_back(&gpu_systems_[member.entity]);
    }
    const std::uint64_t next = systems.front()->cpu_next;
    const bool stale = std::ranges::any_of(chain, [&](const ParticleChainMember& member) {
        const GpuSystem& system = gpu_systems_[member.entity];
        return system.cpu.size() != std::size_t{member.steps.amount} * member.steps.trail ||
               system.cpu_serial != member.steps.serial || system.cpu_next < root.first ||
               system.cpu_next != next;
    });
    if (stale) {
        std::vector<ChainRun> runs;
        for (std::size_t k = 0; k < chain.size(); ++k) {
            runs.push_back({.amount = chain[k].steps.amount,
                            .process = processes[k],
                            .steps = chain[k].steps.steps,
                            .shapes = chain[k].steps.shapes,
                            .trail = chain[k].steps.trail});
        }
        std::vector<std::vector<render::Particle>> all = run_chain(runs);
        for (std::size_t k = 0; k < chain.size(); ++k) {
            systems[k]->cpu = std::move(all[k]);
        }
    } else if (next < end) {
        // As chain_jobs runs them on the device.
        const auto from = static_cast<std::size_t>(next - root.first);
        std::size_t history = 0;
        for (const ParticleChainMember& member : chain) {
            history = std::max(history, trail_history(member.steps.steps, from));
        }
        std::vector<render::ParticleChainLink> links;
        for (std::size_t k = 0; k < chain.size(); ++k) {
            const ParticleSteps& kept = chain[k].steps;
            links.push_back({.particles = systems[k]->cpu,
                             .process = processes[k],
                             .steps = kept.steps.subspan(from - history),
                             .shapes = kept.shapes,
                             .trail = kept.trail,
                             .history = history});
        }
        render::process_particle_chain(links);
    }
    for (std::size_t k = 0; k < chain.size(); ++k) {
        systems[k]->cpu_serial = chain[k].steps.serial;
        systems[k]->cpu_next = end;
    }
}

std::size_t CanvasRenderer::mirror(GpuSystem& system, const ParticleSteps& kept,
                                   const render::ParticleProcess& process) {
    const std::uint64_t end = kept.first + kept.steps.size();
    if (system.cpu.size() != std::size_t{kept.amount} * kept.trail ||
        system.cpu_serial != kept.serial || system.cpu_next < kept.first) {
        system.cpu = run_steps(kept.amount, process, kept.steps, kept.shapes, kept.trail);
    } else if (system.cpu_next < end) {
        // As particle_job runs them on the device.
        const auto from = static_cast<std::size_t>(system.cpu_next - kept.first);
        const std::size_t history = trail_history(kept.steps, from);
        const render::ParticleChainLink link{.particles = system.cpu,
                                             .process = &process,
                                             .steps = kept.steps.subspan(from - history),
                                             .shapes = kept.shapes,
                                             .trail = kept.trail,
                                             .history = history};
        render::process_particle_chain({&link, 1});
    }
    system.cpu_serial = kept.serial;
    system.cpu_next = end;
    return live_count(system.cpu, kept.trail);
}

Result<void> CanvasRenderer::run_particle_jobs(std::span<const ParticleJob> jobs) {
    for (std::size_t i = 0, links = 1; i < jobs.size(); i += links) {
        links = std::clamp<std::size_t>(jobs[i].links, 1,
                                        std::min(jobs.size() - i, render::kMaxParticleChain));
        std::array<render::ParticleRun, render::kMaxParticleChain> runs;
        const auto run = [&](bool first) {
            for (std::size_t k = 0; k < links; ++k) {
                const ParticleJob& job = jobs[i + k];
                runs.at(k) = {.particles = job.particles,
                              .process = job.process,
                              .steps = first ? std::span<const render::ParticleStep>{&*job.first, 1}
                                             : job.rest,
                              .shapes = job.shapes,
                              .history = first ? 0 : job.history};
            }
            return device_->process_particle_chain({runs.data(), links});
        };
        Result<void> ran;
        if (jobs[i].first) {
            ran = run(true);
        }
        if (ran && jobs[i].rest.size() > jobs[i].history) {
            ran = run(false);
        }
        if (!ran) {
            for (auto& [entity, system] : gpu_systems_) {
                system.serial = 0;
            }
            return ran;
        }
    }
    return {};
}

void CanvasRenderer::drop_unseen_gpu_systems() {
    std::erase_if(gpu_systems_, [&](const auto& entry) {
        if (entry.second.seen) {
            return false;
        }
        if (entry.second.id != render::ParticlesId::None) {
            device_->destroy_particles(entry.second.id);
        }
        return true;
    });
}

const CanvasRenderer::LayerCells& CanvasRenderer::cells(entt::entity entity,
                                                        const world::TileLayer2D& layer,
                                                        const TileSet& set,
                                                        std::uint64_t set_version) {
    auto [it, added] = layer_cells_.try_emplace(entity);
    LayerCells& cached = it->second;
    cached.seen = true;
    if (added || cached.set_version != set_version || cached.layer.tile_set != layer.tile_set ||
        !(cached.layer.origin == layer.origin) || cached.layer.legend != layer.legend ||
        cached.layer.rows != layer.rows) {
        cached.set_version = set_version;
        cached.layer = layer;
        auto decoded = decode_cells(layer, set);
        cached.error = decoded ? std::string() : decoded.error().message;
        cached.cells = decoded ? std::move(decoded).value() : Cells{};
        cached.order = draw_order(set, cached.cells);
    }
    return cached;
}

Result<const render::Image*> CanvasRenderer::light_image(const std::string& path) {
    auto it = light_images_.find(path);
    if (it == light_images_.end()) {
        auto loaded = assets_->load<render::Image>(path);
        if (!loaded) {
            return loaded.error();
        }
        it = light_images_.emplace(path, std::move(loaded).value()).first;
    }
    return it->second.get();
}

render::Lighting CanvasRenderer::lighting(const world::World& world,
                                          const TransformOf& transform_of,
                                          const world::Canvases& canvases, double time) {
    constexpr std::string_view kEvent = "a light can't shine";
    const auto images = [this](const std::string& path) { return light_image(path); };
    const auto tile_sets = [this](const std::string& path) { return tile_set(path); };
    std::vector<LightProblem> problems;
    SceneLighting scene = collect_lighting(world, images, transform_of, problems, &shadow_cache_,
                                           &canvases, tile_sets, time);
    for (const LightProblem& problem : problems) {
        warn_once(entity_name(world, problem.entity), problem.message, "id", kEvent);
    }
    canvas_lighting_ = std::move(scene.canvases);
    render::Lighting out;
    if (!scene.lit) {
        // Nothing lights the world now: let the light textures go.
        for (render::TextureId* texture : {&atlas_, &shadow_map_}) {
            if (*texture != render::TextureId::None) {
                device_->destroy_texture(*texture);
                *texture = render::TextureId::None;
            }
        }
        atlas_key_.clear();
        atlas_rects_.clear();
        shadow_rows_ = 0;
        shadow_pixels_.clear();
        return out;
    }
    // The atlas, packed again when a light texture comes, goes or changes.
    std::vector<std::pair<std::string, std::uint64_t>> key;
    for (const SceneLight& light : scene.lights) {
        if (light.light.kind != render::LightKind::Point) {
            continue;
        }
        const std::uint64_t version =
            light.texture.empty() ? 0 : light_images_.at(light.texture).version();
        const std::string place = light_atlas_key(light);
        if (std::ranges::find(key, std::pair{place, version}) == key.end()) {
            key.emplace_back(place, version);
        }
    }
    if (key != atlas_key_) {
        if (atlas_ != render::TextureId::None) {
            device_->destroy_texture(atlas_);
            atlas_ = render::TextureId::None;
        }
        atlas_key_.clear();
        atlas_rects_.clear();
        if (!key.empty()) {
            auto atlas = pack_light_atlas(scene.lights, images);
            if (!atlas) {
                warn_once("atlas", atlas.error().message, "lights", kEvent);
            } else if (auto made = device_->create_texture({.width = atlas.value().width,
                                                            .height = atlas.value().height,
                                                            .filter = render::Filter::Linear,
                                                            .render_target = false},
                                                           atlas.value().pixels);
                       !made) {
                warn_once("atlas", made.error().message, "lights", kEvent);
            } else {
                atlas_ = made.value();
                atlas_key_ = key;
                for (const SceneLight& light : scene.lights) {
                    atlas_rects_[light_atlas_key(light)] = light.light.atlas_rect;
                }
            }
        }
    }
    for (SceneLight& light : scene.lights) {
        if (light.light.kind != render::LightKind::Point) {
            out.lights.push_back(light.light);
        } else if (const auto rect = atlas_rects_.find(light_atlas_key(light));
                   rect != atlas_rects_.end()) {
            light.light.atlas_rect = rect->second;
            out.lights.push_back(light.light);
        }
    }
    out.atlas = atlas_;

    // The shadow map, uploaded when its rows change.
    if (scene.shadow_rows != shadow_rows_ && shadow_map_ != render::TextureId::None) {
        device_->destroy_texture(shadow_map_);
        shadow_map_ = render::TextureId::None;
        shadow_pixels_.clear();
    }
    shadow_rows_ = scene.shadow_rows;
    if (scene.shadow_rows > 0) {
        Result<void> uploaded;
        if (shadow_map_ == render::TextureId::None) {
            auto made = device_->create_texture({.width = render::kShadowMapWidth,
                                                 .height = scene.shadow_rows,
                                                 .filter = render::Filter::Nearest,
                                                 .render_target = false},
                                                scene.shadow_pixels);
            if (made) {
                shadow_map_ = made.value();
            } else {
                uploaded = made.error();
            }
        } else if (scene.shadow_pixels != shadow_pixels_) {
            uploaded = device_->update_texture(shadow_map_, scene.shadow_pixels);
        }
        if (!uploaded || shadow_map_ == render::TextureId::None) {
            if (!uploaded) {
                warn_once("shadow map", uploaded.error().message, "lights", kEvent);
            }
            for (render::Light& light : out.lights) {
                light.shadow_row = -1;
            }
        } else {
            shadow_pixels_ = std::move(scene.shadow_pixels);
            out.shadow_map = shadow_map_;
        }
    }
    return out;
}

void CanvasRenderer::set_target(std::string_view name, render::TextureId texture,
                                std::uint32_t width, std::uint32_t height) {
    if (texture == render::TextureId::None) {
        if (const auto found = targets_.find(name); found != targets_.end()) {
            targets_.erase(found);
        }
        return;
    }
    auto found = targets_.find(name);
    if (found == targets_.end()) {
        found = targets_.emplace(std::string(name), Texture{}).first;
    }
    Texture& entry = found->second;
    entry.path = std::string(ui::kTargetPrefix) + std::string(name);
    entry.id = texture;
    entry.width = width;
    entry.height = height;
    entry.format = render::TextureFormat::Rgba8;
}

Result<const CanvasRenderer::Texture*> CanvasRenderer::texture(const std::string& path,
                                                               render::Filter filter) {
    if (path.starts_with(ui::kTargetPrefix)) {
        // The host's render target, drawn as it is now.
        const auto found = targets_.find(std::string_view(path).substr(ui::kTargetPrefix.size()));
        if (found == targets_.end()) {
            return make_error(ErrorCode::NotFound, "no render target \"" + path + "\" is set");
        }
        return &found->second;
    }
    const auto key = std::make_pair(path, filter);
    auto it = textures_.find(key);
    if (path.starts_with(video::kTexturePrefix)) {
        // A Video's frame, made again whenever the video system decodes another.
        const video::Shown shown =
            world_ != nullptr
                ? video::shown(*world_, std::string_view(path).substr(video::kTexturePrefix.size()))
                : video::Shown{};
        if (shown.image == nullptr) {
            return make_error(ErrorCode::NotFound,
                              shown.error.empty() ? "no video frame decoded yet" : shown.error);
        }
        if (it == textures_.end()) {
            it = textures_.emplace(key, Texture{}).first;
        }
        it->second.builtin = shown.image;
        it->second.path = path;
        it->second.video_version = shown.version;
    }
    if (it == textures_.end()) {
        Texture entry;
        if (path.starts_with(ui::kBuiltinPrefix)) {
            entry.builtin = ui::builtin_icon(path);
            if (entry.builtin == nullptr) {
                return make_error(ErrorCode::NotFound, "no built-in icon \"" + path + "\"");
            }
        } else {
            auto image = assets_->load<render::Image>(path);
            if (!image) {
                return image.error();
            }
            entry.image = std::move(image).value();
        }
        entry.path = path;
        it = textures_.emplace(key, std::move(entry)).first;
    }
    Texture& entry = it->second;
    if (entry.id != render::TextureId::None && entry.version == entry.image_version()) {
        return &entry;
    }
    // New, or its file changed since it was made. A file's compressed blocks go to a device that
    // samples them as they are, its pixels to any other.
    const render::Image& image = entry.pixels();
    const bool blocks = !image.blocks.empty() && device_->supports(image.block_format);
    const render::TextureFormat format = blocks ? image.block_format : render::TextureFormat::Rgba8;
    const std::span<const std::uint8_t> texels = blocks ? image.blocks : image.pixels;
    if (entry.id != render::TextureId::None &&
        (entry.width != image.width || entry.height != image.height || entry.format != format)) {
        device_->destroy_texture(entry.id);
        entry.id = render::TextureId::None;
    }
    if (entry.id == render::TextureId::None) {
        auto made = device_->create_texture({.width = image.width,
                                             .height = image.height,
                                             .filter = filter,
                                             .render_target = false,
                                             .format = format},
                                            texels);
        if (!made) {
            return made.error();
        }
        entry.id = made.value();
    } else if (auto updated = device_->update_texture(entry.id, texels); !updated) {
        return updated.error();
    }
    entry.version = entry.image_version();
    entry.width = image.width;
    entry.height = image.height;
    entry.format = format;
    return &entry;
}

Result<const CanvasRenderer::MaterialEntry*>
CanvasRenderer::material_entry(const std::string& path) {
    auto it = materials_.find(path);
    if (it == materials_.end()) {
        auto loaded = assets_->load<CanvasMaterial>(path);
        if (!loaded) {
            return loaded.error();
        }
        MaterialEntry entry;
        entry.material = std::move(loaded).value();
        it = materials_.emplace(path, std::move(entry)).first;
    }
    MaterialEntry& entry = it->second;
    const bool changed = entry.material_version != entry.material.version() ||
                         (entry.source && entry.source_version != entry.source.version()) ||
                         (entry.graph && entry.graph_version != entry.graph.version());
    if (changed) {
        entry.material_version = entry.material.version();
        entry.error.clear();
        const CanvasMaterial& material = *entry.material;
        std::shared_ptr<const render::CompiledShader> compiled;
        if (!material.shader.empty()) {
            // The shader file is an asset, so poll() reloads it and the shader is made again.
            auto made = compile_material_shader(
                material, [&](std::string_view file) -> Result<std::string> {
                    if (file.ends_with(procedural::kTextureSuffix)) {
                        // A live graph, and the graphs it extends.
                        if (file == material.shader &&
                            (!entry.graph || entry.graph.path() != file)) {
                            auto graph = assets_->load<render::Image>(file);
                            if (!graph) {
                                return graph.error();
                            }
                            entry.graph = std::move(graph).value();
                        }
                        return assets_->read(file, "texture_graph");
                    }
                    if (!entry.source || entry.source.path() != file) {
                        auto source = assets_->load<std::string>(file);
                        if (!source) {
                            return source.error();
                        }
                        entry.source = std::move(source).value();
                    }
                    return *entry.source;
                });
            if (made) {
                compiled = std::move(made).value();
            } else {
                entry.error = made.error().message;
            }
        }
        if (material.shader.empty() || material.compiled) {
            entry.source = {};
            entry.graph = {};
        }
        entry.source_version = entry.source ? entry.source.version() : 0;
        entry.graph_version = entry.graph ? entry.graph.version() : 0;
        if (compiled != entry.compiled) {
            if (entry.shader != render::ShaderId::None) {
                device_->destroy_shader(entry.shader);
                entry.shader = render::ShaderId::None;
            }
            entry.compiled = compiled;
            if (compiled) {
                auto shader = device_->create_shader(*compiled);
                if (shader) {
                    entry.shader = shader.value();
                } else {
                    entry.error = material.shader + ": " + shader.error().message;
                }
            }
        }
    }
    if (!entry.error.empty()) {
        return make_error(ErrorCode::InvalidArgument, entry.error);
    }
    return &entry;
}

Result<render::Material> CanvasRenderer::material(const world::Sprite2D& sprite,
                                                  render::Filter filter, double time,
                                                  render::LightMode* light_mode, Vec2 wind) {
    auto entry = material_entry(sprite.material);
    if (!entry) {
        return entry.error();
    }
    std::string failed;
    auto instance = instantiate(*entry.value()->material, sprite.material_params, time, &failed);
    if (!instance) {
        return make_error(instance.error().code,
                          "material_params/" + failed + ": " + instance.error().message);
    }
    render::Material out;
    out.blend = instance.value().blend;
    *light_mode = instance.value().light_mode;
    out.program = std::move(instance.value().program);
    out.shader = entry.value()->shader;
    if (out.shader != render::ShaderId::None &&
        out.program.constants.size() > render::kShaderWindConstant) {
        out.program.constants[render::kShaderWindConstant] = {
            static_cast<float>(wind.x), static_cast<float>(wind.y), 0.0F, 0.0F};
    }
    for (std::size_t slot = 0; slot < out.textures.size(); ++slot) {
        const MaterialTextureRef& ref = instance.value().textures.at(slot);
        if (ref.path.empty()) {
            continue;
        }
        auto texture = this->texture(ref.path, resolve_filter(ref.filter, filter));
        if (!texture) {
            return make_error(texture.error().code, ref.path + ": " + texture.error().message);
        }
        out.textures.at(slot) = {.texture = texture.value()->id, .repeat = ref.repeat};
    }
    return out;
}

Result<render::TextureId> CanvasRenderer::atlas_page(const text::Fonts& fonts, std::uint32_t page) {
    // Another world's fonts have their own pages: upload every page again.
    if (pages_of_ != &fonts) {
        pages_of_ = &fonts;
        for (auto& entry : pages_) {
            entry.second = static_cast<std::uint64_t>(-1);
        }
    }
    const text::AtlasPage& source = fonts.pages().at(page);
    while (pages_.size() <= page) {
        pages_.emplace_back(render::TextureId::None, static_cast<std::uint64_t>(-1));
    }
    auto& [texture, version] = pages_[page];
    if (texture == render::TextureId::None) {
        auto created = device_->create_texture({.width = source.width,
                                                .height = source.height,
                                                .filter = render::Filter::Linear,
                                                .render_target = false},
                                               source.rgba);
        if (!created) {
            return created.error();
        }
        texture = created.value();
        version = source.version;
    } else if (version != source.version) {
        if (auto updated = device_->update_texture(texture, source.rgba); !updated) {
            return updated.error();
        }
        version = source.version;
    }
    return texture;
}

// What draw gathered for a frame, for submit to draw.
struct CanvasRenderer::Submission {
    const CanvasOptions& options;
    const render::Lighting& lighting;
    render::Scaling scaling;
    const std::vector<Item>& items;
    const std::vector<render::Vertex2D>& vertices;
    const CollisionShapes& shapes;
    std::optional<render::Mat4> camera; // the world canvas's
    std::size_t world_canvas = 0;
    std::size_t canvases = 0; // canvases.all().size()
    const ui::DrawList& controls;
    const ui::DrawList& overlay;
    const std::vector<std::optional<render::TextureId>>& control_textures;
    const std::vector<std::optional<render::TextureId>>& overlay_textures;
    const std::vector<std::optional<render::Mat4>>& control_matrices;
    std::span<const ParticleJob> particle_jobs;
    std::span<const ReflectionPass> reflections;
    text::Fonts& fonts;
    const std::optional<scene3d::Frame3D>& scene; // the 3D world's, under every canvas
    // What the frame draws, counted when it draws.
    std::size_t sprites = 0;
    std::size_t tiles = 0;
    std::size_t particles = 0;
    std::size_t shadows = 0;
    // Show generated frames before the drawn one (CanvasOptions::generate), made with this
    // frame generator; nullopt for none.
    std::optional<render::FrameGeneratorChoice> generate;
    // The grid the world's picture shows through when distortions bend it, or none.
    std::span<const render::Vertex2D> distortion;
    std::size_t distortions = 0;
};

namespace {

// Readies the 3D renderer for a frame and says what generates frames from it, if anything: where
// the settings ask for it and the device makes frames, not for a path-traced world or a headset's
// eye.
std::optional<render::FrameGeneratorChoice>
ready_scene3d(scene3d::Renderer& scene3d, const render::RenderDevice& device,
              const Settings& settings, const CanvasOptions& options, bool traced) {
    const bool generate = options.generate && settings.frame_generation &&
                          device.generates_frames() && !traced && !options.view3d;
    render::FrameGeneratorChoice choice;
    if (generate) {
        choice = render::choose_frame_generator(settings.frame_generator, settings.generated_frames,
                                                device);
    }
    scene3d.set_frame_generator(choice.name);
    scene3d.set_tick_seconds(settings.tick_seconds);
    scene3d.set_view(options.view3d);
    scene3d.set_frame_generation(generate);
    // A path-traced frame's paths see every cluster of a virtualized surface.
    scene3d.set_cluster_culling(options.cull_clusters && !traced);
    scene3d.set_cluster_streaming(settings.cluster_streaming);
    scene3d.set_ggx_samples(settings.ggx_samples);
    scene3d.set_probe_update_speed(settings.probe_update_speed);
    return generate ? std::optional(choice) : std::nullopt;
}

} // namespace

struct CanvasRenderer::DrawState {
    const world::World& world;
    const CanvasOptions& options;
    const world::Tree2D& tree;
    const world::Canvases& canvases;
    std::vector<Item>& items;
    std::vector<render::Vertex2D>& vertices;
    std::vector<ReflectionPass>& reflections;
    // Something that can't draw as written, for FrameContents: the entity, a JSON Pointer into
    // it and why.
    std::function<void(entt::entity, std::string, std::string)> problem;
    // How lights shade a draw: its light mode, light mask, z index and canvas.
    std::function<render::Shading(render::LightMode, int, int, std::size_t)> shading_for;
    // Draws the vertices from first on again at each repeat of a Parallax2D over the entity.
    std::function<void(entt::entity, std::size_t)> repeat;
    // Where an entity draws, part of the way from the last tick's.
    std::function<world::Transform2D(entt::entity)> transform_of;
};
// Cloth2D: its sheet where 2D physics put its points, between the last two steps, or where
// its transform puts it at rest before physics steps it; the texture stretched over it.
void CanvasRenderer::gather_cloths(DrawState& state) {
    const world::World& world = state.world;
    const CanvasOptions& options = state.options;
    const world::Tree2D& tree = state.tree;
    const world::Canvases& canvases = state.canvases;
    const std::vector<world::Canvas>& canvas_list = canvases.all();
    const auto& ecs = world.ecs();
    std::vector<Item>& items = state.items;
    std::vector<render::Vertex2D>& vertices = state.vertices;
    for (const auto [entity, cloth] : ecs.view<const world::Cloth2D>().each()) {
        const Inherited from_parents = inherited(world, tree, entity);
        const std::size_t canvas = canvases.of(entity);
        if (!cloth.visible || !from_parents.visible || !canvas_list[canvas].visible) {
            continue;
        }
        const int z = z_index(cloth.sort_order, cloth.sort_order_relative, from_parents);
        const int columns = world::cloth_columns(cloth);
        const int rows = world::cloth_rows(cloth);
        const auto count = static_cast<std::size_t>(columns) * static_cast<std::size_t>(rows);
        std::vector<Vec2> points;
        const world::ClothPoints2D* simulated = world::cloth_points_2d(world, entity);
        if (simulated != nullptr && simulated->current.size() == count &&
            simulated->previous.size() == count) {
            const auto t = static_cast<float>(std::clamp(options.interpolation, 0.0, 1.0));
            points.reserve(count);
            for (std::size_t i = 0; i < count; ++i) {
                points.push_back(simulated->previous[i] +
                                 ((simulated->current[i] - simulated->previous[i]) * t));
            }
        } else {
            points = world::cloth_rest_2d(cloth, tree.global_affine(entity));
        }
        render::TextureId texture_id = render::TextureId::None;
        const render::Image* image = nullptr;
        std::string_view path;
        if (!cloth.texture.empty()) {
            auto texture =
                this->texture(cloth.texture, resolve_filter(cloth.filter, options.texture_filter));
            if (!texture) {
                warn_once(cloth.texture, texture.error().message, "texture", "cloth can't draw");
                state.problem(entity, "/components/Cloth2D/texture", texture.error().message);
                continue;
            }
            texture_id = texture.value()->id;
            image = &texture.value()->pixels();
            path = texture.value()->path;
        }
        render::Material material;
        material.shading =
            state.shading_for(render::LightMode::Normal, cloth.light_layers, z, canvas);
        const std::array<std::uint8_t, 4> rgba{to_byte(cloth.color.x * from_parents.modulate.x),
                                               to_byte(cloth.color.y * from_parents.modulate.y),
                                               to_byte(cloth.color.z * from_parents.modulate.z),
                                               to_byte(cloth.color.w * from_parents.modulate.w)};
        const auto corner = [&](int row, int column) {
            const Vec2 point =
                points[(static_cast<std::size_t>(row) * static_cast<std::size_t>(columns)) +
                       static_cast<std::size_t>(column)];
            return render::Vertex2D{.x = static_cast<float>(point.x),
                                    .y = static_cast<float>(point.y),
                                    .u = static_cast<float>(column) /
                                         static_cast<float>(columns - 1),
                                    .v = static_cast<float>(row) / static_cast<float>(rows - 1),
                                    .rgba = rgba};
        };
        // Triangles with a torn side leave a gap.
        const std::vector<bool> whole = world::cloth_triangles_2d(world::cloth_grid_2d(cloth));
        const std::size_t first = vertices.size();
        std::size_t triangle = 0;
        for (int row = 0; row + 1 < rows; ++row) {
            for (int column = 0; column + 1 < columns; ++column) {
                const render::Vertex2D top_left = corner(row, column);
                const render::Vertex2D top_right = corner(row, column + 1);
                const render::Vertex2D bottom_left = corner(row + 1, column);
                const render::Vertex2D bottom_right = corner(row + 1, column + 1);
                if (whole[triangle++]) {
                    vertices.insert(vertices.end(), {top_left, top_right, bottom_left});
                }
                if (whole[triangle++]) {
                    vertices.insert(vertices.end(), {top_right, bottom_right, bottom_left});
                }
            }
        }
        state.repeat(entity, first);
        items.push_back({.canvas = canvas,
                         .z_index = z,
                         .order = tree.draw_key(entity),
                         .part = 0,
                         .texture = texture_id,
                         .first = first,
                         .count = vertices.size() - first,
                         .material = std::move(material),
                         .entity = entity,
                         .kind = FrameItem::Kind::Sprite,
                         .image = image,
                         .path = path,
                         .drawn = 1,
                         .particles = render::ParticlesId::None,
                         .look = {}});
    }
}

// Hair2D: its groom's strands (or cards) as ribbons following its guides, where 2D physics put
// them between the last two steps, or where its transform puts them at rest before physics steps
// them; strands narrow from root to tip and blend from the root's color to the tip's.
void CanvasRenderer::gather_hair(DrawState& state) {
    const world::World& world = state.world;
    const CanvasOptions& options = state.options;
    const world::Tree2D& tree = state.tree;
    const world::Canvases& canvases = state.canvases;
    const std::vector<world::Canvas>& canvas_list = canvases.all();
    const auto& ecs = world.ecs();
    std::vector<Item>& items = state.items;
    std::vector<render::Vertex2D>& vertices = state.vertices;
    std::vector<Vec3> line;
    for (const auto [entity, hair] : ecs.view<const world::Hair2D>().each()) {
        const Inherited from_parents = inherited(world, tree, entity);
        const std::size_t canvas = canvases.of(entity);
        if (!hair.visible || !from_parents.visible || !canvas_list[canvas].visible) {
            continue;
        }
        auto grown = world::hair_growth_2d(world, entity);
        if (!grown) {
            state.problem(entity, "/components/Hair2D/groom", grown.error().message);
            continue;
        }
        const world::Groom& groom = *grown.value().groom;
        const world::HairGrowth2D& growth = *grown.value().growth;
        const auto n = static_cast<std::size_t>(std::max(groom.segments, 1) + 1);
        const std::size_t count = growth.guides.size() * n;
        const world::Affine2D place = tree.global_affine(entity);
        // The guides' points in the world.
        std::vector<Vec3> guides;
        guides.reserve(count);
        const world::HairStrands* simulated = world::hair_strands_2d(world, entity);
        if (simulated != nullptr && simulated->current.size() == count &&
            simulated->previous.size() == count) {
            const auto t = static_cast<float>(std::clamp(options.interpolation, 0.0, 1.0));
            for (std::size_t i = 0; i < count; ++i) {
                guides.push_back(simulated->previous[i] +
                                 ((simulated->current[i] - simulated->previous[i]) * t));
            }
        } else {
            for (const world::HairGuide2D& guide : growth.guides) {
                for (const Vec2 point : guide.rest) {
                    const Vec2 at = place.apply(point);
                    guides.push_back({at.x, at.y, 0.0F});
                }
            }
        }
        if (guides.size() != count) {
            continue;
        }
        const bool cards = groom.render == "cards";
        render::TextureId texture_id = render::TextureId::None;
        const render::Image* image = nullptr;
        std::string_view path;
        if (cards && !groom.texture.empty()) {
            auto texture =
                this->texture(groom.texture, resolve_filter(hair.filter, options.texture_filter));
            if (!texture) {
                warn_once(groom.texture, texture.error().message, "texture", "hair can't draw");
                state.problem(entity, "/components/Hair2D/groom", texture.error().message);
                continue;
            }
            texture_id = texture.value()->id;
            image = &texture.value()->pixels();
            path = texture.value()->path;
        }
        const int z = z_index(hair.sort_order, hair.sort_order_relative, from_parents);
        render::Material material;
        material.shading =
            state.shading_for(render::LightMode::Normal, hair.light_layers, z, canvas);
        const Vec4 tint{
            hair.tint.x * from_parents.modulate.x, hair.tint.y * from_parents.modulate.y,
            hair.tint.z * from_parents.modulate.z, hair.tint.w * from_parents.modulate.w};
        const std::size_t first = vertices.size();
        // A ribbon along points, narrowing from root to tip.
        const auto ribbon = [&](std::span<const Vec3> along, Vec4 color, real_t root_width,
                                real_t tip_width) {
            const std::size_t size = along.size();
            if (size < 2) {
                return;
            }
            const auto corner = [&](std::size_t k, float side) {
                const float t = static_cast<float>(k) / static_cast<float>(size - 1);
                const Vec3 way = along[std::min(k + 1, size - 1)] - along[k == 0 ? 0 : k - 1];
                const real_t way_size = std::sqrt((way.x * way.x) + (way.y * way.y));
                const Vec2 across =
                    way_size > 0.0F ? Vec2{-way.y / way_size, way.x / way_size} : Vec2{1.0F, 0.0F};
                const real_t width = root_width + ((tip_width - root_width) * t);
                const Vec2 at = Vec2{along[k].x, along[k].y} + (across * (width * side));
                const auto mix = [&](float a, float b, float c) {
                    return to_byte((a + ((b - a) * t)) * c);
                };
                return render::Vertex2D{
                    .x = static_cast<float>(at.x),
                    .y = static_cast<float>(at.y),
                    .u = side + 0.5F,
                    .v = t,
                    .rgba = {mix(groom.root_color.x, groom.tip_color.x, color.x * tint.x),
                             mix(groom.root_color.y, groom.tip_color.y, color.y * tint.y),
                             mix(groom.root_color.z, groom.tip_color.z, color.z * tint.z),
                             mix(groom.root_color.w, groom.tip_color.w, color.w * tint.w)}};
            };
            for (std::size_t k = 0; k + 1 < size; ++k) {
                const render::Vertex2D a = corner(k, -0.5F);
                const render::Vertex2D b = corner(k, 0.5F);
                const render::Vertex2D c = corner(k + 1, -0.5F);
                const render::Vertex2D d = corner(k + 1, 0.5F);
                vertices.insert(vertices.end(), {a, b, c, b, d, c});
            }
        };
        if (cards) {
            for (std::size_t g = 0; g < growth.guides.size(); ++g) {
                ribbon(std::span(guides).subspan(g * n, n), {1.0F, 1.0F, 1.0F, 1.0F},
                       groom.card_width, groom.card_width);
            }
        } else {
            for (const world::HairStrand2D& strand : growth.strands) {
                const world::HairGuide2D& guide = growth.guides[strand.guide];
                const Vec2 offset2 = (place.x * (strand.root.x - guide.root.x)) +
                                     (place.y * (strand.root.y - guide.root.y));
                const Vec2 side2 = (place.x * guide.normal.y) - (place.y * guide.normal.x);
                world::follow_guide(std::span(guides).subspan(strand.guide * n, n),
                                    {offset2.x, offset2.y, 0.0F}, strand.length, strand.clump,
                                    groom.curl_radius, groom.curl_turns, strand.phase,
                                    {side2.x, side2.y, 0.0F}, true, line);
                ribbon(line, strand.color, groom.width, groom.tip_width);
            }
        }
        if (vertices.size() == first) {
            continue;
        }
        state.repeat(entity, first);
        items.push_back({.canvas = canvas,
                         .z_index = z,
                         .order = tree.draw_key(entity),
                         .part = 0,
                         .texture = texture_id,
                         .first = first,
                         .count = vertices.size() - first,
                         .material = std::move(material),
                         .entity = entity,
                         .kind = FrameItem::Kind::Sprite,
                         .image = image,
                         .path = path,
                         .drawn = 1,
                         .particles = render::ParticlesId::None,
                         .look = {}});
    }
}

// Fluid2D: a disc at each particle, colored as the recipe says (scene3d::fluid_quads' 2D
// twin), a liquid lit by 2D lights and a gas not.
void CanvasRenderer::gather_fluids(DrawState& state) {
    const world::World& world = state.world;
    const CanvasOptions& options = state.options;
    const world::Tree2D& tree = state.tree;
    const world::Canvases& canvases = state.canvases;
    const std::vector<world::Canvas>& canvas_list = canvases.all();
    const auto& ecs = world.ecs();
    std::vector<Item>& items = state.items;
    std::vector<render::Vertex2D>& vertices = state.vertices;
    for (const auto [entity, fluid] : ecs.view<const world::Fluid2D>().each()) {
        const Inherited from_parents = inherited(world, tree, entity);
        const std::size_t canvas = canvases.of(entity);
        if (!fluid.visible || !from_parents.visible || !canvas_list[canvas].visible) {
            continue;
        }
        const world::FluidParticles* particles = world::fluid_particles(world, entity);
        if (particles == nullptr || particles->size() == 0) {
            continue;
        }
        auto loaded = world::load_fluid(world, fluid.recipe, fluid.overrides);
        if (!loaded) {
            state.problem(entity, "/components/Fluid2D/recipe", loaded.error().message);
            continue;
        }
        const world::FluidRecipe& recipe = *loaded.value();
        if (!assets_->load<render::Image>(scene3d::kFluidDisc)) {
            render::Image image = scene3d::fluid_disc_image();
            const std::size_t bytes = image.pixels.size();
            (void)assets_->put(scene3d::kFluidDisc, std::move(image), bytes);
        }
        auto texture = this->texture(std::string(scene3d::kFluidDisc),
                                     resolve_filter("linear", options.texture_filter));
        if (!texture) {
            state.problem(entity, "/components/Fluid2D", texture.error().message);
            continue;
        }
        const int z = z_index(fluid.sort_order, fluid.sort_order_relative, from_parents);
        render::Material material;
        material.shading =
            state.shading_for(recipe.gas ? render::LightMode::Unshaded : render::LightMode::Normal,
                              fluid.light_layers, z, canvas);
        const Vec4 tint{
            fluid.tint.x * from_parents.modulate.x, fluid.tint.y * from_parents.modulate.y,
            fluid.tint.z * from_parents.modulate.z, fluid.tint.w * from_parents.modulate.w};
        const float half = world::fluid_draw_size(recipe) * 0.5F;
        const std::size_t first = vertices.size();
        std::size_t drawn = 0;
        const auto byte_color = [&](Vec4 color) {
            return std::array<std::uint8_t, 4>{to_byte(static_cast<float>(color.x * tint.x)),
                                               to_byte(static_cast<float>(color.y * tint.y)),
                                               to_byte(static_cast<float>(color.z * tint.z)),
                                               to_byte(static_cast<float>(color.w * tint.w))};
        };
        const bool surface = !recipe.gas && recipe.surface;
        if (surface) {
            // The liquid's body as one surface, its triangles over the disc's solid middle.
            std::vector<scene3d::FluidCorner2D> corners;
            scene3d::fluid_surface_2d(recipe, *particles, corners);
            for (const scene3d::FluidCorner2D& corner : corners) {
                vertices.push_back(render::Vertex2D{.x = corner.position.x,
                                                    .y = corner.position.y,
                                                    .u = 0.5F,
                                                    .v = 0.5F,
                                                    .rgba = byte_color(corner.color)});
            }
            drawn += corners.size() / 3;
        }
        // Smoke is lit from above through the smoke over it.
        std::vector<float> light;
        if (recipe.gas) {
            light = world::fluid_transmittance(recipe, *particles, Vec3f{0.0F, -1.0F, 0.0F});
            for (float& seen : light) {
                seen = 0.4F + (0.6F * seen);
            }
        }
        for (std::size_t i = 0; i < particles->size(); ++i) {
            if (surface && !world::fluid_is_spray(recipe, *particles, i)) {
                continue;
            }
            const Vec4 color =
                world::fluid_color(recipe, *particles, i, i < light.size() ? light[i] : 1.0F);
            const std::array<std::uint8_t, 4> rgba = byte_color(color);
            if (rgba[3] == 0) {
                continue;
            }
            const Vec3f p = particles->position[i];
            const auto corner = [&](float cx, float cy) {
                return render::Vertex2D{.x = p.x + (cx * half),
                                        .y = p.y + (cy * half),
                                        .u = (cx + 1.0F) * 0.5F,
                                        .v = (cy + 1.0F) * 0.5F,
                                        .rgba = rgba};
            };
            const render::Vertex2D a = corner(-1.0F, -1.0F);
            const render::Vertex2D b = corner(1.0F, -1.0F);
            const render::Vertex2D c = corner(1.0F, 1.0F);
            const render::Vertex2D d = corner(-1.0F, 1.0F);
            vertices.insert(vertices.end(), {a, b, c, a, c, d});
            ++drawn;
        }
        if (drawn == 0) {
            continue;
        }
        state.repeat(entity, first);
        items.push_back({.canvas = canvas,
                         .z_index = z,
                         .order = tree.draw_key(entity),
                         .part = 0,
                         .texture = texture.value()->id,
                         .first = first,
                         .count = vertices.size() - first,
                         .material = std::move(material),
                         .entity = entity,
                         .kind = FrameItem::Kind::Sprite,
                         .image = &texture.value()->pixels(),
                         .path = texture.value()->path,
                         .drawn = drawn,
                         .particles = render::ParticlesId::None,
                         .look = {}});
    }
}

// Grains2D: each grain (and its upres points) as a round disc, stretched glue as strips.
void CanvasRenderer::gather_grains(DrawState& state) {
    const world::World& world = state.world;
    const CanvasOptions& options = state.options;
    const world::Tree2D& tree = state.tree;
    const world::Canvases& canvases = state.canvases;
    const std::vector<world::Canvas>& canvas_list = canvases.all();
    std::vector<Item>& items = state.items;
    std::vector<render::Vertex2D>& vertices = state.vertices;
    std::vector<world::GrainDrawPoint> points;
    std::vector<world::GrainStrand> strands;
    for (const auto [entity, body] : world.ecs().view<const world::Grains2D>().each()) {
        const Inherited from_parents = inherited(world, tree, entity);
        const std::size_t canvas = canvases.of(entity);
        if (!body.visible || !from_parents.visible || !canvas_list[canvas].visible) {
            continue;
        }
        const world::Grains* grains = world::grains_of(world, entity);
        if (grains == nullptr || grains->size() == 0) {
            continue;
        }
        auto loaded = world::load_grains(world, body.recipe, body.overrides);
        if (!loaded) {
            state.problem(entity, "/components/Grains2D/recipe", loaded.error().message);
            continue;
        }
        const world::GrainsRecipe& recipe = *loaded.value();
        if (!assets_->load<render::Image>(scene3d::kFluidDisc)) {
            render::Image image = scene3d::fluid_disc_image();
            const std::size_t bytes = image.pixels.size();
            (void)assets_->put(scene3d::kFluidDisc, std::move(image), bytes);
        }
        auto texture = this->texture(std::string(scene3d::kFluidDisc),
                                     resolve_filter("linear", options.texture_filter));
        if (!texture) {
            state.problem(entity, "/components/Grains2D", texture.error().message);
            continue;
        }
        const int z = z_index(body.sort_order, body.sort_order_relative, from_parents);
        render::Material material;
        material.shading =
            state.shading_for(render::LightMode::Normal, body.light_layers, z, canvas);
        const Vec4 tint{
            body.tint.x * from_parents.modulate.x, body.tint.y * from_parents.modulate.y,
            body.tint.z * from_parents.modulate.z, body.tint.w * from_parents.modulate.w};
        std::vector<std::array<std::uint8_t, 4>> colors(grains->size());
        for (std::size_t i = 0; i < grains->size(); ++i) {
            const Vec4 color = world::grain_color(recipe, *grains, i);
            colors[i] = {to_byte(static_cast<float>(color.x * tint.x)),
                         to_byte(static_cast<float>(color.y * tint.y)),
                         to_byte(static_cast<float>(color.z * tint.z)),
                         to_byte(static_cast<float>(color.w * tint.w))};
        }
        const std::size_t first = vertices.size();
        std::size_t drawn = 0;
        world::grain_draw_points(recipe, *grains, points);
        for (const world::GrainDrawPoint& point : points) {
            const std::array<std::uint8_t, 4>& rgba = colors[point.grain];
            if (rgba[3] == 0) {
                continue;
            }
            const float half = point.size * 0.5F;
            const Vec3f p = point.position;
            const auto corner = [&](float cx, float cy) {
                return render::Vertex2D{.x = p.x + (cx * half),
                                        .y = p.y + (cy * half),
                                        .u = (cx + 1.0F) * 0.5F,
                                        .v = (cy + 1.0F) * 0.5F,
                                        .rgba = rgba};
            };
            const render::Vertex2D a = corner(-1.0F, -1.0F);
            const render::Vertex2D b = corner(1.0F, -1.0F);
            const render::Vertex2D c = corner(1.0F, 1.0F);
            const render::Vertex2D d = corner(-1.0F, 1.0F);
            vertices.insert(vertices.end(), {a, b, c, a, c, d});
            ++drawn;
        }
        world::grain_strands(recipe, *grains, strands);
        for (const world::GrainStrand& strand : strands) {
            const std::array<std::uint8_t, 4>& rgba = colors[strand.grain];
            const float dx = strand.b.x - strand.a.x;
            const float dy = strand.b.y - strand.a.y;
            const float len = std::sqrt((dx * dx) + (dy * dy));
            if (rgba[3] == 0 || len < 1e-6F) {
                continue;
            }
            const float sx = -dy / len * strand.width * 0.5F;
            const float sy = dx / len * strand.width * 0.5F;
            // The disc's solid middle, so the whole strip is opaque.
            const auto corner = [&](Vec3f at, float side) {
                return render::Vertex2D{.x = at.x + (sx * side),
                                        .y = at.y + (sy * side),
                                        .u = 0.5F,
                                        .v = 0.5F,
                                        .rgba = rgba};
            };
            const render::Vertex2D a = corner(strand.a, -1.0F);
            const render::Vertex2D b = corner(strand.a, 1.0F);
            const render::Vertex2D c = corner(strand.b, 1.0F);
            const render::Vertex2D d = corner(strand.b, -1.0F);
            vertices.insert(vertices.end(), {a, b, c, a, c, d});
            ++drawn;
        }
        if (drawn == 0) {
            continue;
        }
        state.repeat(entity, first);
        items.push_back({.canvas = canvas,
                         .z_index = z,
                         .order = tree.draw_key(entity),
                         .part = 0,
                         .texture = texture.value()->id,
                         .first = first,
                         .count = vertices.size() - first,
                         .material = std::move(material),
                         .entity = entity,
                         .kind = FrameItem::Kind::Sprite,
                         .image = &texture.value()->pixels(),
                         .path = texture.value()->path,
                         .drawn = drawn,
                         .particles = render::ParticlesId::None,
                         .look = {}});
    }
}

// Water2D: its body seen from the side, the surface moved by its waves and ripples with foam
// along it, deeper water darker below.
void CanvasRenderer::gather_water(DrawState& state) {
    const world::World& world = state.world;
    const CanvasOptions& options = state.options;
    const world::Tree2D& tree = state.tree;
    const world::Canvases& canvases = state.canvases;
    const std::vector<world::Canvas>& canvas_list = canvases.all();
    std::vector<Item>& items = state.items;
    std::vector<render::Vertex2D>& vertices = state.vertices;
    if (world.ecs().view<const world::Water2D>().empty()) {
        return;
    }
    const double time =
        world::water_time(world, static_cast<float>(std::clamp(options.interpolation, 0.0, 1.0)));
    for (const world::WaterBody& body : world::water_bodies(world, true)) {
        const entt::entity entity = body.entity;
        const Inherited from_parents = inherited(world, tree, entity);
        const std::size_t canvas = canvases.of(entity);
        if (!body.visible || !from_parents.visible || !canvas_list[canvas].visible ||
            body.half.x <= 0.0F || body.half.y <= 0.0F) {
            continue;
        }
        const world::WaterRecipe& recipe = *body.recipe;
        if (!assets_->load<render::Image>(scene3d::kFluidDisc)) {
            render::Image image = scene3d::fluid_disc_image();
            const std::size_t bytes = image.pixels.size();
            (void)assets_->put(scene3d::kFluidDisc, std::move(image), bytes);
        }
        auto texture = this->texture(std::string(scene3d::kFluidDisc),
                                     resolve_filter("linear", options.texture_filter));
        if (!texture) {
            state.problem(entity, "/components/Water2D", texture.error().message);
            continue;
        }
        const int z = z_index(body.z_index, body.z_as_relative, from_parents);
        render::Material material;
        material.shading = state.shading_for(render::LightMode::Normal, body.light_mask, z, canvas);
        const Vec4 tint{
            body.modulate.x * from_parents.modulate.x, body.modulate.y * from_parents.modulate.y,
            body.modulate.z * from_parents.modulate.z, body.modulate.w * from_parents.modulate.w};
        const auto byte_color = [&](Vec4 color) {
            return std::array<std::uint8_t, 4>{to_byte(static_cast<float>(color.x * tint.x)),
                                               to_byte(static_cast<float>(color.y * tint.y)),
                                               to_byte(static_cast<float>(color.z * tint.z)),
                                               to_byte(static_cast<float>(color.w * tint.w))};
        };
        const float left = to_float(body.place.origin.x) - body.half.x;
        const float rest = to_float(body.place.origin.y);
        const float bottom = rest + body.half.y;
        const int columns =
            std::clamp(static_cast<int>(std::ceil(body.half.x * 2.0F / recipe.spacing)), 1, 512);
        // Rows down from the surface: the surface, a band of foam's edge, then the body.
        constexpr std::array<float, 6> kRows{0.0F, 0.0F, 0.15F, 0.35F, 0.65F, 1.0F};
        const float band = std::min(recipe.shore_foam * 0.5F + 2.0F, body.half.y * 0.25F);
        std::vector<std::array<render::Vertex2D, kRows.size()>> strips;
        strips.reserve(static_cast<std::size_t>(columns) + 1);
        for (int i = 0; i <= columns; ++i) {
            const float x =
                left + (body.half.x * 2.0F * static_cast<float>(i) / static_cast<float>(columns));
            const world::WaterSample top = world::displace_water(body, {x, rest, 0.0F}, time);
            const float surface = std::min(top.position.y, bottom);
            const float floor =
                std::isfinite(top.depth) ? std::min(rest + top.depth, bottom) : bottom;
            std::array<render::Vertex2D, kRows.size()> strip{};
            for (std::size_t r = 0; r < kRows.size(); ++r) {
                float y = surface;
                Vec4 color;
                if (r == 0) {
                    color = world::water_color(recipe, std::max(top.depth, recipe.shore_foam),
                                               std::max(top.foam, 0.35F));
                } else if (r == 1) {
                    y = std::min(surface + band, floor);
                    color = world::water_color(recipe, std::max(band, recipe.shore_foam),
                                               top.foam * 0.5F);
                } else {
                    const float below = std::max(floor - surface - band, 0.0F);
                    y = std::min(surface + band + (below * kRows.at(r)), floor);
                    color =
                        world::water_color(recipe, std::max(y - surface, recipe.shore_foam), 0.0F);
                }
                strip.at(r) = render::Vertex2D{
                    .x = top.position.x, .y = y, .u = 0.5F, .v = 0.5F, .rgba = byte_color(color)};
            }
            strips.push_back(strip);
        }
        const std::size_t first = vertices.size();
        for (std::size_t i = 0; i + 1 < strips.size(); ++i) {
            for (std::size_t r = 0; r + 1 < kRows.size(); ++r) {
                const render::Vertex2D& a = strips[i].at(r);
                const render::Vertex2D& b = strips[i + 1].at(r);
                const render::Vertex2D& c = strips[i + 1].at(r + 1);
                const render::Vertex2D& d = strips[i].at(r + 1);
                vertices.insert(vertices.end(), {a, b, c, a, c, d});
            }
        }
        if (vertices.size() == first) {
            continue;
        }
        state.repeat(entity, first);
        items.push_back({.canvas = canvas,
                         .z_index = z,
                         .order = tree.draw_key(entity),
                         .part = 0,
                         .texture = texture.value()->id,
                         .first = first,
                         .count = vertices.size() - first,
                         .material = std::move(material),
                         .entity = entity,
                         .kind = FrameItem::Kind::Sprite,
                         .image = &texture.value()->pixels(),
                         .path = texture.value()->path,
                         .drawn = (vertices.size() - first) / 3,
                         .particles = render::ParticlesId::None,
                         .look = {}});
    }
}

// Polygon2D: its polygon, or each of its polygons, cut into triangles, colored by vertex_colors (or
// color) and textured by uv in the texture's pixels.
void CanvasRenderer::gather_polygons(DrawState& state) {
    const world::World& world = state.world;
    const CanvasOptions& options = state.options;
    const world::Tree2D& tree = state.tree;
    const world::Canvases& canvases = state.canvases;
    const std::vector<world::Canvas>& canvas_list = canvases.all();
    std::vector<Item>& items = state.items;
    std::vector<render::Vertex2D>& vertices = state.vertices;
    const auto polygons = world.ecs().view<const world::Polygon2D>();
    for (const entt::entity entity : polygons) {
        // A reference, not a structured binding, as the lambdas below capture it.
        const world::Polygon2D& polygon = polygons.get<const world::Polygon2D>(entity);
        const Inherited from_parents = inherited(world, tree, entity);
        const std::size_t canvas = canvases.of(entity);
        if (!polygon.visible || !from_parents.visible || !canvas_list[canvas].visible ||
            polygon.polygon.size() < 3) {
            continue;
        }
        render::TextureId texture_id = render::TextureId::None;
        const render::Image* image = nullptr;
        std::string_view path;
        Vec2 texture_size{1.0F, 1.0F};
        if (!polygon.texture.empty()) {
            auto texture = this->texture(polygon.texture,
                                         resolve_filter(polygon.filter, options.texture_filter));
            if (!texture) {
                warn_once(polygon.texture, texture.error().message, "texture",
                          "polygon can't draw");
                state.problem(entity, "/components/Polygon2D/texture", texture.error().message);
                continue;
            }
            texture_id = texture.value()->id;
            image = &texture.value()->pixels();
            path = texture.value()->path;
            texture_size = {static_cast<real_t>(std::max(image->width, 1U)),
                            static_cast<real_t>(std::max(image->height, 1U))};
        }
        const world::Affine2D place = tree.global_affine(entity);
        const int z = z_index(polygon.sort_order, polygon.sort_order_relative, from_parents);
        render::Material material;
        material.shading =
            state.shading_for(render::LightMode::Normal, polygon.light_layers, z, canvas);
        const Vec4 tint{
            polygon.tint.x * from_parents.modulate.x, polygon.tint.y * from_parents.modulate.y,
            polygon.tint.z * from_parents.modulate.z, polygon.tint.w * from_parents.modulate.w};
        // Flesh moves a character's parts' points (slash/world/flesh.hpp), then a skeleton's
        // bones bend them (slash/world/skeleton2d.hpp).
        const std::vector<Vec2>* moved = world::flesh_offsets_2d(world, entity);
        std::vector<Vec2> points(polygon.polygon.size());
        for (std::size_t i = 0; i < points.size(); ++i) {
            const Vec2 flesh = moved != nullptr && i < moved->size() ? (*moved)[i] : Vec2{};
            points[i] = polygon.polygon[i] + polygon.offset + flesh;
        }
        if (auto skin = world::skin_2d(world, tree, entity, points)) {
            if (!skin->problem.empty()) {
                state.problem(entity, skin->path, skin->problem);
            }
            points = std::move(skin->points);
        }
        const auto corner = [&](std::size_t i) {
            const Vec2 at = place.apply(points[i]);
            const Vec4 color =
                i < polygon.vertex_colors.size() ? polygon.vertex_colors[i] : polygon.color;
            const Vec2 uv = i < polygon.uv.size() ? polygon.uv[i] : polygon.polygon[i];
            return render::Vertex2D{.x = static_cast<float>(at.x),
                                    .y = static_cast<float>(at.y),
                                    .u = static_cast<float>(uv.x / texture_size.x),
                                    .v = static_cast<float>(uv.y / texture_size.y),
                                    .rgba = {to_byte(color.x * tint.x), to_byte(color.y * tint.y),
                                             to_byte(color.z * tint.z), to_byte(color.w * tint.w)}};
        };
        const std::size_t first = vertices.size();
        const auto add = [&](const std::vector<std::size_t>& indices) {
            std::vector<Vec2> outline;
            outline.reserve(indices.size());
            for (const std::size_t i : indices) {
                outline.push_back(polygon.polygon[i]);
            }
            for (const std::uint32_t k : triangulate(outline)) {
                vertices.push_back(corner(indices.at(k)));
            }
        };
        if (polygon.polygons.empty()) {
            std::vector<std::size_t> all(polygon.polygon.size());
            for (std::size_t i = 0; i < all.size(); ++i) {
                all[i] = i;
            }
            add(all);
        } else {
            for (const std::vector<int>& part : polygon.polygons) {
                std::vector<std::size_t> indices;
                for (const int i : part) {
                    if (i >= 0 && static_cast<std::size_t>(i) < polygon.polygon.size()) {
                        indices.push_back(static_cast<std::size_t>(i));
                    }
                }
                if (indices.size() >= 3) {
                    add(indices);
                }
            }
        }
        if (vertices.size() == first) {
            continue;
        }
        state.repeat(entity, first);
        items.push_back({.canvas = canvas,
                         .z_index = z,
                         .order = tree.draw_key(entity),
                         .part = 0,
                         .texture = texture_id,
                         .first = first,
                         .count = vertices.size() - first,
                         .material = std::move(material),
                         .entity = entity,
                         .kind = FrameItem::Kind::Polygon,
                         .image = image,
                         .path = path,
                         .drawn = 1,
                         .particles = render::ParticlesId::None,
                         .look = {}});
    }
}

// Foliage2D: each group's texture at its instances, standing on the type's origin, leaning in
// the wind and from characters, the lowest drawn last so nearer plants cover farther ones.
void CanvasRenderer::gather_foliage(DrawState& state) {
    const world::World& world = state.world;
    const CanvasOptions& options = state.options;
    const world::Tree2D& tree = state.tree;
    const world::Canvases& canvases = state.canvases;
    const std::vector<world::Canvas>& canvas_list = canvases.all();
    const auto& ecs = world.ecs();
    std::vector<Item>& items = state.items;
    std::vector<render::Vertex2D>& vertices = state.vertices;
    std::optional<world::WindField2D> foliage_wind;
    for (const auto [entity, foliage] : ecs.view<const world::Foliage2D>().each()) {
        const Inherited from_parents = inherited(world, tree, entity);
        const std::size_t canvas = canvases.of(entity);
        if (!foliage.visible || !from_parents.visible || !canvas_list[canvas].visible) {
            continue;
        }
        if (!foliage_wind) {
            foliage_wind.emplace(world, tree);
        }
        const int z = z_index(foliage.sort_order, foliage.sort_order_relative, from_parents);
        const world::Affine2D place = tree.global_affine(entity);
        const std::array<std::uint8_t, 4> rgba{to_byte(foliage.tint.x * from_parents.modulate.x),
                                               to_byte(foliage.tint.y * from_parents.modulate.y),
                                               to_byte(foliage.tint.z * from_parents.modulate.z),
                                               to_byte(foliage.tint.w * from_parents.modulate.w)};
        for (std::size_t g = 0; g < foliage.groups.size(); ++g) {
            const world::FoliageGroup2D& group = foliage.groups[g];
            const std::string field = "/components/Foliage2D/groups/" + std::to_string(g) + "/type";
            std::string why;
            const auto type = procedural::foliage_type(world, group.type, &why);
            if (type == nullptr) {
                state.problem(entity, field, why);
                continue;
            }
            if (type->space != "2d") {
                state.problem(entity, field, "is a 3D type: a Foliage2D draws 2D ones");
                continue;
            }
            auto texture = this->texture(type->texture,
                                         resolve_filter(foliage.filter, options.texture_filter));
            if (!texture) {
                warn_once(type->texture, texture.error().message, "texture", "foliage can't draw");
                state.problem(entity, field, texture.error().message);
                continue;
            }
            const std::size_t count = procedural::foliage_count(group);
            std::vector<std::size_t> order(count);
            for (std::size_t i = 0; i < count; ++i) {
                order[i] = i;
            }
            std::ranges::stable_sort(order, [&](std::size_t a, std::size_t b) {
                return procedural::foliage_place(group, a).position.y <
                       procedural::foliage_place(group, b).position.y;
            });
            render::Material material;
            material.shading =
                state.shading_for(render::LightMode::Normal, foliage.light_layers, z, canvas);
            const std::size_t first = vertices.size();
            for (const std::size_t i : order) {
                const procedural::FoliagePlace2D each = procedural::foliage_place(group, i);
                const Vec2 base = place.apply(each.position);
                const float lean =
                    procedural::foliage_lean_2d(world, entity, g, i, *type, base,
                                                foliage_wind->at(base, world::wind_time(world)));
                const Vec2f turn = cos_sin(lean);
                const Vec2f spin = cos_sin(each.rotation);
                const float scale = std::abs(each.scale);
                const float width = type->size.x * scale;
                const float height = type->size.y * scale;
                const bool mirrored = each.scale < 0.0F;
                const auto corner = [&](float across, float down) {
                    // Across and down as shares of the image; up from the origin leans over.
                    const float x = (across - type->origin.x) * width;
                    const float up = (type->origin.y - down) * height;
                    const float bent_x = x + (up * turn.y);
                    const float bent_y = -up * turn.x;
                    const Vec2 local{each.position.x + (bent_x * spin.x) - (bent_y * spin.y),
                                     each.position.y + (bent_x * spin.y) + (bent_y * spin.x)};
                    const Vec2 at = place.apply(local);
                    return render::Vertex2D{.x = static_cast<float>(at.x),
                                            .y = static_cast<float>(at.y),
                                            .u = mirrored ? 1.0F - across : across,
                                            .v = down,
                                            .rgba = rgba};
                };
                const render::Vertex2D top_left = corner(0.0F, 0.0F);
                const render::Vertex2D top_right = corner(1.0F, 0.0F);
                const render::Vertex2D bottom_left = corner(0.0F, 1.0F);
                const render::Vertex2D bottom_right = corner(1.0F, 1.0F);
                vertices.insert(vertices.end(), {top_left, top_right, bottom_left, top_right,
                                                 bottom_right, bottom_left});
            }
            if (vertices.size() == first) {
                continue;
            }
            state.repeat(entity, first);
            items.push_back({.canvas = canvas,
                             .z_index = z,
                             .order = tree.draw_key(entity),
                             .part = static_cast<std::uint32_t>(g),
                             .texture = texture.value()->id,
                             .first = first,
                             .count = vertices.size() - first,
                             .material = std::move(material),
                             .entity = entity,
                             .kind = FrameItem::Kind::Sprite,
                             .image = &texture.value()->pixels(),
                             .path = texture.value()->path,
                             .drawn = count,
                             .particles = render::ParticlesId::None,
                             .look = {}});
        }
    }
}

// Reflections: each one's rect, drawn in strips that ripple sideways over its target, which
// submit fills with what its canvas drew before it, upside down about its top edge.
void CanvasRenderer::gather_reflections(DrawState& state) {
    std::vector<ReflectionPass>& reflections = state.reflections;
    const world::World& world = state.world;
    const CanvasOptions& options = state.options;
    const world::Tree2D& tree = state.tree;
    const world::Canvases& canvases = state.canvases;
    const std::vector<world::Canvas>& canvas_list = canvases.all();
    const auto& ecs = world.ecs();
    std::vector<Item>& items = state.items;
    std::vector<render::Vertex2D>& vertices = state.vertices;
    for (auto& [entity, target] : reflection_targets_) {
        target.seen = false;
    }
    const float pixels_per_unit_x = options.pixel_width > 0 && options.width > 0.0F
                                        ? static_cast<float>(options.pixel_width) / options.width
                                        : 1.0F;
    const float pixels_per_unit_y = options.pixel_height > 0 && options.height > 0.0F
                                        ? static_cast<float>(options.pixel_height) / options.height
                                        : 1.0F;
    for (const auto [entity, reflection] : ecs.view<const world::Reflection2D>().each()) {
        const Inherited from_parents = inherited(world, tree, entity);
        const std::size_t canvas = canvases.of(entity);
        if (!reflection.visible || !from_parents.visible || !canvas_list[canvas].visible ||
            !(reflection.size.x > 0.0F) || !(reflection.size.y > 0.0F)) {
            continue;
        }
        const int z = z_index(reflection.sort_order, reflection.sort_order_relative, from_parents);
        const world::Affine2D place = world::affine(state.transform_of(entity));
        const Vec2 top_left = place.apply({0.0F, 0.0F});
        const Vec2 across = place.apply({reflection.size.x, 0.0F}) - top_left;
        const Vec2 down = place.apply({0.0F, reflection.size.y}) - top_left;
        // The rect on the screen, whose top is the mirror line.
        const world::Affine2D& on_screen = canvas_list[canvas].transform;
        float left = std::numeric_limits<float>::max();
        float right = std::numeric_limits<float>::lowest();
        float top = std::numeric_limits<float>::max();
        float bottom = std::numeric_limits<float>::lowest();
        for (const Vec2 corner :
             {top_left, top_left + across, top_left + down, top_left + across + down}) {
            const Vec2 at = on_screen.apply(corner);
            left = std::min(left, static_cast<float>(at.x));
            right = std::max(right, static_cast<float>(at.x));
            top = std::min(top, static_cast<float>(at.y));
            bottom = std::max(bottom, static_cast<float>(at.y));
        }
        const float width = right - left;
        const float height = bottom - top;
        if (!(width > 0.0F) || !(height > 0.0F)) {
            continue;
        }
        const std::array<std::uint32_t, 2> size{
            static_cast<std::uint32_t>(
                std::clamp(std::ceil(width * pixels_per_unit_x), 1.0F, 4096.0F)),
            static_cast<std::uint32_t>(
                std::clamp(std::ceil(height * pixels_per_unit_y), 1.0F, 4096.0F))};
        ReflectionTarget& target = reflection_targets_[entity];
        if (target.id != render::TextureId::None && target.size != size) {
            device_->destroy_texture(std::exchange(target.id, render::TextureId::None));
        }
        if (target.id == render::TextureId::None) {
            auto made = device_->create_texture({.width = size[0],
                                                 .height = size[1],
                                                 .filter = render::Filter::Linear,
                                                 .render_target = true});
            if (!made) {
                state.problem(entity, "/components/Reflection2D", made.error().message);
                continue;
            }
            target.id = made.value();
            target.size = size;
        }
        target.seen = true;
        // Screen (x, y) goes to (x - left, top - y) of the target: its top row is the line.
        render::Mat4 mirror{};
        mirror[0] = 1.0F;
        mirror[5] = -1.0F;
        mirror[10] = 1.0F;
        mirror[12] = -left;
        mirror[13] = top;
        mirror[15] = 1.0F;
        reflections.push_back(
            {.canvas = canvas,
             .z_index = z,
             .order = tree.draw_key(entity),
             .target = target.id,
             .view = render::multiply(render::pixel_projection(width, height), mirror)});

        // Strips down the rect, each shifted sideways by the ripple at its depth and faded
        // with it; one strip when it doesn't ripple, as the fade is linear.
        const bool ripples = reflection.ripple_amplitude > 0.0F;
        const std::size_t strips =
            ripples ? static_cast<std::size_t>(std::clamp(
                          std::ceil(static_cast<float>(reflection.size.y) / 2.0F), 1.0F, 256.0F))
                    : 1;
        const float wavelength = std::max(reflection.ripple_wavelength, 1.0F);
        const double waves = options.time * static_cast<double>(reflection.ripple_speed);
        const auto shift_at = [&](float depth) {
            if (!ripples) {
                return 0.0F;
            }
            // Whole waves wrap away first, so long times keep their precision.
            const double turns = (static_cast<double>(depth / wavelength)) - waves;
            const auto phase = static_cast<float>(turns - std::floor(turns));
            const Vec2f wave = slash::cos_sin(phase * 2.0F * std::numbers::pi_v<float>);
            return static_cast<float>(reflection.ripple_amplitude * wave.y / reflection.size.x);
        };
        const Vec4 tint{reflection.tint.x * from_parents.modulate.x,
                        reflection.tint.y * from_parents.modulate.y,
                        reflection.tint.z * from_parents.modulate.z,
                        reflection.tint.w * from_parents.modulate.w};
        const auto corner = [&](float s, float t, float shift) {
            const Vec2 at = top_left + (across * s) + (down * t);
            const float alpha = tint.w * reflection.opacity *
                                (1.0F - (std::clamp(reflection.fade, 0.0F, 1.0F) * t));
            return render::Vertex2D{
                .x = static_cast<float>(at.x),
                .y = static_cast<float>(at.y),
                .u = s + shift,
                .v = t,
                .rgba = {to_byte(tint.x), to_byte(tint.y), to_byte(tint.z), to_byte(alpha)}};
        };
        const std::size_t first = vertices.size();
        for (std::size_t k = 0; k < strips; ++k) {
            const float t0 = static_cast<float>(k) / static_cast<float>(strips);
            const float t1 = static_cast<float>(k + 1) / static_cast<float>(strips);
            const float shift = shift_at((t0 + t1) * 0.5F * reflection.size.y);
            const render::Vertex2D a = corner(0.0F, t0, shift);
            const render::Vertex2D b = corner(1.0F, t0, shift);
            const render::Vertex2D c = corner(1.0F, t1, shift);
            const render::Vertex2D d = corner(0.0F, t1, shift);
            vertices.insert(vertices.end(), {a, b, c, a, c, d});
        }
        items.push_back({.canvas = canvas,
                         .z_index = z,
                         .order = tree.draw_key(entity),
                         .part = 0,
                         .texture = target.id,
                         .first = first,
                         .count = vertices.size() - first,
                         .material = {},
                         .entity = entity,
                         .kind = FrameItem::Kind::Reflection,
                         .image = nullptr,
                         .path = {},
                         .drawn = 1,
                         .particles = render::ParticlesId::None,
                         .look = {}});
    }
    std::erase_if(reflection_targets_, [&](const auto& entry) {
        if (!entry.second.seen) {
            device_->destroy_texture(entry.second.id);
            return true;
        }
        return false;
    });
}

std::vector<std::optional<render::TextureId>>
CanvasRenderer::list_textures(const ui::DrawList& list, render::Filter filter) {
    std::vector<std::optional<render::TextureId>> made(list.calls.size());
    for (std::size_t i = 0; i < list.calls.size(); ++i) {
        const ui::DrawCall& call = list.calls[i];
        if (call.source != ui::DrawCall::Source::Texture) {
            made[i] = render::TextureId::None;
            continue;
        }
        if (auto loaded = texture(call.texture, resolve_filter(call.filter, filter)); loaded) {
            made[i] = loaded.value()->id;
        }
    }
    return made;
}

namespace {

// What the world is seen through: the host's view2d, else the current camera's view, part of the
// way from the one before the last tick.
world::CameraView seen_through(const world::World& world, const world::Tree2D& tree, Vec2 viewport,
                               const CanvasOptions& options, const world::CameraView& previous) {
    world::CameraView view = world::camera_view(world, tree, viewport);
    if (options.view2d) {
        view.canvas = *options.view2d;
    } else if (options.interpolation < 1.0 && view.camera != entt::null &&
               view.camera == previous.camera) {
        view.canvas = world::affine(interpolate(world::parts(previous.canvas),
                                                world::parts(view.canvas), options.interpolation));
    }
    return view;
}

// Whether the world canvas draws through a transform: a camera's, or the host's view2d.
bool moves_world(const world::CameraView& view, const CanvasOptions& options) {
    return view.camera != entt::null || options.view2d.has_value();
}

} // namespace

Result<void> CanvasRenderer::draw(const world::World& world, const CanvasOptions& options) {
    SLASH_PROFILE_ZONE("CanvasRenderer::draw");
    world_ = &world;
    std::vector<ParticleJob> particle_jobs;
    std::vector<Item> items;
    std::vector<render::Vertex2D> vertices;
    std::size_t sprites = 0;
    std::size_t tiles = 0;
    std::size_t particles = 0;
    const auto& ecs = world.ecs();
    const world::Tree2D tree(world);
    // A canvas shader's WIND is the wind at its node, as the wind system blows it.
    const NodeWind wind(world, tree);
    // The Parallax2D whose repeat an entity's drawing takes, the nearest of it and its parents that
    // repeats; null for none.
    const bool parallaxes = !ecs.view<const world::Parallax2D>().empty();
    std::unordered_map<entt::entity, entt::entity> sources;
    const auto repeat_source = [&](entt::entity entity) -> entt::entity {
        if (!parallaxes) {
            return entt::null;
        }
        const auto [found, added] = sources.try_emplace(entity, entt::null);
        if (added) {
            // Not past a top_level entity, which hangs from the canvas.
            for (entt::entity up = entity; up != entt::null; up = tree.transform_parent(up)) {
                if (const auto* parallax = ecs.try_get<world::Parallax2D>(up);
                    parallax != nullptr &&
                    (parallax->repeat_size.x > 0.0F || parallax->repeat_size.y > 0.0F)) {
                    found->second = up;
                    break;
                }
            }
        }
        return found->second;
    };
    // Whether a repeating Parallax2D wrapped round in the last tick: drawn part of the way from
    // where it was, it would slide back across a repeat, so it draws where it is, as a Parallax2D
    // isn't interpolated.
    const auto wrapped = [&](entt::entity source) {
        const auto before = previous_parallax_.find(source);
        const auto* transform = ecs.try_get<world::Transform2D>(source);
        if (before == previous_parallax_.end() || transform == nullptr) {
            return false;
        }
        const world::Parallax2D& parallax = ecs.get<world::Parallax2D>(source);
        const Vec2 moved = transform->position - before->second;
        const float across = std::abs(parallax.repeat_size.x * transform->scale.x);
        const float down = std::abs(parallax.repeat_size.y * transform->scale.y);
        return (across > 0.0F && std::abs(moved.x) * 2.0F >= across) ||
               (down > 0.0F && std::abs(moved.y) * 2.0F >= down);
    };
    // Where each entity draws: its transform after its parents', part of the way from the last
    // tick's.
    const auto transform_of = [&](entt::entity entity, const world::Transform2D& /*current*/) {
        world::Transform2D now = tree.global(entity);
        if (options.interpolation < 1.0) {
            if (const auto before = previous_.find(entity); before != previous_.end()) {
                const entt::entity source = repeat_source(entity);
                if (source == entt::null || !wrapped(source)) {
                    return interpolate(before->second, now, options.interpolation);
                }
            }
        }
        return now;
    };
    FrameContents* contents = options.contents;
    if (contents != nullptr) {
        *contents = {};
    }
    // Something that can't draw as written, for FrameContents.
    const auto problem = [&](entt::entity entity, std::string path, std::string message) {
        if (contents != nullptr) {
            contents->problems.push_back(
                {.entity = entity, .path = std::move(path), .message = std::move(message)});
        }
    };
    // The viewport, which controls are laid out in and the camera fills.
    const Vec2 viewport = options.width > 0.0F && options.height > 0.0F
                              ? Vec2{options.width, options.height}
                              : ui::settings(world).viewport;
    // The 3D world, seen through its current Camera3D, which fills the viewport, upscaled with FSR
    // 2, FSR 3, MetalFX or the game's own temporal upscaler where the scaling settings and the
    // device take it.
    const render::Scaling& scaling = settings(world).scaling;
    std::optional<render::Fsr2Scaling> fsr2;
    if (render::uses_fsr2(scaling, settings(world).rendering_method, *device_)) {
        const std::string_view mode = render::scaling_mode_on(scaling, *device_);
        fsr2 = render::Fsr2Scaling{.scale = scaling.scale,
                                   .sharpness = scaling.fsr_sharpness,
                                   .fsr3 = mode == render::kFsr3,
                                   .metalfx = mode == render::kMetalFxTemporal,
                                   .upscaler = render::temporal_upscaler_on(
                                       scaling, settings(world).rendering_method, *device_)};
    }
    // A path-traced frame sees every mesh as it is, and antialiases itself.
    const bool traced = options.path_trace.has_value();
    if (traced) {
        fsr2.reset();
    }
    const std::optional<render::FrameGeneratorChoice> generate =
        ready_scene3d(scene3d_, *device_, settings(world), options, traced);
    std::optional<scene3d::Frame3D> scene = scene3d_.prepare(
        world, viewport.x, viewport.y, options.interpolation, options.clear,
        settings(world).shadows, options.time, settings(world).depth_of_field, settings(world).ssao,
        settings(world).ssr, settings(world).reflection_atlas, settings(world).rendering_method,
        settings(world).voxel_gi_high_quality, settings(world).use_taa && !traced, fsr2,
        settings(world).decal_filter, settings(world).volumetric_fog,
        traced ? 0.0F : settings(world).mesh_lod_threshold,
        traced ? render::OcclusionCulling{} : settings(world).occlusion_culling,
        traced ? render::RayTracing3D{} : settings(world).ray_tracing);
    if (scene) {
        apply_settings(scene->scene, settings(world));
        scene3d::apply_pipeline_passes(scene->pipeline_passes, scene->scene);
        scene->scene.path_trace = options.path_trace;
        // Mesh blending turns its search a step each 60th of a second.
        scene->scene.mesh_blend.frame = static_cast<std::uint32_t>(
            static_cast<std::uint64_t>(std::max(options.time, 0.0) * 60.0) & 0xFFFFFFFFU);
        scene3d_.apply_mesh_blend(world, scene->scene.mesh_blend);
    }
    for (const scene3d::Problem& unseen : scene3d_.problems()) {
        problem(unseen.entity, unseen.path, unseen.message);
        warn_once(entity_name(world, unseen.entity), unseen.message, "id", "a 3D node can't draw");
    }
    // What the world is seen through.
    const world::CameraView view = seen_through(world, tree, viewport, options, previous_view_);
    // The canvases, the world's through that view, and the matrix each one's draws move by:
    // the camera's for the world, a ScreenLayer's transform, or none to leave them in place.
    const world::Canvases canvases(world, tree, view, viewport);
    const std::vector<world::Canvas>& canvas_list = canvases.all();
    const std::size_t world_canvas = canvases.world_canvas();
    std::vector<std::optional<render::Mat4>> matrices(canvas_list.size());
    for (std::size_t c = 0; c < canvas_list.size(); ++c) {
        if (c == world_canvas ? moves_world(view, options)
                              : canvas_list[c].transform != world::Affine2D{}) {
            matrices[c] = matrix(canvas_list[c].transform);
        }
    }
    const std::optional<render::Mat4>& camera = matrices[world_canvas];
    // Where a Parallax2D's repeat draws its children, worked out once each frame.
    std::unordered_map<entt::entity, std::vector<Vec2>> repeats;
    const auto offsets_of = [&](entt::entity source) -> const std::vector<Vec2>& {
        auto [found, added] = repeats.try_emplace(source);
        if (added) {
            found->second =
                repeat_offsets(ecs.get<world::Parallax2D>(source),
                               world::affine(transform_of(source, world::Transform2D{})));
        }
        return found->second;
    };
    // Draws the vertices from first on again at each repeat of the Parallax2D the entity is under.
    const auto repeat = [&](entt::entity entity, std::size_t first) {
        const entt::entity source = repeat_source(entity);
        if (source == entt::null || first >= vertices.size()) {
            return;
        }
        const std::vector<Vec2>& offsets = offsets_of(source);
        const std::vector<render::Vertex2D> once(
            vertices.begin() + static_cast<std::ptrdiff_t>(first), vertices.end());
        vertices.resize(first);
        for (const Vec2 offset : offsets) {
            for (render::Vertex2D vertex : once) {
                vertex.x += offset.x;
                vertex.y += offset.y;
                vertices.push_back(vertex);
            }
        }
    };
    const render::Lighting lights = lighting(world, transform_of, canvases, options.time);
    // How lights shade a sprite or layer: as its canvas is lit, or not at all.
    const auto shading_for = [&](render::LightMode mode, int light_mask, int z_index,
                                 std::size_t canvas) {
        render::Shading shading;
        if (const CanvasLighting& lit = canvas_lighting_.at(canvas); lit.lit) {
            shading.mode = mode;
            shading.light_mask = static_cast<std::uint32_t>(std::max(light_mask, 0));
            shading.z_index = z_index;
            shading.layer = lit.layer;
            shading.ambient = lit.ambient;
            shading.to_lights = lit.to_lights;
        }
        return shading;
    };
    std::vector<ReflectionPass> reflections;
    DrawState state{.world = world,
                    .options = options,
                    .tree = tree,
                    .canvases = canvases,
                    .items = items,
                    .vertices = vertices,
                    .reflections = reflections,
                    .problem = problem,
                    .shading_for = shading_for,
                    .repeat = repeat,
                    .transform_of = [&](entt::entity entity) {
                        return transform_of(entity, world::Transform2D{});
                    }};
    for (const auto [entity, current, own_sprite] :
         ecs.view<const world::Transform2D, const world::Sprite2D>().each()) {
        const Inherited from_parents = inherited(world, tree, entity);
        const std::size_t canvas = canvases.of(entity);
        if (!own_sprite.visible || !from_parents.visible || own_sprite.texture.empty() ||
            !canvas_list[canvas].visible) {
            continue;
        }
        // Tinted by its parents' modulate too.
        std::optional<world::Sprite2D> tinted;
        if (from_parents.modulate != Vec4{1.0F, 1.0F, 1.0F, 1.0F}) {
            tinted = own_sprite;
            tinted->tint = {own_sprite.tint.x * from_parents.modulate.x,
                            own_sprite.tint.y * from_parents.modulate.y,
                            own_sprite.tint.z * from_parents.modulate.z,
                            own_sprite.tint.w * from_parents.modulate.w};
        }
        const world::Sprite2D& sprite = tinted ? *tinted : own_sprite;
        const int z = z_index(sprite.sort_order, sprite.sort_order_relative, from_parents);
        const render::Filter filter = resolve_filter(sprite.filter, options.texture_filter);
        if (awaits_video_frame(world, sprite.texture)) {
            continue;
        }
        auto texture = this->texture(sprite.texture, filter);
        if (!texture) {
            warn_once(sprite.texture, texture.error().message, "texture");
            problem(entity, "/components/Sprite2D/texture", texture.error().message);
            continue;
        }
        render::Material material;
        render::LightMode light_mode = render::LightMode::Normal;
        if (!sprite.material.empty()) {
            auto made = this->material(sprite, filter, options.time, &light_mode, wind.at(entity));
            if (!made) {
                warn_once(sprite.material, made.error().message, "material");
                problem(entity, "/components/Sprite2D/material", made.error().message);
                continue;
            }
            material = std::move(made).value();
        }
        material.shading = shading_for(light_mode, sprite.light_layers, z, canvas);
        if (material.shading.mode != render::LightMode::Unshaded) {
            // Normal and specular maps, left out with a warning if they don't load.
            for (const auto& [path, slot, field] :
                 {std::tuple{&sprite.normal_texture, &material.shading.normal_map,
                             "normal_texture"},
                  std::tuple{&sprite.specular_texture, &material.shading.specular_map,
                             "specular_texture"}}) {
                if (path->empty()) {
                    continue;
                }
                if (auto map = this->texture(*path, filter); map) {
                    *slot = map.value()->id;
                } else {
                    warn_once(*path, map.error().message, "texture");
                    problem(entity, std::string("/components/Sprite2D/") + field,
                            map.error().message);
                }
            }
            material.shading.specular = {sprite.specular_color.x, sprite.specular_color.y,
                                         sprite.specular_color.z,
                                         sprite.specular_color.w * sprite.specular_shininess};
        }
        auto quad = sprite_quad(sprite, transform_of(entity, current), texture.value()->width,
                                texture.value()->height);
        if (!quad) {
            warn_once(entity_name(world, entity), quad.error().message, "id");
            problem(entity, "/components/Sprite2D", quad.error().message);
            continue;
        }
        const std::size_t first = vertices.size();
        vertices.insert(vertices.end(), quad.value().begin(), quad.value().end());
        repeat(entity, first);
        items.push_back({.canvas = canvas,
                         .z_index = z,
                         .order = tree.draw_key(entity),
                         .part = 0,
                         .texture = texture.value()->id,
                         .first = first,
                         .count = vertices.size() - first,
                         .material = std::move(material),
                         .entity = entity,
                         .kind = FrameItem::Kind::Sprite,
                         .image = &texture.value()->pixels(),
                         .path = texture.value()->path,
                         .drawn = 1,
                         .particles = render::ParticlesId::None,
                         .look = {}});
        ++sprites;
    }

    for (const auto [entity, emitter] : ecs.view<const world::Emitter2D>().each()) {
        const Inherited from_parents = inherited(world, tree, entity);
        const std::size_t canvas = canvases.of(entity);
        if (!emitter.visible || !from_parents.visible || !canvas_list[canvas].visible) {
            continue;
        }
        const int z = z_index(emitter.sort_order, emitter.sort_order_relative, from_parents);
        const std::vector<Particle> live = canvas::particles(world, entity);
        if (live.empty()) {
            continue;
        }
        constexpr std::string_view kEvent = "particles can't draw";
        const render::Filter filter = resolve_filter(emitter.filter, options.texture_filter);
        // A particle is its texture's frame, or a white pixel.
        render::TextureId texture_id = render::TextureId::None;
        const render::Image* image = nullptr;
        std::string_view path;
        float frame_w = 1.0F;
        float frame_h = 1.0F;
        float sheet_w = 1.0F;
        float sheet_h = 1.0F;
        const int hframes = std::max(emitter.columns, 1);
        const int vframes = std::max(emitter.rows, 1);
        if (!emitter.texture.empty()) {
            auto texture = this->texture(emitter.texture, filter);
            if (!texture) {
                warn_once(emitter.texture, texture.error().message, "texture", kEvent);
                problem(entity, "/components/Emitter2D/texture", texture.error().message);
                continue;
            }
            texture_id = texture.value()->id;
            image = &texture.value()->pixels();
            path = texture.value()->path;
            sheet_w = static_cast<float>(texture.value()->width);
            sheet_h = static_cast<float>(texture.value()->height);
            frame_w = sheet_w / static_cast<float>(hframes);
            frame_h = sheet_h / static_cast<float>(vframes);
        }
        render::Material material;
        render::LightMode light_mode = render::LightMode::Normal;
        if (!emitter.material.empty()) {
            world::Sprite2D look;
            look.material = emitter.material;
            look.material_params = emitter.material_params;
            auto made = this->material(look, filter, options.time, &light_mode, wind.at(entity));
            if (!made) {
                warn_once(emitter.material, made.error().message, "material", kEvent);
                problem(entity, "/components/Emitter2D/material", made.error().message);
                continue;
            }
            material = std::move(made).value();
        }
        material.shading = shading_for(light_mode, emitter.light_layers, z, canvas);
        // With local_coords, particles move with the entity's transform.
        world::Transform2D local;
        if (const auto* current = ecs.try_get<world::Transform2D>(entity);
            emitter.local_space && current != nullptr) {
            local = transform_of(entity, *current);
        }
        const auto place = [&](Vec2 point) { return world_position(emitter, local, point); };
        const int total = hframes * vframes;
        const auto t = static_cast<float>(std::clamp(options.interpolation, 0.0, 1.0));
        const std::size_t first = vertices.size();
        for (const Particle& particle : live) {
            // The frame its animation is on.
            auto frame = static_cast<int>(std::floor(particle.frame * static_cast<float>(total)));
            frame = emitter.anim_loop ? ((frame % total) + total) % total
                                      : std::clamp(frame, 0, total - 1);
            const int column = frame % hframes;
            const int row = frame / hframes;
            const float u0 = static_cast<float>(column) * frame_w / sheet_w;
            const float v0 = static_cast<float>(row) * frame_h / sheet_h;
            const float u1 = u0 + (frame_w / sheet_w);
            const float v1 = v0 + (frame_h / sheet_h);
            const Vec2 at{particle.previous.x + ((particle.position.x - particle.previous.x) * t),
                          particle.previous.y + ((particle.position.y - particle.previous.y) * t)};
            const Vec2 x_axis = particle.axis * (frame_w * 0.5F * particle.scale);
            const Vec2 y_axis =
                Vec2{-particle.axis.y, particle.axis.x} * (frame_h * 0.5F * particle.scale);
            const std::array<std::uint8_t, 4> rgba{
                to_byte(particle.color.x * from_parents.modulate.x),
                to_byte(particle.color.y * from_parents.modulate.y),
                to_byte(particle.color.z * from_parents.modulate.z),
                to_byte(particle.color.w * from_parents.modulate.w)};
            const auto corner = [&](float sx, float sy, float u, float v) {
                const Vec2 point = place(at + (x_axis * sx) + (y_axis * sy));
                return render::Vertex2D{.x = static_cast<float>(point.x),
                                        .y = static_cast<float>(point.y),
                                        .u = u,
                                        .v = v,
                                        .rgba = rgba};
            };
            const render::Vertex2D top_left = corner(-1.0F, -1.0F, u0, v0);
            const render::Vertex2D top_right = corner(1.0F, -1.0F, u1, v0);
            const render::Vertex2D bottom_left = corner(-1.0F, 1.0F, u0, v1);
            const render::Vertex2D bottom_right = corner(1.0F, 1.0F, u1, v1);
            vertices.insert(vertices.end(), {top_left, top_right, bottom_left, top_right,
                                             bottom_right, bottom_left});
        }
        repeat(entity, first);
        items.push_back({.canvas = canvas,
                         .z_index = z,
                         .order = tree.draw_key(entity),
                         .part = 0,
                         .texture = texture_id,
                         .first = first,
                         .count = vertices.size() - first,
                         .material = std::move(material),
                         .entity = entity,
                         .kind = FrameItem::Kind::Particles,
                         .image = image,
                         .path = path,
                         .drawn = live.size(),
                         .particles = render::ParticlesId::None,
                         .look = {}});
        particles += live.size();
    }

    gather_cloths(state);
    gather_hair(state);
    gather_fluids(state);
    gather_grains(state);
    gather_water(state);
    gather_polygons(state);

    gather_foliage(state);

    // GpuEmitter2D: each system runs the steps it hasn't on the device once the frame begins,
    // then draws there.
    for (auto& [entity, cached] : gpu_systems_) {
        cached.seen = false;
    }
    static const render::ParticleProcess kStill{};
    const double tick_seconds = settings(world).tick_seconds;
    constexpr std::string_view kParticlesEvent = "particles can't draw";
    const auto shown = [&](entt::entity entity) {
        return ecs.get<world::GpuEmitter2D>(entity).visible &&
               inherited(world, tree, entity).visible && canvas_list[canvases.of(entity)].visible;
    };
    std::set<entt::entity> unprocessed; // emitters whose process material didn't load
    const auto process_of = [&](entt::entity entity) -> const render::ParticleProcess* {
        const auto& emitter = ecs.get<world::GpuEmitter2D>(entity);
        if (emitter.particle_rules.empty()) {
            return &kStill;
        }
        auto loaded = this->process_material(emitter.particle_rules);
        if (!loaded) {
            if (unprocessed.insert(entity).second) {
                warn_once(emitter.particle_rules, loaded.error().message, "particle_rules",
                          kParticlesEvent);
                problem(entity, "/components/GpuEmitter2D/particle_rules", loaded.error().message);
            }
            return nullptr;
        }
        return loaded.value();
    };
    // A chain of sub-emitters runs from its root, all of it while any of it shows, before any
    // of it draws.
    std::set<entt::entity> chained;
    for (const auto [entity, emitter] : ecs.view<const world::GpuEmitter2D>().each()) {
        const std::optional<ParticleSteps> kept = particle_steps(world, entity);
        if (!kept || kept->links < 2 || kept->link != 0) {
            continue;
        }
        const std::vector<ParticleChainMember> chain = particle_chain(world, entity);
        for (const ParticleChainMember& member : chain) {
            chained.insert(member.entity);
            gpu_systems_[member.entity].seen = true;
        }
        if (chain.empty() || kept->steps.empty() ||
            std::ranges::none_of(
                chain, [&](const ParticleChainMember& member) { return shown(member.entity); })) {
            continue;
        }
        std::vector<const render::ParticleProcess*> processes;
        processes.reserve(chain.size());
        for (const ParticleChainMember& member : chain) {
            processes.push_back(process_of(member.entity));
        }
        if (std::ranges::find(processes, nullptr) != processes.end()) {
            continue;
        }
        if (auto made = chain_jobs(chain, processes, particle_jobs); !made) {
            warn_once(entity_name(world, entity), made.error().message, "id", kParticlesEvent);
            problem(entity, "/components/GpuEmitter2D/amount", made.error().message);
            continue;
        }
        if (contents != nullptr) {
            mirror_chain(chain, processes);
        }
    }
    for (const auto [entity, emitter] : ecs.view<const world::GpuEmitter2D>().each()) {
        const std::optional<ParticleSteps> kept = particle_steps(world, entity);
        if (!kept) {
            continue;
        }
        // Kept while hidden, to run the steps it missed once shown.
        GpuSystem& cached = gpu_systems_[entity];
        cached.seen = true;
        const Inherited from_parents = inherited(world, tree, entity);
        const std::size_t canvas = canvases.of(entity);
        if (kept->steps.empty() || !emitter.visible || !from_parents.visible ||
            !canvas_list[canvas].visible) {
            continue;
        }
        const int z = z_index(emitter.sort_order, emitter.sort_order_relative, from_parents);
        const render::ParticleProcess* process = process_of(entity);
        if (process == nullptr) {
            continue;
        }
        const render::Filter filter = resolve_filter(emitter.filter, options.texture_filter);
        // A particle is its texture's frame, or a white pixel.
        render::ParticleDraw look;
        look.hframes = static_cast<std::uint32_t>(std::max(emitter.columns, 1));
        look.vframes = static_cast<std::uint32_t>(std::max(emitter.rows, 1));
        render::TextureId texture_id = render::TextureId::None;
        const render::Image* image = nullptr;
        std::string_view path;
        if (!emitter.texture.empty()) {
            auto texture = this->texture(emitter.texture, filter);
            if (!texture) {
                warn_once(emitter.texture, texture.error().message, "texture", kParticlesEvent);
                problem(entity, "/components/GpuEmitter2D/texture", texture.error().message);
                continue;
            }
            texture_id = texture.value()->id;
            image = &texture.value()->pixels();
            path = texture.value()->path;
            look.size = {
                static_cast<float>(texture.value()->width) / static_cast<float>(look.hframes),
                static_cast<float>(texture.value()->height) / static_cast<float>(look.vframes)};
        }
        render::Material material;
        render::LightMode light_mode = render::LightMode::Normal;
        if (!emitter.material.empty()) {
            world::Sprite2D sprite;
            sprite.material = emitter.material;
            sprite.material_params = emitter.material_params;
            auto made = this->material(sprite, filter, options.time, &light_mode, wind.at(entity));
            if (!made) {
                warn_once(emitter.material, made.error().message, "material", kParticlesEvent);
                problem(entity, "/components/GpuEmitter2D/material", made.error().message);
                continue;
            }
            material = std::move(made).value();
        }
        material.shading = shading_for(light_mode, emitter.light_layers, z, canvas);
        const bool in_chain = chained.contains(entity);
        if (!in_chain) {
            auto job = particle_job(cached, *kept, process);
            if (!job) {
                warn_once(entity_name(world, entity), job.error().message, "id", kParticlesEvent);
                problem(entity, "/components/GpuEmitter2D/amount", job.error().message);
                continue;
            }
            if (job.value()) {
                particle_jobs.push_back(*job.value());
            }
        }
        if (cached.id == render::ParticlesId::None) {
            continue;
        }
        look.order = particle_order(emitter.draw_order);
        if (look.order != render::ParticleOrder::Index) {
            look.lifetime_split =
                render::particle_lifetime_split(kept->amount, kept->steps.back().system_phase);
        }
        look.anim_loop = emitter.anim_loop;
        look.modulate = from_parents.modulate;
        if (kept->trail > 1) {
            look.trail_subdivisions = static_cast<std::uint32_t>(
                std::clamp(emitter.trail_section_subdivisions, 1,
                           static_cast<int>(render::kMaxParticleTrailSubdivisions)));
            look.trail_steps = kept->steps.back().trail_steps;
            look.step_delta = kept->steps.back().delta;
        }
        if (emitter.interpolate) {
            // Drawn between ticks, as the rest of the world is: where they were that much
            // before the tick ended.
            const double behind = (1.0 - std::clamp(options.interpolation, 0.0, 1.0)) *
                                  tick_seconds * std::max(emitter.speed_scale, 0.0F);
            look.remainder = kept->remainder - static_cast<float>(behind);
        }
        // Particles in the emitter's coordinates move with it.
        world::Affine2D placed;
        if (emitter.local_space && ecs.all_of<world::Transform2D>(entity)) {
            placed = world::affine(transform_of(entity, world::Transform2D{}));
        }
        // FrameContents gets the particles run on the CPU, as the device runs them.
        std::size_t live = 0;
        if (contents != nullptr) {
            live = in_chain ? live_count(cached.cpu, kept->trail) : mirror(cached, *kept, *process);
        }
        // Again at each repeat of the Parallax2D it is under.
        const entt::entity source = repeat_source(entity);
        const std::vector<Vec2> unmoved{Vec2{}};
        const std::vector<Vec2>& offsets = source != entt::null ? offsets_of(source) : unmoved;
        for (std::size_t r = 0; r < offsets.size(); ++r) {
            render::ParticleDraw at = look;
            at.transform = {static_cast<float>(placed.x.x),
                            static_cast<float>(placed.x.y),
                            static_cast<float>(placed.y.x),
                            static_cast<float>(placed.y.y),
                            static_cast<float>(placed.origin.x + offsets[r].x),
                            static_cast<float>(placed.origin.y + offsets[r].y)};
            const std::size_t first = vertices.size();
            if (contents != nullptr) {
                append_live_quads(cached.cpu, at, kept->trail, vertices);
            }
            items.push_back({.canvas = canvas,
                             .z_index = z,
                             .order = tree.draw_key(entity),
                             .part = static_cast<std::uint32_t>(r),
                             .texture = texture_id,
                             .first = first,
                             .count = vertices.size() - first,
                             .material = material,
                             .entity = entity,
                             .kind = FrameItem::Kind::GpuParticles,
                             .image = image,
                             .path = path,
                             .drawn = r == 0 ? live : 0,
                             .particles = cached.id,
                             .look = at});
        }
        particles += kept->amount;
    }
    drop_unseen_gpu_systems();

    for (auto& [entity, cached] : layer_cells_) {
        cached.seen = false;
    }
    for (const auto [entity, layer] : ecs.view<const world::TileLayer2D>().each()) {
        const Inherited from_parents = inherited(world, tree, entity);
        const std::size_t canvas = canvases.of(entity);
        if (!layer.visible || !from_parents.visible || layer.tile_set.empty() ||
            layer.rows.empty() || !canvas_list[canvas].visible) {
            continue;
        }
        const int z = z_index(layer.sort_order, layer.sort_order_relative, from_parents);
        constexpr std::string_view kEvent = "a tile map layer can't draw";
        auto set = tile_set(layer.tile_set);
        if (!set) {
            warn_once(layer.tile_set, set.error().message, "tile_set", kEvent);
            problem(entity, "/components/TileLayer2D/tile_set", set.error().message);
            continue;
        }
        const LayerCells& cached =
            cells(entity, layer, *set.value(), tile_sets_.at(layer.tile_set).version());
        if (!cached.error.empty()) {
            warn_once(entity_name(world, entity), "TileLayer2D" + cached.error, "id", kEvent);
            // The error starts with the bad value's JSON Pointer in the layer.
            const std::size_t split = cached.error.find(": ");
            problem(entity,
                    "/components/TileLayer2D" +
                        (split == std::string::npos ? "" : cached.error.substr(0, split)),
                    split == std::string::npos ? cached.error : cached.error.substr(split + 2));
            continue;
        }
        world::Transform2D transform;
        if (const auto* current = ecs.try_get<world::Transform2D>(entity); current != nullptr) {
            transform = transform_of(entity, *current);
        }
        const float cos_r = std::cos(transform.rotation);
        const float sin_r = std::sin(transform.rotation);
        const float cos_k =
            transform.skew == 0.0F ? cos_r : std::cos(transform.rotation + transform.skew);
        const float sin_k =
            transform.skew == 0.0F ? sin_r : std::sin(transform.rotation + transform.skew);
        const Vec4 tint{
            layer.tint.x * from_parents.modulate.x, layer.tint.y * from_parents.modulate.y,
            layer.tint.z * from_parents.modulate.z, layer.tint.w * from_parents.modulate.w};
        std::array<std::uint8_t, 4> rgba{};
        const auto corner = [&](float x, float y, float u, float v) {
            const float sx = x * transform.scale.x;
            const float sy = y * transform.scale.y;
            return render::Vertex2D{
                .x = to_float(transform.position.x + (sx * cos_r) - (sy * sin_k)),
                .y = to_float(transform.position.y + (sx * sin_r) + (sy * cos_k)),
                .u = u,
                .v = v,
                .rgba = rgba};
        };
        const render::Filter filter = resolve_filter(layer.filter, options.texture_filter);
        // How each source's tiles are shaded: with its normal and specular maps, left out with a
        // warning if they don't load.
        std::map<const AtlasSource*, render::Material> source_materials;
        const auto material_of = [&](const AtlasSource& source) -> const render::Material& {
            auto [found, added] = source_materials.try_emplace(&source);
            if (!added) {
                return found->second;
            }
            render::Shading& shading = found->second.shading;
            shading = shading_for(render::LightMode::Normal, layer.light_layers, z, canvas);
            if (shading.mode == render::LightMode::Unshaded) {
                return found->second;
            }
            for (const auto& [path, slot] :
                 {std::pair{&source.normal_texture, &shading.normal_map},
                  std::pair{&source.specular_texture, &shading.specular_map}}) {
                if (path->empty()) {
                    continue;
                }
                if (auto map = this->texture(*path, filter); map) {
                    *slot = map.value()->id;
                } else {
                    warn_once(*path, map.error().message, "texture", kEvent);
                    problem(entity, "/components/TileLayer2D/tile_set",
                            *path + ": " + map.error().message);
                }
            }
            shading.specular = {source.specular_color.x, source.specular_color.y,
                                source.specular_color.z,
                                source.specular_color.w * source.specular_shininess};
            return found->second;
        };
        // Tiles go in runs with one texture and material; each run is one draw.
        constexpr std::size_t kNoRun = SIZE_MAX;
        std::size_t run = kNoRun;
        std::uint32_t part = 0;
        const std::size_t first_run = items.size();
        for (const auto* entry : cached.order) {
            const auto& [cell, tile] = *entry;
            const AtlasSource& source = set.value()->sources.find(tile.source)->second;
            auto texture = this->texture(source.texture, filter);
            if (!texture) {
                warn_once(source.texture, texture.error().message, "texture", kEvent);
                problem(entity, "/components/TileLayer2D/tile_set",
                        source.texture + ": " + texture.error().message);
                continue;
            }
            // An animated tile shows the frame for the time drawn, from the cell's own start
            // with random_start_times; every frame must be in the texture, whichever shows.
            const TileData* data = set.value()->find(tile);
            const int frames =
                data != nullptr ? static_cast<int>(data->animation_frames.size()) : 1;
            int frame = 0;
            if (frames > 1) {
                frame = tile_frame(*data, options.time,
                                   data->animation_mode == TileAnimationMode::RandomStartTimes
                                       ? tile_animation_offset(world.id_of(entity), cell)
                                       : 0.0);
            }
            const auto width = static_cast<int>(texture.value()->width);
            const auto height = static_cast<int>(texture.value()->height);
            std::string outside;
            for (int each = 0; each < frames && outside.empty(); ++each) {
                const auto [x, y, w, h] = tile_region(source, tile.atlas, each);
                if (x + w > width || y + h > height) {
                    outside = "the tile " + tile.source + ":" + std::to_string(tile.atlas.x) + "," +
                              std::to_string(tile.atlas.y) +
                              (frames > 1 ? "'s frame " + std::to_string(each) : "") + " at [" +
                              std::to_string(x) + ", " + std::to_string(y) + ", " +
                              std::to_string(w) + ", " + std::to_string(h) + "] goes outside the " +
                              std::to_string(width) + "x" + std::to_string(height) + " texture " +
                              source.texture;
                }
            }
            if (!outside.empty()) {
                warn_once(layer.tile_set, outside, "tile_set", kEvent);
                problem(entity, "/components/TileLayer2D/tile_set", std::move(outside));
                continue;
            }
            const auto [rx, ry, rw, rh] = tile_region(source, tile.atlas, frame);
            const render::Material& material = material_of(source);
            if (run == kNoRun || items[run].texture != texture.value()->id ||
                items[run].material != material) {
                items.push_back({.canvas = canvas,
                                 .z_index = z,
                                 .order = tree.draw_key(entity),
                                 .part = part++,
                                 .texture = texture.value()->id,
                                 .first = vertices.size(),
                                 .count = 0,
                                 .material = material,
                                 .entity = entity,
                                 .kind = FrameItem::Kind::Tiles,
                                 .image = &texture.value()->pixels(),
                                 .path = texture.value()->path,
                                 .drawn = 0,
                                 .particles = render::ParticlesId::None,
                                 .look = {}});
                run = items.size() - 1;
            }
            // The tile's region on its cell, moved by its texture origin and turned: transposed
            // (the texture's x and y swapped), then flipped.
            const TileLook look = tile_look(*set.value(), tile);
            rgba = {to_byte(tint.x * look.modulate.x), to_byte(tint.y * look.modulate.y),
                    to_byte(tint.z * look.modulate.z), to_byte(tint.w * look.modulate.w)};
            const Vec2 center = map_to_local(*set.value(), cell);
            const float x0 = center.x + look.position.x;
            const float y0 = center.y + look.position.y;
            const float x1 = x0 + look.size.x;
            const float y1 = y0 + look.size.y;
            float u0 = static_cast<float>(rx) / static_cast<float>(width);
            float v0 = static_cast<float>(ry) / static_cast<float>(height);
            float u1 = static_cast<float>(rx + rw) / static_cast<float>(width);
            float v1 = static_cast<float>(ry + rh) / static_cast<float>(height);
            // Flips swap the texture's coordinates along the drawn x (u, or v when transposed)
            // and the drawn y (v, or u).
            if ((look.flip_h && !look.transpose) || (look.flip_v && look.transpose)) {
                std::swap(u0, u1);
            }
            if ((look.flip_v && !look.transpose) || (look.flip_h && look.transpose)) {
                std::swap(v0, v1);
            }
            const auto uv = [&](bool right, bool bottom) {
                return look.transpose ? std::array<float, 2>{bottom ? u1 : u0, right ? v1 : v0}
                                      : std::array<float, 2>{right ? u1 : u0, bottom ? v1 : v0};
            };
            const auto at = [&](float x, float y, bool right, bool bottom) {
                const auto [u, v] = uv(right, bottom);
                return corner(x, y, u, v);
            };
            const render::Vertex2D top_left = at(x0, y0, false, false);
            const render::Vertex2D top_right = at(x1, y0, true, false);
            const render::Vertex2D bottom_left = at(x0, y1, false, true);
            const render::Vertex2D bottom_right = at(x1, y1, true, true);
            vertices.insert(vertices.end(), {top_left, top_right, bottom_left, top_right,
                                             bottom_right, bottom_left});
            items[run].count += 6;
            ++items[run].drawn;
            ++tiles;
        }
        // Under a repeating Parallax2D, each run again at each repeat. The runs follow each
        // other in vertices, so each one's are taken out and put back repeated in turn.
        if (repeat_source(entity) != entt::null && first_run < items.size()) {
            const std::size_t from = items[first_run].first;
            const std::vector<render::Vertex2D> all(
                vertices.begin() + static_cast<std::ptrdiff_t>(from), vertices.end());
            vertices.resize(from);
            for (std::size_t i = first_run; i < items.size(); ++i) {
                const std::size_t start = vertices.size();
                const auto begin = all.begin() + static_cast<std::ptrdiff_t>(items[i].first - from);
                vertices.insert(vertices.end(), begin,
                                begin + static_cast<std::ptrdiff_t>(items[i].count));
                repeat(entity, start);
                items[i].first = start;
                items[i].count = vertices.size() - start;
            }
        }
    }
    std::erase_if(layer_cells_, [](const auto& entry) { return !entry.second.seen; });

    gather_reflections(state);

    std::ranges::sort(items, [](const Item& a, const Item& b) {
        if (a.canvas != b.canvas) {
            return a.canvas < b.canvas;
        }
        if (a.z_index != b.z_index) {
            return a.z_index < b.z_index;
        }
        return a.order != b.order ? a.order < b.order : a.part < b.part;
    });
    for (Item& item : items) {
        item.material.transform = matrices[item.canvas];
    }

    // Collision shapes, over the world's canvas. Those of entities in a ScreenLayer are drawn
    // where the layer shows them, through the camera's view undone.
    CollisionShapes shapes;
    if (options.collisions) {
        const world::Affine2D undo_camera = canvas_list[world_canvas].transform.inverse();
        shapes =
            collision_shapes(world, [&](entt::entity entity, const world::Transform2D& current) {
                world::Transform2D placed = transform_of(entity, current);
                const std::size_t canvas = canvases.of(entity);
                if (canvas == world_canvas) {
                    return placed;
                }
                return world::parts(undo_camera * canvas_list[canvas].transform *
                                    world::affine(placed));
            });
    }

    // Controls, in their canvases, then the overlay's.
    text::Fonts* fonts = ui::fonts(world);
    if (fonts == nullptr) {
        if (fonts_ == nullptr) {
            text::add_asset_types(*assets_);
            fonts_ = std::make_unique<text::Fonts>(*assets_);
        }
        fonts = fonts_.get();
    }
    ui::Layout layout = ui::layout(world, *fonts, viewport);
    const ui::DrawList controls = ui::draw_calls(layout, world, *fonts);
    ui::DrawList overlay;
    if (options.overlay != nullptr) {
        overlay = ui::draw_calls(ui::layout(*options.overlay, *fonts, viewport), *options.overlay,
                                 *fonts);
    }
    // The layout places a ScreenLayer's controls with the camera as it is; following the
    // viewport between ticks, they move to where this frame shows the layer.
    std::vector<std::optional<render::Mat4>> control_matrices(canvas_list.size() + 1);
    if (options.interpolation < 1.0 && layout.canvases.size() == canvas_list.size()) {
        for (std::size_t c = 0; c < canvas_list.size(); ++c) {
            if (c != world_canvas && canvas_list[c].transform != layout.canvases[c].transform) {
                control_matrices[c] =
                    matrix(canvas_list[c].transform * layout.canvases[c].transform.inverse());
            }
        }
    }
    // Their textures, made now so the null device checks them too; a call whose texture doesn't
    // load draws nothing (layout leaves out the boxes whose textures don't).
    const std::vector<std::optional<render::TextureId>> control_textures =
        list_textures(controls, options.texture_filter);
    const std::vector<std::optional<render::TextureId>> overlay_textures =
        list_textures(overlay, options.texture_filter);

    if (contents != nullptr) {
        // Each item's draws together: a layer's runs, a control's boxes and text.
        const auto add = [&](FrameItem::Kind kind, entt::entity entity,
                             std::size_t canvas) -> FrameItem& {
            if (contents->items.empty() || contents->items.back().entity != entity ||
                contents->items.back().kind != kind) {
                contents->items.push_back({.kind = kind,
                                           .entity = entity,
                                           .count = 0,
                                           .canvas = canvas,
                                           .pieces = {},
                                           .uncut = {}});
            }
            return contents->items.back();
        };
        std::size_t order = 0; // pieces in drawing order
        // A control draws as one item, though what it draws over its children comes later; the
        // popup menu it opened is another, and its tooltip another.
        std::unordered_map<entt::entity, std::size_t> control_items;
        std::unordered_map<entt::entity, std::size_t> popup_items;
        std::unordered_map<entt::entity, std::size_t> tooltip_items;
        const auto control_item = [&](entt::entity entity, bool popup, bool tooltip,
                                      std::size_t canvas) -> FrameItem& {
            FrameItem::Kind kind = FrameItem::Kind::Widget;
            auto* kept = &control_items;
            if (tooltip) {
                kind = FrameItem::Kind::Tooltip;
                kept = &tooltip_items;
            } else if (popup) {
                kind = FrameItem::Kind::Popup;
                kept = &popup_items;
            }
            const auto [found, made] = kept->try_emplace(entity, contents->items.size());
            if (made) {
                contents->items.push_back({.kind = kind,
                                           .entity = entity,
                                           .count = 0,
                                           .canvas = canvas,
                                           .pieces = {},
                                           .uncut = {}});
            }
            return contents->items[found->second];
        };
        // A piece of a control's: triangles over its call's texture or glyph page, if it has one.
        const auto control_piece = [&](const ui::DrawCall& call, auto first,
                                       auto last) -> std::optional<FramePiece> {
            FramePiece piece{.pixels = nullptr,
                             .width = 0,
                             .height = 0,
                             .field = call.field,
                             .vertices = {first, last},
                             .order = order,
                             .texture = {}};
            if (call.source == ui::DrawCall::Source::Atlas) {
                const text::AtlasPage& page = fonts->pages().at(call.page);
                piece.pixels = page.rgba.data();
                piece.width = page.width;
                piece.height = page.height;
            } else if (call.source == ui::DrawCall::Source::Texture) {
                auto made =
                    texture(call.texture, resolve_filter(call.filter, options.texture_filter));
                if (!made) {
                    return std::nullopt;
                }
                const render::Image& image = made.value()->pixels();
                piece.pixels = image.pixels.data();
                piece.width = image.width;
                piece.height = image.height;
                if (made.value()->builtin == nullptr) {
                    piece.texture = made.value()->path;
                }
            }
            return piece;
        };
        // In drawing order: each canvas's sprites, layers and particles, then its controls,
        // then what draws over every canvas.
        std::size_t next_item = 0;
        std::size_t next_span = 0;
        for (std::size_t c = 0; c <= canvas_list.size(); ++c) {
            for (; next_item < items.size() && items[next_item].canvas == c; ++next_item) {
                const Item& item = items[next_item];
                FrameItem& out = add(item.kind, item.entity, c);
                out.count += item.drawn;
                const auto from = vertices.begin() + static_cast<std::ptrdiff_t>(item.first);
                FramePiece& piece = out.pieces.emplace_back(FramePiece{
                    .pixels = item.image != nullptr ? item.image->pixels.data() : nullptr,
                    .width = item.image != nullptr ? item.image->width : 0,
                    .height = item.image != nullptr ? item.image->height : 0,
                    .field = {},
                    .vertices = {from, from + static_cast<std::ptrdiff_t>(item.count)},
                    .order = order++,
                    .texture = item.path});
                // In viewport pixels, as the camera or the canvas layer shows them.
                if (matrices[c]) {
                    for (render::Vertex2D& vertex : piece.vertices) {
                        const Vec2 placed = canvas_list[c].transform.apply({vertex.x, vertex.y});
                        vertex.x = placed.x;
                        vertex.y = placed.y;
                    }
                }
            }
            for (; next_span < controls.spans.size() &&
                   controls.calls[controls.spans[next_span].call].canvas <= c;
                 ++next_span) {
                const ui::DrawSpan& span = controls.spans[next_span];
                const ui::DrawCall& call = controls.calls[span.call];
                if (!control_textures[span.call]) {
                    continue;
                }
                const auto from = call.vertices.begin() + static_cast<std::ptrdiff_t>(span.first);
                if (auto piece =
                        control_piece(call, from, from + static_cast<std::ptrdiff_t>(span.count));
                    piece) {
                    ++order;
                    control_item(span.entity, span.popup, span.tooltip, call.canvas)
                        .pieces.push_back(std::move(*piece));
                }
            }
        }
        for (const ui::UncutDraw& uncut : controls.uncut) {
            if (auto piece = control_piece(uncut.call, uncut.call.vertices.begin(),
                                           uncut.call.vertices.end());
                piece) {
                control_item(uncut.entity, uncut.popup, false, uncut.call.canvas)
                    .uncut.push_back(std::move(*piece));
            }
        }
        contents->layout = std::move(layout);
        contents->camera = view;
        contents->canvases = canvas_list;
    }

    // The null device stands in for a window it doesn't have, as draw_empty_frame allows: the
    // sprites and tiles are checked and counted, and nothing is drawn.
    const auto shadows = static_cast<std::size_t>(std::ranges::count_if(
        lights.lights, [](const render::Light& l) { return l.shadow_row >= 0; }));
    if (options.target == render::TextureId::None && device_->backend() == render::Backend::Null) {
        if (auto ran = run_particle_jobs(particle_jobs); !ran) {
            return ran.error();
        }
        sprites_drawn_ = sprites;
        tiles_drawn_ = tiles;
        particles_drawn_ = particles;
        lights_drawn_ = lights.lights.size();
        shadows_drawn_ = shadows;
        controls_drawn_ = controls.controls;
        glyphs_drawn_ = controls.glyphs;
        boxes_drawn_ = controls.boxes;
        shapes_drawn_ = shapes.shapes;
        meshes_drawn_ = scene3d_.meshes();
        lods_drawn_ = scene3d_.lods_drawn();
        clusters_drawn_ = scene3d_.clusters_drawn();
        meshes_occluded_ = scene3d_.occluded();
        meshes_out_of_range_ = scene3d_.out_of_range();
        virtual_tiles_ = scene3d_.virtual_tiles();
        lights_3d_drawn_ = scene ? scene3d_.lights() : 0;
        return {};
    }
    const Vec2f view_size{
        options.width > 0.0F ? options.width : static_cast<float>(options.pixel_width),
        options.height > 0.0F ? options.height : static_cast<float>(options.pixel_height)};
    const std::vector<Distortion> bending = distortions(world, view_size, !options.view3d);
    const std::vector<render::Vertex2D> bent = distortion_mesh(bending, view_size, options.time);
    return submit({.options = options,
                   .lighting = lights,
                   .scaling = settings(world).scaling,
                   .items = items,
                   .vertices = vertices,
                   .shapes = shapes,
                   .camera = camera,
                   .world_canvas = world_canvas,
                   .canvases = canvas_list.size(),
                   .controls = controls,
                   .overlay = overlay,
                   .control_textures = control_textures,
                   .overlay_textures = overlay_textures,
                   .control_matrices = control_matrices,
                   .particle_jobs = particle_jobs,
                   .reflections = reflections,
                   .fonts = *fonts,
                   .scene = scene,
                   .sprites = sprites,
                   .tiles = tiles,
                   .particles = particles,
                   .shadows = shadows,
                   .generate = generate,
                   .distortion = bent,
                   .distortions = bending.size()});
}

Result<void> CanvasRenderer::submit(const Submission& submission) {
    const CanvasOptions& options = submission.options;
    const render::Lighting& lights = submission.lighting;
    const render::Scaling& scaling = submission.scaling;
    const std::vector<Item>& items = submission.items;
    const std::vector<render::Vertex2D>& vertices = submission.vertices;
    const CollisionShapes& shapes = submission.shapes;
    const std::optional<render::Mat4>& camera = submission.camera;
    const std::size_t world_canvas = submission.world_canvas;
    const ui::DrawList& controls = submission.controls;
    const ui::DrawList& overlay = submission.overlay;
    const std::span<const ParticleJob> particle_jobs = submission.particle_jobs;
    // The render scale (render/upscaler.hpp): the world, with the canvases below it, draws into
    // the upscaler's input at the render size, which is scaled over the screen before the
    // world's controls and the canvases above draw at full size.
    const std::uint32_t output_width =
        options.pixel_width > 0 ? options.pixel_width : static_cast<std::uint32_t>(options.width);
    const std::uint32_t output_height = options.pixel_height > 0
                                            ? options.pixel_height
                                            : static_cast<std::uint32_t>(options.height);
    // A 3D world FSR 2 or 3 upscales draws at full size here, the 3D smaller in the device.
    const std::optional<render::Fsr2Scaling>* fsr2_scaling =
        submission.scene ? &submission.scene->scene.fsr2 : nullptr;
    const bool fsr2 = fsr2_scaling != nullptr && fsr2_scaling->has_value();
    const std::string temporal = fsr2 ? (*fsr2_scaling)->upscaler : std::string{};
    std::string chosen;
    if (output_width > 0 && output_height > 0 && !fsr2) {
        chosen = render::choose_upscaler(scaling, *device_);
    }
    if (!scaling.upscaler.empty() && chosen != scaling.upscaler && temporal != scaling.upscaler &&
        warned_.insert("upscaler " + scaling.upscaler).second) {
        log::warn(
            "the upscaler isn't available here, so the scaling mode is used",
            {{"upscaler", scaling.upscaler}, {"mode", chosen.empty() ? "none" : chosen.c_str()}});
    }
    if (chosen != upscaler_name_) {
        if (upscaler_ != nullptr) {
            upscaler_->release(*device_);
            upscaler_.reset();
        }
        upscaler_name_ = chosen;
        if (const std::optional<render::UpscalerInfo> info = render::find_upscaler(chosen); info) {
            upscaler_ = info->make();
        }
    }
    scaled_ = {};
    if (fsr2 && output_width > 0 && output_height > 0) {
        scaled_ = {.upscaler = temporal.empty()
                                   ? std::string(render::scaling_mode_on(scaling, *device_))
                                   : temporal,
                   .size = {.render_width = render::render_size(output_width, scaling.scale),
                            .render_height = render::render_size(output_height, scaling.scale),
                            .output_width = output_width,
                            .output_height = output_height}};
    }
    const float view_width =
        options.width > 0.0F ? options.width : static_cast<float>(output_width);
    const float view_height =
        options.height > 0.0F ? options.height : static_cast<float>(output_height);

    render::Frame frame;
    frame.target = options.target;
    frame.clear = options.clear;
    frame.lighting = lights;
    // The 3D world draws under the world's canvas, in whichever frame draws that.
    path_target_.reset();
    const auto with_scene = [&](render::Frame& world_frame) {
        if (submission.scene) {
            world_frame.scene = submission.scene->scene;
            world_frame.clear = submission.scene->clear;
            if (world_frame.scene->path_trace) {
                path_target_ = world_frame.target;
            }
        }
    };
    const auto draw_scene = [&]() -> Result<void> {
        return submission.scene ? scene3d_.draw() : Result<void>{};
    };
    if (options.width > 0.0F && options.height > 0.0F) {
        frame.view = render::pixel_projection(options.width, options.height);
    }
    const auto draw_control = [&](const ui::DrawCall& call,
                                  const std::optional<render::TextureId>& made,
                                  const std::optional<render::Mat4>& transform) -> Result<void> {
        if (!made) {
            return {};
        }
        render::TextureId texture = *made;
        if (call.source == ui::DrawCall::Source::Atlas) {
            auto page = atlas_page(submission.fonts, call.page);
            if (!page) {
                return page.error();
            }
            texture = page.value();
        }
        render::Material material;
        material.field = call.field;
        material.transform = transform;
        return device_->draw(texture, call.vertices, material);
    };
    // Each canvas in turn: its sprites, layers and particles, the collision shapes over the
    // world's, then its controls; then what draws over every canvas, then the overlay.
    std::size_t next_item = 0;
    std::size_t next_call = 0;
    const auto draw_items = [&](std::size_t c) -> Result<void> {
        for (; next_item < items.size() && items[next_item].canvas == c; ++next_item) {
            const Item& item = items[next_item];
            if (item.particles != render::ParticlesId::None) {
                if (auto drawn = device_->draw_particles(item.particles, item.texture, item.look,
                                                         item.material);
                    !drawn) {
                    return drawn.error();
                }
                continue;
            }
            const std::span<const render::Vertex2D> span(vertices.data() + item.first, item.count);
            if (auto drawn = device_->draw(item.texture, span, item.material); !drawn) {
                return drawn.error();
            }
        }
        if (c == world_canvas && !shapes.vertices.empty()) {
            render::Material material;
            material.transform = camera;
            return device_->draw(render::TextureId::None, shapes.vertices, material);
        }
        return {};
    };
    const auto draw_controls = [&](std::size_t c) -> Result<void> {
        for (; next_call < controls.calls.size() && controls.calls[next_call].canvas <= c;
             ++next_call) {
            if (auto drawn =
                    draw_control(controls.calls[next_call], submission.control_textures[next_call],
                                 submission.control_matrices[c]);
                !drawn) {
                return drawn;
            }
        }
        return {};
    };
    const auto end_after = [&](const Error& error) -> Result<void> {
        (void)device_->end_frame();
        return error;
    };
    // A frame that didn't begin before the particle jobs ran: they run again next frame.
    const auto not_begun = [&](const Error& error) -> Result<void> {
        for (auto& [entity, cached] : gpu_systems_) {
            cached.serial = 0;
        }
        return error;
    };

    // The world, with the canvases below it and their controls, drawn into world_frame's
    // target with the 3D world under it; it ends the frame.
    const auto draw_world = [&](render::Frame world_frame) -> Result<void> {
        with_scene(world_frame);
        if (auto began = device_->begin_frame(world_frame); !began) {
            return not_begun(began.error());
        }
        if (auto drawn = draw_scene(); !drawn) {
            return end_after(drawn.error());
        }
        if (auto ran = run_particle_jobs(particle_jobs); !ran) {
            return end_after(ran.error());
        }
        for (std::size_t c = 0; c <= world_canvas; ++c) {
            if (auto drawn = draw_items(c); !drawn) {
                return end_after(drawn.error());
            }
            if (c == world_canvas) {
                break;
            }
            if (auto drawn = draw_controls(c); !drawn) {
                return end_after(drawn.error());
            }
        }
        return device_->end_frame();
    };
    const std::array<render::Vertex2D, 6> screen{
        render::Vertex2D{.x = 0.0F, .y = 0.0F, .u = 0.0F, .v = 0.0F},
        render::Vertex2D{.x = view_width, .y = 0.0F, .u = 1.0F, .v = 0.0F},
        render::Vertex2D{.x = view_width, .y = view_height, .u = 1.0F, .v = 1.0F},
        render::Vertex2D{.x = 0.0F, .y = 0.0F, .u = 0.0F, .v = 0.0F},
        render::Vertex2D{.x = view_width, .y = view_height, .u = 1.0F, .v = 1.0F},
        render::Vertex2D{.x = 0.0F, .y = view_height, .u = 0.0F, .v = 1.0F}};

    // Each reflection's target first: what its canvas draws before it, upside down about its
    // line, lit where it is in the world.
    for (const ReflectionPass& pass : submission.reflections) {
        render::Frame mirrored;
        mirrored.target = pass.target;
        mirrored.clear = {.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 0.0F};
        mirrored.view = pass.view;
        mirrored.lighting = lights;
        if (auto began = device_->begin_frame(mirrored); !began) {
            return not_begun(began.error());
        }
        for (const Item& item : items) {
            if (!reflected(item, pass)) {
                continue;
            }
            const std::span<const render::Vertex2D> span(vertices.data() + item.first, item.count);
            if (auto drawn = device_->draw(item.texture, span, item.material); !drawn) {
                return end_after(drawn.error());
            }
        }
        if (auto ended = device_->end_frame(); !ended) {
            return ended;
        }
    }

    // The world's picture, drawn over the screen before the world's controls, when the world
    // drew apart: upscaled, or into frame generation's target.
    struct Backdrop {
        render::TextureId texture = render::TextureId::None;
        render::Material material;
    };
    std::optional<Backdrop> picture;
    if (upscaler_ != nullptr) {
        const render::UpscaleSize size{
            .render_width = render::render_size(output_width, scaling.scale),
            .render_height = render::render_size(output_height, scaling.scale),
            .output_width = output_width,
            .output_height = output_height};
        auto input = upscaler_->input(*device_, size);
        if (!input) {
            return not_begun(input.error());
        }
        render::Frame world_frame = frame;
        world_frame.target = input.value();
        world_frame.view = render::pixel_projection(view_width, view_height);
        if (auto drawn = draw_world(world_frame); !drawn) {
            return drawn;
        }
        auto made = upscaler_->upscale(*device_, size, scaling);
        if (!made) {
            return made.error();
        }
        picture = Backdrop{.texture = made.value().texture, .material = made.value().material};
        frame.view = render::pixel_projection(view_width, view_height);
        scaled_ = {.upscaler = upscaler_name_, .size = size};
    }

    // Distortions: the world draws into a target of its own, shown through their grid.
    distortions_drawn_ = 0;
    const bool distort = !submission.distortion.empty() && output_width > 0 && output_height > 0;
    if (distort && !picture) {
        if (distortion_size_ != std::array{output_width, output_height}) {
            if (distortion_target_ != render::TextureId::None) {
                device_->destroy_texture(
                    std::exchange(distortion_target_, render::TextureId::None));
            }
            auto made = device_->create_texture({.width = output_width,
                                                 .height = output_height,
                                                 .filter = render::Filter::Linear,
                                                 .render_target = true});
            if (!made) {
                return not_begun(made.error());
            }
            distortion_target_ = made.value();
            distortion_size_ = {output_width, output_height};
        }
        render::Frame world_frame = frame;
        world_frame.target = distortion_target_;
        world_frame.view = render::pixel_projection(view_width, view_height);
        if (auto drawn = draw_world(world_frame); !drawn) {
            return drawn;
        }
        picture = Backdrop{.texture = distortion_target_, .material = {}};
        frame.view = render::pixel_projection(view_width, view_height);
    } else if (!distort && distortion_target_ != render::TextureId::None) {
        device_->destroy_texture(std::exchange(distortion_target_, render::TextureId::None));
        distortion_size_ = {};
    }
    const std::span<const render::Vertex2D> shown_mesh =
        distort ? submission.distortion : std::span<const render::Vertex2D>(screen);

    // Frame generation: the world's picture goes into the first of its targets, and the frames
    // between it and the one before into the next ones, shown first, earliest first.
    generated_ = false;
    std::vector<Backdrop> generated;
    const bool generate = submission.generate && output_width > 0 && output_height > 0;
    const std::uint32_t frames = generate ? submission.generate->frames : 0;
    if (generate) {
        generator_ = submission.generate->name.empty() ? std::string(render::kFsr3FrameGeneration)
                                                       : submission.generate->name;
    } else {
        generator_.clear();
    }
    if (generate && (generation_size_ != std::array{output_width, output_height} ||
                     generation_targets_.at(frames) == render::TextureId::None)) {
        release_generation_targets();
        for (std::size_t i = 0; i <= frames; ++i) {
            render::TextureId& target = generation_targets_.at(i);
            auto made = device_->create_texture({.width = output_width,
                                                 .height = output_height,
                                                 .filter = render::Filter::Nearest,
                                                 .render_target = true});
            if (!made) {
                return picture ? made.error() : not_begun(made.error());
            }
            target = made.value();
        }
        generation_size_ = {output_width, output_height};
    } else if (!generate) {
        release_generation_targets();
    }
    if (generate) {
        render::Frame world_frame = frame;
        world_frame.target = generation_targets_[0];
        world_frame.view = render::pixel_projection(view_width, view_height);
        if (picture) {
            const Backdrop drawn_picture = picture.value_or(Backdrop{});
            if (auto began = device_->begin_frame(world_frame); !began) {
                return began.error();
            }
            if (auto drawn = device_->draw(drawn_picture.texture, screen, drawn_picture.material);
                !drawn) {
                return end_after(drawn.error());
            }
            if (auto ended = device_->end_frame(); !ended) {
                return ended;
            }
        } else if (auto drawn = draw_world(world_frame); !drawn) {
            return drawn;
        }
        picture = Backdrop{.texture = generation_targets_[0], .material = {}};
        frame.view = render::pixel_projection(view_width, view_height);
        const std::span<const render::TextureId> into(&generation_targets_.at(1), frames);
        if (auto made =
                device_->generate_frames(generation_targets_[0], into, submission.generate->name);
            made) {
            for (const render::TextureId target : into) {
                generated.push_back(Backdrop{.texture = target, .material = {}});
            }
        } else if (warned_.insert("frame generation").second) {
            log::warn("generating a frame failed", {{"error", made.error().message}});
        }
    }

    // A frame into options.target: the world (or its picture), then the world's controls, the
    // canvases above and the overlay. Returns whether the frame was drawn.
    const std::size_t first_item = next_item;
    const std::size_t first_call = next_call;
    const auto show = [&](const std::optional<Backdrop>& shown) -> Result<bool> {
        next_item = first_item;
        next_call = first_call;
        render::Frame shown_frame = frame;
        if (!shown) {
            with_scene(shown_frame);
        }
        auto began = device_->begin_frame(shown_frame);
        if (!began) {
            if (!picture) {
                (void)not_begun(began.error());
            }
            return began.error();
        }
        std::size_t first_canvas = 0;
        if (shown) {
            if (auto drawn = device_->draw(shown->texture, shown_mesh, shown->material); !drawn) {
                return end_after(drawn.error()).error();
            }
            if (auto drawn = draw_controls(world_canvas); !drawn) {
                return end_after(drawn.error()).error();
            }
            first_canvas = world_canvas + 1;
        } else {
            if (auto drawn = draw_scene(); !drawn) {
                return end_after(drawn.error()).error();
            }
            if (auto ran = run_particle_jobs(particle_jobs); !ran) {
                return end_after(ran.error()).error();
            }
        }
        for (std::size_t c = first_canvas; c <= submission.canvases; ++c) {
            if (auto drawn = draw_items(c); !drawn) {
                return end_after(drawn.error()).error();
            }
            if (auto drawn = draw_controls(c); !drawn) {
                return end_after(drawn.error()).error();
            }
        }
        for (std::size_t i = 0; i < overlay.calls.size(); ++i) {
            if (auto drawn =
                    draw_control(overlay.calls[i], submission.overlay_textures[i], std::nullopt);
                !drawn) {
                return end_after(drawn.error()).error();
            }
        }
        if (auto ended = device_->end_frame(); !ended) {
            return ended.error();
        }
        return began.value();
    };
    for (const Backdrop& shown_generated : generated) {
        if (auto shown = show(shown_generated); !shown) {
            return shown.error();
        }
        generated_ = true;
        ++frames_generated_;
        if (options.between_frames) {
            options.between_frames(static_cast<std::uint32_t>(generated.size()) + 1);
        }
    }
    const Result<bool> began = show(picture);
    if (!began) {
        return began.error();
    }
    distortions_drawn_ = began.value() && distort ? submission.distortions : 0;
    controls_drawn_ = began.value() ? controls.controls : 0;
    glyphs_drawn_ = began.value() ? controls.glyphs : 0;
    boxes_drawn_ = began.value() ? controls.boxes : 0;
    sprites_drawn_ = began.value() ? submission.sprites : 0;
    tiles_drawn_ = began.value() ? submission.tiles : 0;
    particles_drawn_ = began.value() ? submission.particles : 0;
    lights_drawn_ = began.value() ? lights.lights.size() : 0;
    shadows_drawn_ = began.value() ? submission.shadows : 0;
    shapes_drawn_ = began.value() ? shapes.shapes : 0;
    meshes_drawn_ = began.value() ? scene3d_.meshes() : 0;
    lods_drawn_ = began.value() ? scene3d_.lods_drawn() : 0;
    clusters_drawn_ = began.value() ? scene3d_.clusters_drawn() : 0;
    meshes_occluded_ = began.value() ? scene3d_.occluded() : 0;
    meshes_out_of_range_ = began.value() ? scene3d_.out_of_range() : 0;
    virtual_tiles_ = began.value() ? scene3d_.virtual_tiles() : 0;
    lights_3d_drawn_ = began.value() && submission.scene ? scene3d_.lights() : 0;
    return {};
}

} // namespace slash::canvas
