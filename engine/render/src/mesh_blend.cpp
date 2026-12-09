#include "mesh_blend.hpp"

#include "mesh_shading.hpp"

#include "slash/core/bits.hpp"
#include "slash/core/json.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::render {

std::vector<MeshBlendProfile> MeshBlendSettings::default_profiles() {
    // MeshBlend for Unreal's four sizes, in meters.
    return {{.name = "small", .size = 0.06F},
            {.name = "medium", .size = 0.1F},
            {.name = "large", .size = 0.2F},
            {.name = "extra_large", .size = 0.3F}};
}

const MeshBlendProfile* MeshBlendSettings::profile(std::string_view name) const {
    for (const MeshBlendProfile& found : profiles) {
        if (found.name == name) {
            return &found;
        }
    }
    return nullptr;
}

namespace {

template <std::size_t N, typename Enum>
void read_enum(const json::Value& value, std::string_view key,
               const std::array<std::string_view, N>& names, Enum& field) {
    if (const json::Value* found = value.find(key); found != nullptr && found->is_string()) {
        for (std::size_t i = 0; i < names.size(); ++i) {
            if (found->as_string() == names.at(i)) {
                field = static_cast<Enum>(i);
            }
        }
    }
}

void read_number(const json::Value& value, std::string_view key, float low, float high,
                 float& field) {
    if (const json::Value* found = value.find(key); found != nullptr && found->is_number()) {
        const double read = found->as_double();
        if (read >= low && read <= high) {
            field = static_cast<float>(read);
        }
    }
}

void read_count(const json::Value& value, std::string_view key, std::uint32_t high,
                std::uint32_t& field) {
    if (const json::Value* found = value.find(key); found != nullptr && found->is_integral()) {
        const double read = found->as_double();
        if (read >= 0.0 && read <= static_cast<double>(high)) {
            field = static_cast<std::uint32_t>(read);
        }
    }
}

} // namespace

MeshBlendSettings mesh_blend_settings_from_json(const json::Value& value) {
    MeshBlendSettings out;
    if (!value.is_object()) {
        return out;
    }
    read_enum(value, "quality", kMeshBlendQualityNames, out.quality);
    read_count(value, "directions", detail::kMaxMeshBlendDirections, out.directions);
    read_count(value, "steps", detail::kMaxMeshBlendSteps, out.steps);
    read_count(value, "refine", detail::kMaxMeshBlendRefine, out.refine);
    read_number(value, "strength", 0.0F, 1.0F, out.strength);
    read_number(value, "slope_factor", 1.0F, 16.0F, out.slope_factor);
    read_number(value, "min_pixels", 0.0F, 256.0F, out.min_pixels);
    read_number(value, "max_pixels", 1.0F, 512.0F, out.max_pixels);
    read_number(value, "noise_tile", 0.001F, 1000.0F, out.noise_tile);
    read_number(value, "noise_offset", -1.0F, 1.0F, out.noise_offset);
    read_number(value, "noise_fade", 0.0F, 1.0F, out.noise_fade);
    read_number(value, "fade_start", 0.0F, 1.0e6F, out.fade_start);
    read_number(value, "fade_end", 0.0F, 1.0e6F, out.fade_end);
    read_number(value, "depth_tolerance", 0.0F, 16.0F, out.depth_tolerance);
    read_enum(value, "size_rule", kMeshBlendSizeRuleNames, out.size_rule);
    read_enum(value, "curve", kMeshBlendCurveNames, out.curve);
    read_enum(value, "debug", kMeshBlendDebugNames, out.debug);
    if (const json::Value* found = value.find("frame_dither");
        found != nullptr && found->is_bool()) {
        out.frame_dither = found->as_bool();
    }
    if (const json::Value* found = value.find("profiles"); found != nullptr && found->is_object()) {
        for (const auto& [name, fields] : found->as_object()) {
            MeshBlendProfile read{.name = name};
            if (const MeshBlendProfile* was = out.profile(name); was != nullptr) {
                read = *was;
            }
            if (fields.is_object()) {
                read_number(fields, "size", 0.0F, 1000.0F, read.size);
                read_number(fields, "sharpness", 0.01F, 100.0F, read.sharpness);
                read_number(fields, "noise", 0.0F, 1.0F, read.noise);
                read_number(fields, "bias", -1.0F, 1.0F, read.bias);
                read_number(fields, "strength", 0.0F, 1.0F, read.strength);
            }
            const auto at = std::find_if(out.profiles.begin(), out.profiles.end(),
                                         [&](const MeshBlendProfile& p) { return p.name == name; });
            if (at != out.profiles.end()) {
                *at = read;
            } else {
                out.profiles.push_back(read);
            }
        }
    }
    return out;
}

} // namespace slash::render

