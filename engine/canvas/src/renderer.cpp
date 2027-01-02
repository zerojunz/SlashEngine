// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#include "tilemap_decode.hpp"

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
#include "slash/render/image.hpp"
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

const std::uint8_t*
atlas_piece_pixels(const text::AtlasPage& page, FrameContents& contents,
                   std::unordered_map<std::uint64_t, std::size_t>& snapshot_index) {
    auto [it, inserted] =
        snapshot_index.try_emplace(page.incarnation, contents.atlas_snapshots.size());
    if (inserted) {
        contents.atlas_snapshots.push_back(
            std::make_shared<std::vector<std::uint8_t>>(page.pixels));
    }
    return contents.atlas_snapshots[it->second]->data();
}

FrameItem& find_or_add_item(FrameContents& contents, FrameItem::Kind kind, entt::entity entity,
                            std::size_t canvas) {
    if (contents.items.empty() || contents.items.back().entity != entity ||
        contents.items.back().kind != kind) {
        contents.items.push_back({.kind = kind,
                                  .entity = entity,
                                  .count = 0,
                                  .canvas = canvas,
                                  .pieces = {},
                                  .uncut = {}});
    }
    return contents.items.back();
}

FrameItem& find_or_add_control_item(FrameContents& contents,
                                    std::unordered_map<entt::entity, std::size_t>& control_items,
                                    std::unordered_map<entt::entity, std::size_t>& popup_items,
                                    std::unordered_map<entt::entity, std::size_t>& tooltip_items,
                                    entt::entity entity, bool popup, bool tooltip,
                                    std::size_t canvas) {
    FrameItem::Kind kind = FrameItem::Kind::Widget;
    auto* kept = &control_items;
    if (tooltip) {
        kind = FrameItem::Kind::Tooltip;
        kept = &tooltip_items;
    } else if (popup) {
        kind = FrameItem::Kind::Popup;
        kept = &popup_items;
    }
    const auto [found, made] = kept->try_emplace(entity, contents.items.size());
    if (made) {
        contents.items.push_back({.kind = kind,
                                  .entity = entity,
                                  .count = 0,
                                  .canvas = canvas,
                                  .pieces = {},
                                  .uncut = {}});
    }
    return contents.items[found->second];
}

std::uint8_t to_byte(float channel) {
    return static_cast<std::uint8_t>(std::lround(std::clamp(channel, 0.0F, 1.0F) * 255.0F));
}

std::array<std::uint8_t, 4> tinted_bytes(Vec4 color, Vec4 tint) {
    return {to_byte(color.x * tint.x), to_byte(color.y * tint.y), to_byte(color.z * tint.z),
            to_byte(color.w * tint.w)};
}

