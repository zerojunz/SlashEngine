#include "../engine/render/src/mesh_blend.hpp"
#include "devices.hpp"

#include "slash/core/bits.hpp"
#include "slash/core/json.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/mesh.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <utility>
#include <vector>

namespace render = slash::render;
namespace detail = render::detail;
namespace json = slash::json;
using render::Image;
using render::Material3D;
using render::MeshBlendShading;
using render::RenderDevice;
using render::Vertex3D;
using Float3 = std::array<float, 3>;
using Mat4 = std::array<float, 16>;

namespace {

constexpr Mat4 kIdentity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

// The devices that draw with the clustered renderer: the software device and the GPU device.
// The OpenGL devices always draw with the compatibility renderer, which has no mesh blending.
std::vector<std::unique_ptr<RenderDevice>> forward_devices() {
    std::vector<std::unique_ptr<RenderDevice>> devices;
    devices.push_back(render::create_software_device());
    if (auto gpu = slash::test::gpu_device(); gpu != nullptr) {
        devices.push_back(std::move(gpu));
    }
    return devices;
}

std::array<int, 4> pixel(const Image& image, std::uint32_t x, std::uint32_t y) {
    const std::size_t at = (std::size_t{y} * image.width + x) * 4;
    return {image.pixels.at(at), image.pixels.at(at + 1), image.pixels.at(at + 2),
            image.pixels.at(at + 3)};
}

// How many pixels of a and b differ by more than by in a channel, and the most any does.
std::pair<int, int> differing(const Image& a, const Image& b, int by) {
    int count = 0;
    int worst = 0;
    for (std::uint32_t y = 0; y < a.height; ++y) {
        for (std::uint32_t x = 0; x < a.width; ++x) {
            const std::array<int, 4> p = pixel(a, x, y);
            const std::array<int, 4> q = pixel(b, x, y);
            int most = 0;
            for (std::size_t c = 0; c < 4; ++c) {
                most = std::max(most, std::abs(p.at(c) - q.at(c)));
            }
            count += most > by ? 1 : 0;
            worst = std::max(worst, most);
        }
    }
    return {count, worst};
}

// A cube of side 1 around the origin.
std::vector<Vertex3D> cube() {
    struct Face {
        Float3 n;
        Float3 u;
        Float3 up;
    };
    const std::array<Face, 6> faces{{
        {{1, 0, 0}, {0, 0, -1}, {0, 1, 0}},
        {{-1, 0, 0}, {0, 0, 1}, {0, 1, 0}},
        {{0, 1, 0}, {1, 0, 0}, {0, 0, -1}},
        {{0, -1, 0}, {1, 0, 0}, {0, 0, 1}},
        {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}},
        {{0, 0, -1}, {-1, 0, 0}, {0, 1, 0}},
    }};
    std::vector<Vertex3D> out;
    for (const Face& f : faces) {
        const auto corner = [&](float s, float t) {
            return Vertex3D{.position = {(f.n[0] * 0.5F) + ((f.u[0] * s) + (f.up[0] * t)) * 0.5F,
                                         (f.n[1] * 0.5F) + ((f.u[1] * s) + (f.up[1] * t)) * 0.5F,
                                         (f.n[2] * 0.5F) + ((f.u[2] * s) + (f.up[2] * t)) * 0.5F},
                            .normal = f.n,
                            .tangent = {f.u[0], f.u[1], f.u[2], 1.0F},
                            .uv = {(s + 1.0F) * 0.5F, (1.0F - t) * 0.5F}};
        };
        const Vertex3D a = corner(-1, 1);
        const Vertex3D b = corner(1, 1);
        const Vertex3D c = corner(1, -1);
        const Vertex3D d = corner(-1, -1);
        out.insert(out.end(), {a, b, c, a, c, d});
    }
    return out;
}

MeshBlendShading blending(std::uint32_t id, float size = 0.1F) {
    return {.enabled = true, .id = id, .size = size};
}