namespace slash::render::detail {

bool uses_mesh_blend(const Scene3D& scene) {
    return scene.method == RenderMethod::ForwardPlus &&
           scene.mesh_blend.quality != MeshBlendQuality::Disabled && !scene.capture &&
           !scene.path_trace;
}

bool draws_mesh_blend(const Material3D& material) {
    const MeshBlendShading& blend = material.mesh_blend;
    return blend.enabled && material.transparency != Transparency::Alpha && blend.size > 0.0F &&
           blend.strength > 0.0F;
}

MeshBlendSearch mesh_blend_search(const MeshBlendSettings& settings) {
    MeshBlendSearch out;
    switch (settings.quality) {
    case MeshBlendQuality::Low:
        out = {.directions = 4, .steps = 4};
        break;
    case MeshBlendQuality::High:
        out = {.directions = 12, .steps = 8};
        break;
    case MeshBlendQuality::Ultra:
        out = {.directions = 16, .steps = 12};
        break;
    default:
        out = {.directions = 8, .steps = 6};
        break;
    }
    if (settings.directions != 0) {
        out.directions = std::min(settings.directions, kMaxMeshBlendDirections);
    }
    if (settings.steps != 0) {
        out.steps = std::min(settings.steps, kMaxMeshBlendSteps);
    }
    return out;
}

namespace {

bool alike_but_id(const MeshBlendShading& a, const MeshBlendShading& b) {
    MeshBlendShading c = b;
    c.id = a.id;
    return a == c;
}

bool touches(const MeshBlendDraw& a, const MeshBlendDraw& b, float reach) {
    for (std::size_t i = 0; i < 3; ++i) {
        if (a.low.at(i) - reach > b.high.at(i) || b.low.at(i) - reach > a.high.at(i)) {
            return false;
        }
    }
    return true;
}

} // namespace

MeshBlendTable mesh_blend_table(std::span<const MeshBlendDraw> draws) {
    MeshBlendTable out;
    out.slots.assign(draws.size(), 0);
    // Each slot's shading and the draws in it.
    std::vector<MeshBlendShading> shading;
    std::vector<std::vector<std::size_t>> members;
    const auto fill = [&](std::uint32_t slot, const MeshBlendShading& blend) {
        out.records.params.at(slot) = {blend.size, std::max(blend.sharpness, 0.01F),
                                       std::clamp(blend.noise, 0.0F, 1.0F),
                                       std::clamp(blend.bias, -1.0F, 1.0F)};
        out.records.info.at(slot) = {
            blend.id, blend.layers, blend.mask,
            bit_cast<std::uint32_t>(std::clamp(blend.strength, 0.0F, 1.0F))};
        out.largest = std::max(out.largest, blend.size);
    };
    for (std::size_t i = 0; i < draws.size(); ++i) {
        const MeshBlendShading& blend = draws[i].blend;
        std::uint32_t slot = 0;
        for (std::size_t s = 0; s < shading.size(); ++s) {
            if (shading[s] == blend) {
                slot = static_cast<std::uint32_t>(s + 1);
                break;
            }
        }
        if (slot == 0 && shading.size() + 1 < kMeshBlendSlots) {
            shading.push_back(blend);
            members.emplace_back();
            slot = static_cast<std::uint32_t>(shading.size());
            fill(slot, blend);
        }
        if (slot == 0) {
            // The table is full: share a slot alike but for its id whose draws are out of reach.
            for (std::size_t s = 0; s < shading.size() && slot == 0; ++s) {
                if (!alike_but_id(shading[s], blend)) {
                    continue;
                }
                const float reach = 2.0F * blend.size;
                const bool clear =
                    std::none_of(members[s].begin(), members[s].end(),
                                 [&](std::size_t m) { return touches(draws[m], draws[i], reach); });
                if (clear) {
                    slot = static_cast<std::uint32_t>(s + 1);
                }
            }
        }
        if (slot == 0) {
            ++out.dropped;
            continue;
        }
        members[slot - 1].push_back(i);
        out.slots[i] = slot;
    }
    out.used = static_cast<std::uint32_t>(shading.size());
    return out;
}

MeshBlendDraw mesh_blend_draw(const Material3D& material, const std::array<float, 3>& low,
                              const std::array<float, 3>& high, const Mat4& transform) {
    MeshBlendDraw out{.blend = material.mesh_blend};
    out.low = {1.0e30F, 1.0e30F, 1.0e30F};
    out.high = {-1.0e30F, -1.0e30F, -1.0e30F};
    for (std::uint32_t corner = 0; corner < 8; ++corner) {
        const std::array<float, 3> p{(corner & 1U) != 0 ? high[0] : low[0],
                                     (corner & 2U) != 0 ? high[1] : low[1],
                                     (corner & 4U) != 0 ? high[2] : low[2]};
        for (std::size_t i = 0; i < 3; ++i) {
            const float placed = (transform.at(i) * p[0]) + (transform.at(4 + i) * p[1]) +
                                 (transform.at(8 + i) * p[2]) + transform.at(12 + i);
            out.low.at(i) = std::min(out.low.at(i), placed);
            out.high.at(i) = std::max(out.high.at(i), placed);
        }
    }
    return out;
}

Float4 mesh_blend_slot_color(std::uint32_t slot) {
    return {static_cast<float>(slot & 0xFFU) / 255.0F,
            static_cast<float>((slot >> 8U) & 0xFFU) / 255.0F, 0.0F, 1.0F};
}

MeshBlendUniforms mesh_blend_uniforms(const Scene3D& scene, std::uint32_t width,
                                      std::uint32_t height, float largest) {
    const MeshBlendSettings& settings = scene.mesh_blend;
    const MeshBlendSearch search = mesh_blend_search(settings);
    const std::array<float, 16>& m = scene.projection;
    MeshBlendUniforms out;
    out.size = {width, height, search.directions, search.steps};
    out.options = {
        std::min(settings.refine, kMaxMeshBlendRefine), static_cast<std::uint32_t>(settings.debug),
        static_cast<std::uint32_t>(settings.curve), static_cast<std::uint32_t>(settings.size_rule)};
    const std::uint32_t seed = settings.frame_dither ? settings.frame : 0U;
    out.frame = {seed, m[11] == 0.0F ? 1U : 0U, 0U, 0U};
    out.params = {std::clamp(settings.strength, 0.0F, 1.0F), std::max(settings.slope_factor, 1.0F),
                  std::max(settings.min_pixels, 0.0F),
                  std::max({settings.max_pixels, settings.min_pixels, 1.0F})};
    out.noise = {1.0F / std::max(settings.noise_tile, 0.001F), settings.noise_offset,
                 std::clamp(settings.noise_fade, 0.0F, 1.0F),
                 std::max(settings.depth_tolerance, 0.0F)};
    out.fade = {settings.fade_start, settings.fade_end,
                0.5F * static_cast<float>(height) * std::abs(m[5]), largest};
    const std::array<double, 16> inv = inverse_matrix(scene.projection);
    for (std::size_t r = 0; r < 4; ++r) {
        out.inv_projection.at(r) = {
            static_cast<float>(inv.at(r)), static_cast<float>(inv.at(4 + r)),
            static_cast<float>(inv.at(8 + r)), static_cast<float>(inv.at(12 + r))};
    }
    const std::array<double, 16> place = inverse_matrix(scene.camera);
    for (std::size_t r = 0; r < 3; ++r) {
        out.inv_view.at(r) = {static_cast<float>(place.at(r)), static_cast<float>(place.at(4 + r)),
                              static_cast<float>(place.at(8 + r)),
                              static_cast<float>(place.at(12 + r))};
    }
    out.projection_w = {m[3], m[7], m[11], m[15]};
    // The directions, turned by the golden ratio's share of a step each frame.
    const double turned = static_cast<double>(seed) * 0.6180339887498949;
    const double turn = turned - std::floor(turned);
    for (std::uint32_t i = 0; i < search.directions; ++i) {
        const double angle = 2.0 * std::numbers::pi * (static_cast<double>(i) + turn) /
                             static_cast<double>(search.directions);
        out.directions.at(i) = {static_cast<float>(std::cos(angle)),
                                static_cast<float>(std::sin(angle)), 0.0F, 0.0F};
    }
    return out;
}

std::uint32_t mesh_blend_hash(std::uint32_t value) {
    std::uint32_t x = value;
    x ^= x >> 16U;
    x *= 0x7FEB352DU;
    x ^= x >> 15U;
    x *= 0x846CA68BU;
    x ^= x >> 16U;
    return x;
}

namespace {

// The hash of a lattice point, 0 to 1 in steps of 2^-24.
float lattice(std::int32_t x, std::int32_t y, std::int32_t z) {
    const std::uint32_t h =
        mesh_blend_hash(static_cast<std::uint32_t>(x) +
                        mesh_blend_hash(static_cast<std::uint32_t>(y) +
                                        mesh_blend_hash(static_cast<std::uint32_t>(z))));
    return static_cast<float>(h >> 8U) * (1.0F / 16777216.0F);
}

float lerp(float a, float b, float t) {
    return a + ((b - a) * t);
}

float saturate(float v) {
    return std::clamp(v, 0.0F, 1.0F);
}

} // namespace

float mesh_blend_noise(std::array<float, 3> point) {
    const float fx = std::floor(point[0]);
    const float fy = std::floor(point[1]);
    const float fz = std::floor(point[2]);
    const auto x = static_cast<std::int32_t>(fx);
    const auto y = static_cast<std::int32_t>(fy);
    const auto z = static_cast<std::int32_t>(fz);
    const auto smooth = [](float t) { return t * t * (3.0F - (2.0F * t)); };
    const float u = smooth(point[0] - fx);
    const float v = smooth(point[1] - fy);
    const float w = smooth(point[2] - fz);
    const float a = lerp(lattice(x, y, z), lattice(x + 1, y, z), u);
    const float b = lerp(lattice(x, y + 1, z), lattice(x + 1, y + 1, z), u);
    const float c = lerp(lattice(x, y, z + 1), lattice(x + 1, y, z + 1), u);
    const float d = lerp(lattice(x, y + 1, z + 1), lattice(x + 1, y + 1, z + 1), u);
    return lerp(lerp(a, b, v), lerp(c, d, v), w);
}

namespace {

using Float3 = std::array<float, 3>;

float dot4(const Float4& a, const Float4& b) {
    return (a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]) + (a[3] * b[3]);
}
Float3 sub(const Float3& a, const Float3& b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
float dot3(const Float3& a, const Float3& b) {
    return (a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]);
}
float length3(const Float3& a) {
    return std::sqrt(dot3(a, a));
}
Float3 cross3(const Float3& a, const Float3& b) {
    return {(a[1] * b[2]) - (a[2] * b[1]), (a[2] * b[0]) - (a[0] * b[2]),
            (a[0] * b[1]) - (a[1] * b[0])};
}

// The pass's view of its textures and uniforms, mesh_blend.hlsl's functions as methods.
struct Pass {
    const MeshBlendUniforms& u;
    const MeshBlendRecords& records;
    std::span<const float> world;
    std::span<const float> depth;
    std::span<const float> slots;
    int width;
    int height;

