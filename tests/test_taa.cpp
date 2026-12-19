#include "../engine/render/src/forward_post.hpp"
#include "../engine/render/src/mesh_shading.hpp"
#include "../engine/render/src/taa.hpp"
#include "devices.hpp"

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
#include <span>
#include <utility>
#include <vector>

namespace render = slash::render;
namespace detail = render::detail;
using render::Image;
using render::Material3D;
using render::RenderDevice;
using render::Vertex3D;

namespace {

// The devices that draw with the clustered renderer: the software device and the GPU device.
// The OpenGL devices always draw with the compatibility renderer, which has no TAA.
std::vector<std::unique_ptr<RenderDevice>> forward_devices() {
    std::vector<std::unique_ptr<RenderDevice>> devices;
    devices.push_back(render::create_software_device());
    if (auto gpu = slash::test::gpu_device(); gpu != nullptr) {
        devices.push_back(std::move(gpu));
    }
    return devices;
}

int difference(const Image& a, const Image& b) {
    int worst = 0;
    for (std::size_t i = 0; i < a.pixels.size(); ++i) {
        worst = std::max(worst, std::abs(int{a.pixels[i]} - int{b.pixels[i]}));
    }
    return worst;
}

// How many of the channels of a and b differ by more than by.
std::size_t differing(const Image& a, const Image& b, int by) {
    std::size_t count = 0;
    for (std::size_t i = 0; i < a.pixels.size(); ++i) {
        count += std::abs(int{a.pixels[i]} - int{b.pixels[i]}) > by ? 1U : 0U;
    }
    return count;
}

int red(const Image& image, std::uint32_t x, std::uint32_t y) {
    return image.pixels.at((std::size_t{y} * image.width + x) * 4);
}

// How many pixels are neither the square's white nor the background's red: the square's edges
// where a pixel is partly covered.
std::size_t blended(const Image& image) {
    std::size_t count = 0;
    for (std::size_t i = 0; i < image.pixels.size(); i += 4) {
        count += image.pixels[i] > 40 && image.pixels[i] < 215 ? 1U : 0U;
    }
    return count;
}

// A square facing +Z, one unit across, its corners clockwise from the front, moved right by x.
std::vector<Vertex3D> square(float x = 0.0F) {
    const auto corner = [x](float cx, float cy) {
        return Vertex3D{.position = {x + (cx * 0.5F), cy * 0.5F, 0.0F},
                        .normal = {0.0F, 0.0F, 1.0F},
                        .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                        .uv = {(cx + 1.0F) * 0.5F, (1.0F - cy) * 0.5F}};
    };
    return {corner(-1, 1), corner(1, 1),  corner(1, -1),
            corner(-1, 1), corner(1, -1), corner(-1, -1)};
}

// What draw_square draws.
struct Square {
    bool taa = true;
    render::RenderMethod method = render::RenderMethod::ForwardPlus;
    std::uint32_t frames = 1; // drawn in a row on one target
    float step = 0.0F;        // how far the square moves right each frame
    bool previous = true;     // whether its draws say where it was in the frame before
    bool update = false;      // moved by update_mesh instead of its transform
    float turn = 0.0F;        // how far the camera moves right each frame
    std::uint32_t empty = 0;  // a frame drawn without the square, counted from 1
    float blur = 0.0F;        // PostProcess::motion_blur
    float blur_max = 0.25F;   // PostProcess::motion_blur_max
    bool backdrop = false;    // a static background quad behind the square
};

// A white unshaded square turned 30 degrees, on a dark red background, seen in an orthogonal
// projection three units across into a 32x32 target, its edges stepping across the pixels.
// Moving, it ends at the same place as a still one: it starts as far to the left as it moves.
Image draw_square(RenderDevice& device, const Square& square_settings) {
    auto target = device.create_texture({.width = 32, .height = 32, .render_target = true});
    REQUIRE(target.ok());
    const float start = -square_settings.step * static_cast<float>(square_settings.frames - 1);
    auto mesh = device.create_mesh(square(square_settings.update ? start : 0.0F), {});
    REQUIRE(mesh.ok());
    std::optional<render::MeshId> backdrop;
    if (square_settings.backdrop) {
        auto created = device.create_mesh(square(), {});
        REQUIRE(created.ok());
        backdrop = created.value();
    }
    const float turn = 0.5235988F;
    const float c = std::cos(turn);
    const float s = std::sin(turn);
    std::array<float, 16> last{};
    for (std::uint32_t frame = 0; frame < square_settings.frames; ++frame) {
        const float moved = start + (square_settings.step * static_cast<float>(frame));
        if (square_settings.update && frame > 0) {
            REQUIRE(device.update_mesh(mesh.value(), square(moved)).ok());
        }
        const float x = square_settings.update ? 0.0F : moved;
        const std::array<float, 16> transform{c, s, 0, 0, -s, c, 0, 0, 0, 0, 1, 0, x, 0, 0, 1};
        render::Scene3D scene;
        scene.method = square_settings.method;
        scene.use_taa = square_settings.taa;
        scene.post.motion_blur = square_settings.blur;
        scene.post.motion_blur_max = square_settings.blur_max;
        const float eye = square_settings.turn * static_cast<float>(frame);
        scene.camera = render::look_at({eye, 0.0F, 2.5F}, {eye, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::orthogonal(3.0F, 1.0F, 0.1F, 20.0F);
        REQUIRE(device
                    .begin_frame({.target = target.value(),
                                  .clear = {0.15F, 0.02F, 0.02F, 1.0F},
                                  .scene = scene})
                    .ok());
        if (backdrop.has_value()) {
            const Material3D dark{.albedo = {0.15F, 0.02F, 0.02F, 1.0F},
                                  .unshaded = true,
                                  .cull = render::CullMode::Disabled};
            // Far background (~0.10 reversed ortho depth) behind the square (~0.88).
            const std::array<float, 16> back_transform{4, 0, 0, 0, 0, 4, 0,     0,
                                                       0, 0, 1, 0, 0, 0, -15.5, 1};
            const std::optional<std::array<float, 16>> back_previous =
                frame > 0 ? std::optional{back_transform} : std::nullopt;
            REQUIRE(device
                        .draw_mesh(*backdrop, back_transform, dark, 1, render::ShadowCasting::Off,
                                   back_previous)
                        .ok());
        }
        if (frame + 1 != square_settings.empty) {
            const Material3D white{.unshaded = true, .cull = render::CullMode::Disabled};
            std::optional<std::array<float, 16>> previous;
            if (square_settings.previous && frame > 0) {
                previous = last;
            }
            REQUIRE(device
                        .draw_mesh(mesh.value(), transform, white, 1, render::ShadowCasting::On,
                                   previous)
                        .ok());
        }
        REQUIRE(device.end_frame().ok());
        last = transform;
    }
    auto image = device.read_texture(target.value());
    REQUIRE(image.ok());
    if (backdrop.has_value()) {
        device.destroy_mesh(*backdrop);
    }
    device.destroy_mesh(mesh.value());
    device.destroy_texture(target.value());
    return image.value();
}

slash::json::Value parse(const char* text) {
    auto parsed = slash::json::parse(text);
    REQUIRE(parsed.ok());
    return std::move(parsed).value();
}

} // namespace

TEST_CASE("TAA's jitter is a Halton sequence over 16 frames, within half a pixel") {
    CHECK(detail::halton(0, 2) == -1.0F);
    CHECK(detail::halton(1, 2) == 0.0F);
    CHECK(detail::halton(2, 2) == -0.5F);
    CHECK(detail::halton(3, 2) == 0.5F);
    CHECK(detail::halton(1, 3) == doctest::Approx(-1.0F / 3.0F));
    CHECK(detail::halton(2, 3) == doctest::Approx(1.0F / 3.0F));
    // A clip-space unit is half the target, so a jitter of 1 / width moves half a pixel.
    const std::array<float, 2> first = detail::taa_jitter(3, 64, 32);
    CHECK(first[0] == 0.5F / 64.0F);
    CHECK(first[1] == doctest::Approx((detail::halton(3, 3)) / 32.0F));
    CHECK(detail::taa_jitter(3 + detail::kTaaPhases, 64, 32) == first);
    for (std::uint32_t frame = 0; frame < detail::kTaaPhases; ++frame) {
        const std::array<float, 2> jitter = detail::taa_jitter(frame, 64, 32);
        CHECK(std::abs(jitter[0]) <= 1.0F / 64.0F);
        CHECK(std::abs(jitter[1]) <= 1.0F / 32.0F);
    }
    // The jitter moves every point by the same amount in clip space after the divide, in a
    // perspective projection as in an orthogonal one.
    for (const std::array<float, 16>& projection : {render::perspective(60.0F, 1.0F, 0.1F, 20.0F),
                                                    render::orthogonal(3.0F, 1.0F, 0.1F, 20.0F)}) {
        const std::array<float, 16> moved = detail::jittered(projection, {0.25F, -0.125F});
        for (const std::array<float, 3>& point :
             {std::array{0.0F, 0.0F, -1.0F}, std::array{0.3F, -0.2F, -5.0F}}) {
            const auto clip = [&](const std::array<float, 16>& m) {
                std::array<float, 4> out{};
                for (std::size_t row = 0; row < 4; ++row) {
                    out.at(row) = (m.at(row) * point[0]) + (m.at(4 + row) * point[1]) +
                                  (m.at(8 + row) * point[2]) + m.at(12 + row);
                }
                return out;
            };
            const std::array<float, 4> plain = clip(projection);
            const std::array<float, 4> shifted = clip(moved);
            CHECK(shifted[0] / shifted[3] == doctest::Approx((plain[0] / plain[3]) + 0.25F));
            CHECK(shifted[1] / shifted[3] == doctest::Approx((plain[1] / plain[3]) - 0.125F));
            CHECK(shifted[2] == plain[2]);
        }
    }
}

TEST_CASE("TAA's motion vectors point from each pixel to where it was, without the jitter") {
    render::Scene3D scene;
    scene.camera = render::look_at({0.0F, 0.0F, 2.5F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::orthogonal(4.0F, 1.0F, 0.1F, 20.0F);
    const std::array<float, 16> view_projection = render::multiply(scene.projection, scene.camera);
    const detail::MeshCameraUniforms camera =
        detail::taa_camera_uniforms(scene, {0.01F, -0.02F}, view_projection);
    CHECK(camera.previous_view_projection == view_projection);
    CHECK(camera.jitter == detail::Float4{0.01F, -0.02F, 0.0F, 0.0F});
    // A mesh one unit right of where it was, and one unit lower: two units are half the frame,
    // a quarter of it in texture coordinates, which run down.
    const std::array<float, 16> now{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, -1, 0, 1};
    const std::array<float, 16> before{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const detail::MeshInstanceUniforms instance =
        detail::mesh_instance_uniforms(now, Material3D{}, before);
    const Vertex3D vertex{.position = {0.2F, 0.3F, 0.0F}};
    const detail::MeshCorner corner = detail::mesh_vertex(camera, instance, vertex);
    const std::array<float, 2> motion =
        detail::motion_vector(corner.motion_clip, corner.previous_clip);
    CHECK(motion[0] == doctest::Approx(-0.25F));
    CHECK(motion[1] == doctest::Approx(-0.25F));
    // The drawn position keeps the jitter; the motion vector's doesn't.
    CHECK(corner.clip[0] / corner.clip[3] ==
          doctest::Approx((corner.motion_clip[0] / corner.motion_clip[3]) + 0.01F));
    // A vertex update_mesh moved is moved by where it was in the mesh too.
    const detail::MeshCorner updated = detail::mesh_vertex(
        camera, detail::mesh_instance_uniforms(before, Material3D{}), vertex, {0.2F, 1.3F, 0.0F});
    const std::array<float, 2> down =
        detail::motion_vector(updated.motion_clip, updated.previous_clip);
    CHECK(down[0] == doctest::Approx(0.0F));
    CHECK(down[1] == doctest::Approx(-0.25F));
}

TEST_CASE("TAA's resolve blends the frame with its history") {
    constexpr std::uint32_t kSize = 8;
    const detail::TaaUniforms uniforms = detail::taa_uniforms(kSize, kSize);
    CHECK(uniforms.size[0] == kSize);
    CHECK(uniforms.params[0] == 2.5F);
    // The variance clipping box: 1.1 at 1080 pixels high, kept from 0.75 to 1.
    CHECK(uniforms.params[1] == 1.0F);
    CHECK(detail::taa_uniforms(3840, 2160).params[1] == 0.75F);
    // A checkerboard of black and white, and a grey history.
    std::vector<float> color(std::size_t{kSize} * kSize * 4, 1.0F);
    for (std::uint32_t y = 0; y < kSize; ++y) {
        for (std::uint32_t x = 0; x < kSize; ++x) {
            const float value = (x + y) % 2 == 0 ? 1.0F : 0.0F;
            for (std::size_t c = 0; c < 3; ++c) {
                color.at((((std::size_t{y} * kSize) + x) * 4) + c) = value;
            }
        }
    }
    const std::vector<float> depth(std::size_t{kSize} * kSize, 0.5F);
    const std::vector<float> still(std::size_t{kSize} * kSize * 2, 0.0F);
    std::vector<float> grey(color.size(), 0.5F);
    std::vector<float> out(color.size(), 0.0F);
    detail::run_taa(uniforms,
                    {.color = color,
                     .depth = depth,
                     .velocity = still,
                     .last_velocity = still,
                     .history = grey},
                    out);
    // Each pixel takes a 16th of the frame at most, less where it flickers against the history:
    // white pixels stay close to the grey, a little lighter, and black ones a little darker.
    CHECK(out[0] > 0.5F);
    CHECK(out[0] < 0.55F);
    CHECK(out[4] < 0.5F);
    CHECK(out[4] > 0.45F);
    CHECK(out[3] == 1.0F);
    // History that moved off the frame is dropped for the frame, less the share kept where
    // the frame's luminance jumps from the history's.
    std::vector<float> away(still.size(), 0.0F);
    for (std::size_t i = 0; i < away.size(); i += 2) {
        away[i] = 2.0F;
    }
    detail::run_taa(
        uniforms,
        {.color = color, .depth = depth, .velocity = away, .last_velocity = away, .history = grey},
        out);
    CHECK(out[0] > 0.8F);
    CHECK(out[4] < 0.3F);
    // History the frame's neighborhood can't hold is clipped to it: a white history over a
    // black frame gives black.
    const std::vector<float> black(color.size(), 0.0F);
    const std::vector<float> white(color.size(), 1.0F);
    detail::run_taa(uniforms,
                    {.color = black,
                     .depth = depth,
                     .velocity = still,
                     .last_velocity = still,
                     .history = white},
                    out);
    CHECK(out[0] < 0.001F);
}

TEST_CASE("TAA picks the nearest neighbor's velocity under reversed depth") {
    constexpr std::uint32_t kSize = 8;
    constexpr std::size_t kPixels = std::size_t{kSize} * kSize;
    const auto index = [](std::uint32_t x, std::uint32_t y) {
        return (std::size_t{y} * kSize) + x;
    };
    const auto set_color = [&](std::vector<float>& buffer, std::uint32_t x, std::uint32_t y,
                               float value) {
        const std::size_t base = index(x, y) * 4;
        buffer.at(base) = value;
        buffer.at(base + 1) = value;
        buffer.at(base + 2) = value;
        buffer.at(base + 3) = 1.0F;
    };
    const auto set_velocity = [&](std::vector<float>& buffer, std::uint32_t x, std::uint32_t y,
                                  float vx, float vy) {
        const std::size_t base = index(x, y) * 2;
        buffer.at(base) = vx;
        buffer.at(base + 1) = vy;
    };

    const detail::TaaUniforms uniforms = detail::taa_uniforms(kSize, kSize);
    REQUIRE(uniforms.params[1] == 1.0F);

    // A dark 8x8 frame with a single bright neighbor at (3, 4) so the 3x3 variance box around
    // (4, 4) has width (avg = 2.4/9 = 0.2667, dev = 0.1886). History is white everywhere, far
    // outside the neighborhood, so the box size decides how bright (4, 4) resolves.
    // Under reversed depth (1 near, 0 far), (5, 4) is the near moving neighbor (velocity 0.05,
    // above 0.02), so box_size = 0 and history clips to avg:
    //   reinhard(0.2667) = 0.2105, reinhard(0.2) = 0.1667, diff = 0.0438 / 1.001,
    //   blend = 0.0625 * (1 - diff)^2 = 0.0571, resolved = 0.2627.
    // With the old least-depth comparison, a far background pixel (velocity 0) was chosen,
    // leaving box_size = 1.0, clipping history to avg + dev = 0.4552 and resolving to ~0.4413.
    std::vector<float> color(kPixels * 4, 0.2F);
    for (std::size_t i = 3; i < color.size(); i += 4) {
        color[i] = 1.0F;
    }
    set_color(color, 3, 4, 0.8F);
    const std::vector<float> history(kPixels * 4, 1.0F);

    std::vector<float> depth(kPixels, 0.1F);
    std::vector<float> velocity(kPixels * 2, 0.0F);
    depth.at(index(5, 4)) = 0.9F;
    set_velocity(velocity, 5, 4, 0.05F, 0.0F);

    std::vector<float> out(kPixels * 4, 0.0F);
    detail::run_taa(uniforms,
                    {.color = color,
                     .depth = depth,
                     .velocity = velocity,
                     .last_velocity = velocity,
                     .history = history},
                    out);
    CHECK(out.at(index(4, 4) * 4) == doctest::Approx(0.2627F).epsilon(0.002));

    // Equal greatest depths keep the first neighbor in kOffsets3x3 order: (3, 3) is at offset
    // (-1, -1) and (5, 5) is at (1, 1), so (3, 3)'s fast velocity wins and shrinks the box to 0.
    std::vector<float> tie_depth(kPixels, 0.1F);
    std::vector<float> tie_velocity(kPixels * 2, 0.0F);
    tie_depth.at(index(3, 3)) = 0.9F;
    set_velocity(tie_velocity, 3, 3, 0.05F, 0.0F);
    tie_depth.at(index(5, 5)) = 0.9F;
    set_velocity(tie_velocity, 5, 5, 0.0F, 0.0F);

    detail::run_taa(uniforms,
                    {.color = color,
                     .depth = tie_depth,
                     .velocity = tie_velocity,
                     .last_velocity = tie_velocity,
                     .history = history},
                    out);
    CHECK(out.at(index(4, 4) * 4) == doctest::Approx(0.2627F).epsilon(0.002));
}

TEST_CASE("TAA settings come from project.json's rendering.anti_aliasing.taa") {
    CHECK(render::use_taa(parse(R"({"anti_aliasing": {"taa": true}})")));
    CHECK_FALSE(render::use_taa(parse(R"({"anti_aliasing": {"taa": false}})")));
    CHECK_FALSE(render::use_taa(parse(R"({"anti_aliasing": {}})")));
    CHECK_FALSE(render::use_taa(parse(R"({"anti_aliasing": {"taa": 1}})")));
    CHECK_FALSE(render::use_taa(parse("{}")));
}

TEST_CASE("clustered-renderer TAA smooths a still square's edges over its frames") {
    for (auto& device : forward_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        // Without TAA, each pixel is the square's or the background's.
        const Image plain = draw_square(*device, {.taa = false, .frames = 16});
        CHECK(blended(plain) == 0);
        // A target's first frame with it is drawn as it is, its camera jittered.
        CHECK(blended(draw_square(*device, {})) == 0);
        // Over 16 frames the pixels the edges cross take the share of them the square covers.
        const Image smooth = draw_square(*device, {.frames = 16});
        CHECK(blended(smooth) > 20);
        CHECK(red(smooth, 16, 16) > 250);
        CHECK(red(smooth, 1, 1) == red(plain, 1, 1));
        CHECK(differing(smooth, plain, 40) < 200);
        // the compatibility renderer has no TAA.
        const auto compatibility = render::RenderMethod::Compatibility;
        CHECK(difference(
                  draw_square(*device, {.method = compatibility, .frames = 4}),
                  draw_square(*device, {.taa = false, .method = compatibility, .frames = 4})) == 0);
        // A frame without meshes starts the blending again.
        CHECK(blended(draw_square(*device, {.frames = 6, .empty = 5})) == 0);
    }
}

TEST_CASE("the clustered renderer's TAA follows moving meshes and a moving camera by their motion "
          "vectors") {
    for (auto& device : forward_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const Image still = draw_square(*device, {.frames = 24});
        // Moved by its transform, by update_mesh, or seen by a moving camera, the square ends
        // where the still one is and looks as it does, its edges as smooth. A step of 0.02 (about
        // 0.0067 UV/frame, below the 0.02 UV motion where the variance box collapses to zero)
        // keeps history resampling active rather than clamping edges to the 3x3 average; of the
        // 4096 channels, about 71 differ by more than 60 where all four edges cross pixels, and
        // 35 where update_mesh moves the square along two of them.
        const Image moved = draw_square(*device, {.frames = 24, .step = 0.02F});
        const Image updated = draw_square(*device, {.frames = 24, .step = 0.02F, .update = true});
        for (const Image* drawn : {&moved, &updated}) {
            CHECK(blended(*drawn) > 20);
            CHECK(red(*drawn, 16, 16) > 250);
        }
        CHECK(differing(moved, still, 60) < 100);
        CHECK(differing(updated, still, 60) < 50);
        const Image panned = draw_square(*device, {.frames = 24, .turn = 0.05F});
        CHECK(blended(panned) > 20);
        // Without where it was, the history isn't moved with it, and the square's trailing edges
        // are left behind in it, as far as the neighborhood clipping lets them.
        const Image lost = draw_square(*device, {.frames = 24, .step = 0.02F, .previous = false});
        CHECK(differing(lost, still, 30) > differing(moved, still, 30) + 25);
    }
}

TEST_CASE("GPUs draw TAA as the software device does") {
    auto gpu = slash::test::gpu_device();
    if (gpu == nullptr) {
        MESSAGE("no GPU backend; skipped");
        return;
    }
    const auto software = render::create_software_device();
    const std::vector<Square> squares{
        {.frames = 2},
        {.frames = 16},
        {.frames = 12, .step = 0.07F},
        {.frames = 12, .step = 0.07F, .update = true},
        {.frames = 12, .turn = 0.05F},
        {.frames = 6, .empty = 3},
        {.frames = 12, .step = 0.07F, .backdrop = true},
    };
    for (std::size_t i = 0; i < squares.size(); ++i) {
        CAPTURE(i);
        const Image expected = draw_square(*software, squares[i]);
        const Image drawn = draw_square(*gpu, squares[i]);
        // Floats round differently on each GPU, which moves an edge's coverage now and then.
        CHECK(differing(drawn, expected, 3) <= drawn.pixels.size() / 50);
        CHECK(difference(drawn, expected) <= 24);
    }
}

namespace {

// A 32 x 1 world, black but for one white pixel at x = 16, with a depth buffer of depth and a
// motion vector of motion (texture coordinates) at every pixel.
detail::HdrImage stripe() {
    detail::HdrImage world{.width = 32, .height = 1, .pixels = std::vector<float>(32 * 4, 0.0F)};
    for (std::size_t c = 0; c < 4; ++c) {
        world.pixels.at((16 * 4) + c) = 1.0F;
    }
    return world;
}

detail::HdrImage blur_stripe(const render::PostProcess& post, float depth,
                             std::array<float, 2> motion, std::array<detail::Float4, 4> moved,
                             bool without_motion = false) {
    const std::vector<float> depths(32, depth);
    std::vector<float> motions;
    for (int i = 0; i < 32; ++i) {
        motions.push_back(motion[0]);
        motions.push_back(motion[1]);
    }
    detail::HdrImage out;
    detail::run_motion_blur_pass(
        detail::motion_blur_uniforms(post, 32, 1, moved, {}, without_motion), stripe(), depths,
        without_motion ? std::span<const float>{} : std::span<const float>(motions), out);
    return out;
}

float at(const detail::HdrImage& image, std::size_t x) {
    return image.pixels.at(x * 4);
}

// Clip space moved right by dx: the reprojection of a camera that turned left.
std::array<detail::Float4, 4> moved_by(float dx) {
    return {detail::Float4{1.0F, 0.0F, 0.0F, 0.0F}, detail::Float4{0.0F, 1.0F, 0.0F, 0.0F},
            detail::Float4{0.0F, 0.0F, 1.0F, 0.0F}, detail::Float4{dx, 0.0F, 0.0F, 1.0F}};
}

} // namespace

TEST_CASE("motion blur averages each pixel along its motion, or the camera's for the sky") {
    const render::PostProcess post{.motion_blur = 1.0F, .motion_blur_max = 1.0F};
    // A motion of an eighth of the frame, 4 pixels: 8 points 0.5 pixels apart, centered on each
    // pixel, so the white pixel spreads over 16 +- 2 and the row keeps its light.
    const detail::HdrImage meshes = blur_stripe(post, 0.5F, {0.125F, 0.0F}, moved_by(0.0F));
    CHECK(at(meshes, 13) == 0.0F);
    CHECK(at(meshes, 14) == doctest::Approx(0.125F));
    CHECK(at(meshes, 16) == doctest::Approx(0.25F));
    CHECK(at(meshes, 17) == doctest::Approx(0.25F));
    CHECK(at(meshes, 18) == doctest::Approx(0.125F));
    CHECK(at(meshes, 19) == 0.0F);
    float sum = 0.0F;
    for (std::size_t x = 0; x < 32; ++x) {
        sum += at(meshes, x);
    }
    CHECK(sum == doctest::Approx(1.0F));
    // Where nothing drew (depth 0, the sky), or with no motion vectors at all, the camera's
    // move gives the motion: clip space moved by a quarter is texture space moved by an eighth.
    const detail::HdrImage sky = blur_stripe(post, 0.0F, {0.0F, 0.0F}, moved_by(0.25F));
    const detail::HdrImage none = blur_stripe(post, 0.5F, {0.0F, 0.0F}, moved_by(0.25F), true);
    for (std::size_t x = 0; x < 32; ++x) {
        CHECK(at(sky, x) == doctest::Approx(at(meshes, x)));
        CHECK(at(none, x) == doctest::Approx(at(meshes, x)));
    }
    // motion_blur halves it, and motion_blur_max caps it at a pixel's width (1/32 of the frame).
    const detail::HdrImage half = blur_stripe({.motion_blur = 0.5F, .motion_blur_max = 1.0F}, 0.5F,
                                              {0.125F, 0.0F}, moved_by(0.0F));
    CHECK(at(half, 16) == doctest::Approx(0.5F));
    CHECK(at(half, 14) == 0.0F);
    const detail::HdrImage capped = blur_stripe({.motion_blur = 1.0F, .motion_blur_max = 1.0F / 32},
                                                0.5F, {0.125F, 0.0F}, moved_by(0.0F));
    CHECK(at(capped, 16) == doctest::Approx(1.0F));
    // Still, the pixel stays as it was.
    const detail::HdrImage still = blur_stripe(post, 0.5F, {0.0F, 0.0F}, moved_by(0.0F));
    CHECK(at(still, 16) == 1.0F);
    CHECK(at(still, 15) == 0.0F);
}

TEST_CASE("the clustered renderer's motion blur smears moving meshes and a moving camera") {
    for (auto& device : forward_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const Image sharp = draw_square(*device, {.taa = false, .frames = 3, .step = 0.3F});
        const Image blurred =
            draw_square(*device, {.taa = false, .frames = 3, .step = 0.3F, .blur = 1.0F});
        // The square moves 3.2 pixels a frame: its left and right edges smear across them.
        CAPTURE(blended(sharp));
        CAPTURE(blended(blurred));
        CHECK(blended(blurred) > blended(sharp) + 40);
        CHECK(red(blurred, 16, 16) > 250);
        // It smears over the background beside it too: sharp, pixels 9 and 22 are background.
        CHECK(red(sharp, 9, 16) < 40);
        CHECK(red(sharp, 22, 16) < 40);
        CHECK(red(blurred, 9, 16) > 60);
        CHECK(red(blurred, 22, 16) > 60);
        // Still, or without where it was, nothing smears.
        const Image still = draw_square(*device, {.taa = false, .frames = 3, .blur = 1.0F});
        CHECK(difference(still, draw_square(*device, {.taa = false, .frames = 3})) <= 1);
        const Image lost = draw_square(
            *device, {.taa = false, .frames = 3, .step = 0.3F, .previous = false, .blur = 1.0F});
        CHECK(difference(lost, sharp) <= 1);
        // The camera's move smears it as much.
        const Image panned =
            draw_square(*device, {.taa = false, .frames = 3, .turn = 0.3F, .blur = 1.0F});
        CHECK(blended(panned) > blended(sharp) + 40);
        // A short motion_blur_max keeps it nearly sharp.
        const Image short_blur = draw_square(
            *device, {.taa = false, .frames = 3, .step = 0.3F, .blur = 1.0F, .blur_max = 0.01F});
        CHECK(blended(short_blur) < blended(blurred));
    }
}

TEST_CASE("GPUs draw motion blur as the software device does") {
    auto gpu = slash::test::gpu_device();
    if (gpu == nullptr) {
        MESSAGE("no GPU backend; skipped");
        return;
    }
    const auto software = render::create_software_device();
    const std::vector<Square> squares{
        {.taa = false, .frames = 3, .step = 0.3F, .blur = 1.0F},
        {.taa = false, .frames = 3, .turn = 0.3F, .blur = 0.5F},
        {.taa = false, .frames = 4, .step = 0.3F, .empty = 3, .blur = 1.0F},
        {.frames = 6, .step = 0.2F, .blur = 1.0F},
    };
    for (std::size_t i = 0; i < squares.size(); ++i) {
        CAPTURE(i);
        const Image expected = draw_square(*software, squares[i]);
        const Image drawn = draw_square(*gpu, squares[i]);
        CHECK(differing(drawn, expected, 3) <= drawn.pixels.size() / 50);
        CHECK(difference(drawn, expected) <= 24);
    }
}
