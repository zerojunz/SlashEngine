#include "../engine/render/src/mesh_shading.hpp"
#include "devices.hpp"

#include "slash/core/math.hpp"
#include "slash/core/sha256.hpp"
#include "slash/core/text.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/mesh.hpp"
#include "slash/render/texture_encoder.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace render = slash::render;
using render::Frame;
using render::Image;
using render::Material3D;
using render::MeshId;
using render::RenderDevice;
using render::TextureId;
using render::Vertex3D;
using Mat4 = std::array<float, 16>;
using Float3 = std::array<float, 3>;

namespace {

template <typename T>
std::string error_of(const slash::Result<T>& result) {
    return result.ok() ? "(succeeded)" : result.error().message;
}

Float3 scaled(const Float3& v, float s) {
    return {v[0] * s, v[1] * s, v[2] * s};
}
Float3 sum(const Float3& a, const Float3& b) {
    return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
}

std::vector<Vertex3D> quad(const Float3& center, const Float3& u, const Float3& up,
                           const Float3& normal, float size) {
    const auto corner = [&](float s, float t) {
        return Vertex3D{
            .position = sum(center, sum(scaled(u, s * size * 0.5F), scaled(up, t * size * 0.5F))),
            .normal = normal,
            .tangent = {u[0], u[1], u[2], 1.0F},
            .uv = {(s + 1.0F) * 0.5F, (1.0F - t) * 0.5F}};
    };
    const Vertex3D top_left = corner(-1.0F, 1.0F);
    const Vertex3D top_right = corner(1.0F, 1.0F);
    const Vertex3D bottom_right = corner(1.0F, -1.0F);
    const Vertex3D bottom_left = corner(-1.0F, -1.0F);
    return {top_left, top_right, bottom_right, top_left, bottom_right, bottom_left};
}

std::vector<Vertex3D> cube() {
    struct Face {
        Float3 normal;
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
    for (const Face& face : faces) {
        const std::vector<Vertex3D> side =
            quad(scaled(face.normal, 0.5F), face.u, face.up, face.normal, 1.0F);
        out.insert(out.end(), side.begin(), side.end());
    }
    return out;
}

Mat4 placed(float degrees, float x, float y, float z) {
    const slash::Vec2 turn = slash::cos_sin(degrees * 3.14159265F / 180.0F);
    return {static_cast<float>(turn.x), 0, static_cast<float>(-turn.y), 0, 0, 1, 0, 0,
            static_cast<float>(turn.y), 0, static_cast<float>(turn.x),  0, x, y, z, 1};
}

render::Scene3D lit_scene() {
    render::Scene3D scene;
    scene.camera = render::look_at({2.5F, 2.0F, 3.5F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 100.0F);
    scene.ambient = {0.2F, 0.2F, 0.3F};
    scene.ambient_energy = 0.5F;
    scene.lights = {
        {.type = render::LightType::Directional,
         .color = {1.0F, 0.95F, 0.9F},
         .direction = {-0.4F, -0.8F, -0.45F}},
        {.type = render::LightType::Omni,
         .color = {1.0F, 0.6F, 0.2F},
         .energy = 2.0F,
         .position = {1.4F, 0.6F, 1.2F},
         .range = 3.0F},
        {.type = render::LightType::Spot,
         .color = {0.3F, 0.6F, 1.0F},
         .energy = 3.0F,
         .position = {-1.5F, 2.0F, 0.5F},
         .direction = {0.3F, -1.0F, 0.0F},
         .range = 5.0F,
         .spot_angle = 30.0F},
    };
    return scene;
}

render::TextureDesc target_desc(std::uint32_t size) {
    return {.width = size, .height = size, .render_target = true};
}

std::vector<std::uint8_t> checker() {
    std::vector<std::uint8_t> texels;
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
            const bool dark = ((x / 2) + (y / 2)) % 2 == 0;
            const std::uint8_t alpha = x < 4 ? 0 : 255;
            texels.insert(texels.end(), {static_cast<std::uint8_t>(dark ? 60 : 230),
                                         static_cast<std::uint8_t>(dark ? 90 : 220),
                                         static_cast<std::uint8_t>(dark ? 50 : 200), alpha});
        }
    }
    return texels;
}

Image draw_everything(RenderDevice& device, std::uint32_t size,
                      render::RenderMethod method = render::RenderMethod::ForwardPlus) {
    auto target = device.create_texture(target_desc(size));
    REQUIRE(target.ok());
    const std::vector<std::uint8_t> texels = checker();
    auto texture =
        device.create_texture({.width = 8, .height = 8, .filter = render::Filter::Nearest}, texels);
    REQUIRE(texture.ok());
    auto box = device.create_mesh(cube(), {});
    REQUIRE(box.ok());
    const std::vector<Vertex3D> square = quad({0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 1.0F);
    const std::vector<Vertex3D> corners{square[0], square[1], square[2], square[5]};
    const std::vector<std::uint32_t> indices{0, 1, 2, 0, 2, 3};
    auto card = device.create_mesh(corners, indices);
    REQUIRE(card.ok());
    const std::vector<Vertex3D> ground =
        quad({0, -0.5F, 0}, {1, 0, 0}, {0, 0, -1}, {0, 1, 0}, 6.0F);
    auto floor = device.create_mesh(ground, {});
    REQUIRE(floor.ok());

    render::Scene3D scene = lit_scene();
    scene.method = method;
    auto began = device.begin_frame(
        {.target = target.value(), .clear = {0.05F, 0.05F, 0.1F, 1.0F}, .scene = scene});
    REQUIRE(began.ok());
    const Mat4 identity = placed(0.0F, 0.0F, 0.0F, 0.0F);
    CHECK(device
              .draw_mesh(floor.value(), identity,
                         {.albedo_texture = {.texture = texture.value(), .repeat = true},
                          .roughness = 0.8F,
                          .uv1_scale = {3.0F, 3.0F}})
              .ok());
    CHECK(
        device
            .draw_mesh(box.value(), placed(30.0F, 0.0F, 0.0F, 0.0F),
                       {.albedo = {0.8F, 0.25F, 0.2F, 1.0F}, .metallic = 0.3F, .roughness = 0.45F})
            .ok());
    CHECK(device
              .draw_mesh(box.value(), placed(10.0F, -1.2F, -0.25F, 1.0F),
                         {.albedo = {0.1F, 0.1F, 0.1F, 1.0F},
                          .emission = {0.2F, 0.8F, 0.3F},
                          .emission_energy = 1.5F})
              .ok());
    CHECK(device
              .draw_mesh(box.value(), placed(-20.0F, 1.3F, -0.25F, -1.2F),
                         {.albedo = {0.9F, 0.9F, 0.2F, 1.0F}, .unshaded = true})
              .ok());
    CHECK(device
              .draw_mesh(
                  card.value(), placed(0.0F, 0.6F, 0.2F, 1.2F),
                  {.albedo = {0.2F, 0.4F, 1.0F, 0.5F}, .transparency = render::Transparency::Alpha})
              .ok());
    CHECK(device
              .draw_mesh(card.value(), placed(35.0F, -0.4F, 0.6F, 1.3F),
                         {.albedo_texture = {.texture = texture.value()},
                          .transparency = render::Transparency::AlphaScissor,
                          .cull = render::CullMode::Disabled})
              .ok());
    CHECK(device.draw_mesh(card.value(), placed(180.0F, 0.0F, 1.2F, 0.0F), {}).ok());
    REQUIRE(device.end_frame().ok());
    auto image = device.read_texture(target.value());
    REQUIRE_MESSAGE(image.ok(), error_of(image));
    device.destroy_mesh(box.value());
    device.destroy_mesh(card.value());
    device.destroy_mesh(floor.value());
    device.destroy_texture(texture.value());
    device.destroy_texture(target.value());
    return image.value();
}

std::array<int, 4> pixel(const Image& image, std::uint32_t x, std::uint32_t y) {
    const std::size_t at = (std::size_t{y} * image.width + x) * 4;
    return {image.pixels.at(at), image.pixels.at(at + 1), image.pixels.at(at + 2),
            image.pixels.at(at + 3)};
}

}

TEST_CASE("perspective and orthogonal projections use reversed depth") {
    const Mat4 p = render::perspective(75.0F, 1.5F, 0.05F, 4000.0F);
    const float f = 1.0F / std::tan(37.5F * 3.14159265F / 180.0F);
    CHECK(p[0] == doctest::Approx(f / 1.5F));
    CHECK(p[5] == doctest::Approx(f));
    CHECK(p[11] == -1.0F);
    CHECK(p[15] == 0.0F);
    const auto depth_at = [](const Mat4& m, float distance) {
        const float z = (m[10] * -distance) + m[14];
        const float w = (m[11] * -distance) + m[15];
        return z / w;
    };
    CHECK(depth_at(p, 0.05F) == doctest::Approx(1.0F));
    CHECK(depth_at(p, 4000.0F) == doctest::Approx(0.0F).epsilon(1e-6));
    CHECK(render::Scene3D::perspective_default() ==
          render::perspective(75.0F, 1.0F, 0.05F, 4000.0F));

    const Mat4 o = render::orthogonal(10.0F, 2.0F, 1.0F, 101.0F);
    CHECK(o[0] == doctest::Approx(0.1F));
    CHECK(o[5] == doctest::Approx(0.2F));
    CHECK(o[15] == 1.0F);
    CHECK(depth_at(o, 1.0F) == doctest::Approx(1.0F));
    CHECK(depth_at(o, 101.0F) == doctest::Approx(0.0F));
}

TEST_CASE("frustum is set from a view's tangents, as an XR eye's projection") {
    const float t = std::tan(37.5F * 3.14159265F / 180.0F);
    const Mat4 symmetric = render::frustum(-t * 1.5F, t * 1.5F, -t, t, 0.05F, 4000.0F);
    const Mat4 p = render::perspective(75.0F, 1.5F, 0.05F, 4000.0F);
    for (std::size_t i = 0; i < 16; ++i) {
        CHECK(symmetric[i] == doctest::Approx(p[i]).epsilon(1e-5));
    }
    const Mat4 eye = render::frustum(-1.2F, 0.8F, -1.0F, 1.0F, 0.1F, 100.0F);
    const auto x_at = [&](float x, float distance) {
        return ((eye[0] * x) + (eye[8] * -distance)) / (eye[11] * -distance);
    };
    CHECK(x_at(0.0F, 2.0F) == doctest::Approx(0.2F));
    CHECK(x_at(-2.4F, 2.0F) == doctest::Approx(-1.0F));
    CHECK(x_at(1.6F, 2.0F) == doctest::Approx(1.0F));
}

TEST_CASE("look_at sees the target straight ahead, down -Z") {
    const Mat4 camera = render::look_at({0.0F, 0.0F, 5.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    CHECK(camera[14] == doctest::Approx(-5.0F));
    CHECK(camera[12] == doctest::Approx(0.0F));
    CHECK(camera[5] == doctest::Approx(1.0F));
    const Mat4 side = render::look_at({3.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    const float right_of_plus_z = side[8];
    CHECK(right_of_plus_z == doctest::Approx(-1.0F));
    CHECK(side[14] == doctest::Approx(-3.0F));
}

TEST_CASE("every device checks meshes, scenes and mesh draws") {
    std::vector<std::unique_ptr<RenderDevice>> devices = slash::test::drawing_devices();
    devices.push_back(render::create_null_device());
    for (auto& device : devices) {
        CAPTURE(render::backend_name(device->backend()));
        const std::vector<Vertex3D> triangle{
            {.position = {0, 0, 0}}, {.position = {1, 0, 0}}, {.position = {0, 1, 0}}};
        CHECK(error_of(device->create_mesh(std::span(triangle).first(2), {})) ==
              "a mesh without indices has a multiple of 3 vertices, not 2");
        CHECK(error_of(device->create_mesh(triangle, std::vector<std::uint32_t>{0, 1, 3})) ==
              "index 2 is 3, past the mesh's 3 vertices");
        std::vector<Vertex3D> broken = triangle;
        broken[1].normal[2] = std::numeric_limits<float>::quiet_NaN();
        CHECK(error_of(device->create_mesh(broken, {})) == "vertex 1's numbers are finite");
        auto mesh = device->create_mesh(triangle, {});
        REQUIRE(mesh.ok());
        auto target = device->create_texture(target_desc(8));
        REQUIRE(target.ok());

        render::Scene3D crowded;
        crowded.lights.resize(render::kMaxDirectionalLights3D + 1);
        CHECK(error_of(
                  device->begin_frame({.target = target.value(), .clear = {}, .scene = crowded})) ==
              "a scene takes up to 8 directional lights, not 9");
        crowded.lights.assign(render::kMaxClusteredLights3D + 1, {.type = render::LightType::Omni});
        CHECK(error_of(
                  device->begin_frame({.target = target.value(), .clear = {}, .scene = crowded})) ==
              "a scene takes up to 512 omni and spot lights, not 513");
        const Mat4 identity = placed(0.0F, 0.0F, 0.0F, 0.0F);
        REQUIRE(device->begin_frame({.target = target.value(), .clear = {}}).ok());
        CHECK(error_of(device->draw_mesh(mesh.value(), identity, {})) ==
              "draw_mesh needs a frame with a scene (Frame::scene)");
        REQUIRE(device->end_frame().ok());

        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {}, .scene = render::Scene3D{}})
                .ok());
        CHECK(error_of(device->draw_mesh(static_cast<MeshId>(99), identity, {})) == "no mesh 99");
        Mat4 infinite = identity;
        infinite[12] = std::numeric_limits<float>::infinity();
        CHECK(error_of(device->draw_mesh(mesh.value(), infinite, {})) ==
              "a mesh's transform is finite");
        CHECK(error_of(device->draw_mesh(
                  mesh.value(), identity,
                  {.albedo_texture = {.texture = static_cast<TextureId>(77)}})) == "no texture 77");
        CHECK(error_of(device->draw_mesh(mesh.value(), identity,
                                         {.normal_texture = {.texture = target.value()}})) ==
              "texture " + std::to_string(static_cast<std::uint32_t>(target.value())) +
                  " is this frame's target, so it can't be drawn with until the frame ends");
        CHECK(device->draw_mesh(mesh.value(), identity, {}).ok());
        CHECK(error_of(device->update_mesh(mesh.value(), triangle)).starts_with("update_mesh"));
        REQUIRE(device->end_frame().ok());
        CHECK(error_of(device->draw_mesh(mesh.value(), identity, {})) ==
              "draw_mesh needs a frame; call begin_frame first");
        CHECK(error_of(device->update_mesh(mesh.value(), std::span(triangle).first(2))) ==
              "a mesh's new vertices are as many as it has, 3, not 2");
        CHECK(error_of(device->update_mesh(mesh.value(), broken)) ==
              "vertex 1's numbers are finite");
        CHECK(error_of(device->update_mesh(static_cast<MeshId>(99), triangle)) == "no mesh 99");
        CHECK(device->update_mesh(mesh.value(), triangle).ok());
        device->destroy_mesh(mesh.value());
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {}, .scene = render::Scene3D{}})
                .ok());
        CHECK(error_of(device->draw_mesh(mesh.value(), identity, {})) ==
              "no mesh " + std::to_string(static_cast<std::uint32_t>(mesh.value())));
        const auto ended = device->end_frame();
        REQUIRE_MESSAGE(ended.ok(), error_of(ended));
        device->destroy_texture(target.value());
    }
}