// What draw_crossing draws.
struct Crossing {
    render::RenderMethod method = render::RenderMethod::ForwardPlus;
    render::MeshBlendSettings settings{};
    bool blend = true;
    std::uint32_t floor_id = 1;
    std::uint32_t box_id = 2;
    float strength = 1.0F;
    std::uint32_t size = 48;
};

// A red box sunk into a green floor, seen from above and in front, both unshaded: the blend
// softens the line where the box's sides meet the floor.
Image draw_crossing(RenderDevice& device, const Crossing& crossing) {
    auto target = device.create_texture(
        {.width = crossing.size, .height = crossing.size, .render_target = true});
    REQUIRE(target.ok());
    auto box = device.create_mesh(cube(), {});
    REQUIRE(box.ok());
    render::Scene3D scene;
    scene.method = crossing.method;
    scene.camera = render::look_at({0.0F, 2.0F, 2.5F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(50.0F, 1.0F, 0.1F, 20.0F);
    scene.mesh_blend = crossing.settings;
    REQUIRE(
        device.begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene}).ok());
    Material3D floor;
    floor.albedo = {0.1F, 0.6F, 0.2F, 1.0F};
    floor.unshaded = true;
    Material3D red;
    red.albedo = {0.9F, 0.15F, 0.1F, 1.0F};
    red.unshaded = true;
    if (crossing.blend) {
        floor.mesh_blend = blending(crossing.floor_id, 0.2F);
        red.mesh_blend = blending(crossing.box_id, 0.2F);
        red.mesh_blend.strength = crossing.strength;
    }
    constexpr Mat4 kFloor{4, 0, 0, 0, 0, 0.2F, 0, 0, 0, 0, 4, 0, 0, -0.1F, 0, 1};
    REQUIRE(device.draw_mesh(box.value(), kFloor, floor).ok());
    constexpr Mat4 kBox{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0.3F, 0, 1};
    REQUIRE(device.draw_mesh(box.value(), kBox, red).ok());
    REQUIRE(device.end_frame().ok());
    auto image = device.read_texture(target.value());
    REQUIRE(image.ok());
    device.destroy_mesh(box.value());
    device.destroy_texture(target.value());
    return image.value();
}

// A width x height frame facing an orthogonal camera 2 meters off, 0.8 meters tall: slot a on
// the left half, colored left, and slot b on the right, colored right, all at one depth.
struct Halves {
    static constexpr std::uint32_t kWidth = 64;
    static constexpr std::uint32_t kHeight = 32;
    std::vector<float> world;
    std::vector<float> depth;
    std::vector<float> slots;

    Halves(std::uint32_t a, std::uint32_t b, const std::array<float, 4>& left,
           const std::array<float, 4>& right) {
        const Mat4 projection = projection_matrix();
        const float d = (projection[10] * -2.0F) + projection[14];
        for (std::uint32_t y = 0; y < kHeight; ++y) {
            for (std::uint32_t x = 0; x < kWidth; ++x) {
                const bool on_left = x < kWidth / 2;
                const auto& color = on_left ? left : right;
                world.insert(world.end(), color.begin(), color.end());
                depth.push_back(d);
                const detail::Float4 slot = detail::mesh_blend_slot_color(on_left ? a : b);
                slots.insert(slots.end(), slot.begin(), slot.end());
            }
        }
    }

    static Mat4 projection_matrix() {
        return render::orthogonal(0.8F, static_cast<float>(kWidth) / kHeight, 0.1F, 10.0F);
    }

    // Its pixels after the blend of settings, draws a and b being shaded so.
    [[nodiscard]] std::vector<float> blend(const render::MeshBlendSettings& settings,
                                           const MeshBlendShading& a,
                                           const MeshBlendShading& b) const {
        render::Scene3D scene;
        scene.projection = projection_matrix();
        scene.mesh_blend = settings;
        Material3D first;
        first.mesh_blend = a;
        Material3D second;
        second.mesh_blend = b;
        const std::array draws{detail::mesh_blend_draw(first, {-1, -1, -1}, {0, 1, 1}, kIdentity),
                               detail::mesh_blend_draw(second, {0, -1, -1}, {1, 1, 1}, kIdentity)};
        const detail::MeshBlendTable table = detail::mesh_blend_table(draws);
        const detail::MeshBlendUniforms uniforms =
            detail::mesh_blend_uniforms(scene, kWidth, kHeight, table.largest);
        return detail::run_mesh_blend(uniforms, table.records, world, depth, slots);
    }
};