void ensure_disc_image(asset::Assets& assets) {
    if (!assets.load<render::Image>(scene3d::kFluidDisc)) {
        render::Image image = scene3d::fluid_disc_image();
        const std::size_t bytes = image.pixels.size();
        (void)assets.put(scene3d::kFluidDisc, std::move(image), bytes);
    }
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

bool matrix_axis_aligned(const std::optional<render::Mat4>& m) {
    return !m || (std::abs((*m)[1]) <= 1e-5F && std::abs((*m)[4]) <= 1e-5F);
}

bool canvases_axis_aligned(const std::vector<world::Canvas>& list) {
    return std::ranges::all_of(list, [](const world::Canvas& canvas) {
        return std::abs(canvas.transform.x.y) <= 1e-5F && std::abs(canvas.transform.y.x) <= 1e-5F;
    });
}

bool scissor_edge_safe(float logical, std::uint32_t target, float view) noexcept {
    if (!(view > 0.0F) || target == 0 || !std::isfinite(logical)) {
        return false;
    }
    const double scaled =
        (static_cast<double>(logical) * static_cast<double>(target)) / static_cast<double>(view);
    if (!std::isfinite(scaled)) {
        return false;
    }
    const double frac = scaled - std::floor(scaled);
    const double dist_to_center = std::abs(frac - 0.5);
    constexpr double kAmbiguousBand = 1.0 / 32.0;
    return dist_to_center == 0.0 || dist_to_center > kAmbiguousBand;
}

bool clip_rect_scissor_safe(const Vec4& clip, const std::optional<render::Mat4>& transform,
                            std::uint32_t target_w, std::uint32_t target_h, float view_w,
                            float view_h) noexcept {
    auto x0 = static_cast<float>(clip.x);
    auto y0 = static_cast<float>(clip.y);
    auto x1 = static_cast<float>(clip.z);
    auto y1 = static_cast<float>(clip.w);
    if (transform) {
        const render::Mat4& m = *transform;
        const float ax = (m[0] * x0) + m[12];
        const float ay = (m[5] * y0) + m[13];
        const float bx = (m[0] * x1) + m[12];
        const float by = (m[5] * y1) + m[13];
        x0 = std::min(ax, bx);
        x1 = std::max(ax, bx);
        y0 = std::min(ay, by);
        y1 = std::max(ay, by);
    }
    return scissor_edge_safe(x0, target_w, view_w) && scissor_edge_safe(x1, target_w, view_w) &&
           scissor_edge_safe(y0, target_h, view_h) && scissor_edge_safe(y1, target_h, view_h);
}

bool layout_scissors_safe(const ui::Layout& layout,
                          const std::vector<std::optional<render::Mat4>>& control_matrices,
                          std::uint32_t target_w, std::uint32_t target_h, float view_w,
                          float view_h) {
    for (const ui::Placed& placed : layout.controls) {
        if (!placed.visible || !placed.clip) {
            continue;
        }
        const std::optional<render::Mat4>& mat = placed.canvas < control_matrices.size()
                                                     ? control_matrices[placed.canvas]
                                                     : std::nullopt;
        if (!clip_rect_scissor_safe(*placed.clip, mat, target_w, target_h, view_w, view_h)) {
            return false;
        }
    }
    return std::ranges::all_of(layout.popups, [&](const ui::PopupView& popup) {
        const std::array<float, 4>& m = popup.margins;
        const Vec4 clip{static_cast<float>(popup.position.x + m[0]),
                        static_cast<float>(popup.position.y + m[1]),
                        static_cast<float>(popup.position.x + popup.size.x - m[2]),
                        static_cast<float>(popup.position.y + popup.size.y - m[3])};
        return clip_rect_scissor_safe(clip, std::nullopt, target_w, target_h, view_w, view_h);
    });
}

bool ui_hw_scissor_allowed(const FrameContents* contents,
                           const std::vector<world::Canvas>& canvases,
                           const std::vector<std::optional<render::Mat4>>& control_matrices) {
    return contents == nullptr && canvases_axis_aligned(canvases) &&
           std::ranges::all_of(control_matrices, matrix_axis_aligned);
}

bool transform_axis_aligned_for_coalesce(const std::optional<render::Mat4>& transform) noexcept {
    if (!transform) {
        return true;
    }
    const render::Mat4& m = *transform;
    for (const float v : m) {
        if (!std::isfinite(v)) {
            return false;
        }
    }
    return m[1] == 0.0F && m[4] == 0.0F && m[3] == 0.0F && m[7] == 0.0F && m[0] != 0.0F &&
           m[5] != 0.0F && m[15] > 0.0F;
}

std::uint32_t resolve_target_extent(std::uint32_t explicit_px, std::uint32_t target_dim) {
    return explicit_px > 0 ? explicit_px : target_dim;
}

struct ReflectionBounds {
    Vec2 top_left{};
    Vec2 across{};
    Vec2 down{};
    float left = 0.0F;
    float top = 0.0F;
    float width = 0.0F;
    float height = 0.0F;
};

std::optional<ReflectionBounds> projected_reflection_bounds(const world::Reflection2D& reflection,
                                                            const world::Transform2D& transform,
                                                            const world::Affine2D& on_screen) {
    if (!(reflection.size.x > 0.0F) || !(reflection.size.y > 0.0F)) {
        return std::nullopt;
    }
    const world::Affine2D place = world::affine(transform);
    const Vec2 top_left = place.apply({0.0F, 0.0F});
    const Vec2 across = place.apply({reflection.size.x, 0.0F}) - top_left;
    const Vec2 down = place.apply({0.0F, reflection.size.y}) - top_left;
    const Vec2 p0 = on_screen.apply(top_left);
    const Vec2 p1 = on_screen.apply(top_left + across);
    const Vec2 p2 = on_screen.apply(top_left + down);
    const Vec2 p3 = on_screen.apply(top_left + across + down);
    const Vec2 s_across = p1 - p0;
    const Vec2 s_down = p2 - p0;
    const double cross = (static_cast<double>(s_across.x) * static_cast<double>(s_down.y)) -
                         (static_cast<double>(s_across.y) * static_cast<double>(s_down.x));
    if (!std::isfinite(cross) || std::abs(cross) == 0.0) {
        return std::nullopt;
    }
    float left = std::numeric_limits<float>::max();
    float right = std::numeric_limits<float>::lowest();
    float top = std::numeric_limits<float>::max();
    float bottom = std::numeric_limits<float>::lowest();
    for (const Vec2 at : {p0, p1, p2, p3}) {
        if (!std::isfinite(at.x) || !std::isfinite(at.y)) {
            return std::nullopt;
        }
        left = std::min(left, static_cast<float>(at.x));
        right = std::max(right, static_cast<float>(at.x));
        top = std::min(top, static_cast<float>(at.y));
        bottom = std::max(bottom, static_cast<float>(at.y));
    }
    const float width = right - left;
    const float height = bottom - top;
    if (!(width > 0.0F) || !(height > 0.0F) || !std::isfinite(width) || !std::isfinite(height)) {
        return std::nullopt;
    }
    return ReflectionBounds{.top_left = top_left,
                            .across = across,
                            .down = down,
                            .left = left,
                            .top = top,
                            .width = width,
                            .height = height};
}

struct EligibleReflection {
    std::size_t canvas = 0;
    int z_index = 0;
    std::uint64_t order = 0;
};

template <typename TransformOf>
std::vector<EligibleReflection>
collect_eligible_reflections(const world::World& world, const world::Tree2D& tree,
                             const world::Canvases& canvases, const TransformOf& transform_of) {
    const std::vector<world::Canvas>& canvas_list = canvases.all();
    std::vector<EligibleReflection> out;
    for (const auto [r_entity, reflection] : world.ecs().view<const world::Reflection2D>().each()) {
        const Inherited r_from_parents = inherited(world, tree, r_entity);
        const std::size_t r_canvas = canvases.of(r_entity);
        if (!reflection.visible || !r_from_parents.visible || !canvas_list[r_canvas].visible ||
            !projected_reflection_bounds(reflection, transform_of(r_entity, world::Transform2D{}),
                                         canvas_list[r_canvas].transform)) {
            continue;
        }
        out.push_back({.canvas = r_canvas,
                       .z_index = z_index(reflection.sort_order, reflection.sort_order_relative,
                                          r_from_parents),
                       .order = tree.draw_key(r_entity)});
    }
    return out;
}

bool has_eligible_reflection_for(std::span<const EligibleReflection> eligible, std::size_t canvas,
                                 int z, std::uint64_t order) {
    return std::ranges::any_of(eligible, [&](const EligibleReflection& r) {
        return r.canvas == canvas && (z != r.z_index ? z < r.z_index : order < r.order);
    });
}

struct ProjectionExtent {
    bool has_logical_view = false;
    std::uint32_t physical_width = 0;
    std::uint32_t physical_height = 0;
    std::uint32_t output_width = 0;
    std::uint32_t output_height = 0;
    float view_width = 0.0F;
    float view_height = 0.0F;
    float cull_width = 0.0F;
    float cull_height = 0.0F;
};

ProjectionExtent resolve_projection_extent(const CanvasOptions& options,
                                           std::pair<std::uint32_t, std::uint32_t> target_px) {
    const std::uint32_t physical_width =
        resolve_target_extent(options.pixel_width, target_px.first);
    const std::uint32_t physical_height =
        resolve_target_extent(options.pixel_height, target_px.second);
    const auto resolve_output = [](std::uint32_t physical, float logical) {
        if (physical > 0) {
            return physical;
        }
        return logical > 0.0F ? static_cast<std::uint32_t>(logical) : 0U;
    };
    const std::uint32_t output_width = resolve_output(physical_width, options.width);
    const std::uint32_t output_height = resolve_output(physical_height, options.height);
    const bool has_logical_view = options.width > 0.0F && options.height > 0.0F;
    const float view_width = has_logical_view ? options.width : static_cast<float>(output_width);
    const float view_height = has_logical_view ? options.height : static_cast<float>(output_height);
    float cull_width = 0.0F;
    float cull_height = 0.0F;
    if (has_logical_view) {
        cull_width = options.width;
        cull_height = options.height;
    } else if (target_px.first > 0 && target_px.second > 0) {
        cull_width = static_cast<float>(std::max(target_px.first, output_width));
        cull_height = static_cast<float>(std::max(target_px.second, output_height));
    }
    return {.has_logical_view = has_logical_view,
            .physical_width = physical_width,
            .physical_height = physical_height,
            .output_width = output_width,
            .output_height = output_height,
            .view_width = view_width,
            .view_height = view_height,
            .cull_width = cull_width,
            .cull_height = cull_height};
}

struct UiScissorConfig {
    bool target_known = false;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    float view_width = 0.0F;
    float view_height = 0.0F;
    Vec2 base_pad{1.0F, 1.0F};
    Vec2 pad{1.0F, 1.0F};
};

UiScissorConfig
resolve_ui_scissor_config(const CanvasOptions& options,
                          std::pair<std::uint32_t, std::uint32_t> target_px,
                          const ProjectionExtent& ui_extent, bool ui_intermediate,
                          std::uint32_t intermediate_w, std::uint32_t intermediate_h,
                          const std::vector<std::optional<render::Mat4>>& control_matrices) {
    const bool has_target_texture = options.target != render::TextureId::None;
    const std::uint32_t scissor_w = has_target_texture ? target_px.first : options.pixel_width;
    const std::uint32_t scissor_h = has_target_texture ? target_px.second : options.pixel_height;
    const float scissor_view_w =
        ui_extent.has_logical_view ? options.width : static_cast<float>(scissor_w);
    const float scissor_view_h =
        ui_extent.has_logical_view ? options.height : static_cast<float>(scissor_h);
    const bool target_known = scissor_w > 0 && scissor_h > 0 && !ui_intermediate;
    real_t pad_base_x = scissor_w > 0 && scissor_view_w > 0.0F
                            ? static_cast<real_t>(static_cast<double>(scissor_view_w) /
                                                  static_cast<double>(scissor_w))
                            : real_t{1.0};
    real_t pad_base_y = scissor_h > 0 && scissor_view_h > 0.0F
                            ? static_cast<real_t>(static_cast<double>(scissor_view_h) /
                                                  static_cast<double>(scissor_h))
                            : real_t{1.0};
    if (ui_intermediate && scissor_w > 0 && ui_extent.view_width > 0.0F) {
        pad_base_x =
            std::max(pad_base_x, static_cast<real_t>(static_cast<double>(ui_extent.view_width) /
                                                     static_cast<double>(scissor_w)));
    }
    if (ui_intermediate && scissor_h > 0 && ui_extent.view_height > 0.0F) {
        pad_base_y =
            std::max(pad_base_y, static_cast<real_t>(static_cast<double>(ui_extent.view_height) /
                                                     static_cast<double>(scissor_h)));
    }
    real_t control_pad_x = pad_base_x;
    real_t control_pad_y = pad_base_y;
    if (ui_intermediate && intermediate_w > 0 && ui_extent.view_width > 0.0F) {
        control_pad_x =
            std::max(control_pad_x, static_cast<real_t>(static_cast<double>(ui_extent.view_width) /
                                                        static_cast<double>(intermediate_w)));
    }
    if (ui_intermediate && intermediate_h > 0 && ui_extent.view_height > 0.0F) {
        control_pad_y =
            std::max(control_pad_y, static_cast<real_t>(static_cast<double>(ui_extent.view_height) /
                                                        static_cast<double>(intermediate_h)));
    }
    Vec2 ui_pad{control_pad_x, control_pad_y};
    for (const std::optional<render::Mat4>& mat : control_matrices) {
        if (!mat) {
            continue;
        }
        const auto sx = static_cast<real_t>(std::abs(static_cast<double>((*mat)[0])));
        const auto sy = static_cast<real_t>(std::abs(static_cast<double>((*mat)[5])));
        if (sx > real_t{0.0}) {
            ui_pad.x = std::max(ui_pad.x, control_pad_x / sx);
        }
        if (sy > real_t{0.0}) {
            ui_pad.y = std::max(ui_pad.y, control_pad_y / sy);
        }
    }
    return {.target_known = target_known,
            .width = scissor_w,
            .height = scissor_h,
            .view_width = scissor_view_w,
            .view_height = scissor_view_h,
            .base_pad = {pad_base_x, pad_base_y},
            .pad = ui_pad};
}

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

std::vector<Vec2> repeat_offsets(const world::Parallax2D& parallax, const world::Affine2D& global) {
    const Vec2 size{std::max<real_t>(parallax.repeat_size.x, 0.0F),
                    std::max<real_t>(parallax.repeat_size.y, 0.0F)};
    if (size.x == 0.0F && size.y == 0.0F) {
        return {};
    }
    const int times = std::max(parallax.repeat_times, 1);
    const int before = times / 2;
    const Vec2 start = size * static_cast<float>(-before);
    const int times_x = size.x != 0.0F ? times : 0;
    const int times_y = size.y != 0.0F ? times : 0;
    std::vector<Vec2> out;
    for (int ry = 0; ry <= times_y; ++ry) {
        const float oy = start.y + (static_cast<float>(ry) * size.y);
        for (int rx = 0; rx <= times_x; ++rx) {
            const float ox = start.x + (static_cast<float>(rx) * size.x);
            out.push_back(
                {(global.x.x * ox) + (global.y.x * oy), (global.x.y * ox) + (global.y.y * oy)});
        }
    }
    return out;
}

std::size_t live_count(std::span<const render::Particle> particles, std::uint32_t trail) {
    return static_cast<std::size_t>(
        std::ranges::count_if(particles.first(particles.size() / std::max(trail, 1U)),
                              [](const render::Particle& p) { return p.active(); }));
}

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

struct Item {
    std::size_t canvas = 0;
    int z_index = 0;
    std::uint64_t order = 0;
    std::uint32_t part = 0;
    render::TextureId texture = render::TextureId::None;
    std::size_t first = 0;
    std::size_t count = 0;
    render::Material material;
    entt::entity entity = entt::null;
    FrameItem::Kind kind = FrameItem::Kind::Sprite;
    const render::Image* image = nullptr;
    std::string_view path;
    std::size_t drawn = 0;
    render::ParticlesId particles = render::ParticlesId::None;
    render::ParticleDraw look;
};

struct ReflectionPass {
    std::size_t canvas = 0;
    int z_index = 0;
    std::uint64_t order = 0;
    render::TextureId target = render::TextureId::None;
    std::uint32_t target_width = 0;
    std::uint32_t target_height = 0;
    float view_width = 0.0F;
    float view_height = 0.0F;
    render::Mat4 view{};
};

bool reflected(const Item& item, const ReflectionPass& pass) {
    if (item.canvas != pass.canvas || item.kind == FrameItem::Kind::Reflection ||
        item.particles != render::ParticlesId::None) {
        return false;
    }
    return item.z_index != pass.z_index ? item.z_index < pass.z_index : item.order < pass.order;
}

std::optional<std::pair<float, float>> coalesce_screen_scale(
    const CanvasOptions& options, std::pair<std::uint32_t, std::uint32_t> target_px,
    const ProjectionExtent& extent, const render::Scaling& scaling,
    const render::RenderDevice& device, std::span<const Item> items,
    std::span<const ReflectionPass> reflections, bool has_distortion, bool has_generate) {
    const bool has_target_texture = options.target != render::TextureId::None;
    const std::uint32_t direct_w = has_target_texture ? target_px.first : options.pixel_width;
    const std::uint32_t direct_h = has_target_texture ? target_px.second : options.pixel_height;
    if (direct_w == 0 || direct_h == 0) {
        return std::nullopt;
    }
    const float direct_view_w =
        extent.has_logical_view ? options.width : static_cast<float>(direct_w);
    const float direct_view_h =
        extent.has_logical_view ? options.height : static_cast<float>(direct_h);
    if (!(direct_view_w > 0.0F) || !(direct_view_h > 0.0F) || !std::isfinite(direct_view_w) ||
        !std::isfinite(direct_view_h)) {
        return std::nullopt;
    }
    float scale_x = static_cast<float>(direct_w) / direct_view_w;
    float scale_y = static_cast<float>(direct_h) / direct_view_h;
    const auto fold = [&](std::uint32_t pass_w, std::uint32_t pass_h, float pass_view_w,
                          float pass_view_h) -> bool {
        if (pass_w == 0 || pass_h == 0 || !(pass_view_w > 0.0F) || !(pass_view_h > 0.0F) ||
            !std::isfinite(pass_view_w) || !std::isfinite(pass_view_h)) {
            return false;
        }
        const float px = static_cast<float>(pass_w) / pass_view_w;
        const float py = static_cast<float>(pass_h) / pass_view_h;
        if (!(px > 0.0F) || !(py > 0.0F) || !std::isfinite(px) || !std::isfinite(py)) {
            return false;
        }
        scale_x = std::min(scale_x, px);
        scale_y = std::min(scale_y, py);
        return true;
    };
    const bool has_upscaler = !render::choose_upscaler(scaling, device).empty() &&
                              extent.output_width > 0 && extent.output_height > 0;
    if (has_upscaler) {
        const std::uint32_t render_w = render::render_size(extent.output_width, scaling.scale);
        const std::uint32_t render_h = render::render_size(extent.output_height, scaling.scale);
        if (!fold(render_w, render_h, extent.view_width, extent.view_height)) {
            return std::nullopt;
        }
    }
    if (has_distortion || has_generate) {
        if (!fold(extent.output_width, extent.output_height, extent.view_width,
                  extent.view_height)) {
            return std::nullopt;
        }
    }
    if (has_upscaler || has_distortion || has_generate) {
        if (!fold(direct_w, direct_h, extent.view_width, extent.view_height)) {
            return std::nullopt;
        }
    }
    for (const ReflectionPass& pass : reflections) {
        if (!std::ranges::any_of(items, [&](const Item& item) { return reflected(item, pass); })) {
            continue;
        }
        if (!fold(pass.target_width, pass.target_height, pass.view_width, pass.view_height)) {
            return std::nullopt;
        }
    }
    if (!(scale_x > 0.0F) || !(scale_y > 0.0F) || !std::isfinite(scale_x) ||
        !std::isfinite(scale_y)) {
        return std::nullopt;
    }
    return std::pair{scale_x, scale_y};
}

constexpr std::size_t kMaxBatchLookback = 64;
constexpr std::size_t kMaxGroupBoxes = 64;

struct ItemAabb {
    float min_x = 0.0F;
    float min_y = 0.0F;
    float max_x = 0.0F;
    float max_y = 0.0F;

    [[nodiscard]] bool overlaps(const ItemAabb& other) const noexcept {
        return min_x <= other.max_x && max_x >= other.min_x && min_y <= other.max_y &&
               max_y >= other.min_y;
    }

    [[nodiscard]] bool contains(const ItemAabb& other) const noexcept {
        return min_x <= other.min_x && max_x >= other.max_x && min_y <= other.min_y &&
               max_y >= other.max_y;
    }

    [[nodiscard]] float area() const noexcept { return (max_x - min_x) * (max_y - min_y); }

    void expand(const ItemAabb& other) noexcept {
        min_x = std::min(min_x, other.min_x);
        min_y = std::min(min_y, other.min_y);
        max_x = std::max(max_x, other.max_x);
        max_y = std::max(max_y, other.max_y);
    }
};

void record_group_box(std::vector<ItemAabb>& boxes, const ItemAabb& box) {
    for (const ItemAabb& existing : boxes) {
        if (existing.contains(box)) {
            return;
        }
    }
    if (boxes.size() < kMaxGroupBoxes) {
        boxes.push_back(box);
        return;
    }
    std::size_t best = 0;
    float best_added = std::numeric_limits<float>::max();
    for (std::size_t i = 0; i < boxes.size(); ++i) {
        ItemAabb merged = boxes[i];
        merged.expand(box);
        const float added = merged.area() - boxes[i].area();
        if (added < best_added) {
            best_added = added;
            best = i;
        }
    }
    boxes[best].expand(box);
}

std::optional<ItemAabb> item_aabb(std::span<const render::Vertex2D> verts,
                                  const std::optional<render::Mat4>& transform, float scale_x,
                                  float scale_y) noexcept {
    if (verts.empty()) {
        return std::nullopt;
    }
    const auto project = [&](const render::Vertex2D& v) -> std::pair<float, float> {
        float x = v.x;
        float y = v.y;
        if (transform) {
            const render::Mat4& m = *transform;
            x = ((m[0] * x) + m[12]) / m[15];
            y = ((m[5] * y) + m[13]) / m[15];
        }
        return {x * scale_x, y * scale_y};
    };
    const auto [x0, y0] = project(verts[0]);
    if (!std::isfinite(x0) || !std::isfinite(y0)) {
        return std::nullopt;
    }
    ItemAabb box{.min_x = x0, .min_y = y0, .max_x = x0, .max_y = y0};
    for (std::size_t i = 1; i < verts.size(); ++i) {
        const auto [x, y] = project(verts[i]);
        if (!std::isfinite(x) || !std::isfinite(y)) {
            return std::nullopt;
        }
        box.min_x = std::min(box.min_x, x);
        box.min_y = std::min(box.min_y, y);
        box.max_x = std::max(box.max_x, x);
        box.max_y = std::max(box.max_y, y);
    }
    constexpr float kPixelPad = 0.5625F;
    box.min_x -= kPixelPad;
    box.min_y -= kPixelPad;
    box.max_x += kPixelPad;
    box.max_y += kPixelPad;
    if (!std::isfinite(box.min_x) || !std::isfinite(box.min_y) || !std::isfinite(box.max_x) ||
        !std::isfinite(box.max_y)) {
        return std::nullopt;
    }
    return box;
}

void coalesce_items(std::vector<Item>& items, std::span<const render::Vertex2D> vertices,
                    std::span<const ReflectionPass> reflections, float scale_x, float scale_y) {
    if (items.size() <= 1) {
        return;
    }
    struct BatchGroup {
        render::TextureId texture = render::TextureId::None;
        const render::Material* material = nullptr;
        ItemAabb aabb;
        std::vector<ItemAabb> boxes;
        std::vector<std::size_t> indices;

        [[nodiscard]] bool overlaps(const ItemAabb& other) const noexcept {
            if (!aabb.overlaps(other)) {
                return false;
            }
            return std::ranges::any_of(
                boxes, [&](const ItemAabb& member) { return member.overlaps(other); });
        }

        void add_box(const ItemAabb& other) {
            aabb.expand(other);
            record_group_box(boxes, other);
        }
    };
    std::vector<Item> reordered;
    reordered.reserve(items.size());
    std::vector<BatchGroup> groups;
    bool has_run = false;
    std::size_t run_canvas = 0;
    int run_z = 0;
    std::uint64_t prev_order = 0;
    std::optional<render::Mat4> run_transform;
    const auto flush = [&] {
        for (const BatchGroup& group : groups) {
            for (const std::size_t idx : group.indices) {
                reordered.push_back(items[idx]);
            }
        }
        groups.clear();
        has_run = false;
    };
    const auto reflection_between = [&](std::size_t canvas, int z, std::uint64_t from_order,
                                        std::uint64_t to_order) noexcept {
        if (reflections.empty() || from_order >= to_order) {
            return false;
        }
        return std::ranges::any_of(reflections, [&](const ReflectionPass& pass) {
            return pass.canvas == canvas && pass.z_index == z && from_order < pass.order &&
                   to_order >= pass.order;
        });
    };
    for (std::size_t i = 0; i < items.size(); ++i) {
        const Item& item = items[i];
        const bool is_barrier = item.particles != render::ParticlesId::None ||
                                item.kind == FrameItem::Kind::Reflection ||
                                item.material.shader != render::ShaderId::None || item.count == 0 ||
                                !transform_axis_aligned_for_coalesce(item.material.transform);
        const std::optional<ItemAabb> box =
            is_barrier ? std::nullopt
                       : item_aabb(vertices.subspan(item.first, item.count),
                                   item.material.transform, scale_x, scale_y);
        if (!box) {
            flush();
            reordered.push_back(item);
            continue;
        }
        const ItemAabb current_box = *box;
        if (has_run && (item.canvas != run_canvas || item.z_index != run_z ||
                        item.material.transform != run_transform ||
                        reflection_between(run_canvas, run_z, prev_order, item.order))) {
            flush();
        }
        if (!has_run) {
            has_run = true;
            run_canvas = item.canvas;
            run_z = item.z_index;
            run_transform = item.material.transform;
        }
        prev_order = item.order;
        const std::size_t limit = std::min(groups.size(), kMaxBatchLookback);
        bool placed = false;
        for (std::size_t step = 0; step < limit; ++step) {
            BatchGroup& group = groups[groups.size() - 1 - step];
            if (group.texture == item.texture && *group.material == item.material) {
                group.indices.push_back(i);
                group.add_box(current_box);
                placed = true;
                break;
            }
            if (group.overlaps(current_box)) {
                break;
            }
        }
        if (!placed) {
            groups.push_back({.texture = item.texture,
                              .material = &item.material,
                              .aabb = current_box,
                              .boxes = {current_box},
                              .indices = {i}});
        }
    }
    flush();
    items.swap(reordered);
}

}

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