TEST_CASE("each mesh draw is a draw of its own, counting its triangles") {
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto box = device->create_mesh(cube(), {});
        REQUIRE(box.ok());
        auto target = device->create_texture(target_desc(16));
        REQUIRE(target.ok());
        const render::Stats before = device->stats();
        REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .scene = lit_scene()})
                    .ok());
        REQUIRE(device->draw_mesh(box.value(), placed(0, 0, 0, 0), {}).ok());
        REQUIRE(device->draw_mesh(box.value(), placed(45, 0, 0, 0), {}).ok());
        device->destroy_mesh(box.value());
        REQUIRE(device->end_frame().ok());
        CHECK(device->stats().draws - before.draws == 2);
        CHECK(device->stats().triangles - before.triangles == 24);
        device->destroy_texture(target.value());
    }
}

TEST_CASE("every device lights a face by its formulas") {
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const std::vector<Vertex3D> square = quad({0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 2.0F);
        auto card = device->create_mesh(square, {});
        REQUIRE(card.ok());
        auto target = device->create_texture(target_desc(8));
        REQUIRE(target.ok());
        const auto shade = [&](const render::Scene3D& scene) {
            REQUIRE(
                device->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
            REQUIRE(device
                        ->draw_mesh(card.value(), placed(0, 0, 0, 0),
                                    {.albedo = {0.5F, 0.5F, 0.5F, 1.0F}})
                        .ok());
            REQUIRE(device->end_frame().ok());
            auto image = device->read_texture(target.value());
            REQUIRE_MESSAGE(image.ok(), error_of(image));
            return pixel(image.value(), 4, 4);
        };
        render::Scene3D scene;
        scene.camera = render::look_at({0, 0, 3}, {0, 0, 0}, {0, 1, 0});
        scene.lights = {{.direction = {0.0F, 0.0F, -1.0F}}};
        const std::array<int, 4> lit = shade(scene);
        CAPTURE(lit);
        CHECK(std::abs(lit[0] - 129) <= 1);
        CHECK(lit[0] == lit[1]);
        CHECK(lit[1] == lit[2]);
        CHECK(lit[3] == 255);
        scene.lights = {{.direction = {0.0F, 0.0F, 1.0F}}};
        scene.ambient = {0.5F, 0.5F, 0.5F};
        const std::array<int, 4> ambient = shade(scene);
        CAPTURE(ambient);
        CHECK(std::abs(ambient[0] - 61) <= 1);
        scene.lights = {{.direction = {0.0F, 0.0F, -1.0F}, .cull_mask = 2}};
        CHECK(shade(scene) == ambient);
        device->destroy_mesh(card.value());
        device->destroy_texture(target.value());
    }
}

TEST_CASE("nearer meshes hide farther ones whatever order they are drawn in") {
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const std::vector<Vertex3D> square = quad({0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 2.0F);
        auto card = device->create_mesh(square, {});
        REQUIRE(card.ok());
        auto target = device->create_texture(target_desc(16));
        REQUIRE(target.ok());
        render::Scene3D scene;
        scene.camera = render::look_at({0, 0, 3}, {0, 0, 0}, {0, 1, 0});
        scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 10.0F);
        for (const bool near_first : {true, false}) {
            CAPTURE(near_first);
            REQUIRE(
                device->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
            const Material3D red{.albedo = {1, 0, 0, 1}, .unshaded = true};
            const Material3D blue{.albedo = {0, 0, 1, 1}, .unshaded = true};
            const Mat4 near = placed(0, 0, 0, 0.5F);
            const Mat4 far = placed(0, 0, 0, -0.5F);
            if (near_first) {
                REQUIRE(device->draw_mesh(card.value(), near, red).ok());
                REQUIRE(device->draw_mesh(card.value(), far, blue).ok());
            } else {
                REQUIRE(device->draw_mesh(card.value(), far, blue).ok());
                REQUIRE(device->draw_mesh(card.value(), near, red).ok());
            }
            REQUIRE(device->end_frame().ok());
            auto image = device->read_texture(target.value());
            REQUIRE_MESSAGE(image.ok(), error_of(image));
            CHECK(pixel(image.value(), 8, 8) == std::array<int, 4>{255, 0, 0, 255});
        }
        device->destroy_mesh(card.value());
        device->destroy_texture(target.value());
    }
}

TEST_CASE("cull modes hide back faces, front faces or neither") {
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const std::vector<Vertex3D> square = quad({0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 2.0F);
        auto card = device->create_mesh(square, {});
        REQUIRE(card.ok());
        auto target = device->create_texture(target_desc(8));
        REQUIRE(target.ok());
        render::Scene3D scene;
        scene.camera = render::look_at({0, 0, 3}, {0, 0, 0}, {0, 1, 0});
        for (const auto cull :
             {render::CullMode::Back, render::CullMode::Front, render::CullMode::Disabled}) {
            for (const float turn : {0.0F, 180.0F}) {
                CAPTURE(static_cast<int>(cull));
                CAPTURE(turn);
                REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .scene = scene})
                            .ok());
                REQUIRE(device
                            ->draw_mesh(card.value(), placed(turn, 0, 0, 0),
                                        {.albedo = {1, 1, 1, 1}, .unshaded = true, .cull = cull})
                            .ok());
                REQUIRE(device->end_frame().ok());
                auto image = device->read_texture(target.value());
                REQUIRE_MESSAGE(image.ok(), error_of(image));
                const bool facing = turn == 0.0F;
                const bool shown = cull == render::CullMode::Disabled ||
                                   (cull == render::CullMode::Back) == facing;
                CHECK(pixel(image.value(), 4, 4)[0] == (shown ? 255 : 0));
            }
        }
        device->destroy_mesh(card.value());
        device->destroy_texture(target.value());
    }
}