    [[nodiscard]] bool inside(int x, int y) const {
        return x >= 0 && y >= 0 && x < width && y < height;
    }
    [[nodiscard]] std::size_t at(int x, int y) const {
        return (static_cast<std::size_t>(y) * static_cast<std::size_t>(width)) +
               static_cast<std::size_t>(x);
    }
    [[nodiscard]] std::uint32_t slot(int x, int y) const {
        const std::size_t i = at(x, y) * 4;
        const auto low = static_cast<std::uint32_t>(std::floor((slots[i] * 255.0F) + 0.5F));
        const auto high = static_cast<std::uint32_t>(std::floor((slots[i + 1] * 255.0F) + 0.5F));
        return std::min(low + (high * 256U), kMeshBlendSlots - 1U);
    }
    [[nodiscard]] Float4 color(int x, int y) const {
        const std::size_t i = at(x, y) * 4;
        return {world[i], world[i + 1], world[i + 2], world[i + 3]};
    }
    // The point a pixel shows, in the camera's space.
    [[nodiscard]] Float3 view_position(int x, int y) const {
        const float d = depth[at(x, y)];
        const Float4 clip{
            ((static_cast<float>(x) + 0.5F) / static_cast<float>(width) * 2.0F) - 1.0F,
            1.0F - ((static_cast<float>(y) + 0.5F) / static_cast<float>(height) * 2.0F), d, 1.0F};
        const float w = dot4(u.inv_projection[3], clip);
        return {dot4(u.inv_projection[0], clip) / w, dot4(u.inv_projection[1], clip) / w,
                dot4(u.inv_projection[2], clip) / w};
    }
    // The surface's normal at a pixel, from its neighbors' points, each axis's nearer side.
    [[nodiscard]] Float3 normal(int x, int y, const Float3& p) const {
        const auto side = [&](int dx, int dy) {
            const int ax = std::clamp(x + dx, 0, width - 1);
            const int ay = std::clamp(y + dy, 0, height - 1);
            const int bx = std::clamp(x - dx, 0, width - 1);
            const int by = std::clamp(y - dy, 0, height - 1);
            const Float3 a = sub(view_position(ax, ay), p);
            const Float3 b = sub(p, view_position(bx, by));
            return std::abs(a[2]) < std::abs(b[2]) ? a : b;
        };
        Float3 n = cross3(side(1, 0), side(0, 1));
        const float l = length3(n);
        if (l <= 1.0e-12F) {
            return {0.0F, 0.0F, 1.0F};
        }
        n = {n[0] / l, n[1] / l, n[2] / l};
        return dot3(n, p) > 0.0F ? Float3{-n[0], -n[1], -n[2]} : n;
    }
    [[nodiscard]] int step_to(int from, float by) const {
        return from + static_cast<int>(std::floor(by + 0.5F));
    }
};

Float4 slot_hue(std::uint32_t slot) {
    const std::uint32_t h = mesh_blend_hash(slot * 0x9E3779B9U);
    return {0.25F + (static_cast<float>(h & 0xFFU) / 340.0F),
            0.25F + (static_cast<float>((h >> 8U) & 0xFFU) / 340.0F),
            0.25F + (static_cast<float>((h >> 16U) & 0xFFU) / 340.0F), 1.0F};
}

Float4 size_hue(float size) {
    const float s = saturate(size / 0.4F);
    const Float3 green{0.0F, 1.0F, 0.0F};
    const Float3 blue{0.0F, 0.2F, 1.0F};
    const Float3 red{1.0F, 0.0F, 0.0F};
    const bool low = s < 0.5F;
    const float t = low ? s * 2.0F : (s * 2.0F) - 1.0F;
    const Float3& a = low ? green : blue;
    const Float3& b = low ? blue : red;
    return {lerp(a[0], b[0], t), lerp(a[1], b[1], t), lerp(a[2], b[2], t), 1.0F};
}

Float4 blend_pixel(const Pass& pass, int x, int y) {
    const MeshBlendUniforms& u = pass.u;
    const Float4 color = pass.color(x, y);
    const std::uint32_t debug = u.options[1];
    const std::uint32_t self = pass.slot(x, y);
    if (self == 0) {
        if (debug == static_cast<std::uint32_t>(MeshBlendDebug::Slots) ||
            debug == static_cast<std::uint32_t>(MeshBlendDebug::Sizes)) {
            return {color[0] * 0.25F, color[1] * 0.25F, color[2] * 0.25F, color[3]};
        }
        if (debug == static_cast<std::uint32_t>(MeshBlendDebug::Weight)) {
            return {0.0F, 0.0F, 0.0F, color[3]};
        }
        return color;
    }
    const Float4& own = pass.records.params.at(self);
    const Uint4& own_info = pass.records.info.at(self);
    if (debug == static_cast<std::uint32_t>(MeshBlendDebug::Slots)) {
        return slot_hue(self);
    }
    if (debug == static_cast<std::uint32_t>(MeshBlendDebug::Sizes)) {
        return size_hue(own[0]);
    }
    const Float3 p = pass.view_position(x, y);
    const float clip_w = dot4(u.projection_w, {p[0], p[1], p[2], 1.0F});
    const float per_meter = u.fade[2] / std::max(clip_w, 1.0e-6F);
    const float distance = length3(p);
    float fade = 1.0F;
    if (u.fade[1] > u.fade[0]) {
        fade = 1.0F - saturate((distance - u.fade[0]) / (u.fade[1] - u.fade[0]));
    }
    float weight = 0.0F;
    Float4 other_color = color;
    const auto finish = [&]() -> Float4 {
        if (debug == static_cast<std::uint32_t>(MeshBlendDebug::Weight)) {
            return {weight, weight, weight, color[3]};
        }
        Float4 out{lerp(color[0], other_color[0], weight), lerp(color[1], other_color[1], weight),
                   lerp(color[2], other_color[2], weight), color[3]};
        if (debug == static_cast<std::uint32_t>(MeshBlendDebug::Seams)) {
            const float seam = weight * 2.0F;
            out = {lerp(out[0], 1.0F, seam), lerp(out[1], 1.0F, seam), lerp(out[2], 1.0F, seam),
                   color[3]};
        }
        return out;
    };
    if (fade <= 0.0F) {
        return finish();
    }
    const float reach_meters =
        u.options[3] == static_cast<std::uint32_t>(MeshBlendSizeRule::Min) ? own[0] : u.fade[3];
    const float reach = std::clamp(reach_meters * per_meter, u.params[2], u.params[3]);
    const std::uint32_t seed =
        mesh_blend_hash(static_cast<std::uint32_t>(x) + (static_cast<std::uint32_t>(y) << 16U) +
                        (u.frame[0] * 0x9E3779B9U));
    const float jitter = static_cast<float>(seed >> 8U) * (1.0F / 16777216.0F);
    const auto steps = static_cast<float>(u.size[3]);
    // The nearest pixel of another mesh by its distance on screen, and how far along its
    // direction it was.
    float best = 1.0e30F;
    float best_t = 0.0F;
    std::uint32_t best_slot = 0;
    Float4 best_dir{};
    int best_x = x;
    int best_y = y;
    for (std::uint32_t i = 0; i < u.size[2]; ++i) {
        const Float4& dir = u.directions.at(i);
        float last = 0.0F;
        for (std::uint32_t j = 1; j <= u.size[3]; ++j) {
            const float t = reach * (static_cast<float>(j) - jitter) / steps;
            const int qx = pass.step_to(x, dir[0] * t);
            const int qy = pass.step_to(y, dir[1] * t);
            if (!pass.inside(qx, qy)) {
                break;
            }
            const std::uint32_t s = pass.slot(qx, qy);
            if (s == self) {
                last = t;
                continue;
            }
            if (s == 0) {
                break;
            }
            float lo = last;
            float hi = t;
            for (std::uint32_t k = 0; k < u.options[0]; ++k) {
                const float mid = 0.5F * (lo + hi);
                const std::uint32_t m =
                    pass.slot(pass.step_to(x, dir[0] * mid), pass.step_to(y, dir[1] * mid));
                if (m == self) {
                    lo = mid;
                } else {
                    hi = mid;
                }
            }
            int hx = pass.step_to(x, dir[0] * hi);
            int hy = pass.step_to(y, dir[1] * hi);
            std::uint32_t hs = pass.slot(hx, hy);
            if (hs == self || hs == 0) {
                hx = qx;
                hy = qy;
                hs = s;
                hi = t;
            }
            const auto apart_x = static_cast<float>(hx - x);
            const auto apart_y = static_cast<float>(hy - y);
            const float seen = (apart_x * apart_x) + (apart_y * apart_y);
            if (seen < best) {
                best = seen;
                best_t = hi;
                best_slot = hs;
                best_dir = dir;
                best_x = hx;
                best_y = hy;
            }
            break;
        }
    }
    if (best_slot == 0) {
        return finish();
    }
    const Float4& theirs = pass.records.params.at(best_slot);
    const Uint4& their_info = pass.records.info.at(best_slot);
    if (own_info[0] == their_info[0] || (own_info[1] & their_info[2]) == 0U ||
        (their_info[1] & own_info[2]) == 0U) {
        return finish();
    }
    float size = std::min(own[0], theirs[0]);
    if (u.options[3] == static_cast<std::uint32_t>(MeshBlendSizeRule::Max)) {
        size = std::max(own[0], theirs[0]);
    } else if (u.options[3] == static_cast<std::uint32_t>(MeshBlendSizeRule::Average)) {
        size = 0.5F * (own[0] + theirs[0]);
    }
    const Float3 q = pass.view_position(best_x, best_y);
    const float facing = saturate(dot3(pass.normal(x, y, p), pass.normal(best_x, best_y, q)));
    size = size / (1.0F + ((u.params[1] - 1.0F) * (1.0F - facing)));
    size = std::clamp(size, u.params[2] / per_meter, u.params[3] / per_meter);
    const float apart = length3(sub(q, p));
    if (apart > (size * (1.0F + u.noise[3])) + (1.0F / per_meter)) {
        return finish(); // an edge in front or behind, not a seam
    }
    float along = std::max(apart - (0.5F / per_meter), 0.0F) / size;
    const Float4 world_point{dot4(u.inv_view[0], {p[0], p[1], p[2], 1.0F}),
                             dot4(u.inv_view[1], {p[0], p[1], p[2], 1.0F}),
                             dot4(u.inv_view[2], {p[0], p[1], p[2], 1.0F}), 0.0F};
    const float n = mesh_blend_noise(
        {world_point[0] * u.noise[0], world_point[1] * u.noise[0], world_point[2] * u.noise[0]});
    const float amount =
        0.5F * (own[2] + theirs[2]) * lerp(1.0F, saturate(1.0F - along), u.noise[2]);
    const float side = self < best_slot ? 1.0F : -1.0F;
    along += side * amount * ((2.0F * n) - 1.0F + u.noise[1]);
    const float lean = 0.5F * (theirs[3] - own[3]);
    float mine = saturate((along - lean + 1.0F) * 0.5F);
    const float sharpness = 0.5F * (own[1] + theirs[1]);
    mine = saturate(((mine - 0.5F) * sharpness) + 0.5F);
    if (u.options[2] == static_cast<std::uint32_t>(MeshBlendCurve::Smooth)) {
        mine = mine * mine * (3.0F - (2.0F * mine));
    }
    const float strength = std::min(bit_cast<float>(own_info[3]), bit_cast<float>(their_info[3]));
    weight = (1.0F - mine) * strength * u.params[0] * fade;
    // The other side's color as far past the seam as this pixel is before it.
    int mx = pass.step_to(x, best_dir[0] * ((2.0F * best_t) - 1.0F));
    int my = pass.step_to(y, best_dir[1] * ((2.0F * best_t) - 1.0F));
    if (!pass.inside(mx, my) || pass.slot(mx, my) != best_slot) {
        mx = best_x;
        my = best_y;
    }
    other_color = pass.color(mx, my);
    return finish();
}

} // namespace

std::vector<float> run_mesh_blend(const MeshBlendUniforms& uniforms,
                                  const MeshBlendRecords& records, std::span<const float> world,
                                  std::span<const float> depth, std::span<const float> slots) {
    const Pass pass{.u = uniforms,
                    .records = records,
                    .world = world,
                    .depth = depth,
                    .slots = slots,
                    .width = static_cast<int>(uniforms.size[0]),
                    .height = static_cast<int>(uniforms.size[1])};
    std::vector<float> out(world.size());
    for (int y = 0; y < pass.height; ++y) {
        for (int x = 0; x < pass.width; ++x) {
            const Float4 c = blend_pixel(pass, x, y);
            std::copy(c.begin(), c.end(),
                      out.begin() + static_cast<std::ptrdiff_t>(pass.at(x, y) * 4));
        }
    }
    return out;
}

} // namespace slash::render::detail