std::string entity_name(const world::World& world, entt::entity entity) {
    const std::string_view id = world.id_of(entity);
    return id.empty() ? "entity " + std::to_string(entt::to_entity(entity)) : std::string(id);
}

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

bool awaits_video_frame(const world::World& world, std::string_view texture) {
    if (!texture.starts_with(video::kTexturePrefix)) {
        return false;
    }
    const video::Shown shown =
        video::shown(world, texture.substr(video::kTexturePrefix.size()), false);
    return shown.player && !shown.has_frame() && shown.error.empty();
}

render::YuvMatrix yuv_matrix_of(video::Matrix matrix) noexcept {
    switch (matrix) {
    case video::Matrix::Bt709:
        return render::YuvMatrix::Bt709;
    case video::Matrix::Bt601:
        return render::YuvMatrix::Bt601;
    case video::Matrix::Bt2020:
        return render::YuvMatrix::Bt2020;
    case video::Matrix::Identity:
        return render::YuvMatrix::Identity;
    }
    return render::YuvMatrix::Bt709;
}

render::YuvUpload yuv_upload_of(const video::YuvFrame& frame, render::Filter chroma_filter) {
    render::YuvUpload upload;
    upload.width = frame.width;
    upload.height = frame.height;
    upload.bits = frame.bits;
    upload.ss_x = frame.ss_x;
    upload.ss_y = frame.ss_y;
    upload.monochrome = frame.monochrome;
    upload.full_range = frame.full_range;
    upload.matrix = yuv_matrix_of(frame.matrix);
    upload.chroma_filter = chroma_filter;
    upload.planes[0] = frame.y.empty() ? nullptr : frame.y.data();
    upload.planes[1] = frame.u.empty() ? nullptr : frame.u.data();
    upload.planes[2] = frame.v.empty() ? nullptr : frame.v.data();
    upload.strides[0] = frame.strides[0];
    upload.strides[1] = frame.strides[1];
    return upload;
}

void apply_settings(render::Scene3D& scene, const Settings& project) {
    scene.method = project.rendering_method;
    scene.subsurface = project.subsurface;
    scene.mesh_blend = project.mesh_blend;
    scene.sdfgi.ray_count = project.sdfgi.probe_ray_count;
    scene.sdfgi.frames_to_converge = project.sdfgi.frames_to_converge;
    scene.sdfgi.frames_to_update_light = project.sdfgi.frames_to_update_lights;
}

}

double material_time(std::uint64_t tick, double tick_seconds, double interpolation) {
    return std::max(static_cast<double>(tick) - 1.0 + std::clamp(interpolation, 0.0, 1.0), 0.0) *
           tick_seconds;
}

CanvasRenderer::CanvasRenderer(render::RenderDevice& device, asset::Assets& assets)
    : device_(&device), assets_(&assets),
      scene3d_(
          device,
          [this](const std::string& path, render::Filter filter, bool mipmaps,
                 std::uint8_t max_anisotropy, bool srgb,
                 render::MipMode mip_mode) -> Result<scene3d::SourceTexture> {
              auto made = texture(path, filter, mipmaps, max_anisotropy, srgb, mip_mode);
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
            if (!material->unsupported_3d.empty()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "\"" + path + "\": " + material->unsupported_3d);
            }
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
            .path = texture.path, .repeat = texture.repeat, .filter = texture.filter, .name = {}};
    }
    for (const auto& [name, param] : found.material->params) {
        if (param.type == "texture" && param.slot && *param.slot < out.textures.size()) {
            out.textures.at(*param.slot).name = name;
        }
    }
    if (found.compiled) {
        out.compositor_outputs = found.compiled->compositor_outputs;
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
    for (const AtlasTexture& entry : pages_) {
        if (entry.id != render::TextureId::None) {
            device_->destroy_texture(entry.id);
        }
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

std::size_t trail_history(std::span<const render::ParticleStep> steps, std::size_t from) {
    std::uint32_t span = 1;
    for (std::size_t i = from; i < steps.size(); ++i) {
        span = std::max(span, steps[i].trail_steps);
    }
    return std::min<std::size_t>(from, span - 1);
}

}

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

namespace {

constexpr int floor_div(int value, int divisor) noexcept {
    const int q = value / divisor;
    const int r = value % divisor;
    return (r != 0 && (r < 0) != (divisor < 0)) ? q - 1 : q;
}

std::uint64_t hash_row(std::string_view text) noexcept {
    std::uint64_t h = 0xCBF29CE484222325ULL;
    for (const char ch : text) {
        h = (h ^ static_cast<unsigned char>(ch)) * 0x100000001B3ULL;
    }
    return h;
}

struct ChunkCoord {
    int x = 0;
    int y = 0;

    friend bool operator==(const ChunkCoord&, const ChunkCoord&) = default;
};

struct ChunkCoordHash {
    std::size_t operator()(const ChunkCoord& c) const noexcept {
        const std::uint64_t bits =
            (static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.x)) << 32U) |
            static_cast<std::uint32_t>(c.y);
        return std::hash<std::uint64_t>{}(bits);
    }
};

struct CompactTile {
    Vec2i cell;
    std::uint32_t source_index = 0;
    Vec2i atlas;
    int alternative = 0;
    bool flip_h = false;
    bool flip_v = false;
    bool transpose = false;

    friend bool operator==(const CompactTile&, const CompactTile&) = default;
};

struct SourceState {
    bool resolved = false;
    bool loaded = false;
    render::TextureId id = render::TextureId::None;
    std::uint64_t version = 0;
    const render::Image* image = nullptr;
    std::string_view path;
    int width = 0;
    int height = 0;
    std::string load_error;

    friend bool operator==(const SourceState&, const SourceState&) = default;
};

struct TileOrderKey {
    bool use_center = false;
    Vec2 center;
    Vec2i cell;

    friend bool operator<(const TileOrderKey& a, const TileOrderKey& b) noexcept {
        if (a.use_center && a.center.y != b.center.y) {
            return a.center.y < b.center.y;
        }
        if (a.use_center && a.center.x != b.center.x) {
            return a.center.x < b.center.x;
        }
        return a.cell.y != b.cell.y ? a.cell.y < b.cell.y : a.cell.x < b.cell.x;
    }
};

struct ChunkProblem {
    TileOrderKey order;
    bool is_texture_error = false;
    std::string key;
    std::string message;
    std::string problem_message;
};

struct CachedTile {
    Vec2 center;
    Vec2i cell;
    float x0 = 0.0F;
    float y0 = 0.0F;
    float x1 = 0.0F;
    float y1 = 0.0F;
    float u0 = 0.0F;
    float v0 = 0.0F;
    float u1 = 0.0F;
    float v1 = 0.0F;
    bool transpose = false;
    Vec4 modulate{1.0F, 1.0F, 1.0F, 1.0F};
    std::uint32_t source_index = 0;
    render::TextureId texture = render::TextureId::None;
    const render::Image* image = nullptr;
    std::string_view path;
    std::uint32_t anim_index = UINT32_MAX;
};

struct CachedAnimatedTile {
    std::uint32_t tile_index = 0;
    const TileData* data = nullptr;
    const AtlasSource* source = nullptr;
    Vec2i atlas;
    double offset = 0.0;
    float width = 1.0F;
    float height = 1.0F;
    bool flip_u = false;
    bool flip_v = false;
    int last_frame = 0;
};

struct TileChunk {
    ChunkCoord coord;
    std::vector<CompactTile> raw_cells;
    std::vector<CachedTile> tiles;
    std::vector<CachedAnimatedTile> animated;
    std::vector<ChunkProblem> problems;
    std::vector<std::uint32_t> sources;
    std::vector<std::pair<std::uint32_t, TileOrderKey>> first_source_order;
    std::array<std::pair<std::uint32_t, std::uint32_t>, kTileChunkSize> row_spans{};
    float min_x = 0.0F;
    float min_y = 0.0F;
    float max_x = 0.0F;
    float max_y = 0.0F;
    bool has_bounds = false;
    bool has_random_anim = false;
    bool dirty = true;
};

struct RowCache {
    std::uint64_t hash = 0;
    std::string text;
    std::vector<std::pair<int, TileRef>> cells;
    std::string error;
};

struct TileFrustum {
    bool enabled = false;
    world::Transform2D transform;
    float cos_r = 1.0F;
    float sin_r = 0.0F;
    float cos_k = 1.0F;
    float sin_k = 0.0F;
    float m00 = 1.0F;
    float m01 = 0.0F;
    float m10 = 0.0F;
    float m11 = 0.0F;
    float m20 = 0.0F;
    float m21 = 0.0F;
    double cull_w = 0.0;
    double cull_h = 0.0;

    [[nodiscard]] bool overlaps(const TileChunk& chunk) const noexcept {
        if (!enabled) {
            return true;
        }
        const std::array<float, 2> xs{chunk.min_x, chunk.max_x};
        const std::array<float, 2> ys{chunk.min_y, chunk.max_y};
        double smin_x = std::numeric_limits<double>::max();
        double smax_x = std::numeric_limits<double>::lowest();
        double smin_y = std::numeric_limits<double>::max();
        double smax_y = std::numeric_limits<double>::lowest();
        double max_wx = 0.0;
        double max_wy = 0.0;
        double max_sx = 0.0;
        double max_sy = 0.0;
        for (const float x : xs) {
            const float sx = x * transform.scale.x;
            max_sx = std::max(max_sx, std::abs(static_cast<double>(sx)));
            for (const float y : ys) {
                const float sy = y * transform.scale.y;
                max_sy = std::max(max_sy, std::abs(static_cast<double>(sy)));
                const float wx = to_float(transform.position.x + (sx * cos_r) - (sy * sin_k));
                const float wy = to_float(transform.position.y + (sx * sin_r) + (sy * cos_k));
                const double dwx = wx;
                const double dwy = wy;
                if (!std::isfinite(dwx) || !std::isfinite(dwy)) {
                    return true;
                }
                max_wx = std::max(max_wx, std::abs(dwx));
                max_wy = std::max(max_wy, std::abs(dwy));
                const double scx = (dwx * static_cast<double>(m00)) +
                                   (dwy * static_cast<double>(m10)) + static_cast<double>(m20);
                const double scy = (dwx * static_cast<double>(m01)) +
                                   (dwy * static_cast<double>(m11)) + static_cast<double>(m21);
                if (!std::isfinite(scx) || !std::isfinite(scy)) {
                    return true;
                }
                smin_x = std::min(smin_x, scx);
                smax_x = std::max(smax_x, scx);
                smin_y = std::min(smin_y, scy);
                smax_y = std::max(smax_y, scy);
            }
        }
        constexpr double kEps = std::numeric_limits<float>::epsilon();
        const double pos_x = transform.position.x;
        const double pos_y = transform.position.y;
        const double mag_wx =
            std::max({std::abs(pos_x), max_sx * std::abs(static_cast<double>(cos_r)),
                      max_sy * std::abs(static_cast<double>(sin_k)), max_wx});
        const double mag_wy =
            std::max({std::abs(pos_y), max_sx * std::abs(static_cast<double>(sin_r)),
                      max_sy * std::abs(static_cast<double>(cos_k)), max_wy});
        const double slack_wx = 4.0 * kEps * mag_wx;
        const double slack_wy = 4.0 * kEps * mag_wy;
        const double am00 = std::abs(static_cast<double>(m00));
        const double am01 = std::abs(static_cast<double>(m01));
        const double am10 = std::abs(static_cast<double>(m10));
        const double am11 = std::abs(static_cast<double>(m11));
        const double am20 = std::abs(static_cast<double>(m20));
        const double am21 = std::abs(static_cast<double>(m21));
        const double slack_x = (am00 * slack_wx) + (am10 * slack_wy) +
                               (4.0 * kEps * ((am00 * max_wx) + (am10 * max_wy) + am20)) + 1.0;
        const double slack_y = (am01 * slack_wx) + (am11 * slack_wy) +
                               (4.0 * kEps * ((am01 * max_wx) + (am11 * max_wy) + am21)) + 1.0;
        if (!std::isfinite(slack_x) || !std::isfinite(slack_y)) {
            return true;
        }
        return smax_x + slack_x >= 0.0 && smin_x - slack_x <= cull_w && smax_y + slack_y >= 0.0 &&
               smin_y - slack_y <= cull_h;
    }
};

std::size_t update_chunk_animations(TileChunk& chunk, double time);

bool cell_less(Vec2i a, Vec2i b) noexcept {
    return a.y != b.y ? a.y < b.y : a.x < b.x;
}

bool chunk_order_less(const ChunkCoord& a, const ChunkCoord& b) noexcept {
    return a.y != b.y ? a.y < b.y : a.x < b.x;
}

}

struct CanvasRenderer::LayerCells {
    std::uint64_t set_version = 0;
    std::string tile_set;
    Vec2i origin;
    std::map<std::string, std::string> legend;
    detail::LegendTable legend_table;
    std::string header_error;
    std::string error;
    std::size_t error_count = 0;
    std::vector<RowCache> rows;
    std::unordered_map<std::string, std::uint32_t> source_index;
    std::vector<std::string> source_names;
    std::vector<const AtlasSource*> source_ptrs;
    std::vector<std::size_t> source_counts;
    std::vector<SourceState> source_states;
    std::unordered_map<ChunkCoord, TileChunk, ChunkCoordHash> chunks;
    std::vector<ChunkCoord> chunk_order;
    std::string entity_id;
    bool has_entity_id = false;
    render::Filter filter = render::Filter::Linear;
    bool has_filter = false;
    bool seen = false;

    std::uint32_t intern_source(const std::string& name, const TileSet& set) {
        if (const auto found = source_index.find(name); found != source_index.end()) {
            return found->second;
        }
        const auto id = static_cast<std::uint32_t>(source_names.size());
        source_index.emplace(name, id);
        source_names.push_back(name);
        source_ptrs.push_back(&set.sources.find(name)->second);
        source_counts.push_back(0);
        source_states.emplace_back();
        return id;
    }

    TileChunk& ensure_chunk(const ChunkCoord& coord) {
        auto [it, added] = chunks.try_emplace(coord);
        if (added) {
            it->second.coord = coord;
            const auto pos = std::ranges::lower_bound(chunk_order, coord, chunk_order_less);
            chunk_order.insert(pos, coord);
        }
        return it->second;
    }