TEST_CASE("2D draws go over a frame's meshes") {
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto box = device->create_mesh(cube(), {});
        REQUIRE(box.ok());
        auto target = device->create_texture(target_desc(16));
        REQUIRE(target.ok());
        REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .scene = lit_scene()})
                    .ok());
        REQUIRE(device
                    ->draw_mesh(box.value(), placed(0, 0, 0, 0),
                                {.albedo = {0, 1, 0, 1}, .unshaded = true})
                    .ok());
        const std::vector<render::Vertex2D> corner{
            {.x = 0, .y = 0, .rgba = {255, 0, 255, 255}},
            {.x = 8, .y = 0, .rgba = {255, 0, 255, 255}},
            {.x = 0, .y = 8, .rgba = {255, 0, 255, 255}},
            {.x = 8, .y = 0, .rgba = {255, 0, 255, 255}},
            {.x = 8, .y = 8, .rgba = {255, 0, 255, 255}},
            {.x = 0, .y = 8, .rgba = {255, 0, 255, 255}},
        };
        REQUIRE(device->draw(TextureId::None, corner).ok());
        REQUIRE(device->end_frame().ok());
        auto image = device->read_texture(target.value());
        REQUIRE_MESSAGE(image.ok(), error_of(image));
        CHECK(pixel(image.value(), 2, 2) == std::array<int, 4>{255, 0, 255, 255});
        CHECK(pixel(image.value(), 8, 8) == std::array<int, 4>{0, 255, 0, 255});
        device->destroy_mesh(box.value());
        device->destroy_texture(target.value());
    }
}

TEST_CASE("GPUs draw meshes as the software device does") {
    const auto software = render::create_software_device();
    const Image forward = draw_everything(*software, 96);
    const Image compatibility = draw_everything(*software, 96, render::RenderMethod::Compatibility);
    for (auto& device : slash::test::hardware_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const bool opengl = device->backend() == render::Backend::OpenGl ||
                            device->backend() == render::Backend::OpenGlEs;
        const Image& expected = opengl ? compatibility : forward;
        const Image image = draw_everything(*device, 96);
        int differing = 0;
        int worst = 0;
        std::string first;
        for (std::uint32_t y = 0; y < image.height; ++y) {
            for (std::uint32_t x = 0; x < image.width; ++x) {
                const std::array<int, 4> a = pixel(image, x, y);
                const std::array<int, 4> b = pixel(expected, x, y);
                int most = 0;
                for (std::size_t c = 0; c < 4; ++c) {
                    most = std::max(most, std::abs(a.at(c) - b.at(c)));
                }
                if (most > 2) {
                    if (differing == 0) {
                        first = "(" + std::to_string(x) + ", " + std::to_string(y) + ")";
                    }
                    ++differing;
                }
                worst = std::max(worst, most);
            }
        }
        CAPTURE(first);
        CAPTURE(worst);
        CHECK(differing <= 20);
        if (differing > 20) {
            auto drawn = render::encode_png(image);
            auto wanted = render::encode_png(expected);
            REQUIRE(drawn.ok());
            REQUIRE(wanted.ok());
            MESSAGE("drawn, as a base64 PNG: " << slash::base64_encode(drawn.value()));
            MESSAGE("expected, as a base64 PNG: " << slash::base64_encode(wanted.value()));
        }
    }
}