float red_at(const std::vector<float>& pixels, std::uint32_t x, std::uint32_t y) {
    return pixels.at(((std::size_t{y} * Halves::kWidth) + x) * 4);
}

} // namespace

TEST_CASE("mesh blending settings read project.json's") {
    const render::MeshBlendSettings defaults;
    CHECK(defaults.quality == render::MeshBlendQuality::Medium);
    CHECK(defaults.size_rule == render::MeshBlendSizeRule::Min);
    CHECK(defaults.curve == render::MeshBlendCurve::Smooth);
    CHECK(defaults.frame_dither);
    REQUIRE(defaults.profiles.size() == 4);
    REQUIRE(defaults.profile("small") != nullptr);
    CHECK(defaults.profile("small")->size == 0.06F);
    CHECK(defaults.profile("extra_large")->size == 0.3F);
    CHECK(defaults.profile("huge") == nullptr);

    auto parsed = json::parse(R"({
        "quality": "ultra", "directions": 10, "steps": 20, "refine": 3, "strength": 0.5,
        "slope_factor": 4, "min_pixels": 2, "max_pixels": 100, "noise_tile": 0.5,
        "noise_offset": 0.25, "noise_fade": 1, "fade_start": 20, "fade_end": 40,
        "depth_tolerance": 1, "size_rule": "average", "curve": "linear", "frame_dither": false,
        "debug": "weight",
        "profiles": {"medium": {"size": 0.15}, "moss": {"size": 0.4, "noise": 0.8, "bias": 0.5}}
    })");
    REQUIRE(parsed.ok());
    const render::MeshBlendSettings read = render::mesh_blend_settings_from_json(parsed.value());
    CHECK(read.quality == render::MeshBlendQuality::Ultra);
    CHECK(read.directions == 10);
    CHECK(read.steps == 20);
    CHECK(read.refine == 3);
    CHECK(read.strength == 0.5F);
    CHECK(read.slope_factor == 4.0F);
    CHECK(read.min_pixels == 2.0F);
    CHECK(read.max_pixels == 100.0F);
    CHECK(read.noise_tile == 0.5F);
    CHECK(read.noise_offset == 0.25F);
    CHECK(read.noise_fade == 1.0F);
    CHECK(read.fade_start == 20.0F);
    CHECK(read.fade_end == 40.0F);
    CHECK(read.depth_tolerance == 1.0F);
    CHECK(read.size_rule == render::MeshBlendSizeRule::Average);
    CHECK(read.curve == render::MeshBlendCurve::Linear);
    CHECK(!read.frame_dither);
    CHECK(read.debug == render::MeshBlendDebug::Weight);
    // A profile named again keeps the fields it doesn't name; a new one starts from the
    // defaults.
    REQUIRE(read.profiles.size() == 5);
    CHECK(read.profile("medium")->size == 0.15F);
    CHECK(read.profile("medium")->sharpness == 1.0F);
    CHECK(read.profile("moss")->size == 0.4F);
    CHECK(read.profile("moss")->noise == 0.8F);
    CHECK(read.profile("moss")->bias == 0.5F);
    CHECK(read.profile("moss")->strength == 1.0F);

    // Values out of range or of the wrong kind keep their defaults.
    auto bad = json::parse(
        R"({"quality": "best", "directions": 17, "steps": -1, "strength": 2, "curve": 3,
            "frame_dither": "yes"})");
    REQUIRE(bad.ok());
    CHECK(render::mesh_blend_settings_from_json(bad.value()) == defaults);
}