    void set_cell(int x, int y, const TileRef& tile, const TileSet& set) {
        const ChunkCoord coord{floor_div(x, kTileChunkSize), floor_div(y, kTileChunkSize)};
        TileChunk& chunk = ensure_chunk(coord);
        const std::uint32_t src = intern_source(tile.source, set);
        const CompactTile next{.cell = {x, y},
                               .source_index = src,
                               .atlas = tile.atlas,
                               .alternative = tile.alternative,
                               .flip_h = tile.flip_h,
                               .flip_v = tile.flip_v,
                               .transpose = tile.transpose};
        const auto pos =
            std::ranges::lower_bound(chunk.raw_cells, next.cell, cell_less, &CompactTile::cell);
        if (pos != chunk.raw_cells.end() && pos->cell == next.cell) {
            if (*pos == next) {
                return;
            }
            --source_counts[pos->source_index];
            ++source_counts[src];
            *pos = next;
        } else {
            chunk.raw_cells.insert(pos, next);
            ++source_counts[src];
        }
        chunk.dirty = true;
    }

    void remove_cell(int x, int y) {
        const ChunkCoord coord{floor_div(x, kTileChunkSize), floor_div(y, kTileChunkSize)};
        const auto found = chunks.find(coord);
        if (found == chunks.end()) {
            return;
        }
        TileChunk& chunk = found->second;
        const Vec2i target{x, y};
        const auto pos =
            std::ranges::lower_bound(chunk.raw_cells, target, cell_less, &CompactTile::cell);
        if (pos != chunk.raw_cells.end() && pos->cell == target) {
            --source_counts[pos->source_index];
            chunk.raw_cells.erase(pos);
            chunk.dirty = true;
        }
    }

    void prune_empty_chunks() {
        for (auto it = chunk_order.begin(); it != chunk_order.end();) {
            const auto found = chunks.find(*it);
            if (found == chunks.end() || found->second.raw_cells.empty()) {
                if (found != chunks.end()) {
                    chunks.erase(found);
                }
                it = chunk_order.erase(it);
            } else {
                ++it;
            }
        }
    }

    void clear_decoded() {
        header_error.clear();
        error.clear();
        error_count = 0;
        rows.clear();
        source_index.clear();
        source_names.clear();
        source_ptrs.clear();
        source_counts.clear();
        source_states.clear();
        chunks.clear();
        chunk_order.clear();
        entity_id.clear();
        has_entity_id = false;
        has_filter = false;
    }

    void rebuild_chunk(TileChunk& chunk, const TileSet& set, double time);
    void mark_dirty_for_id(std::string_view current_id);
    void mark_dirty_for_filter(render::Filter next_filter);
    void mark_dirty_for_sources(const std::vector<std::uint8_t>& changed_sources);
    std::size_t rebuild_dirty_chunks(const TileSet& set, double time);
    void collect_visible_chunks(const TileFrustum& frustum, double time,
                                std::vector<const TileChunk*>& visible, bool& any_problems,
                                TileMapStats& stats);
    template <typename OnMaterial, typename OnProblem>
    void replay_diagnostics(bool lit_canvas, OnMaterial&& on_material,
                            OnProblem&& on_problem) const;
};

template <typename OnMaterial, typename OnProblem>
void CanvasRenderer::LayerCells::replay_diagnostics(bool lit_canvas, OnMaterial&& on_material,
                                                    OnProblem&& on_problem) const {
    struct DiagnosticEvent {
        TileOrderKey order;
        bool is_material = false;
        std::uint32_t source_index = 0;
        const ChunkProblem* problem = nullptr;
    };
    std::vector<DiagnosticEvent> diag_events;
    std::vector<std::optional<TileOrderKey>> earliest_source;
    if (lit_canvas) {
        earliest_source.resize(source_ptrs.size());
    }
    for (const ChunkCoord& coord : chunk_order) {
        const TileChunk& chunk = chunks.at(coord);
        for (const ChunkProblem& p : chunk.problems) {
            diag_events.push_back(
                {.order = p.order, .is_material = false, .source_index = 0, .problem = &p});
        }
        if (lit_canvas) {
            for (const auto& [src_idx, key] : chunk.first_source_order) {
                auto& best = earliest_source[src_idx];
                if (!best || key < *best) {
                    best = key;
                }
            }
        }
    }
    if (lit_canvas) {
        for (std::uint32_t s = 0; s < earliest_source.size(); ++s) {
            if (const auto& first = earliest_source[s]; first.has_value()) {
                diag_events.push_back(
                    {.order = *first, .is_material = true, .source_index = s, .problem = nullptr});
            }
        }
    }
    std::ranges::sort(diag_events, [](const DiagnosticEvent& a, const DiagnosticEvent& b) {
        return a.order < b.order;
    });
    for (const DiagnosticEvent& ev : diag_events) {
        if (ev.is_material) {
            on_material(ev.source_index);
        } else {
            on_problem(*ev.problem);
        }
    }
}

void CanvasRenderer::LayerCells::mark_dirty_for_id(std::string_view current_id) {
    if (has_entity_id && entity_id == current_id) {
        return;
    }
    const bool had_id = has_entity_id;
    entity_id = current_id;
    has_entity_id = true;
    if (!had_id) {
        return;
    }
    for (const ChunkCoord& coord : chunk_order) {
        TileChunk& chunk = chunks.at(coord);
        if (chunk.has_random_anim) {
            chunk.dirty = true;
        }
    }
}

void CanvasRenderer::LayerCells::mark_dirty_for_filter(render::Filter next_filter) {
    if (has_filter && filter == next_filter) {
        return;
    }
    filter = next_filter;
    has_filter = true;
    for (const ChunkCoord& coord : chunk_order) {
        chunks.at(coord).dirty = true;
    }
}

void CanvasRenderer::LayerCells::mark_dirty_for_sources(
    const std::vector<std::uint8_t>& changed_sources) {
    for (const ChunkCoord& coord : chunk_order) {
        TileChunk& chunk = chunks.at(coord);
        if (chunk.dirty) {
            continue;
        }
        for (const std::uint32_t s : chunk.sources) {
            if (changed_sources[s] != 0) {
                chunk.dirty = true;
                break;
            }
        }
    }
}

std::size_t CanvasRenderer::LayerCells::rebuild_dirty_chunks(const TileSet& set, double time) {
    std::size_t rebuilt = 0;
    for (const ChunkCoord& coord : chunk_order) {
        TileChunk& chunk = chunks.at(coord);
        if (chunk.dirty) {
            rebuild_chunk(chunk, set, time);
            ++rebuilt;
        }
    }
    return rebuilt;
}

void CanvasRenderer::LayerCells::collect_visible_chunks(const TileFrustum& frustum, double time,
                                                        std::vector<const TileChunk*>& visible,
                                                        bool& any_problems, TileMapStats& stats) {
    stats.chunks_total += chunk_order.size();
    visible.clear();
    visible.reserve(chunk_order.size());
    any_problems = false;
    for (const ChunkCoord& coord : chunk_order) {
        TileChunk& chunk = chunks.at(coord);
        if (!chunk.problems.empty()) {
            any_problems = true;
        }
        if (!chunk.has_bounds) {
            ++stats.chunks_invalid;
            continue;
        }
        if (!frustum.overlaps(chunk)) {
            ++stats.chunks_culled;
            continue;
        }
        if (!chunk.animated.empty()) {
            stats.animated_tiles_updated += update_chunk_animations(chunk, time);
        }
        ++stats.chunks_visible;
        visible.push_back(&chunk);
    }
}

void CanvasRenderer::LayerCells::rebuild_chunk(TileChunk& chunk, const TileSet& set, double time) {
    LayerCells& cached = *this;
    chunk.tiles.clear();
    chunk.animated.clear();
    chunk.problems.clear();
    chunk.sources.clear();
    chunk.first_source_order.clear();
    chunk.row_spans = {};
    chunk.min_x = 0.0F;
    chunk.min_y = 0.0F;
    chunk.max_x = 0.0F;
    chunk.max_y = 0.0F;
    chunk.has_bounds = false;
    chunk.has_random_anim = false;
    chunk.dirty = false;

    const bool non_square = set.shape != TileShape::Square;
    const auto note_source_order = [&](std::uint32_t src_idx, const TileOrderKey& key) {
        for (auto& [existing_src, existing_key] : chunk.first_source_order) {
            if (existing_src == src_idx) {
                if (key < existing_key) {
                    existing_key = key;
                }
                return;
            }
        }
        chunk.first_source_order.emplace_back(src_idx, key);
    };

    for (const CompactTile& raw : chunk.raw_cells) {
        if (std::ranges::find(chunk.sources, raw.source_index) == chunk.sources.end()) {
            chunk.sources.push_back(raw.source_index);
        }
        const Vec2 order_center = non_square ? map_to_local(set, raw.cell) : Vec2{};
        const TileOrderKey order_key{
            .use_center = non_square, .center = order_center, .cell = raw.cell};
        const SourceState& state = cached.source_states[raw.source_index];
        const AtlasSource& source = *cached.source_ptrs[raw.source_index];
        if (!state.loaded) {
            chunk.problems.push_back({.order = order_key,
                                      .is_texture_error = true,
                                      .key = source.texture,
                                      .message = state.load_error,
                                      .problem_message = source.texture + ": " + state.load_error});
            continue;
        }
        const std::string& source_name = cached.source_names[raw.source_index];
        const TileRef ref{.source = source_name,
                          .atlas = raw.atlas,
                          .alternative = raw.alternative,
                          .flip_h = raw.flip_h,
                          .flip_v = raw.flip_v,
                          .transpose = raw.transpose};
        const TileData* data = set.find(ref);
        const int frames = data != nullptr ? static_cast<int>(data->animation_frames.size()) : 1;
        std::string outside;
        for (int each = 0; each < frames && outside.empty(); ++each) {
            const auto [x, y, w, h] = tile_region(source, raw.atlas, each);
            if (x + w > state.width || y + h > state.height) {
                outside = "the tile " + source_name + ":" + std::to_string(raw.atlas.x) + "," +
                          std::to_string(raw.atlas.y) +
                          (frames > 1 ? "'s frame " + std::to_string(each) : "") + " at [" +
                          std::to_string(x) + ", " + std::to_string(y) + ", " + std::to_string(w) +
                          ", " + std::to_string(h) + "] goes outside the " +
                          std::to_string(state.width) + "x" + std::to_string(state.height) +
                          " texture " + source.texture;
            }
        }
        if (!outside.empty()) {
            chunk.problems.push_back({.order = order_key,
                                      .is_texture_error = false,
                                      .key = cached.tile_set,
                                      .message = outside,
                                      .problem_message = std::move(outside)});
            continue;
        }
        note_source_order(raw.source_index, order_key);
        int frame = 0;
        double offset = 0.0;
        if (frames > 1) {
            if (data->animation_mode == TileAnimationMode::RandomStartTimes) {
                chunk.has_random_anim = true;
                offset = tile_animation_offset(cached.entity_id, raw.cell);
            }
            frame = tile_frame(*data, time, offset);
        }
        const auto [rx, ry, rw, rh] = tile_region(source, raw.atlas, frame);
        const TileLook look = tile_look(set, ref);
        const Vec2 center = non_square ? order_center : map_to_local(set, raw.cell);
        const float x0 = center.x + look.position.x;
        const float y0 = center.y + look.position.y;
        const float x1 = x0 + look.size.x;
        const float y1 = y0 + look.size.y;
        const auto width_f = static_cast<float>(state.width);
        const auto height_f = static_cast<float>(state.height);
        float u0 = static_cast<float>(rx) / width_f;
        float v0 = static_cast<float>(ry) / height_f;
        float u1 = static_cast<float>(rx + rw) / width_f;
        float v1 = static_cast<float>(ry + rh) / height_f;
        const bool flip_u = (look.flip_h && !look.transpose) || (look.flip_v && look.transpose);
        const bool flip_v = (look.flip_v && !look.transpose) || (look.flip_h && look.transpose);
        if (flip_u) {
            std::swap(u0, u1);
        }
        if (flip_v) {
            std::swap(v0, v1);
        }
        if (!chunk.has_bounds) {
            chunk.min_x = x0;
            chunk.min_y = y0;
            chunk.max_x = x1;
            chunk.max_y = y1;
            chunk.has_bounds = true;
        } else {
            chunk.min_x = std::min(chunk.min_x, x0);
            chunk.min_y = std::min(chunk.min_y, y0);
            chunk.max_x = std::max(chunk.max_x, x1);
            chunk.max_y = std::max(chunk.max_y, y1);
        }
        std::uint32_t anim_index = UINT32_MAX;
        const auto tile_index = static_cast<std::uint32_t>(chunk.tiles.size());
        if (frames > 1) {
            anim_index = static_cast<std::uint32_t>(chunk.animated.size());
            chunk.animated.push_back({.tile_index = tile_index,
                                      .data = data,
                                      .source = &source,
                                      .atlas = raw.atlas,
                                      .offset = offset,
                                      .width = width_f,
                                      .height = height_f,
                                      .flip_u = flip_u,
                                      .flip_v = flip_v,
                                      .last_frame = frame});
        }
        chunk.tiles.push_back({.center = center,
                               .cell = raw.cell,
                               .x0 = x0,
                               .y0 = y0,
                               .x1 = x1,
                               .y1 = y1,
                               .u0 = u0,
                               .v0 = v0,
                               .u1 = u1,
                               .v1 = v1,
                               .transpose = look.transpose,
                               .modulate = look.modulate,
                               .source_index = raw.source_index,
                               .texture = state.id,
                               .image = state.image,
                               .path = state.path,
                               .anim_index = anim_index});
    }

    if (non_square && chunk.problems.size() > 1) {
        std::ranges::sort(chunk.problems, [](const ChunkProblem& a, const ChunkProblem& b) {
            return a.order < b.order;
        });
    }

    if (!non_square) {
        const int base_y = chunk.coord.y * kTileChunkSize;
        for (std::size_t i = 0; i < chunk.tiles.size(); ++i) {
            const auto ly = static_cast<std::size_t>(chunk.tiles[i].cell.y - base_y);
            if (chunk.row_spans[ly].second == 0) {
                chunk.row_spans[ly].first = static_cast<std::uint32_t>(i);
            }
            chunk.row_spans[ly].second = static_cast<std::uint32_t>(i + 1);
        }
    } else if (chunk.tiles.size() > 1) {
        std::ranges::stable_sort(chunk.tiles, [](const CachedTile& a, const CachedTile& b) {
            return a.center.y != b.center.y ? a.center.y < b.center.y : a.center.x < b.center.x;
        });
        for (std::size_t i = 0; i < chunk.tiles.size(); ++i) {
            if (chunk.tiles[i].anim_index != UINT32_MAX) {
                chunk.animated[chunk.tiles[i].anim_index].tile_index =
                    static_cast<std::uint32_t>(i);
            }
        }
    }
}