TEST_CASE("every device draws a mesh's LODs from their own indices") {
    std::vector<std::unique_ptr<RenderDevice>> devices = slash::test::drawing_devices();
    devices.push_back(render::create_null_device());
    const std::vector<Vertex3D> square = quad({0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 1.0F);
    const std::vector<Vertex3D> corners{square[0], square[1], square[2], square[5]};
    const std::vector<std::uint32_t> indices{0, 1, 2, 0, 2, 3};
    const std::vector<std::uint32_t> upper_right{0, 1, 2};
    const std::array<std::span<const std::uint32_t>, 1> lods{upper_right};
    for (auto& device : devices) {
        CAPTURE(render::backend_name(device->backend()));
        const std::vector<std::uint32_t> two{0, 1};
        const std::vector<std::uint32_t> past{0, 1, 9};
        CHECK(error_of(device->create_mesh(corners, indices,
                                           std::array<std::span<const std::uint32_t>, 1>{two})) ==
              "a mesh's LOD 1 has a multiple of 3 indices, more than none, not 2");
        CHECK(error_of(device->create_mesh(corners, indices,
                                           std::array<std::span<const std::uint32_t>, 1>{past})) ==
              "index 2 of LOD 1 is 9, past the mesh's 4 vertices");
        auto card = device->create_mesh(corners, indices, lods);
        REQUIRE_MESSAGE(card.ok(), error_of(card));
        auto unindexed = device->create_mesh(square, {}, lods);
        REQUIRE_MESSAGE(unindexed.ok(), error_of(unindexed));
        auto target = device->create_texture(target_desc(16));
        REQUIRE(target.ok());
        render::Scene3D scene;
        scene.camera = render::look_at({0.0F, 0.0F, 1.2F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 10.0F);
        const Material3D white{.albedo = {1.0F, 1.0F, 1.0F, 1.0F}, .unshaded = true};
        const Mat4 identity = placed(0.0F, 0.0F, 0.0F, 0.0F);
        for (const MeshId mesh : {card.value(), unindexed.value()}) {
            for (const std::uint32_t lod : {0U, 1U}) {
                CAPTURE(lod);
                const render::Stats before = device->stats();
                REQUIRE(device
                            ->begin_frame({.target = target.value(),
                                           .clear = {0.0F, 0.0F, 0.0F, 1.0F},
                                           .scene = scene})
                            .ok());
                REQUIRE(device
                            ->draw_mesh(mesh, identity, white, 1, render::ShadowCasting::On,
                                        std::nullopt, lod)
                            .ok());
                CHECK(error_of(device->draw_mesh(mesh, identity, white, 1,
                                                 render::ShadowCasting::On, std::nullopt, 2)) ==
                      "a mesh with 1 LODs has no LOD 2");
                REQUIRE(device->end_frame().ok());
                CHECK(device->stats().triangles - before.triangles == (lod == 0 ? 2 : 1));
                if (device->backend() == render::Backend::Null) {
                    continue;
                }
                const auto image = device->read_texture(target.value());
                REQUIRE(image.ok());
                CHECK(pixel(image.value(), 11, 4) == std::array{255, 255, 255, 255});
                CHECK(pixel(image.value(), 4, 11) ==
                      (lod == 0 ? std::array{255, 255, 255, 255} : std::array{0, 0, 0, 255}));
            }
        }
        device->destroy_mesh(card.value());
        device->destroy_mesh(unindexed.value());
        device->destroy_texture(target.value());
    }
}

TEST_CASE("every device replaces a mesh's indices and draws them as a new mesh would") {
    std::vector<std::unique_ptr<RenderDevice>> devices = slash::test::drawing_devices();
    devices.push_back(render::create_null_device());
    const std::vector<Vertex3D> square = quad({0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 1.0F);
    const std::vector<Vertex3D> corners{square[0], square[1], square[2], square[5]};
    const std::vector<std::uint32_t> upper_right{0, 1, 2};
    const std::vector<std::uint32_t> both{0, 1, 2, 0, 2, 3};
    const std::vector<std::uint32_t> lower_left{0, 2, 3};
    const std::array<std::span<const std::uint32_t>, 1> lods{upper_right};
    for (auto& device : devices) {
        CAPTURE(render::backend_name(device->backend()));
        auto target = device->create_texture(target_desc(16));
        REQUIRE(target.ok());
        render::Scene3D scene;
        scene.camera = render::look_at({0.0F, 0.0F, 1.2F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 10.0F);
        const Material3D white{.albedo = {1.0F, 1.0F, 1.0F, 1.0F}, .unshaded = true};
        const Mat4 identity = placed(0.0F, 0.0F, 0.0F, 0.0F);
        const auto drawn = [&](MeshId mesh) {
            const render::Stats before = device->stats();
            REQUIRE(device
                        ->begin_frame({.target = target.value(),
                                       .clear = {0.0F, 0.0F, 0.0F, 1.0F},
                                       .scene = scene})
                        .ok());
            REQUIRE(device->draw_mesh(mesh, identity, white).ok());
            REQUIRE(device->end_frame().ok());
            std::pair<std::uint64_t, Image> out{device->stats().triangles - before.triangles, {}};
            if (device->backend() != render::Backend::Null) {
                auto image = device->read_texture(target.value());
                REQUIRE(image.ok());
                out.second = std::move(image).value();
            }
            return out;
        };

        auto mesh = device->create_mesh(corners, upper_right, lods);
        REQUIRE_MESSAGE(mesh.ok(), error_of(mesh));
        CHECK(error_of(device->update_mesh_indices(mesh.value(), {})) ==
              "a mesh's new indices are a multiple of 3, more than none, not 0");
        CHECK(error_of(device->update_mesh_indices(
                  mesh.value(), std::span<const std::uint32_t>(both).first(4))) ==
              "a mesh's new indices are a multiple of 3, more than none, not 4");
        CHECK(error_of(
                  device->update_mesh_indices(mesh.value(), std::vector<std::uint32_t>{0, 1, 4})) ==
              "index 2 is 4, past the mesh's 4 vertices");
        CHECK(error_of(device->update_mesh_indices(static_cast<MeshId>(99), both)) == "no mesh 99");
        CHECK(drawn(mesh.value()).first == 1);

        for (const std::vector<std::uint32_t>* indices : {&both, &lower_left, &both}) {
            CAPTURE(indices->size());
            REQUIRE_MESSAGE(device->update_mesh_indices(mesh.value(), *indices).ok(),
                            error_of(device->update_mesh_indices(mesh.value(), *indices)));
            auto fresh = device->create_mesh(corners, *indices);
            REQUIRE(fresh.ok());
            const auto replaced = drawn(mesh.value());
            const auto made = drawn(fresh.value());
            CHECK(replaced.first == indices->size() / 3);
            CHECK(replaced.first == made.first);
            CHECK(replaced.second.pixels == made.second.pixels);
            device->destroy_mesh(fresh.value());
        }
        std::vector<std::uint32_t> many;
        for (int t = 0; t < 1001; ++t) {
            many.insert(many.end(), {0, 1, 2});
        }
        REQUIRE(device->update_mesh_indices(mesh.value(), many).ok());
        CHECK(drawn(mesh.value()).first == 1001);
        REQUIRE(device->update_mesh_indices(mesh.value(), both).ok());
        REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        CHECK(error_of(device->draw_mesh(mesh.value(), identity, white, 1,
                                         render::ShadowCasting::On, std::nullopt, 1)) ==
              "a mesh with 0 LODs has no LOD 1");
        CHECK(error_of(device->update_mesh_indices(mesh.value(), both))
                  .starts_with("update_mesh_indices"));
        REQUIRE(device->end_frame().ok());
        device->destroy_mesh(mesh.value());
        device->destroy_texture(target.value());
    }
}

namespace {

int srgb_byte(float linear) {
    const double s = linear <= 0.0031308F ? linear * 12.92
                                          : (1.055 * std::pow(double{linear}, 1.0 / 2.4)) - 0.055;
    return static_cast<int>(std::lround(std::clamp(s, 0.0, 1.0) * 255.0));
}

double linear_of(int byte) {
    const double s = byte / 255.0;
    return s <= 0.04045 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
}

std::vector<Vertex3D> sphere(const Float3& center, float radius) {
    constexpr int kRings = 16;
    constexpr int kSegments = 24;
    const auto corner = [&](int ring, int segment) {
        const double theta = std::numbers::pi * ring / kRings;
        const double phi = 2.0 * std::numbers::pi * segment / kSegments;
        const Float3 n{static_cast<float>(std::sin(theta) * std::cos(phi)),
                       static_cast<float>(std::cos(theta)),
                       static_cast<float>(std::sin(theta) * std::sin(phi))};
        return Vertex3D{
            .position = sum(center, scaled(n, radius)),
            .normal = n,
            .tangent = {static_cast<float>(-std::sin(phi)), 0.0F, static_cast<float>(std::cos(phi)),
                        1.0F},
            .uv = {static_cast<float>(segment) / kSegments, static_cast<float>(ring) / kRings}};
    };
    std::vector<Vertex3D> out;
    for (int ring = 0; ring < kRings; ++ring) {
        for (int segment = 0; segment < kSegments; ++segment) {
            const Vertex3D a = corner(ring, segment);
            const Vertex3D b = corner(ring, segment + 1);
            const Vertex3D c = corner(ring + 1, segment + 1);
            const Vertex3D d = corner(ring + 1, segment);
            out.insert(out.end(), {a, b, c, a, c, d});
        }
    }
    return out;
}

Image draw_layers(RenderDevice& device, std::uint32_t size, render::RenderMethod method) {
    auto target = device.create_texture(target_desc(size));
    REQUIRE(target.ok());
    auto ball = device.create_mesh(sphere({0.0F, 0.0F, 0.0F}, 0.6F), {});
    REQUIRE(ball.ok());
    render::Scene3D scene;
    scene.method = method;
    scene.camera = render::look_at({0.0F, 0.4F, 4.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(45.0F, 1.0F, 0.1F, 100.0F);
    scene.ambient = {0.1F, 0.1F, 0.15F};
    scene.lights = {{.type = render::LightType::Directional,
                     .color = {1.0F, 0.95F, 0.9F},
                     .direction = {-0.5F, -0.4F, -0.75F}},
                    {.type = render::LightType::Omni,
                     .color = {0.4F, 0.6F, 1.0F},
                     .energy = 3.0F,
                     .position = {1.5F, 1.0F, 1.5F},
                     .range = 4.0F}};
    scene.sky.kind = render::SkyKind::Procedural;
    scene.radiance = {.kind = render::SkyKind::Procedural,
                      .size = 32,
                      .ambient = true,
                      .ambient_mix = 0.5F,
                      .reflections = true};
    REQUIRE(device
                .begin_frame(
                    {.target = target.value(), .clear = {0.05F, 0.05F, 0.1F, 1.0F}, .scene = scene})
                .ok());
    const render::CullMode both = render::CullMode::Disabled;
    CHECK(device
              .draw_mesh(ball.value(), placed(0.0F, -1.4F, 0.0F, 0.0F),
                         {.albedo = {0.8F, 0.5F, 0.4F, 1.0F},
                          .roughness = 0.6F,
                          .cull = both,
                          .rim = 0.8F,
                          .rim_tint = 0.3F})
              .ok());
    CHECK(device
              .draw_mesh(ball.value(), placed(0.0F, 0.0F, 0.0F, 0.0F),
                         {.albedo = {0.6F, 0.1F, 0.1F, 1.0F},
                          .roughness = 0.7F,
                          .cull = both,
                          .clearcoat = 1.0F,
                          .clearcoat_roughness = 0.3F})
              .ok());
    CHECK(device
              .draw_mesh(ball.value(), placed(0.0F, 1.4F, 0.0F, 0.0F),
                         {.albedo = {0.7F, 0.6F, 0.4F, 1.0F},
                          .metallic = 0.8F,
                          .roughness = 0.4F,
                          .cull = both,
                          .anisotropy = 0.7F})
              .ok());
    REQUIRE(device.end_frame().ok());
    auto image = device.read_texture(target.value());
    REQUIRE_MESSAGE(image.ok(), error_of(image));
    device.destroy_mesh(ball.value());
    device.destroy_texture(target.value());
    return image.value();
}

}

TEST_CASE("every device lights a rim, a clearcoat and anisotropy by its formulas") {
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const std::vector<Vertex3D> square = quad({0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 2.0F);
        auto card = device->create_mesh(square, {});
        REQUIRE(card.ok());
        auto target = device->create_texture(target_desc(9));
        REQUIRE(target.ok());
        const auto shade = [&](const render::Scene3D& scene, const render::Material3D& material) {
            REQUIRE(
                device->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
            REQUIRE(device->draw_mesh(card.value(), placed(0, 0, 0, 0), material).ok());
            REQUIRE(device->end_frame().ok());
            auto image = device->read_texture(target.value());
            REQUIRE_MESSAGE(image.ok(), error_of(image));
            return pixel(image.value(), 4, 4);
        };
        render::Scene3D scene;
        scene.camera = render::look_at({0, 0, 3}, {0, 0, 0}, {0, 1, 0});
        render::Material3D material{.albedo = {0.5F, 0.5F, 0.5F, 1.0F}};

        scene.lights = {{.direction = {0.1F, 0.0F, 0.995F}}};
        CHECK(shade(scene, material)[0] == 0);
        material.rim = 1.0F;
        constexpr float kAlbedo = 0.21404F;
        constexpr float kPi = std::numbers::pi_v<float>;
        std::array<int, 4> rim = shade(scene, material);
        CAPTURE(rim);
        CHECK(std::abs(rim[0] - srgb_byte(kPi * kAlbedo)) <= 2);
        material.rim_tint = 1.0F;
        rim = shade(scene, material);
        CHECK(std::abs(rim[0] - srgb_byte(kPi * kAlbedo * kAlbedo)) <= 2);
        material.rim = 0.0F;

        scene.lights = {{.direction = {0.0F, 0.0F, -1.0F}}};
        const std::array<int, 4> plain = shade(scene, material);
        material.clearcoat = 0.25F;
        material.clearcoat_roughness = 1.0F;
        const std::array<int, 4> coated = shade(scene, material);
        CAPTURE(plain);
        CAPTURE(coated);
        const double coat =
            std::numbers::pi * 0.5 * 0.25 * (0.25 / 1.0001) * 0.04 / (0.01 * std::numbers::pi);
        CHECK(linear_of(coated[0]) - linear_of(plain[0]) == doctest::Approx(coat).epsilon(0.08));
        material.clearcoat = 0.0F;

        material.roughness = 0.4F;
        render::Scene3D along = scene;
        along.lights = {{.direction = {-0.5F, 0.0F, -0.866F}}};
        render::Scene3D across = scene;
        across.lights = {{.direction = {0.0F, -0.5F, -0.866F}}};
        CHECK(std::abs(shade(along, material)[0] - shade(across, material)[0]) <= 1);
        material.anisotropy = 0.8F;
        const int stretched = shade(along, material)[0];
        const int narrowed = shade(across, material)[0];
        CAPTURE(stretched);
        CAPTURE(narrowed);
        CHECK(stretched > narrowed + 10);
        device->destroy_mesh(card.value());
        device->destroy_texture(target.value());
    }
}

TEST_CASE("GPUs draw rims, clearcoats and anisotropy as the software device does") {
    const auto software = render::create_software_device();
    const Image forward = draw_layers(*software, 96, render::RenderMethod::ForwardPlus);
    const Image compatibility = draw_layers(*software, 96, render::RenderMethod::Compatibility);
    CHECK(forward.pixels != compatibility.pixels);
    for (auto& device : slash::test::hardware_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const bool opengl = device->backend() == render::Backend::OpenGl ||
                            device->backend() == render::Backend::OpenGlEs;
        const Image& expected = opengl ? compatibility : forward;
        const Image image = draw_layers(*device, 96, render::RenderMethod::ForwardPlus);
        int differing = 0;
        int worst = 0;
        for (std::uint32_t y = 0; y < image.height; ++y) {
            for (std::uint32_t x = 0; x < image.width; ++x) {
                const std::array<int, 4> a = pixel(image, x, y);
                const std::array<int, 4> b = pixel(expected, x, y);
                int most = 0;
                for (std::size_t c = 0; c < 4; ++c) {
                    most = std::max(most, std::abs(a.at(c) - b.at(c)));
                }
                differing += most > 2 ? 1 : 0;
                worst = std::max(worst, most);
            }
        }
        CAPTURE(worst);
        CHECK(differing <= 20);
    }
}

TEST_CASE("anisotropic filtering preserves stripe contrast on a grazing plane") {
    constexpr std::uint32_t kSize = 64;
    Image base{.width = kSize, .height = kSize, .pixels = {}};
    base.pixels.reserve(std::size_t{kSize} * kSize * 4U);
    for (std::uint32_t y = 0; y < kSize; ++y) {
        for (std::uint32_t x = 0; x < kSize; ++x) {
            const std::uint8_t v = ((x / 2U) % 2U) == 0U ? 255 : 0;
            base.pixels.insert(base.pixels.end(), {v, v, v, 255});
        }
    }
    auto chain = render::generate_mip_chain(base, {.mode = render::MipMode::Linear});
    REQUIRE(chain.ok());

    const auto draw_grazing = [&](RenderDevice& device, std::uint8_t aniso) -> Image {
        auto target = device.create_texture(target_desc(128));
        REQUIRE(target.ok());
        auto texture = device.create_texture({.width = kSize,
                                              .height = kSize,
                                              .filter = render::Filter::Linear,
                                              .mip_levels = 0,
                                              .max_anisotropy = aniso},
                                             chain.value());
        REQUIRE(texture.ok());
        const std::vector<Vertex3D> ground = quad({0.0F, 0.0F, -25.0F}, {1.0F, 0.0F, 0.0F},
                                                  {0.0F, 0.0F, -1.0F}, {0.0F, 1.0F, 0.0F}, 60.0F);
        auto floor = device.create_mesh(ground, {});
        REQUIRE(floor.ok());

        render::Scene3D scene;
        scene.camera =
            render::look_at({0.0F, 0.6F, 2.0F}, {0.0F, 0.0F, -25.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(50.0F, 1.0F, 0.1F, 100.0F);
        scene.ambient = {1.0F, 1.0F, 1.0F};
        scene.ambient_energy = 1.0F;
        REQUIRE(device.begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        REQUIRE(device
                    .draw_mesh(floor.value(), placed(0.0F, 0.0F, 0.0F, 0.0F),
                               {.albedo_texture = {.texture = texture.value(), .repeat = true},
                                .roughness = 1.0F,
                                .unshaded = true,
                                .uv1_scale = {6.0F, 18.0F}})
                    .ok());
        REQUIRE(device.end_frame().ok());
        auto image = device.read_texture(target.value());
        REQUIRE(image.ok());
        device.destroy_mesh(floor.value());
        device.destroy_texture(texture.value());
        device.destroy_texture(target.value());
        return std::move(image).value();
    };

    const auto row_contrast = [](const Image& image, std::uint32_t y) -> int {
        int lo = 255;
        int hi = 0;
        for (std::uint32_t x = 16; x < image.width - 16; ++x) {
            const int v = pixel(image, x, y)[0];
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
        return hi - lo;
    };

    std::vector<std::unique_ptr<RenderDevice>> devices = slash::test::hardware_devices();
    devices.push_back(render::create_software_device());
    for (auto& device : devices) {
        CAPTURE(render::backend_name(device->backend()));
        const Image iso = draw_grazing(*device, 1);
        const Image aniso = draw_grazing(*device, 16);
        int best_gain = -255;
        int iso_at_best = 0;
        int aniso_at_best = 0;
        for (std::uint32_t y = 64; y < 96; ++y) {
            const int c_iso = row_contrast(iso, y);
            const int c_aniso = row_contrast(aniso, y);
            if (c_aniso - c_iso > best_gain) {
                best_gain = c_aniso - c_iso;
                iso_at_best = c_iso;
                aniso_at_best = c_aniso;
            }
        }
        CAPTURE(iso_at_best);
        CAPTURE(aniso_at_best);
        CAPTURE(best_gain);
        if (device->backend() == render::Backend::Metal ||
            device->backend() == render::Backend::Vulkan ||
            device->backend() == render::Backend::D3D12 ||
            device->backend() == render::Backend::Software) {
            CHECK(aniso_at_best > iso_at_best + 20);
        } else {
            CHECK(aniso_at_best >= iso_at_best);
        }
    }
}

TEST_CASE("sRGB textures filter in linear light without double-gamma on 3D meshes") {
    constexpr std::uint32_t kSize = 8;
    std::vector<std::uint8_t> checker;
    checker.reserve(std::size_t{kSize} * kSize * 4U);
    for (std::uint32_t y = 0; y < kSize; ++y) {
        for (std::uint32_t x = 0; x < kSize; ++x) {
            const std::uint8_t v = ((x + y) % 2U) == 0U ? 255 : 0;
            checker.insert(checker.end(), {v, v, v, 255});
        }
    }
    std::vector<std::uint8_t> solid_mid;
    solid_mid.reserve(std::size_t{kSize} * kSize * 4U);
    for (std::size_t i = 0; i < std::size_t{kSize} * kSize; ++i) {
        solid_mid.insert(solid_mid.end(), {188, 188, 188, 255});
    }

    const auto render_quad = [&](RenderDevice& device, render::TextureFormat format,
                                 const std::vector<std::uint8_t>& texels, bool srgb,
                                 bool as_emission) -> Image {
        auto target = device.create_texture(
            {.width = 8, .height = 8, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        auto mesh = device.create_mesh(quad({0.0F, 0.0F, 0.0F}, {1.0F, 0.0F, 0.0F},
                                            {0.0F, 1.0F, 0.0F}, {0.0F, 0.0F, 1.0F}, 2.0F),
                                       {});
        REQUIRE(mesh.ok());
        std::vector<std::uint8_t> upload = texels;
        if (render::is_compressed(format)) {
            auto encoded = render::encode_mip_texels(format, kSize, kSize, texels, srgb);
            REQUIRE_MESSAGE(encoded.ok(), error_of(encoded));
            upload = std::move(encoded).value();
        }
        auto tex = device.create_texture({.width = kSize,
                                          .height = kSize,
                                          .filter = render::Filter::Linear,
                                          .render_target = false,
                                          .format = format,
                                          .mip_levels = 1,
                                          .srgb = srgb},
                                         upload);
        REQUIRE_MESSAGE(tex.ok(), error_of(tex));
        render::Scene3D scene;
        scene.camera = render::look_at({0.0F, 0.0F, 2.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(50.0F, 1.0F, 0.1F, 10.0F);
        scene.ambient = {0.0F, 0.0F, 0.0F};
        scene.ambient_energy = 0.0F;
        Material3D mat;
        if (as_emission) {
            mat.albedo = {0.0F, 0.0F, 0.0F, 1.0F};
            mat.emission = {0.0F, 0.0F, 0.0F};
            mat.emission_energy = 1.0F;
            mat.emission_texture = {.texture = tex.value(), .repeat = true};
            mat.unshaded = false;
        } else {
            mat.albedo = {1.0F, 1.0F, 1.0F, 1.0F};
            mat.albedo_texture = {.texture = tex.value(), .repeat = true};
            mat.unshaded = true;
        }
        REQUIRE(device.begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        REQUIRE(device.draw_mesh(mesh.value(), placed(0.0F, 0.0F, 0.0F, 0.0F), mat).ok());
        REQUIRE(device.end_frame().ok());
        auto image = device.read_texture(target.value());
        REQUIRE(image.ok());
        device.destroy_mesh(mesh.value());
        device.destroy_texture(tex.value());
        device.destroy_texture(target.value());
        return std::move(image).value();
    };

    const auto draw_checker_half = [&](RenderDevice& device, bool srgb) -> Image {
        auto target = device.create_texture(
            {.width = 8, .height = 8, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        std::vector<Vertex3D> verts = quad({0.0F, 0.0F, 0.0F}, {1.0F, 0.0F, 0.0F},
                                           {0.0F, 1.0F, 0.0F}, {0.0F, 0.0F, 1.0F}, 2.0F);
        for (Vertex3D& v : verts) {
            v.uv = {1.0F / static_cast<float>(kSize), 1.0F / static_cast<float>(kSize)};
        }
        auto mesh = device.create_mesh(verts, {});
        REQUIRE(mesh.ok());
        auto tex = device.create_texture({.width = kSize,
                                          .height = kSize,
                                          .filter = render::Filter::Linear,
                                          .render_target = false,
                                          .format = render::TextureFormat::Rgba8,
                                          .mip_levels = 1,
                                          .srgb = srgb},
                                         checker);
        REQUIRE_MESSAGE(tex.ok(), error_of(tex));
        render::Scene3D scene;
        scene.camera = render::look_at({0.0F, 0.0F, 2.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(50.0F, 1.0F, 0.1F, 10.0F);
        Material3D mat;
        mat.albedo = {1.0F, 1.0F, 1.0F, 1.0F};
        mat.albedo_texture = {.texture = tex.value(), .repeat = true};
        mat.unshaded = true;
        REQUIRE(device.begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        REQUIRE(device.draw_mesh(mesh.value(), placed(0.0F, 0.0F, 0.0F, 0.0F), mat).ok());
        REQUIRE(device.end_frame().ok());
        auto image = device.read_texture(target.value());
        REQUIRE(image.ok());
        device.destroy_mesh(mesh.value());
        device.destroy_texture(tex.value());
        device.destroy_texture(target.value());
        return std::move(image).value();
    };

    std::vector<std::unique_ptr<RenderDevice>> devices = slash::test::hardware_devices();
    devices.push_back(render::create_software_device());
    for (const auto& device : devices) {
        CAPTURE(render::backend_name(device->backend()));
        const Image lin_filtered = draw_checker_half(*device, true);
        const int mid_srgb = pixel(lin_filtered, 4, 4)[0];
        CAPTURE(mid_srgb);
        CHECK(std::abs(mid_srgb - 188) <= 3);

        const Image unorm_filtered = draw_checker_half(*device, false);
        const int mid_unorm = pixel(unorm_filtered, 4, 4)[0];
        CAPTURE(mid_unorm);
        CHECK(std::abs(mid_unorm - 128) <= 3);

        const Image albedo_out =
            render_quad(*device, render::TextureFormat::Rgba8, solid_mid, true, false);
        CHECK(std::abs(pixel(albedo_out, 4, 4)[0] - 188) <= 3);

        const Image emission_out =
            render_quad(*device, render::TextureFormat::Rgba8, solid_mid, true, true);
        CHECK(std::abs(pixel(emission_out, 4, 4)[0] - 188) <= 3);

        for (const render::TextureFormat format :
             {render::TextureFormat::Bc7, render::TextureFormat::Astc4x4}) {
            CAPTURE(render::texture_format_name(format));
            const Image compressed_out = render_quad(*device, format, solid_mid, true, false);
            CHECK(std::abs(pixel(compressed_out, 4, 4)[0] - 188) <= 3);
        }
    }
}

TEST_CASE("apply_mesh_srgb_flags sets non-terrain, virtual and layered terrain bits") {
    using render::detail::apply_mesh_srgb_flags;
    using render::detail::kMeshAlbedoTextureSrgb;
    using render::detail::kMeshEmissionTextureSrgb;
    using render::detail::kMeshTerrainAlbedoSrgb;
    using render::detail::MeshSurfaceUniforms;

    const auto is_srgb = [](TextureId id) {
        return id == TextureId{1} || id == TextureId{3} || id == TextureId{5};
    };

    MeshSurfaceUniforms none_out{};
    const Material3D none_mat;
    apply_mesh_srgb_flags(none_out, none_mat, is_srgb);
    CHECK(none_out.options[0] == 0U);
    CHECK(none_out.options[3] == 0U);

    MeshSurfaceUniforms unorm_out{};
    Material3D unorm_mat;
    unorm_mat.albedo_texture.texture = TextureId{2};
    unorm_mat.emission_texture.texture = TextureId{4};
    apply_mesh_srgb_flags(unorm_out, unorm_mat, is_srgb);
    CHECK(unorm_out.options[0] == 0U);
    CHECK(unorm_out.options[3] == 0U);

    MeshSurfaceUniforms color_out{};
    Material3D color_mat;
    color_mat.albedo_texture.texture = TextureId{1};
    color_mat.emission_texture.texture = TextureId{3};
    apply_mesh_srgb_flags(color_out, color_mat, is_srgb);
    CHECK((color_out.options[0] & kMeshAlbedoTextureSrgb) != 0U);
    CHECK((color_out.options[0] & kMeshEmissionTextureSrgb) != 0U);
    CHECK(color_out.options[3] == 0U);

    MeshSurfaceUniforms virtual_out{};
    Material3D virtual_mat;
    virtual_mat.terrain.enabled = true;
    virtual_mat.terrain.virtual_ground.texture = TextureId{1};
    virtual_mat.terrain.layers[1].albedo_bump.texture = TextureId{3};
    virtual_mat.albedo_texture.texture = TextureId{1};
    apply_mesh_srgb_flags(virtual_out, virtual_mat, is_srgb);
    CHECK(virtual_out.options[0] == 0U);
    CHECK(virtual_out.options[3] == kMeshTerrainAlbedoSrgb);

    MeshSurfaceUniforms virtual_unorm_out{};
    Material3D virtual_unorm_mat;
    virtual_unorm_mat.terrain.enabled = true;
    virtual_unorm_mat.terrain.virtual_ground.texture = TextureId{2};
    virtual_unorm_mat.terrain.layers[0].albedo_bump.texture = TextureId{1};
    apply_mesh_srgb_flags(virtual_unorm_out, virtual_unorm_mat, is_srgb);
    CHECK(virtual_unorm_out.options[0] == 0U);
    CHECK(virtual_unorm_out.options[3] == 0U);

    MeshSurfaceUniforms layered_out{};
    Material3D layered_mat;
    layered_mat.terrain.enabled = true;
    layered_mat.terrain.layers[0].albedo_bump.texture = TextureId{1};
    layered_mat.terrain.layers[1].albedo_bump.texture = TextureId{2};
    layered_mat.terrain.layers[2].albedo_bump.texture = TextureId{3};
    layered_mat.terrain.layers[3].albedo_bump.texture = TextureId{5};
    layered_mat.albedo_texture.texture = TextureId{1};
    apply_mesh_srgb_flags(layered_out, layered_mat, is_srgb);
    CHECK(layered_out.options[0] == 0U);
    CHECK(layered_out.options[3] ==
          ((kMeshTerrainAlbedoSrgb << 0U) | (kMeshTerrainAlbedoSrgb << 2U) |
           (kMeshTerrainAlbedoSrgb << 3U)));
}

TEST_CASE("terrain sRGB albedo layer filters in linear light without double-gamma") {
    constexpr std::uint32_t kSize = 8;
    std::vector<std::uint8_t> checker;
    checker.reserve(std::size_t{kSize} * kSize * 4U);
    for (std::uint32_t y = 0; y < kSize; ++y) {
        for (std::uint32_t x = 0; x < kSize; ++x) {
            const std::uint8_t v = ((x + y) % 2U) == 0U ? 255 : 0;
            checker.insert(checker.end(), {v, v, v, 255});
        }
    }
    std::vector<std::uint8_t> solid_mid;
    solid_mid.reserve(std::size_t{kSize} * kSize * 4U);
    for (std::size_t i = 0; i < std::size_t{kSize} * kSize; ++i) {
        solid_mid.insert(solid_mid.end(), {188, 188, 188, 255});
    }
    const std::vector<std::uint8_t> splat_layer0{255, 0, 0, 0};

    const auto render_terrain = [&](RenderDevice& device, const std::vector<std::uint8_t>& texels,
                                    bool srgb, bool boundary_uv) -> Image {
        auto target = device.create_texture(
            {.width = 8, .height = 8, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        std::vector<Vertex3D> verts = quad({0.0F, 0.0F, 0.0F}, {1.0F, 0.0F, 0.0F},
                                           {0.0F, 1.0F, 0.0F}, {0.0F, 0.0F, 1.0F}, 2.0F);
        if (boundary_uv) {
            for (Vertex3D& v : verts) {
                v.uv = {1.0F / static_cast<float>(kSize), 1.0F / static_cast<float>(kSize)};
            }
        }
        auto mesh = device.create_mesh(verts, {});
        REQUIRE(mesh.ok());
        auto splat = device.create_texture({.width = 1,
                                            .height = 1,
                                            .filter = render::Filter::Nearest,
                                            .render_target = false,
                                            .format = render::TextureFormat::Rgba8,
                                            .mip_levels = 1,
                                            .srgb = false},
                                           splat_layer0);
        REQUIRE(splat.ok());
        auto layer = device.create_texture({.width = kSize,
                                            .height = kSize,
                                            .filter = render::Filter::Linear,
                                            .render_target = false,
                                            .format = render::TextureFormat::Rgba8,
                                            .mip_levels = 1,
                                            .srgb = srgb},
                                           texels);
        REQUIRE(layer.ok());

        render::Scene3D scene;
        scene.camera = render::look_at({0.0F, 0.0F, 2.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(50.0F, 1.0F, 0.1F, 10.0F);
        Material3D mat;
        mat.albedo = {1.0F, 1.0F, 1.0F, 1.0F};
        mat.unshaded = true;
        mat.terrain.enabled = true;
        mat.terrain.splatmap = {.texture = splat.value(), .repeat = false};
        mat.terrain.layers[0].albedo_bump = {.texture = layer.value(), .repeat = true};
        mat.terrain.layers[0].uv_scale = 1.0F;
        REQUIRE(device.begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        REQUIRE(device.draw_mesh(mesh.value(), placed(0.0F, 0.0F, 0.0F, 0.0F), mat).ok());
        REQUIRE(device.end_frame().ok());
        auto image = device.read_texture(target.value());
        REQUIRE(image.ok());
        device.destroy_mesh(mesh.value());
        device.destroy_texture(layer.value());
        device.destroy_texture(splat.value());
        device.destroy_texture(target.value());
        return std::move(image).value();
    };

    std::vector<std::unique_ptr<RenderDevice>> devices = slash::test::hardware_devices();
    devices.push_back(render::create_software_device());
    for (const auto& device : devices) {
        CAPTURE(render::backend_name(device->backend()));
        const Image srgb_checker = render_terrain(*device, checker, true, true);
        CAPTURE(static_cast<int>(pixel(srgb_checker, 4, 4)[0]));
        CHECK(std::abs(static_cast<int>(pixel(srgb_checker, 4, 4)[0]) - 188) <= 3);

        const Image unorm_checker = render_terrain(*device, checker, false, true);
        CAPTURE(static_cast<int>(pixel(unorm_checker, 4, 4)[0]));
        CHECK(std::abs(static_cast<int>(pixel(unorm_checker, 4, 4)[0]) - 128) <= 3);

        const Image srgb_solid = render_terrain(*device, solid_mid, true, false);
        CAPTURE(static_cast<int>(pixel(srgb_solid, 4, 4)[0]));
        CHECK(std::abs(static_cast<int>(pixel(srgb_solid, 4, 4)[0]) - 188) <= 3);
    }
}

TEST_CASE("mesh texture fetch gating flags track bound slots across material types") {
    using render::detail::kMeshAlbedoTexture;
    using render::detail::kMeshEmissionTexture;
    using render::detail::kMeshMetallicTexture;
    using render::detail::kMeshNormalMap;
    using render::detail::kMeshRoughnessTexture;
    using render::detail::kMeshTextures;
    using render::detail::mesh_surface_uniforms;
    using render::detail::mesh_texture_needed;
    using render::detail::MeshSurfaceUniforms;

    const auto count_needed = [](const MeshSurfaceUniforms& s) {
        std::size_t count = 0;
        for (std::size_t slot = 0; slot < kMeshTextures; ++slot) {
            count += mesh_texture_needed(s, slot) ? 1U : 0U;
        }
        return count;
    };

    const Material3D untextured;
    const MeshSurfaceUniforms s_none = mesh_surface_uniforms(untextured, 1);
    CHECK(count_needed(s_none) == 0U);

    Material3D albedo_only;
    albedo_only.albedo_texture.texture = TextureId{1};
    const MeshSurfaceUniforms s_albedo = mesh_surface_uniforms(albedo_only, 1);
    CHECK((s_albedo.options[0] & kMeshAlbedoTexture) != 0U);
    CHECK(count_needed(s_albedo) == 1U);
    CHECK(mesh_texture_needed(s_albedo, 0));

    Material3D pbr;
    pbr.albedo_texture.texture = TextureId{1};
    pbr.metallic_texture.texture = TextureId{2};
    pbr.roughness_texture.texture = TextureId{3};
    pbr.emission_texture.texture = TextureId{4};
    pbr.normal_texture.texture = TextureId{5};
    pbr.voxel_gi.atlas = TextureId{6};
    pbr.voxel_gi.count = 1;
    pbr.voxel_gi.probes[0].levels = 1;
    pbr.voxel_gi.probes[0].size = {4, 4, 4};
    const MeshSurfaceUniforms s_pbr = mesh_surface_uniforms(pbr, 1);
    CHECK((s_pbr.options[0] & kMeshAlbedoTexture) != 0U);
    CHECK((s_pbr.options[0] & kMeshMetallicTexture) != 0U);
    CHECK((s_pbr.options[0] & kMeshRoughnessTexture) != 0U);
    CHECK((s_pbr.options[0] & kMeshEmissionTexture) != 0U);
    CHECK((s_pbr.options[0] & kMeshNormalMap) != 0U);
    CHECK(count_needed(s_pbr) == 5U);
    CHECK_FALSE(mesh_texture_needed(s_pbr, 5));
    CHECK_FALSE(mesh_texture_needed(s_pbr, 10));

    Material3D lightmapped;
    lightmapped.albedo_texture.texture = TextureId{1};
    lightmapped.lightmap.texture = TextureId{7};
    const MeshSurfaceUniforms s_lm = mesh_surface_uniforms(lightmapped, 1);
    CHECK(count_needed(s_lm) == 1U);
    CHECK_FALSE(mesh_texture_needed(s_lm, 10));

    Material3D terrain;
    terrain.albedo_texture.texture = TextureId{1};
    terrain.terrain.enabled = true;
    terrain.terrain.layers[0].normal_roughness.texture = TextureId{2};
    terrain.terrain.layers[2].normal_roughness.texture = TextureId{3};
    const MeshSurfaceUniforms s_terrain = mesh_surface_uniforms(terrain, 1);
    CHECK((s_terrain.options[0] &
           (kMeshAlbedoTexture | kMeshMetallicTexture | kMeshRoughnessTexture)) == 0U);
    CHECK(count_needed(s_terrain) == 9U);
    CHECK(mesh_texture_needed(s_terrain, 7));
    CHECK_FALSE(mesh_texture_needed(s_terrain, 8));
    CHECK(mesh_texture_needed(s_terrain, 9));
    CHECK_FALSE(mesh_texture_needed(s_terrain, 10));

    Material3D virtual_terrain;
    virtual_terrain.terrain.enabled = true;
    virtual_terrain.terrain.virtual_ground.texture = TextureId{8};
    const MeshSurfaceUniforms s_virtual = mesh_surface_uniforms(virtual_terrain, 1);
    CHECK(count_needed(s_virtual) == 4U);
    CHECK(mesh_texture_needed(s_virtual, 0));
    CHECK(mesh_texture_needed(s_virtual, 2));
    CHECK(mesh_texture_needed(s_virtual, 3));
    CHECK(mesh_texture_needed(s_virtual, 7));
    CHECK_FALSE(mesh_texture_needed(s_virtual, 1));
    CHECK_FALSE(mesh_texture_needed(s_virtual, 4));
}

TEST_CASE("gated mesh texture fetches match between GPU and software with sRGB intact") {
    constexpr std::uint32_t kSize = 16;
    const auto solid = [](std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a = 255) {
        std::vector<std::uint8_t> out;
        out.reserve(4U * 4U * 4U);
        for (int i = 0; i < 16; ++i) {
            out.insert(out.end(), {r, g, b, a});
        }
        return out;
    };
    const auto draw_case = [&](RenderDevice& device, int mode) {
        auto target =
            device.create_texture({.width = kSize, .height = kSize, .render_target = true});
        REQUIRE(target.ok());
        auto mesh = device.create_mesh(quad({0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 2.0F), {});
        REQUIRE(mesh.ok());
        std::vector<TextureId> created;
        const auto make_tex = [&](const std::vector<std::uint8_t>& px, bool srgb) {
            auto tex = device.create_texture({.width = 4, .height = 4, .srgb = srgb}, px);
            REQUIRE(tex.ok());
            created.push_back(tex.value());
            return tex.value();
        };
        Material3D mat;
        mat.albedo = {1.0F, 1.0F, 1.0F, 1.0F};
        mat.metallic = 0.8F;
        mat.roughness = 0.6F;
        if (mode == 1) {
            mat.albedo_texture.texture = make_tex(solid(128, 64, 192), true);
            mat.unshaded = true;
        } else if (mode == 2) {
            mat.albedo_texture.texture = make_tex(solid(200, 150, 100), true);
            mat.metallic_texture.texture = make_tex(solid(128, 128, 128), false);
            mat.roughness_texture.texture = make_tex(solid(180, 180, 180), false);
            mat.emission_texture.texture = make_tex(solid(64, 32, 16), true);
            mat.emission_energy = 1.0F;
            mat.normal_texture.texture = make_tex(solid(128, 160, 255), false);
        }
        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.camera = render::look_at({0.0F, 0.0F, 3.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(50.0F, 1.0F, 0.1F, 10.0F);
        scene.ambient = {0.2F, 0.2F, 0.2F};
        scene.lights = {{.type = render::LightType::Directional,
                         .color = {1.0F, 1.0F, 1.0F},
                         .direction = {0.0F, 0.0F, -1.0F}}};
        REQUIRE(device.begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        REQUIRE(device.draw_mesh(mesh.value(), placed(0.0F, 0.0F, 0.0F, 0.0F), mat).ok());
        REQUIRE(device.end_frame().ok());
        auto image = device.read_texture(target.value());
        REQUIRE(image.ok());
        device.destroy_mesh(mesh.value());
        for (const TextureId id : created) {
            device.destroy_texture(id);
        }
        device.destroy_texture(target.value());
        return std::move(image).value();
    };
    const auto software = render::create_software_device();
    for (const int mode : {0, 1, 2}) {
        CAPTURE(mode);
        const Image expected = draw_case(*software, mode);
        if (mode == 1) {
            const auto center = pixel(expected, kSize / 2, kSize / 2);
            CHECK(std::abs(static_cast<int>(center[0]) - 128) <= 3);
            CHECK(std::abs(static_cast<int>(center[1]) - 64) <= 3);
            CHECK(std::abs(static_cast<int>(center[2]) - 192) <= 3);
        }
        for (auto& device : slash::test::hardware_devices()) {
            CAPTURE(render::backend_name(device->backend()));
            const Image actual = draw_case(*device, mode);
            const auto a = pixel(actual, kSize / 2, kSize / 2);
            const auto b = pixel(expected, kSize / 2, kSize / 2);
            for (std::size_t c = 0; c < 4; ++c) {
                CHECK(std::abs(static_cast<int>(a.at(c)) - static_cast<int>(b.at(c))) <= 3);
            }
        }
    }
}

TEST_CASE("skin look binds texture slots 6-8, sets flags, and preserves standard 816-byte prefix") {
    using namespace render::detail;

    const MeshSurfaceUniforms standard_u = mesh_surface_uniforms(Material3D{}, 1U);
    const std::string_view prefix(reinterpret_cast<const char*>(&standard_u), 816U);
    CHECK(slash::sha256_hex(prefix) ==
          "2a244d896b0a84c6619500bea87f61355f4231da36569373f35c7a4a71d5631c");

    Material3D skin_mat;
    skin_mat.look = render::SurfaceLook::Skin;
    skin_mat.skin.roughness_2 = 0.62F;
    skin_mat.skin.lobe_mix = 0.85F;
    skin_mat.skin.cavity_strength = 0.6F;
    skin_mat.skin.scatter_distance_mm = 3.6F;
    skin_mat.skin.scatter_texture = {.texture = static_cast<TextureId>(10), .repeat = true};
    skin_mat.skin.cavity_texture = {.texture = static_cast<TextureId>(11), .repeat = true};
    skin_mat.skin.detail_normal_texture = {.texture = static_cast<TextureId>(12), .repeat = true};
    skin_mat.skin.detail_normal_scale = 0.4F;
    skin_mat.skin.detail_uv_scale = 40.0F;
    skin_mat.skin.detail_fade_m = 0.5F;

    const auto slots = mesh_texture_slots(skin_mat);
    CHECK(slots[6].texture == static_cast<TextureId>(10));
    CHECK(slots[7].texture == static_cast<TextureId>(11));
    CHECK(slots[8].texture == static_cast<TextureId>(12));

    const MeshSurfaceUniforms skin_u = mesh_surface_uniforms(skin_mat, 1U);
    const std::uint32_t expected_flags =
        kMeshScatterTexture | kMeshCavityTexture | kMeshDetailNormal;
    CHECK((skin_u.options[0] & expected_flags) == expected_flags);
    CHECK(skin_u.look[0] == doctest::Approx(1.0F));
    CHECK(skin_u.look[1] == doctest::Approx(0.62F));
    CHECK(skin_u.look[2] == doctest::Approx(0.85F));
    CHECK(skin_u.look[3] == doctest::Approx(0.6F));
    CHECK(skin_u.look_detail[0] == doctest::Approx(0.4F));
    CHECK(skin_u.look_detail[1] == doctest::Approx(40.0F));
    CHECK(skin_u.look_detail[2] == doctest::Approx(0.5F));
    CHECK(skin_u.look_detail[3] == doctest::Approx(0.0036F));
    CHECK(mesh_texture_needed(skin_u, 6));
    CHECK(mesh_texture_needed(skin_u, 7));
    CHECK(mesh_texture_needed(skin_u, 8));
    const auto detail_uv = mesh_texture_uv(skin_u, 8, {0.25F, 0.5F});
    CHECK(detail_uv[0] == doctest::Approx(10.0F));
    CHECK(detail_uv[1] == doctest::Approx(20.0F));
}