TEST_CASE("mesh blending's search follows its quality unless overridden") {
    render::MeshBlendSettings settings;
    settings.quality = render::MeshBlendQuality::Low;
    CHECK(detail::mesh_blend_search(settings).directions == 4);
    CHECK(detail::mesh_blend_search(settings).steps == 4);
    settings.quality = render::MeshBlendQuality::Medium;
    CHECK(detail::mesh_blend_search(settings).directions == 8);
    settings.quality = render::MeshBlendQuality::High;
    CHECK(detail::mesh_blend_search(settings).directions == 12);
    settings.quality = render::MeshBlendQuality::Ultra;
    CHECK(detail::mesh_blend_search(settings).directions == 16);
    CHECK(detail::mesh_blend_search(settings).steps == 12);
    settings.directions = 5;
    settings.steps = 30;
    CHECK(detail::mesh_blend_search(settings).directions == 5);
    CHECK(detail::mesh_blend_search(settings).steps == 30);
}

TEST_CASE("only opaque blending materials in clustered-renderer frames blend") {
    render::Scene3D scene;
    scene.method = render::RenderMethod::ForwardPlus;
    CHECK(detail::uses_mesh_blend(scene));
    scene.mesh_blend.quality = render::MeshBlendQuality::Disabled;
    CHECK(!detail::uses_mesh_blend(scene));
    scene.mesh_blend.quality = render::MeshBlendQuality::High;
    scene.method = render::RenderMethod::Compatibility;
    CHECK(!detail::uses_mesh_blend(scene));
    scene.method = render::RenderMethod::ForwardPlus;
    scene.path_trace = render::PathTrace3D{};
    CHECK(!detail::uses_mesh_blend(scene));

    Material3D material;
    CHECK(!detail::draws_mesh_blend(material));
    material.mesh_blend = blending(1);
    CHECK(detail::draws_mesh_blend(material));
    material.transparency = render::Transparency::AlphaScissor;
    CHECK(detail::draws_mesh_blend(material));
    material.transparency = render::Transparency::Alpha;
    CHECK(!detail::draws_mesh_blend(material));
    material.transparency = render::Transparency::Disabled;
    material.mesh_blend.strength = 0.0F;
    CHECK(!detail::draws_mesh_blend(material));
    material.mesh_blend.strength = 1.0F;
    material.mesh_blend.size = 0.0F;
    CHECK(!detail::draws_mesh_blend(material));
}

TEST_CASE("mesh blending's table gives each shading a slot, sharing them past its size") {
    Material3D a;
    a.mesh_blend = blending(1, 0.2F);
    Material3D b;
    b.mesh_blend = blending(2, 0.3F);
    b.mesh_blend.noise = 0.7F;
    b.mesh_blend.bias = -0.5F;
    b.mesh_blend.strength = 0.5F;
    b.mesh_blend.layers = 2;
    b.mesh_blend.mask = 5;
    const std::array draws{detail::mesh_blend_draw(a, {0, 0, 0}, {1, 1, 1}, kIdentity),
                           detail::mesh_blend_draw(b, {0, 0, 0}, {1, 1, 1}, kIdentity),
                           detail::mesh_blend_draw(a, {5, 0, 0}, {6, 1, 1}, kIdentity)};
    const detail::MeshBlendTable table = detail::mesh_blend_table(draws);
    // Draws shaded alike share a slot; 0 is no mesh.
    CHECK(table.slots == std::vector<std::uint32_t>{1, 2, 1});
    CHECK(table.used == 2);
    CHECK(table.dropped == 0);
    CHECK(table.largest == 0.3F);
    CHECK(table.records.params.at(2) == detail::Float4{0.3F, 1.0F, 0.7F, -0.5F});
    CHECK(table.records.info.at(2)[0] == 2);
    CHECK(table.records.info.at(2)[1] == 2);
    CHECK(table.records.info.at(2)[2] == 5);
    CHECK(slash::bit_cast<float>(table.records.info.at(2)[3]) == 0.5F);

    // Past 511 shadings, a draw shares a slot alike but for its id whose draws are out of its
    // reach, and is dropped when every such slot is within it.
    std::vector<detail::MeshBlendDraw> many;
    for (std::uint32_t i = 0; i < detail::kMeshBlendSlots + 1; ++i) {
        Material3D m;
        m.mesh_blend = blending(i + 1);
        const auto x = static_cast<float>(i) * 10.0F;
        many.push_back(detail::mesh_blend_draw(m, {x, 0, 0}, {x + 1, 1, 1}, kIdentity));
    }
    Material3D near;
    near.mesh_blend = blending(10000);
    many.push_back(detail::mesh_blend_draw(near, {0, 0, 0}, {1, 1, 1}, kIdentity));
    const detail::MeshBlendTable full = detail::mesh_blend_table(many);
    CHECK(full.used == detail::kMeshBlendSlots - 1);
    CHECK(full.slots.at(detail::kMeshBlendSlots - 1) != 0);
    CHECK(full.slots.at(detail::kMeshBlendSlots) != 0);
    CHECK(full.slots.back() != full.slots.front());
    std::vector<detail::MeshBlendDraw> crowded(many.begin(), many.begin() + 511);
    for (std::uint32_t i = 0; i < 3; ++i) {
        Material3D m;
        m.mesh_blend = blending(20000 + i);
        crowded.push_back(detail::mesh_blend_draw(m, {-1.0e5F, -1.0e5F, -1.0e5F},
                                                  {1.0e5F, 1.0e5F, 1.0e5F}, kIdentity));
    }
    const detail::MeshBlendTable dropped = detail::mesh_blend_table(crowded);
    CHECK(dropped.dropped == 3);
    CHECK(dropped.slots.back() == 0);
}