namespace {

std::size_t update_chunk_animations(TileChunk& chunk, double time) {
    std::size_t updated = 0;
    for (CachedAnimatedTile& anim : chunk.animated) {
        const int frame = tile_frame(*anim.data, time, anim.offset);
        if (frame == anim.last_frame) {
            continue;
        }
        anim.last_frame = frame;
        const auto [rx, ry, rw, rh] = tile_region(*anim.source, anim.atlas, frame);
        float u0 = static_cast<float>(rx) / anim.width;
        float v0 = static_cast<float>(ry) / anim.height;
        float u1 = static_cast<float>(rx + rw) / anim.width;
        float v1 = static_cast<float>(ry + rh) / anim.height;
        if (anim.flip_u) {
            std::swap(u0, u1);
        }
        if (anim.flip_v) {
            std::swap(v0, v1);
        }
        CachedTile& tile = chunk.tiles[anim.tile_index];
        tile.u0 = u0;
        tile.v0 = v0;
        tile.u1 = u1;
        tile.v1 = v1;
        ++updated;
    }
    return updated;
}

TileFrustum compute_tile_frustum(const world::Transform2D& transform,
                                 const world::Affine2D& canvas_transform, float cos_r, float sin_r,
                                 float cos_k, float sin_k, float cull_w, float cull_h,
                                 bool allow_cull) noexcept {
    if (!allow_cull || !std::isfinite(cull_w) || !std::isfinite(cull_h) || cull_w <= 0.0F ||
        cull_h <= 0.0F) {
        return {};
    }
    const world::Affine2D to_screen = canvas_transform * world::affine(transform);
    const double det = (to_screen.x.x * to_screen.y.y) - (to_screen.x.y * to_screen.y.x);
    if (!std::isfinite(det) || std::abs(det) <= 1e-12) {
        return {};
    }
    const auto m00 = static_cast<float>(canvas_transform.x.x);
    const auto m01 = static_cast<float>(canvas_transform.x.y);
    const auto m10 = static_cast<float>(canvas_transform.y.x);
    const auto m11 = static_cast<float>(canvas_transform.y.y);
    const auto m20 = static_cast<float>(canvas_transform.origin.x);
    const auto m21 = static_cast<float>(canvas_transform.origin.y);
    if (!std::isfinite(m00) || !std::isfinite(m01) || !std::isfinite(m10) || !std::isfinite(m11) ||
        !std::isfinite(m20) || !std::isfinite(m21) || !std::isfinite(transform.position.x) ||
        !std::isfinite(transform.position.y) || !std::isfinite(transform.scale.x) ||
        !std::isfinite(transform.scale.y) || !std::isfinite(cos_r) || !std::isfinite(sin_r) ||
        !std::isfinite(cos_k) || !std::isfinite(sin_k)) {
        return {};
    }
    return {.enabled = true,
            .transform = transform,
            .cos_r = cos_r,
            .sin_r = sin_r,
            .cos_k = cos_k,
            .sin_k = sin_k,
            .m00 = m00,
            .m01 = m01,
            .m10 = m10,
            .m11 = m11,
            .m20 = m20,
            .m21 = m21,
            .cull_w = cull_w,
            .cull_h = cull_h};
}

template <typename Emit>
void for_each_visible_tile(const std::vector<const TileChunk*>& visible_chunks, TileShape shape,
                           Emit&& emit_tile) {
    if (shape == TileShape::Square) {
        std::size_t band = 0;
        while (band < visible_chunks.size()) {
            const int cy = visible_chunks[band]->coord.y;
            std::size_t band_end = band + 1;
            while (band_end < visible_chunks.size() && visible_chunks[band_end]->coord.y == cy) {
                ++band_end;
            }
            for (int ly = 0; ly < kTileChunkSize; ++ly) {
                for (std::size_t b = band; b < band_end; ++b) {
                    const auto [begin, end] =
                        visible_chunks[b]->row_spans[static_cast<std::size_t>(ly)];
                    const auto& chunk_tiles = visible_chunks[b]->tiles;
                    for (std::uint32_t i = begin; i < end; ++i) {
                        emit_tile(chunk_tiles[i]);
                    }
                }
            }
            band = band_end;
        }
        return;
    }
    struct Cursor {
        const TileChunk* chunk = nullptr;
        std::uint32_t index = 0;
    };
    const auto greater = [](const Cursor& a, const Cursor& b) {
        const CachedTile& ta = a.chunk->tiles[a.index];
        const CachedTile& tb = b.chunk->tiles[b.index];
        if (ta.center.y != tb.center.y) {
            return ta.center.y > tb.center.y;
        }
        if (ta.center.x != tb.center.x) {
            return ta.center.x > tb.center.x;
        }
        if (ta.cell.y != tb.cell.y) {
            return ta.cell.y > tb.cell.y;
        }
        return ta.cell.x > tb.cell.x;
    };
    std::vector<Cursor> heap;
    heap.reserve(visible_chunks.size());
    for (const TileChunk* chunk : visible_chunks) {
        if (!chunk->tiles.empty()) {
            heap.push_back({.chunk = chunk, .index = 0});
        }
    }
    std::make_heap(heap.begin(), heap.end(), greater);
    while (!heap.empty()) {
        std::pop_heap(heap.begin(), heap.end(), greater);
        Cursor cur = heap.back();
        emit_tile(cur.chunk->tiles[cur.index]);
        ++cur.index;
        if (cur.index < cur.chunk->tiles.size()) {
            heap.back() = cur;
            std::push_heap(heap.begin(), heap.end(), greater);
        } else {
            heap.pop_back();
        }
    }
}

void emit_tile_vertex_quad(std::vector<render::Vertex2D>& vertices, const CachedTile& tile,
                           const world::Transform2D& transform, float cos_r, float sin_r,
                           float cos_k, float sin_k, const Vec4& tint) {
    const std::array<std::uint8_t, 4> rgba{
        to_byte(tint.x * tile.modulate.x), to_byte(tint.y * tile.modulate.y),
        to_byte(tint.z * tile.modulate.z), to_byte(tint.w * tile.modulate.w)};
    const auto corner = [&](float x, float y, float u, float v) {
        const float sx = x * transform.scale.x;
        const float sy = y * transform.scale.y;
        return render::Vertex2D{.x = to_float(transform.position.x + (sx * cos_r) - (sy * sin_k)),
                                .y = to_float(transform.position.y + (sx * sin_r) + (sy * cos_k)),
                                .u = u,
                                .v = v,
                                .rgba = rgba};
    };
    const auto at = [&](float x, float y, bool right, bool bottom) {
        const bool u_hi = tile.transpose ? bottom : right;
        const bool v_hi = tile.transpose ? right : bottom;
        return corner(x, y, u_hi ? tile.u1 : tile.u0, v_hi ? tile.v1 : tile.v0);
    };
    const render::Vertex2D top_left = at(tile.x0, tile.y0, false, false);
    const render::Vertex2D top_right = at(tile.x1, tile.y0, true, false);
    const render::Vertex2D bottom_left = at(tile.x0, tile.y1, false, true);
    const render::Vertex2D bottom_right = at(tile.x1, tile.y1, true, true);
    vertices.insert(vertices.end(),
                    {top_left, top_right, bottom_left, top_right, bottom_right, bottom_left});
}

}

CanvasRenderer::LayerCells& CanvasRenderer::update_layer_cells(entt::entity entity,
                                                               const world::TileLayer2D& layer,
                                                               const TileSet& set,
                                                               std::uint64_t set_version) {
    auto [it, added] = layer_cells_.try_emplace(entity);
    if (added) {
        it->second = std::make_unique<LayerCells>();
    }
    LayerCells& cached = *it->second;
    cached.seen = true;

    const bool full_rebuild = added || cached.set_version != set_version ||
                              cached.tile_set != layer.tile_set ||
                              !(cached.origin == layer.origin) || cached.legend != layer.legend;
    if (full_rebuild) {
        cached.clear_decoded();
        cached.set_version = set_version;
        cached.tile_set = layer.tile_set;
        cached.origin = layer.origin;
        cached.legend = layer.legend;
        std::vector<json::ValidationError> errors;
        detail::prepare_legend(layer, set, cached.legend_table, errors, true);
        if (!errors.empty()) {
            cached.header_error = errors.front().path + ": " + errors.front().message;
            cached.error = cached.header_error;
            return cached;
        }
        if (layer.origin.x < kMinCell || layer.origin.x > kMaxCell || layer.origin.y < kMinCell ||
            layer.origin.y > kMaxCell) {
            cached.header_error = "/origin: cells are from -32768 to 32767 in each direction";
            cached.error = cached.header_error;
            return cached;
        }
        cached.rows.resize(layer.rows.size());
        for (std::size_t r = 0; r < layer.rows.size(); ++r) {
            RowCache& row = cached.rows[r];
            row.hash = hash_row(layer.rows[r]);
            row.text = layer.rows[r];
            errors.clear();
            detail::decode_row(layer, cached.legend_table, r, &row.cells, errors);
            if (!errors.empty()) {
                row.error = errors.front().path + ": " + errors.front().message;
                row.cells.clear();
                ++cached.error_count;
                if (cached.error.empty()) {
                    cached.error = row.error;
                }
            } else {
                const int y = layer.origin.y + static_cast<int>(r);
                for (const auto& [x, tile] : row.cells) {
                    cached.set_cell(x, y, tile, set);
                }
            }
        }
        return cached;
    }

    if (!cached.header_error.empty()) {
        return cached;
    }

    const std::size_t old_count = cached.rows.size();
    const std::size_t new_count = layer.rows.size();
    for (std::size_t r = new_count; r < old_count; ++r) {
        if (!cached.rows[r].error.empty()) {
            --cached.error_count;
        }
        const int y = layer.origin.y + static_cast<int>(r);
        for (const auto& [x, tile] : cached.rows[r].cells) {
            cached.remove_cell(x, y);
        }
    }
    if (new_count != old_count) {
        cached.rows.resize(new_count);
    }

    bool any_changed = new_count < old_count;
    std::vector<std::pair<int, TileRef>> next_cells;
    std::vector<json::ValidationError> row_errors;
    for (std::size_t r = 0; r < new_count; ++r) {
        RowCache& row = cached.rows[r];
        const std::uint64_t h = hash_row(layer.rows[r]);
        if (r < old_count && row.hash == h && row.text == layer.rows[r]) {
            continue;
        }
        any_changed = true;
        row.hash = h;
        row.text = layer.rows[r];
        next_cells.clear();
        row_errors.clear();
        detail::decode_row(layer, cached.legend_table, r, &next_cells, row_errors);
        if (!row.error.empty()) {
            --cached.error_count;
            row.error.clear();
        }
        if (!row_errors.empty()) {
            row.error = row_errors.front().path + ": " + row_errors.front().message;
            ++cached.error_count;
            next_cells.clear();
        }
        const int y = layer.origin.y + static_cast<int>(r);
        std::size_t oi = 0;
        std::size_t ni = 0;
        while (oi < row.cells.size() && ni < next_cells.size()) {
            if (row.cells[oi].first < next_cells[ni].first) {
                cached.remove_cell(row.cells[oi].first, y);
                ++oi;
            } else if (row.cells[oi].first > next_cells[ni].first) {
                cached.set_cell(next_cells[ni].first, y, next_cells[ni].second, set);
                ++ni;
            } else {
                if (row.cells[oi].second != next_cells[ni].second) {
                    cached.set_cell(next_cells[ni].first, y, next_cells[ni].second, set);
                }
                ++oi;
                ++ni;
            }
        }
        for (; oi < row.cells.size(); ++oi) {
            cached.remove_cell(row.cells[oi].first, y);
        }
        for (; ni < next_cells.size(); ++ni) {
            cached.set_cell(next_cells[ni].first, y, next_cells[ni].second, set);
        }
        row.cells.swap(next_cells);
    }

    if (any_changed) {
        cached.prune_empty_chunks();
        if (cached.error_count == 0) {
            cached.error.clear();
        } else {
            cached.error.clear();
            for (const RowCache& row : cached.rows) {
                if (!row.error.empty()) {
                    cached.error = row.error;
                    break;
                }
            }
        }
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

Result<const CanvasRenderer::Texture*>
CanvasRenderer::texture(const std::string& path, render::Filter filter, bool mipmaps,
                        std::uint8_t max_anisotropy, bool srgb, render::MipMode mip_mode) {
    if (path.starts_with(ui::kTargetPrefix)) {
        const auto found = targets_.find(std::string_view(path).substr(ui::kTargetPrefix.size()));
        if (found == targets_.end()) {
            return make_error(ErrorCode::NotFound, "no render target \"" + path + "\" is set");
        }
        return &found->second;
    }
    const std::uint8_t aniso = render::effective_anisotropy(
        {.filter = filter, .mipmaps = mipmaps, .max_anisotropy = max_anisotropy});
    const render::MipMode key_mode = mipmaps ? mip_mode : render::MipMode::Linear;
    const TextureKey key{.path = path,
                         .filter = filter,
                         .mipmaps = mipmaps,
                         .max_anisotropy = aniso,
                         .srgb = srgb,
                         .mip_mode = key_mode};
    auto it = textures_.find(key);
    if (path.starts_with(video::kTexturePrefix)) {
        const std::string_view entity_id =
            std::string_view(path).substr(video::kTexturePrefix.size());
        const video::Shown shown =
            world_ != nullptr ? video::shown(*world_, entity_id, false) : video::Shown{};
        if (!shown.player || !shown.has_frame()) {
            for (auto drop = textures_.begin(); drop != textures_.end();) {
                if (drop->first.path == path) {
                    if (drop->second.id != render::TextureId::None) {
                        device_->destroy_texture(drop->second.id);
                    }
                    drop = textures_.erase(drop);
                } else {
                    ++drop;
                }
            }
            return make_error(ErrorCode::NotFound,
                              shown.error.empty() ? "no video frame decoded yet" : shown.error);
        }
        const bool can_gpu_yuv =
            shown.yuv != nullptr && device_->backend() != render::Backend::Software &&
            device_->backend() != render::Backend::Null &&
            device_->supports(render::TextureFormat::R8) &&
            (shown.yuv->bits == 8 || device_->supports(render::TextureFormat::R16));
        if (it == textures_.end()) {
            it = textures_.emplace(key, Texture{}).first;
        }
        Texture& entry = it->second;
        entry.path = path;
        if (can_gpu_yuv) {
            const bool wants_direct_rt = !srgb && !mipmaps && aniso <= 1;
            const std::uint32_t desired_levels =
                mipmaps ? render::full_mip_count(shown.yuv->width, shown.yuv->height) : 1U;
            if (entry.id != render::TextureId::None && entry.video_generation == shown.generation &&
                entry.version == shown.version && entry.width == shown.yuv->width &&
                entry.height == shown.yuv->height && entry.format == render::TextureFormat::Rgba8 &&
                entry.mip_levels == desired_levels && entry.srgb == srgb &&
                entry.render_target == wants_direct_rt) {
                return &entry;
            }
            if (entry.id != render::TextureId::None &&
                (entry.width != shown.yuv->width || entry.height != shown.yuv->height ||
                 entry.format != render::TextureFormat::Rgba8 ||
                 entry.mip_levels != desired_levels || entry.srgb != srgb ||
                 entry.render_target != wants_direct_rt)) {
                device_->destroy_texture(entry.id);
                entry.id = render::TextureId::None;
            }
            if (entry.id == render::TextureId::None) {
                const render::TextureDesc desc{.width = shown.yuv->width,
                                               .height = shown.yuv->height,
                                               .filter = filter,
                                               .render_target = wants_direct_rt,
                                               .format = render::TextureFormat::Rgba8,
                                               .mip_levels = desired_levels,
                                               .max_anisotropy = aniso,
                                               .srgb = srgb};
                auto made = device_->create_texture(desc);
                if (!made) {
                    return made.error();
                }
                entry.id = made.value();
            }
            const render::YuvUpload upload = yuv_upload_of(*shown.yuv, filter);
            const Result<void> converted =
                wants_direct_rt ? device_->convert_yuv_to_rgba(upload, entry.id)
                                : device_->convert_yuv_to_sampled(upload, entry.id, key_mode);
            if (!converted) {
                return converted.error();
            }
            entry.builtin = nullptr;
            entry.video_generation = shown.generation;
            entry.video_version = shown.version;
            entry.version = shown.version;
            entry.width = shown.yuv->width;
            entry.height = shown.yuv->height;
            entry.format = render::TextureFormat::Rgba8;
            entry.mip_levels = desired_levels;
            entry.srgb = srgb;
            entry.render_target = wants_direct_rt;
            return &entry;
        }
        const video::Shown rgba =
            world_ != nullptr ? video::shown(*world_, entity_id, true) : video::Shown{};
        if (rgba.image == nullptr) {
            return make_error(ErrorCode::NotFound,
                              rgba.error.empty() ? "no video frame decoded yet" : rgba.error);
        }
        if (entry.video_generation != rgba.generation || entry.width != rgba.image->width ||
            entry.height != rgba.image->height) {
            entry.version = 0;
        }
        entry.builtin = rgba.image;
        entry.video_generation = rgba.generation;
        entry.video_version = rgba.version;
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
            entry.assets_revision = assets_->revision();
        }
        entry.path = path;
        it = textures_.emplace(key, std::move(entry)).first;
    } else if (it->second.builtin == nullptr && it->second.assets_revision != assets_->revision()) {
        auto image = assets_->load<render::Image>(path);
        if (!image) {
            if (path.starts_with(asset::kMadePrefix)) {
                return image.error();
            }
        } else {
            if (image.value().identity() != it->second.image.identity()) {
                it->second.version = 0;
            }
            it->second.image = std::move(image).value();
            it->second.assets_revision = assets_->revision();
        }
    }
    Texture& entry = it->second;
    if (entry.id != render::TextureId::None && entry.version == entry.image_version()) {
        return &entry;
    }
    const render::Image& image = entry.pixels();
    auto prepared = render::prepare_image_texture(image, *device_, filter, mipmaps, max_anisotropy,
                                                  srgb, mip_mode);
    if (!prepared) {
        return prepared.error();
    }
    const render::TextureDesc& desc = prepared.value().desc;
    const std::span<const std::uint8_t> texels = prepared.value().texels();
    if (entry.id != render::TextureId::None &&
        (entry.width != image.width || entry.height != image.height ||
         entry.format != desc.format || entry.mip_levels != desc.mip_levels ||
         entry.srgb != desc.srgb || entry.render_target != desc.render_target)) {
        device_->destroy_texture(entry.id);
        entry.id = render::TextureId::None;
    }
    if (entry.id == render::TextureId::None) {
        auto made = device_->create_texture(desc, texels);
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
    entry.format = desc.format;
    entry.mip_levels = desc.mip_levels;
    entry.srgb = desc.srgb;
    entry.render_target = desc.render_target;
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
            auto made = compile_material_shader(
                material, [&](std::string_view file) -> Result<std::string> {
                    if (file.ends_with(procedural::kTextureSuffix)) {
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

void CanvasRenderer::reconcile_atlas_textures(const text::Fonts* fonts) {
    if (fonts == nullptr) {
        for (const AtlasTexture& entry : pages_) {
            if (entry.id != render::TextureId::None) {
                device_->destroy_texture(entry.id);
            }
        }
        pages_.clear();
        pages_of_ = nullptr;
        return;
    }
    if (pages_of_ != fonts) {
        for (const AtlasTexture& entry : pages_) {
            if (entry.id != render::TextureId::None) {
                device_->destroy_texture(entry.id);
            }
        }
        pages_.clear();
        pages_of_ = fonts;
        return;
    }
    const auto& all_pages = fonts->pages();
    const std::size_t keep_limit = std::min(all_pages.size(), fonts->max_pages());
    while (pages_.size() > keep_limit) {
        if (pages_.back().id != render::TextureId::None) {
            device_->destroy_texture(pages_.back().id);
        }
        pages_.pop_back();
    }
    for (std::size_t i = 0; i < pages_.size(); ++i) {
        AtlasTexture& entry = pages_[i];
        if (entry.id == render::TextureId::None) {
            continue;
        }
        const text::AtlasPage& source = all_pages[i];
        if (source.version == 0 || entry.incarnation != source.incarnation ||
            entry.width != source.width || entry.height != source.height ||
            entry.msdf != source.msdf || entry.color != source.color) {
            device_->destroy_texture(entry.id);
            entry = {};
        }
    }
    while (!pages_.empty() && pages_.back().id == render::TextureId::None) {
        pages_.pop_back();
    }
}

Result<render::TextureId> CanvasRenderer::atlas_page(const text::Fonts& fonts, std::uint32_t page) {
    if (pages_of_ != &fonts) {
        for (const AtlasTexture& entry : pages_) {
            if (entry.id != render::TextureId::None) {
                device_->destroy_texture(entry.id);
            }
        }
        pages_.clear();
        pages_of_ = &fonts;
    }
    const auto& all_pages = fonts.pages();
    while (pages_.size() > all_pages.size()) {
        if (pages_.back().id != render::TextureId::None) {
            device_->destroy_texture(pages_.back().id);
        }
        pages_.pop_back();
    }
    const text::AtlasPage& source = all_pages.at(page);
    if (pages_.size() <= page) {
        pages_.resize(static_cast<std::size_t>(page) + 1);
    }
    AtlasTexture& entry = pages_[page];
    if (entry.id != render::TextureId::None &&
        (entry.incarnation != source.incarnation || entry.width != source.width ||
         entry.height != source.height || entry.msdf != source.msdf ||
         entry.color != source.color)) {
        device_->destroy_texture(entry.id);
        entry = {};
    }
    if (entry.id == render::TextureId::None) {
        const render::TextureFormat format = (source.msdf || source.color)
                                                 ? render::TextureFormat::Rgba8
                                                 : render::TextureFormat::R8;
        auto created = device_->create_texture({.width = source.width,
                                                .height = source.height,
                                                .filter = render::Filter::Linear,
                                                .render_target = false,
                                                .format = format},
                                               source.pixels);
        if (!created) {
            return created.error();
        }
        entry = {.id = created.value(),
                 .version = source.version,
                 .epoch = source.epoch,
                 .incarnation = source.incarnation,
                 .width = source.width,
                 .height = source.height,
                 .msdf = source.msdf,
                 .color = source.color};
    } else if (entry.version != source.version) {
        const std::vector<text::DirtyRect> regions = source.dirty_regions_since(entry.version);
        const std::size_t bpp = source.bytes_per_texel();
        const std::size_t row_stride = static_cast<std::size_t>(source.width) * bpp;
        std::vector<std::uint8_t> packed;
        for (const text::DirtyRect& rect : regions) {
            if (rect.x == 0 && rect.y == 0 && rect.width == source.width &&
                rect.height == source.height) {
                if (auto updated = device_->update_texture(entry.id, source.pixels); !updated) {
                    return updated.error();
                }
                continue;
            }
            std::span<const std::uint8_t> upload;
            if (rect.width == source.width) {
                const std::size_t offset = static_cast<std::size_t>(rect.y) * row_stride;
                const std::size_t count = static_cast<std::size_t>(rect.height) * row_stride;
                upload = std::span<const std::uint8_t>(source.pixels.data() + offset, count);
            } else {
                const std::size_t copy_bytes = static_cast<std::size_t>(rect.width) * bpp;
                packed.resize(copy_bytes * rect.height);
                for (std::uint32_t row = 0; row < rect.height; ++row) {
                    const std::size_t src_off =
                        ((static_cast<std::size_t>(rect.y + row) * source.width) + rect.x) * bpp;
                    std::copy_n(source.pixels.data() + src_off, copy_bytes,
                                packed.data() + (static_cast<std::size_t>(row) * copy_bytes));
                }
                upload = packed;
            }
            if (auto updated = device_->update_texture_region(entry.id, rect.x, rect.y, rect.width,
                                                              rect.height, upload);
                !updated) {
                return updated.error();
            }
        }
        entry.version = source.version;
    }
    return entry.id;
}

struct CanvasRenderer::Submission {
    const CanvasOptions& options;
    const render::Lighting& lighting;
    render::Scaling scaling;
    const std::vector<Item>& items;
    const std::vector<render::Vertex2D>& vertices;
    const CollisionShapes& shapes;
    std::optional<render::Mat4> camera;
    std::size_t world_canvas = 0;
    std::size_t canvases = 0;
    const ui::DrawList& controls;
    const ui::DrawList& overlay;
    const std::vector<std::optional<render::TextureId>>& control_textures;
    const std::vector<std::optional<render::TextureId>>& overlay_textures;
    const std::vector<std::optional<render::Mat4>>& control_matrices;
    std::span<const ParticleJob> particle_jobs;
    std::span<const ReflectionPass> reflections;
    text::Fonts& fonts;
    const std::optional<scene3d::Frame3D>& scene;
    std::size_t sprites = 0;
    std::size_t tiles = 0;
    std::size_t particles = 0;
    std::size_t shadows = 0;
    std::optional<render::FrameGeneratorChoice> generate;
    std::span<const render::Vertex2D> distortion;
    std::size_t distortions = 0;
};

namespace {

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
    scene3d.set_cluster_culling(options.cull_clusters && !traced);
    scene3d.set_sync_cluster_streaming(options.sync_cluster_streaming);
    scene3d.set_cluster_streaming(settings.cluster_streaming);
    scene3d.set_ggx_samples(settings.ggx_samples);
    scene3d.set_max_anisotropy(settings.max_anisotropy);
    scene3d.set_probe_update_speed(settings.probe_update_speed);
    return generate ? std::optional(choice) : std::nullopt;
}

}

struct CanvasRenderer::DrawState {
    const world::World& world;
    const CanvasOptions& options;
    const world::Tree2D& tree;
    const world::Canvases& canvases;
    std::vector<Item>& items;
    std::vector<render::Vertex2D>& vertices;
    std::vector<ReflectionPass>& reflections;
    std::function<void(entt::entity, std::string, std::string)> problem;
    std::function<render::Shading(render::LightMode, int, int, std::size_t)> shading_for;
    std::function<void(entt::entity, std::size_t)> repeat;
    std::function<world::Transform2D(entt::entity)> transform_of;
};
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
            image = texture.value()->image_ptr();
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
            image = texture.value()->image_ptr();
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
        ensure_disc_image(*assets_);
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
        const auto byte_color = [&](Vec4 color) { return tinted_bytes(color, tint); };
        const bool surface = !recipe.gas && recipe.surface;
        if (surface) {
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
                         .image = texture.value()->image_ptr(),
                         .path = texture.value()->path,
                         .drawn = drawn,
                         .particles = render::ParticlesId::None,
                         .look = {}});
    }
}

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
        ensure_disc_image(*assets_);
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
            colors[i] = tinted_bytes(color, tint);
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
                         .image = texture.value()->image_ptr(),
                         .path = texture.value()->path,
                         .drawn = drawn,
                         .particles = render::ParticlesId::None,
                         .look = {}});
    }
}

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
        ensure_disc_image(*assets_);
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
        const auto byte_color = [&](Vec4 color) { return tinted_bytes(color, tint); };
        const float left = to_float(body.place.origin.x) - body.half.x;
        const float rest = to_float(body.place.origin.y);
        const float bottom = rest + body.half.y;
        const int columns =
            std::clamp(static_cast<int>(std::ceil(body.half.x * 2.0F / recipe.spacing)), 1, 512);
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
                         .image = texture.value()->image_ptr(),
                         .path = texture.value()->path,
                         .drawn = (vertices.size() - first) / 3,
                         .particles = render::ParticlesId::None,
                         .look = {}});
    }
}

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
            image = texture.value()->image_ptr();
            path = texture.value()->path;
            texture_size = {static_cast<real_t>(std::max(texture.value()->width, 1U)),
                            static_cast<real_t>(std::max(texture.value()->height, 1U))};
        }
        const world::Affine2D place = tree.global_affine(entity);
        const int z = z_index(polygon.sort_order, polygon.sort_order_relative, from_parents);
        render::Material material;
        material.shading =
            state.shading_for(render::LightMode::Normal, polygon.light_layers, z, canvas);
        const Vec4 tint{
            polygon.tint.x * from_parents.modulate.x, polygon.tint.y * from_parents.modulate.y,
            polygon.tint.z * from_parents.modulate.z, polygon.tint.w * from_parents.modulate.w};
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
                             .image = texture.value()->image_ptr(),
                             .path = texture.value()->path,
                             .drawn = count,
                             .particles = render::ParticlesId::None,
                             .look = {}});
        }
    }
}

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
        if (!reflection.visible || !from_parents.visible || !canvas_list[canvas].visible) {
            continue;
        }
        const std::optional<ReflectionBounds> bounds = projected_reflection_bounds(
            reflection, state.transform_of(entity), canvas_list[canvas].transform);
        if (!bounds) {
            continue;
        }
        const int z = z_index(reflection.sort_order, reflection.sort_order_relative, from_parents);
        const Vec2 top_left = bounds->top_left;
        const Vec2 across = bounds->across;
        const Vec2 down = bounds->down;
        const float left = bounds->left;
        const float top = bounds->top;
        const float width = bounds->width;
        const float height = bounds->height;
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
             .target_width = target.size[0],
             .target_height = target.size[1],
             .view_width = width,
             .view_height = height,
             .view = render::multiply(render::pixel_projection(width, height), mirror)});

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