TEST_CASE("the blend softens a seam the same from both sides") {
    const std::array<float, 4> red{1.0F, 0.0F, 0.0F, 1.0F};
    const std::array<float, 4> green{0.0F, 1.0F, 0.0F, 1.0F};
    const Halves halves(1, 2, red, green);
    render::MeshBlendSettings settings;
    settings.frame_dither = false;
    MeshBlendShading a = blending(1, 0.1F);
    a.noise = 0.0F;
    MeshBlendShading b = blending(2, 0.1F);
    b.noise = 0.0F;
    const std::vector<float> out = halves.blend(settings, a, b);
    constexpr std::uint32_t kRow = 16;
    // Far from the seam (a size is 4 pixels here), each side keeps its color.
    CHECK(red_at(out, 0, kRow) == 1.0F);
    CHECK(red_at(out, 20, kRow) == 1.0F);
    CHECK(red_at(out, 63, kRow) == 0.0F);
    CHECK(red_at(out, 44, kRow) == 0.0F);
    // Across the seam, red fades out evenly over a size each side, the two sides mirroring each
    // other: the hard step of 1 becomes steps of under a quarter.
    CHECK(red_at(out, 31, kRow) + red_at(out, 32, kRow) == doctest::Approx(1.0F).epsilon(0.01));
    CHECK(red_at(out, 30, kRow) + red_at(out, 33, kRow) == doctest::Approx(1.0F).epsilon(0.01));
    CHECK(red_at(out, 31, kRow) > 0.5F);
    for (std::uint32_t x = 24; x < 40; ++x) {
        CAPTURE(x);
        CHECK(red_at(out, x, kRow) >= red_at(out, x + 1, kRow));
        CHECK(red_at(out, x, kRow) - red_at(out, x + 1, kRow) < 0.25F);
    }

    // With noise, the seam wanders, but its two sides still meet.
    a.noise = 1.0F;
    b.noise = 1.0F;
    const std::vector<float> noisy = halves.blend(settings, a, b);
    CHECK(noisy != out);
    for (std::uint32_t y = 0; y < Halves::kHeight; ++y) {
        CAPTURE(y);
        CHECK(std::abs(red_at(noisy, 31, y) - red_at(noisy, 32, y)) < 0.35F);
    }

    // A bias leans the blend onto the other side.
    a.noise = 0.0F;
    b.noise = 0.0F;
    a.bias = 1.0F;
    const std::vector<float> leaned = halves.blend(settings, a, b);
    CHECK(red_at(leaned, 33, kRow) > red_at(out, 33, kRow));
    CHECK(red_at(leaned, 30, kRow) > red_at(out, 30, kRow));
}