bool moves_world(const world::CameraView& view, const CanvasOptions& options) {
    return view.camera != entt::null || options.view2d.has_value();
}

std::optional<render::Fsr2Scaling> prepare_fsr2_scaling(const Settings& canvas_settings,
                                                        const render::RenderDevice& device,
                                                        bool traced) {
    if (traced) {
        return std::nullopt;
    }
    const render::Scaling& scaling = canvas_settings.scaling;
    if (!render::uses_fsr2(scaling, canvas_settings.rendering_method, device)) {
        return std::nullopt;
    }
    const std::string_view mode = render::scaling_mode_on(scaling, device);
    return render::Fsr2Scaling{.scale = scaling.scale,
                               .sharpness = scaling.fsr_sharpness,
                               .fsr3 = mode == render::kFsr3,
                               .metalfx = mode == render::kMetalFxTemporal,
                               .upscaler = render::temporal_upscaler_on(
                                   scaling, canvas_settings.rendering_method, device)};
}

UiScissorConfig compute_ui_scissor_config(const CanvasOptions& options,
                                          const render::Scaling& scaling,
                                          const render::RenderDevice& device, bool has_distortion,
                                          bool has_generate,
                                          const std::vector<std::optional<render::Mat4>>& mats) {
    const auto target_px = options.target != render::TextureId::None
                               ? device.texture_size(options.target)
                               : std::pair<std::uint32_t, std::uint32_t>{0, 0};
    const ProjectionExtent ui_extent = resolve_projection_extent(options, target_px);
    const bool ui_upscaled = !render::choose_upscaler(scaling, device).empty() &&
                             ui_extent.output_width > 0 && ui_extent.output_height > 0;
    const bool ui_intermediate = ui_upscaled || has_distortion || has_generate;
    std::uint32_t ui_intermediate_w = 0;
    std::uint32_t ui_intermediate_h = 0;
    if (ui_upscaled) {
        ui_intermediate_w = render::render_size(ui_extent.output_width, scaling.scale);
        ui_intermediate_h = render::render_size(ui_extent.output_height, scaling.scale);
    } else if (has_distortion || has_generate) {
        ui_intermediate_w = ui_extent.output_width;
        ui_intermediate_h = ui_extent.output_height;
    }
    return resolve_ui_scissor_config(options, target_px, ui_extent, ui_intermediate,
                                     ui_intermediate_w, ui_intermediate_h, mats);
}

}

void CanvasRenderer::prune_orphaned_video_textures(const world::World& world, bool world_changed) {
    for (auto drop = textures_.begin(); drop != textures_.end();) {
        if (drop->first.path.starts_with(video::kTexturePrefix)) {
            const std::string_view entity_id =
                std::string_view(drop->first.path).substr(video::kTexturePrefix.size());
            const video::Shown shown =
                world_changed ? video::Shown{} : video::shown(world, entity_id, false);
            if (!shown.player || !shown.has_frame()) {
                if (drop->second.id != render::TextureId::None) {
                    device_->destroy_texture(drop->second.id);
                }
                drop = textures_.erase(drop);
                continue;
            }
        }
        ++drop;
    }
}