TEST_CASE("the blend leaves alone what shouldn't blend") {
    const std::array<float, 4> red{1.0F, 0.0F, 0.0F, 1.0F};
    const std::array<float, 4> green{0.0F, 1.0F, 0.0F, 1.0F};
    const Halves halves(1, 2, red, green);
    render::MeshBlendSettings settings;
    const MeshBlendShading a = blending(1);
    const MeshBlendShading b = blending(2);
    CHECK(halves.blend(settings, a, b) != halves.world);
    // One id: one mesh's surfaces, or a group's meshes.
    CHECK(halves.blend(settings, a, blending(1)) == halves.world);
    // Layers the other doesn't blend with.
    MeshBlendShading masked = b;
    masked.mask = 2;
    CHECK(halves.blend(settings, a, masked) == halves.world);
    MeshBlendShading layered = b;
    layered.layers = 4;
    layered.mask = 0xFFFFFFFFU;
    MeshBlendShading choosy = a;
    choosy.mask = 1;
    CHECK(halves.blend(settings, choosy, layered) == halves.world);
    // No strength.
    render::MeshBlendSettings weak = settings;
    weak.strength = 0.0F;
    CHECK(halves.blend(weak, a, b) == halves.world);
    // Faded out by distance: the frame is 2 meters away.
    render::MeshBlendSettings faded = settings;
    faded.fade_start = 0.5F;
    faded.fade_end = 1.0F;
    CHECK(halves.blend(faded, a, b) == halves.world);
    // Pixels of no blending mesh keep their color.
    const Halves background(0, 2, red, green);
    const std::vector<float> lone = background.blend(settings, a, b);
    CHECK(red_at(lone, 31, 16) == 1.0F);
}

TEST_CASE("mesh blending's debug views show its slots, sizes and weights") {
    const std::array<float, 4> red{1.0F, 0.0F, 0.0F, 1.0F};
    const std::array<float, 4> green{0.0F, 1.0F, 0.0F, 1.0F};
    const Halves halves(1, 2, red, green);
    render::MeshBlendSettings settings;
    settings.frame_dither = false;
    const MeshBlendShading a = blending(1, 0.06F);
    const MeshBlendShading b = blending(2, 0.3F);
    settings.debug = render::MeshBlendDebug::Weight;
    const std::vector<float> weight = halves.blend(settings, a, b);
    CHECK(red_at(weight, 0, 16) == 0.0F);
    CHECK(red_at(weight, 31, 16) > 0.2F);
    CHECK(weight.at(((16 * Halves::kWidth) + 31) * 4 + 1) == red_at(weight, 31, 16));
    settings.debug = render::MeshBlendDebug::Slots;
    const std::vector<float> slots = halves.blend(settings, a, b);
    CHECK(slots.at(0) != slots.at(63 * 4));
    settings.debug = render::MeshBlendDebug::Sizes;
    const std::vector<float> sizes = halves.blend(settings, a, b);
    // Small is green, large red.
    CHECK(sizes.at(1) > sizes.at(0));
    CHECK(sizes.at(63 * 4) > sizes.at((63 * 4) + 1));
    settings.debug = render::MeshBlendDebug::Seams;
    const std::vector<float> seams = halves.blend(settings, a, b);
    CHECK(seams.at((16 * Halves::kWidth + 32) * 4 + 2) > 0.5F);
    CHECK(red_at(seams, 63, 16) == 0.0F);
}