Result<void> CanvasRenderer::draw(const world::World& world, const CanvasOptions& options) {
    SLASH_PROFILE_ZONE("CanvasRenderer::draw");
    const bool world_changed = world_ != &world;
    world_ = &world;
    prune_orphaned_video_textures(world, world_changed);
    std::vector<ParticleJob> particle_jobs;
    std::vector<Item> items;
    std::vector<render::Vertex2D> vertices;
    std::size_t sprites = 0;
    std::size_t tiles = 0;
    std::size_t particles = 0;
    const auto& ecs = world.ecs();
    const world::Tree2D tree(world);
    const NodeWind wind(world, tree);
    const bool parallaxes = !ecs.view<const world::Parallax2D>().empty();
    std::unordered_map<entt::entity, entt::entity> sources;
    const auto repeat_source = [&](entt::entity entity) -> entt::entity {
        if (!parallaxes) {
            return entt::null;
        }
        const auto [found, added] = sources.try_emplace(entity, entt::null);
        if (added) {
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
    const auto problem = [&](entt::entity entity, std::string path, std::string message) {
        if (contents != nullptr) {
            contents->problems.push_back(
                {.entity = entity, .path = std::move(path), .message = std::move(message)});
        }
    };
    const Vec2 viewport = options.width > 0.0F && options.height > 0.0F
                              ? Vec2{options.width, options.height}
                              : ui::settings(world).viewport;
    const bool traced =
        options.path_trace.has_value() && !scene3d_.pipeline_pass_disabled(world, "ray_tracing");
    const std::optional<render::Fsr2Scaling> fsr2 =
        prepare_fsr2_scaling(settings(world), *device_, traced);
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
        traced ? render::RayTracing3D{} : settings(world).ray_tracing, traced,
        settings(world).mesh_blend);
    if (scene) {
        apply_settings(scene->scene, settings(world));
        scene3d::apply_pipeline_passes(scene->pipeline_passes, scene->scene);
        if (!scene3d::pipeline_pass_off(scene->pipeline_passes, "ray_tracing")) {
            scene->scene.path_trace = options.path_trace;
        }
        scene->scene.mesh_blend.frame = static_cast<std::uint32_t>(
            static_cast<std::uint64_t>(std::max(options.time, 0.0) * 60.0) & 0xFFFFFFFFU);
    }
    const bool scaling_off = scene && scene3d::pipeline_pass_off(scene->pipeline_passes, "scaling");
    const render::Scaling effective_scaling =
        scaling_off ? render::Scaling{} : settings(world).scaling;
    const std::optional<render::FrameGeneratorChoice> effective_generate =
        scaling_off ? std::nullopt : generate;
    for (const scene3d::Problem& unseen : scene3d_.problems()) {
        problem(unseen.entity, unseen.path, unseen.message);
        warn_once(entity_name(world, unseen.entity), unseen.message, "id", "a 3D node can't draw");
    }
    const world::CameraView view = seen_through(world, tree, viewport, options, previous_view_);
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
    const auto shading_for = [&](render::LightMode mode, int light_mask, int z_index,
                                 std::size_t canvas) {
        render::Shading shading;
        if (const CanvasLighting& lit = canvas_lighting_.at(canvas); lit.lit) {
            shading.mode = mode;
            if (mode != render::LightMode::Unshaded) {
                shading.light_mask = static_cast<std::uint32_t>(std::max(light_mask, 0));
                shading.z_index = z_index;
                shading.layer = lit.layer;
                shading.ambient = lit.ambient;
                shading.to_lights = lit.to_lights;
            }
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
                         .image = texture.value()->image_ptr(),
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
            image = texture.value()->image_ptr();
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
    std::set<entt::entity> unprocessed;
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
            image = texture.value()->image_ptr();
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
            const double behind = (1.0 - std::clamp(options.interpolation, 0.0, 1.0)) *
                                  tick_seconds * std::max(emitter.speed_scale, 0.0F);
            look.remainder = kept->remainder - static_cast<float>(behind);
        }
        world::Affine2D placed;
        if (emitter.local_space && ecs.all_of<world::Transform2D>(entity)) {
            placed = world::affine(transform_of(entity, world::Transform2D{}));
        }
        std::size_t live = 0;
        if (contents != nullptr) {
            live = in_chain ? live_count(cached.cpu, kept->trail) : mirror(cached, *kept, *process);
        }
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

    TileMapStats tile_map_stats;
    const auto tile_target_px = options.target != render::TextureId::None
                                    ? device_->texture_size(options.target)
                                    : std::pair<std::uint32_t, std::uint32_t>{0, 0};
    const ProjectionExtent tile_extent = resolve_projection_extent(options, tile_target_px);
    const std::vector<EligibleReflection> eligible_reflections =
        contents == nullptr ? collect_eligible_reflections(world, tree, canvases, transform_of)
                            : std::vector<EligibleReflection>{};
    for (auto& [entity, cached] : layer_cells_) {
        cached->seen = false;
    }
    for (const auto [entity, layer] : ecs.view<const world::TileLayer2D>().each()) {
        const Inherited from_parents = inherited(world, tree, entity);
        const std::size_t canvas = canvases.of(entity);
        if (!layer.visible || !from_parents.visible || layer.tile_set.empty() ||
            layer.rows.empty() || !canvas_list[canvas].visible) {
            continue;
        }
        const int z = z_index(layer.sort_order, layer.sort_order_relative, from_parents);
        const std::uint64_t layer_order = tree.draw_key(entity);
        constexpr std::string_view kEvent = "a tile map layer can't draw";
        auto set = tile_set(layer.tile_set);
        if (!set) {
            warn_once(layer.tile_set, set.error().message, "tile_set", kEvent);
            problem(entity, "/components/TileLayer2D/tile_set", set.error().message);
            continue;
        }
        LayerCells& cached = update_layer_cells(entity, layer, *set.value(),
                                                tile_sets_.at(layer.tile_set).version());
        if (!cached.error.empty()) {
            warn_once(entity_name(world, entity), "TileLayer2D" + cached.error, "id", kEvent);
            const std::size_t split = cached.error.find(": ");
            problem(entity,
                    "/components/TileLayer2D" +
                        (split == std::string::npos ? "" : cached.error.substr(0, split)),
                    split == std::string::npos ? cached.error : cached.error.substr(split + 2));
            continue;
        }
        cached.mark_dirty_for_id(world.id_of(entity));
        const render::Filter filter = resolve_filter(layer.filter, options.texture_filter);
        cached.mark_dirty_for_filter(filter);
        std::vector<std::uint8_t> changed_sources(cached.source_ptrs.size(), 0);
        bool any_source_changed = false;
        for (std::size_t s = 0; s < cached.source_ptrs.size(); ++s) {
            if (cached.source_counts[s] == 0) {
                continue;
            }
            const AtlasSource& source = *cached.source_ptrs[s];
            auto tex = this->texture(source.texture, filter);
            SourceState next;
            next.resolved = true;
            if (!tex) {
                next.loaded = false;
                next.load_error = tex.error().message;
            } else {
                next.loaded = true;
                next.id = tex.value()->id;
                next.version = tex.value()->image_version();
                next.image = tex.value()->image_ptr();
                next.path = tex.value()->path;
                next.width = static_cast<int>(tex.value()->width);
                next.height = static_cast<int>(tex.value()->height);
            }
            if (next != cached.source_states[s]) {
                cached.source_states[s] = std::move(next);
                changed_sources[s] = 1;
                any_source_changed = true;
            }
        }
        if (any_source_changed) {
            cached.mark_dirty_for_sources(changed_sources);
        }
        tile_map_stats.chunks_rebuilt += cached.rebuild_dirty_chunks(*set.value(), options.time);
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
        const bool has_eligible_reflection =
            has_eligible_reflection_for(eligible_reflections, canvas, z, layer_order);
        const TileFrustum frustum = compute_tile_frustum(
            transform, canvas_list[canvas].transform, cos_r, sin_r, cos_k, sin_k,
            tile_extent.cull_width, tile_extent.cull_height,
            contents == nullptr && repeat_source(entity) == entt::null && !has_eligible_reflection);
        std::vector<const TileChunk*> visible_chunks;
        bool any_problems = false;
        cached.collect_visible_chunks(frustum, options.time, visible_chunks, any_problems,
                                      tile_map_stats);
        const Vec4 tint{
            layer.tint.x * from_parents.modulate.x, layer.tint.y * from_parents.modulate.y,
            layer.tint.z * from_parents.modulate.z, layer.tint.w * from_parents.modulate.w};
        const int layer_light_layers = layer.light_layers;
        std::vector<std::optional<render::Material>> source_materials(cached.source_ptrs.size());
        const auto material_of = [&](std::uint32_t src_idx) -> const render::Material& {
            std::optional<render::Material>& slot_mat = source_materials[src_idx];
            if (slot_mat) {
                return *slot_mat;
            }
            const AtlasSource& source = *cached.source_ptrs[src_idx];
            render::Material made;
            render::Shading& shading = made.shading;
            shading = shading_for(render::LightMode::Normal, layer_light_layers, z, canvas);
            if (shading.mode != render::LightMode::Unshaded) {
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
            }
            slot_mat = std::move(made);
            return *slot_mat;
        };
        const bool lit_canvas = canvas_lighting_.at(canvas).lit;
        if (any_problems || lit_canvas) {
            cached.replay_diagnostics(
                lit_canvas, [&](std::uint32_t src_idx) { (void)material_of(src_idx); },
                [&](const ChunkProblem& p) {
                    warn_once(p.key, p.message, p.is_texture_error ? "texture" : "tile_set",
                              kEvent);
                    problem(entity, "/components/TileLayer2D/tile_set", p.problem_message);
                });
        }
        constexpr std::size_t kNoRun = SIZE_MAX;
        std::size_t run = kNoRun;
        std::uint32_t part = 0;
        const std::size_t first_run = items.size();
        for_each_visible_tile(visible_chunks, set.value()->shape, [&](const CachedTile& tile) {
            const render::Material& material = material_of(tile.source_index);
            if (run == kNoRun || items[run].texture != tile.texture ||
                items[run].material != material) {
                items.push_back({.canvas = canvas,
                                 .z_index = z,
                                 .order = layer_order,
                                 .part = part++,
                                 .texture = tile.texture,
                                 .first = vertices.size(),
                                 .count = 0,
                                 .material = material,
                                 .entity = entity,
                                 .kind = FrameItem::Kind::Tiles,
                                 .image = tile.image,
                                 .path = tile.path,
                                 .drawn = 0,
                                 .particles = render::ParticlesId::None,
                                 .look = {}});
                run = items.size() - 1;
            }
            emit_tile_vertex_quad(vertices, tile, transform, cos_r, sin_r, cos_k, sin_k, tint);
            items[run].count += 6;
            ++items[run].drawn;
            ++tiles;
        });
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
    tile_map_stats_ = tile_map_stats;
    std::erase_if(layer_cells_, [](const auto& entry) { return !entry.second->seen; });

    gather_reflections(state);

    std::ranges::stable_sort(items, [](const Item& a, const Item& b) {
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
    const bool need_submit =
        options.target != render::TextureId::None || device_->backend() != render::Backend::Null;
    const Vec2f distortion_view_size{
        options.width > 0.0F ? options.width : static_cast<float>(options.pixel_width),
        options.height > 0.0F ? options.height : static_cast<float>(options.pixel_height)};
    const std::vector<Distortion> bending =
        need_submit ? distortions(world, distortion_view_size, !options.view3d)
                    : std::vector<Distortion>{};
    const std::vector<render::Vertex2D> bent =
        need_submit ? distortion_mesh(bending, distortion_view_size, options.time)
                    : std::vector<render::Vertex2D>{};
    const bool has_distortion =
        !bent.empty() && tile_extent.output_width > 0 && tile_extent.output_height > 0;
    const bool has_generate =
        effective_generate && tile_extent.output_width > 0 && tile_extent.output_height > 0;
    if (contents == nullptr) {
        if (const auto scale =
                coalesce_screen_scale(options, tile_target_px, tile_extent, effective_scaling,
                                      *device_, items, reflections, has_distortion, has_generate);
            scale) {
            coalesce_items(items, vertices, reflections, scale->first, scale->second);
        }
    }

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

    text::Fonts* fonts = ui::fonts(world);
    if (fonts == nullptr) {
        if (fonts_ == nullptr) {
            text::add_asset_types(*assets_);
            fonts_ = std::make_unique<text::Fonts>(*assets_);
        }
        fonts = fonts_.get();
    }
    Result<void> result;
    {
        const text::Fonts::FramePin pin = fonts->pin_frame();
        const std::shared_ptr<const ui::Layout> layout_ptr =
            ui::cached_layout(world, *fonts, viewport);
        const ui::Layout& layout = *layout_ptr;
        std::vector<std::optional<render::Mat4>> control_matrices(canvas_list.size() + 1);
        if (options.interpolation < 1.0 && layout.canvases.size() == canvas_list.size()) {
            for (std::size_t c = 0; c < canvas_list.size(); ++c) {
                if (c != world_canvas && canvas_list[c].transform != layout.canvases[c].transform) {
                    control_matrices[c] =
                        matrix(canvas_list[c].transform * layout.canvases[c].transform.inverse());
                }
            }
        }
        const UiScissorConfig scissor_cfg = compute_ui_scissor_config(
            options, effective_scaling, *device_, has_distortion, has_generate, control_matrices);
        const bool hw_scissor =
            scissor_cfg.target_known &&
            ui_hw_scissor_allowed(contents, layout.canvases, control_matrices) &&
            layout_scissors_safe(layout, control_matrices, scissor_cfg.width, scissor_cfg.height,
                                 scissor_cfg.view_width, scissor_cfg.view_height);
        const ui::DrawList controls =
            ui::draw_calls(layout, world, *fonts, !hw_scissor, scissor_cfg.pad);
        ui::DrawList overlay;
        if (options.overlay != nullptr) {
            const std::shared_ptr<const ui::Layout> overlay_layout =
                ui::cached_layout(*options.overlay, *fonts, viewport);
            const std::vector<std::optional<render::Mat4>> no_mats;
            const bool overlay_hw_scissor =
                scissor_cfg.target_known && contents == nullptr &&
                canvases_axis_aligned(overlay_layout->canvases) &&
                layout_scissors_safe(*overlay_layout, no_mats, scissor_cfg.width,
                                     scissor_cfg.height, scissor_cfg.view_width,
                                     scissor_cfg.view_height);
            overlay = ui::draw_calls(*overlay_layout, *options.overlay, *fonts, !overlay_hw_scissor,
                                     scissor_cfg.base_pad);
        }
        const std::vector<std::optional<render::TextureId>> control_textures =
            list_textures(controls, options.texture_filter);
        const std::vector<std::optional<render::TextureId>> overlay_textures =
            list_textures(overlay, options.texture_filter);

        if (contents != nullptr) {
            std::unordered_map<std::uint64_t, std::size_t> snapshot_index;
            const auto add = [&](FrameItem::Kind kind, entt::entity entity,
                                 std::size_t canvas) -> FrameItem& {
                return find_or_add_item(*contents, kind, entity, canvas);
            };
            std::size_t order = 0;
            std::unordered_map<entt::entity, std::size_t> control_items;
            std::unordered_map<entt::entity, std::size_t> popup_items;
            std::unordered_map<entt::entity, std::size_t> tooltip_items;
            const auto control_item = [&](entt::entity entity, bool popup, bool tooltip,
                                          std::size_t canvas) -> FrameItem& {
                return find_or_add_control_item(*contents, control_items, popup_items,
                                                tooltip_items, entity, popup, tooltip, canvas);
            };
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
                    piece.pixels = atlas_piece_pixels(page, *contents, snapshot_index);
                    piece.width = page.width;
                    piece.height = page.height;
                    piece.coverage = !page.msdf && !page.color;
                } else if (call.source == ui::DrawCall::Source::Texture) {
                    auto made =
                        texture(call.texture, resolve_filter(call.filter, options.texture_filter));
                    if (!made) {
                        return std::nullopt;
                    }
                    const render::Image* image = made.value()->image_ptr();
                    if (image != nullptr) {
                        piece.pixels = image->pixels.empty() ? nullptr : image->pixels.data();
                        piece.width = image->width;
                        piece.height = image->height;
                    } else {
                        piece.pixels = nullptr;
                        piece.width = made.value()->width;
                        piece.height = made.value()->height;
                    }
                    if (made.value()->builtin == nullptr && made.value()->video_version == 0) {
                        piece.texture = made.value()->path;
                    }
                }
                return piece;
            };
            std::size_t next_item = 0;
            std::size_t next_span = 0;
            for (std::size_t c = 0; c <= canvas_list.size(); ++c) {
                for (; next_item < items.size() && items[next_item].canvas == c; ++next_item) {
                    const Item& item = items[next_item];
                    FrameItem& out = add(item.kind, item.entity, c);
                    out.count += item.drawn;
                    const auto from = vertices.begin() + static_cast<std::ptrdiff_t>(item.first);
                    FramePiece& piece = out.pieces.emplace_back(FramePiece{
                        .pixels = (item.image != nullptr && !item.image->pixels.empty())
                                      ? item.image->pixels.data()
                                      : nullptr,
                        .width = item.image != nullptr ? item.image->width : 0,
                        .height = item.image != nullptr ? item.image->height : 0,
                        .field = {},
                        .vertices = {from, from + static_cast<std::ptrdiff_t>(item.count)},
                        .order = order++,
                        .texture = item.path});
                    if (matrices[c]) {
                        for (render::Vertex2D& vertex : piece.vertices) {
                            const Vec2 placed =
                                canvas_list[c].transform.apply({vertex.x, vertex.y});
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
                    const auto from =
                        call.vertices.begin() + static_cast<std::ptrdiff_t>(span.first);
                    if (auto piece = control_piece(call, from,
                                                   from + static_cast<std::ptrdiff_t>(span.count));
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
            contents->layout = layout;
            contents->camera = view;
            contents->canvases = canvas_list;
        }

        const auto shadows = static_cast<std::size_t>(std::ranges::count_if(
            lights.lights, [](const render::Light& l) { return l.shadow_row >= 0; }));
        if (!need_submit) {
            if (auto ran = run_particle_jobs(particle_jobs); !ran) {
                result = ran.error();
            } else {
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
            }
        } else {
            result = submit({.options = options,
                             .lighting = lights,
                             .scaling = effective_scaling,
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
                             .generate = effective_generate,
                             .distortion = bent,
                             .distortions = bending.size()});
        }
    }
    reconcile_atlas_textures(fonts);
    return result;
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
    const auto target_px = options.target != render::TextureId::None
                               ? device_->texture_size(options.target)
                               : std::pair<std::uint32_t, std::uint32_t>{0, 0};
    const ProjectionExtent extent = resolve_projection_extent(options, target_px);
    const std::uint32_t output_width = extent.output_width;
    const std::uint32_t output_height = extent.output_height;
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
    const bool has_logical_view = extent.has_logical_view;
    const float view_width = extent.view_width;
    const float view_height = extent.view_height;

    render::Frame frame;
    frame.target = options.target;
    frame.clear = options.clear;
    frame.lighting = lights;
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
    bool scene_drawn = false;
    const auto draw_scene = [&]() -> Result<void> {
        if (!submission.scene) {
            return {};
        }
        if (auto drawn = scene3d_.draw(); !drawn) {
            return drawn;
        }
        scene_drawn = true;
        return {};
    };
    if (has_logical_view) {
        frame.view = render::pixel_projection(options.width, options.height);
    }
    const auto draw_control = [&](const ui::DrawCall& call,
                                  const std::optional<render::TextureId>& made,
                                  const std::optional<render::Mat4>& transform,
                                  std::uint32_t target_w, std::uint32_t target_h) -> Result<void> {
        if (!made) {
            return {};
        }
        render::TextureId texture = *made;
        render::Material material;
        material.field = call.field;
        material.transform = transform;
        if (call.clip) {
            float x0 = call.clip->x;
            float y0 = call.clip->y;
            float x1 = call.clip->z;
            float y1 = call.clip->w;
            if (transform) {
                const render::Mat4& m = *transform;
                const float ax = (m[0] * x0) + m[12];
                const float ay = (m[5] * y0) + m[13];
                const float bx = (m[0] * x1) + m[12];
                const float by = (m[5] * y1) + m[13];
                x0 = std::min(ax, bx);
                x1 = std::max(ax, bx);
                y0 = std::min(ay, by);
                y1 = std::max(ay, by);
            }
            const auto pixel_edge = [](float logical, std::uint32_t target,
                                       float view) -> std::int32_t {
                const double scaled = (static_cast<double>(logical) * static_cast<double>(target)) /
                                      static_cast<double>(view);
                const double shifted = std::ceil(scaled - 0.5);
                if (!(shifted > 0.0)) {
                    return 0;
                }
                if (shifted >= static_cast<double>(target)) {
                    return static_cast<std::int32_t>(target);
                }
                return static_cast<std::int32_t>(shifted);
            };
            const float proj_w = has_logical_view ? view_width : static_cast<float>(target_w);
            const float proj_h = has_logical_view ? view_height : static_cast<float>(target_h);
            const std::int32_t cx0 = proj_w > 0.0F ? pixel_edge(x0, target_w, proj_w) : 0;
            const std::int32_t cy0 = proj_h > 0.0F ? pixel_edge(y0, target_h, proj_h) : 0;
            const std::int32_t cx1 = proj_w > 0.0F ? pixel_edge(x1, target_w, proj_w) : 0;
            const std::int32_t cy1 = proj_h > 0.0F ? pixel_edge(y1, target_h, proj_h) : 0;
            if (cx1 <= cx0 || cy1 <= cy0) {
                return {};
            }
            material.scissor = std::array<std::int32_t, 4>{cx0, cy0, cx1 - cx0, cy1 - cy0};
        }
        if (call.source == ui::DrawCall::Source::Atlas) {
            const text::AtlasPage& source = submission.fonts.pages().at(call.page);
            if (call.incarnation != 0 && source.incarnation != call.incarnation) {
                return make_error(ErrorCode::Conflict, "atlas page changed during frame");
            }
            auto page = atlas_page(submission.fonts, call.page);
            if (!page) {
                return page.error();
            }
            texture = page.value();
            material.coverage = !source.msdf && !source.color && call.field.pixel_range == 0.0F;
        }
        return device_->draw(texture, call.vertices, material);
    };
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
    const auto draw_controls = [&](std::size_t c, std::uint32_t target_w,
                                   std::uint32_t target_h) -> Result<void> {
        for (; next_call < controls.calls.size() && controls.calls[next_call].canvas <= c;
             ++next_call) {
            if (auto drawn =
                    draw_control(controls.calls[next_call], submission.control_textures[next_call],
                                 submission.control_matrices[c], target_w, target_h);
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
    const auto not_begun = [&](const Error& error) -> Result<void> {
        for (auto& [entity, cached] : gpu_systems_) {
            cached.serial = 0;
        }
        return error;
    };

    const auto draw_world = [&](render::Frame world_frame, std::uint32_t target_w,
                                std::uint32_t target_h) -> Result<void> {
        with_scene(world_frame);
        auto began = device_->begin_frame(world_frame);
        if (!began) {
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
            if (auto drawn = draw_controls(c, target_w, target_h); !drawn) {
                return end_after(drawn.error());
            }
        }
        auto ended = device_->end_frame();
        if (ended && scene_drawn) {
            scene_drawn = false;
            if (began.value()) {
                scene3d_.after_frame();
            }
        }
        return ended;
    };
    const std::array<render::Vertex2D, 6> screen{
        render::Vertex2D{.x = 0.0F, .y = 0.0F, .u = 0.0F, .v = 0.0F},
        render::Vertex2D{.x = view_width, .y = 0.0F, .u = 1.0F, .v = 0.0F},
        render::Vertex2D{.x = view_width, .y = view_height, .u = 1.0F, .v = 1.0F},
        render::Vertex2D{.x = 0.0F, .y = 0.0F, .u = 0.0F, .v = 0.0F},
        render::Vertex2D{.x = view_width, .y = view_height, .u = 1.0F, .v = 1.0F},
        render::Vertex2D{.x = 0.0F, .y = view_height, .u = 0.0F, .v = 1.0F}};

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
        if (auto drawn = draw_world(world_frame, size.render_width, size.render_height); !drawn) {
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
        if (auto drawn = draw_world(world_frame, output_width, output_height); !drawn) {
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
            if (auto began = device_->begin_frame(world_frame); !began) {
                return began.error();
            }
            if (auto drawn = device_->draw(picture->texture, screen, picture->material); !drawn) {
                return end_after(drawn.error());
            }
            if (auto ended = device_->end_frame(); !ended) {
                return ended;
            }
        } else if (auto drawn = draw_world(world_frame, output_width, output_height); !drawn) {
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
        const std::uint32_t direct_width = target_px.first > 0 ? target_px.first : output_width;
        const std::uint32_t direct_height = target_px.second > 0 ? target_px.second : output_height;
        std::size_t first_canvas = 0;
        if (shown) {
            if (auto drawn = device_->draw(shown->texture, shown_mesh, shown->material); !drawn) {
                return end_after(drawn.error()).error();
            }
            if (auto drawn = draw_controls(world_canvas, direct_width, direct_height); !drawn) {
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
            if (auto drawn = draw_controls(c, direct_width, direct_height); !drawn) {
                return end_after(drawn.error()).error();
            }
        }
        for (std::size_t i = 0; i < overlay.calls.size(); ++i) {
            if (auto drawn = draw_control(overlay.calls[i], submission.overlay_textures[i],
                                          std::nullopt, direct_width, direct_height);
                !drawn) {
                return end_after(drawn.error()).error();
            }
        }
        if (auto ended = device_->end_frame(); !ended) {
            return ended.error();
        }
        if (scene_drawn) {
            scene_drawn = false;
            if (began.value()) {
                scene3d_.after_frame();
            }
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

}