TEST_CASE("the size rule picks which of two meshes' sizes a seam takes") {
    const std::array<float, 4> red{1.0F, 0.0F, 0.0F, 1.0F};
    const std::array<float, 4> green{0.0F, 1.0F, 0.0F, 1.0F};
    const Halves halves(1, 2, red, green);
    render::MeshBlendSettings settings;
    settings.frame_dither = false;
    settings.curve = render::MeshBlendCurve::Linear;
    MeshBlendShading small = blending(1, 0.05F);
    small.noise = 0.0F;
    MeshBlendShading large = blending(2, 0.3F);
    large.noise = 0.0F;
    // Counted in blended pixels on the red side.
    const auto reach = [&](const render::MeshBlendSettings& s) {
        const std::vector<float> out = halves.blend(s, small, large);
        int count = 0;
        for (std::uint32_t x = 0; x < 32; ++x) {
            count += red_at(out, x, 16) < 0.999F ? 1 : 0;
        }
        return count;
    };
    const int min = reach(settings);
    settings.size_rule = render::MeshBlendSizeRule::Max;
    const int max = reach(settings);
    settings.size_rule = render::MeshBlendSizeRule::Average;
    const int average = reach(settings);
    CAPTURE(min);
    CAPTURE(max);
    CAPTURE(average);
    CHECK(min < average);
    CHECK(average < max);
}

TEST_CASE("every clustered-renderer device blends meshes where they cross") {
    for (auto& device : forward_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const Image plain = draw_crossing(*device, {.blend = false});
        const Image blended = draw_crossing(*device, {});
        const auto [count, worst] = differing(plain, blended, 2);
        CAPTURE(worst);
        CHECK(count > 20);
        CHECK(pixel(blended, 0, 0) == pixel(plain, 0, 0));
        // One id, no strength, disabled or in Compatibility: nothing blends.
        CHECK(differing(draw_crossing(*device, {.box_id = 1}), plain, 0).first == 0);
        CHECK(differing(draw_crossing(*device, {.strength = 0.0F}), plain, 0).first == 0);
        render::MeshBlendSettings off;
        off.quality = render::MeshBlendQuality::Disabled;
        CHECK(differing(draw_crossing(*device, {.settings = off}), plain, 0).first == 0);
        CHECK(differing(draw_crossing(*device, {.method = render::RenderMethod::Compatibility}),
                        draw_crossing(*device, {.method = render::RenderMethod::Compatibility,
                                                .blend = false}),
                        0)
                  .first == 0);
        // The slots view colors every blending mesh.
        render::MeshBlendSettings slots;
        slots.debug = render::MeshBlendDebug::Slots;
        CHECK(differing(draw_crossing(*device, {.settings = slots}), plain, 2).first > 200);
    }
}

TEST_CASE("GPUs blend meshes as the software device does") {
    const auto software = render::create_software_device();
    render::MeshBlendSettings high;
    high.quality = render::MeshBlendQuality::High;
    const Image expected = draw_crossing(*software, {.settings = high});
    render::MeshBlendSettings weight = high;
    weight.debug = render::MeshBlendDebug::Weight;
    const Image weights = draw_crossing(*software, {.settings = weight});
    for (auto& device : slash::test::hardware_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        if (device->backend() == render::Backend::OpenGl ||
            device->backend() == render::Backend::OpenGlEs) {
            continue;
        }
        const auto [count, worst] =
            differing(draw_crossing(*device, {.settings = high}), expected, 3);
        CAPTURE(worst);
        CHECK(count <= 30);
        const auto [weight_count, weight_worst] =
            differing(draw_crossing(*device, {.settings = weight}), weights, 3);
        CAPTURE(weight_worst);
        CHECK(weight_count <= 30);
    }
}

TEST_CASE("the GPU device blends meshes as a frame graph whose textures the pool keeps") {
    auto gpu = slash::test::gpu_device();
    if (gpu == nullptr) {
        return;
    }
    CAPTURE(render::backend_name(gpu->backend()));
    draw_crossing(*gpu, {});
    // The blending meshes' slots, the world's copy and the blend, then the tonemap pass.
    const render::Stats stats = gpu->stats();
    CHECK(stats.graph_passes == 4);
    CHECK(stats.graph_culled == 0);
    CHECK(stats.transient_bytes > 0);
    // A second frame takes the same textures from the pool.
    draw_crossing(*gpu, {});
    CHECK(gpu->stats().transient_allocated_bytes == stats.transient_allocated_bytes);
}
