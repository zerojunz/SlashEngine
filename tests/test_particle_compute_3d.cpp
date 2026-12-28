#include "../engine/render/src/gpu_device.hpp"
#include "../engine/render/src/particle_layout_3d.hpp"
#include "devices.hpp"

#include "slash/core/math.hpp"
#include "slash/core/text.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/mesh.hpp"
#include "slash/render/particles3d.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace render = slash::render;
using render::EmissionShape;
using render::Image;
using render::Particle3D;
using render::ParticleMeshDraw3D;
using render::ParticleParam;
using render::ParticleProcess3D;
using render::ParticleStep3D;
using render::RenderDevice;
using render::Vertex3D;
using slash::Vec3;
using slash::Vec4;

namespace {

template <typename T>
std::string error_of(const slash::Result<T>& result) {
    return result.ok() ? "(succeeded)" : result.error().message;
}

void set_range(ParticleProcess3D& process, ParticleParam param, float low, float high) {
    process.param_min.at(static_cast<std::size_t>(param)) = low;
    process.param_max.at(static_cast<std::size_t>(param)) = high;
}

render::ParticleCurve& curve(ParticleProcess3D& process, ParticleParam param) {
    return process.param_curve.at(static_cast<std::size_t>(param));
}

ParticleProcess3D busy_process() {
    ParticleProcess3D process;
    process.emission_shape = EmissionShape::Sphere;
    process.emission_sphere_radius = 0.5F;
    process.direction = {0.0F, 1.0F, 0.0F};
    process.spread = 60.0F;
    process.gravity = {0.0F, -2.0F, 0.0F};
    set_range(process, ParticleParam::InitialVelocity, 1.0F, 3.0F);
    set_range(process, ParticleParam::AngularVelocity, -90.0F, 90.0F);
    set_range(process, ParticleParam::LinearAccel, 0.5F, 1.0F);
    set_range(process, ParticleParam::RadialAccel, -1.0F, 1.0F);
    set_range(process, ParticleParam::TangentialAccel, 0.0F, 2.0F);
    set_range(process, ParticleParam::Damping, 0.2F, 0.6F);
    set_range(process, ParticleParam::Angle, 0.0F, 180.0F);
    set_range(process, ParticleParam::Scale, 0.5F, 1.5F);
    set_range(process, ParticleParam::HueVariation, -0.2F, 0.2F);
    set_range(process, ParticleParam::AnimSpeed, 1.0F, 2.0F);
    curve(process, ParticleParam::Scale) = {{0.0F, 1.0F}, {1.0F, 0.2F}};
    process.scale_curve.axes[1] = {{0.0F, 0.5F}, {1.0F, 1.5F}};
    process.alpha_curve = {{0.0F, 1.0F}, {0.7F, 0.6F}, {1.0F, 0.0F}};
    process.color_ramp = {{.offset = 0.0F, .color = {1.0F, 0.9F, 0.2F, 1.0F}},
                          {.offset = 1.0F, .color = {0.8F, 0.1F, 0.1F, 1.0F}}};
    process.lifetime_randomness = 0.3F;
    process.rotate_y = true;
    return process;
}

std::vector<ParticleProcess3D> varied_processes() {
    std::vector<ParticleProcess3D> processes{busy_process()};

    ParticleProcess3D box = busy_process();
    box.emission_shape = EmissionShape::Box;
    box.emission_box_extents = {1.0F, 0.2F, 0.5F};
    box.emission_shape_offset = {0.0F, 0.5F, 0.0F};
    box.emission_shape_scale = {2.0F, 1.0F, 1.0F};
    box.align_y = true;
    box.rotate_y = false;
    box.damping_as_friction = true;
    box.velocity_limit_curve = {{0.0F, 3.0F}, {1.0F, 0.5F}};
    box.emission_curve = {{0.0F, 0.5F}, {1.0F, 0.0F}};
    box.color_initial_ramp = {{.offset = 0.0F, .color = {1.0F, 0.0F, 0.0F, 1.0F}},
                              {.offset = 0.5F, .color = {0.0F, 1.0F, 0.0F, 1.0F}},
                              {.offset = 1.0F, .color = {0.0F, 0.0F, 1.0F, 0.5F}}};
    curve(box, ParticleParam::AngularVelocity) = {{0.0F, 1.0F}, {1.0F, -1.0F}};
    processes.push_back(box);

    ParticleProcess3D points = busy_process();
    points.emission_shape = EmissionShape::DirectedPoints;
    points.emission_points = {{1.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F}, {0.0F, 0.0F, -1.0F}};
    points.emission_normals = {{0.0F, 1.0F, 0.0F}, {1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F}};
    points.emission_colors = {{1.0F, 0.0F, 0.0F, 1.0F}, {0.0F, 1.0F, 0.0F, 1.0F}};
    points.flatness = 0.5F;
    points.inherit_velocity_ratio = 0.5F;
    processes.push_back(points);

    ParticleProcess3D scattered = busy_process();
    scattered.emission_shape = EmissionShape::Points;
    scattered.emission_points = {{-1.0F, 0.0F, 0.0F}, {0.5F, 0.5F, 0.5F}};
    processes.push_back(scattered);

    ParticleProcess3D ring = busy_process();
    ring.emission_shape = EmissionShape::Ring;
    ring.emission_ring_axis = {1.0F, 1.0F, 0.0F};
    ring.emission_ring_radius = 1.0F;
    ring.emission_ring_inner_radius = 0.4F;
    ring.emission_ring_height = 0.5F;
    ring.emission_ring_cone_angle = 60.0F;
    ring.directional_velocity_min = 0.5F;
    ring.directional_velocity_max = 1.5F;
    ring.directional_velocity_curve.axes[0] = {{0.0F, 1.0F}, {1.0F, -1.0F}};
    ring.directional_velocity_curve.axes[2] = {{0.0F, 0.5F}, {1.0F, 0.5F}};
    ring.directional_velocity_global = true;
    processes.push_back(ring);

    ParticleProcess3D swirl = busy_process();
    swirl.emission_shape = EmissionShape::SphereSurface;
    swirl.velocity_pivot = {0.0F, 0.5F, 0.0F};
    set_range(swirl, ParticleParam::OrbitVelocity, 0.2F, 0.5F);
    swirl.orbit_velocity_curve.axes[1] = {{0.0F, 1.0F}, {1.0F, 0.0F}};
    set_range(swirl, ParticleParam::RadialVelocity, 0.5F, 1.0F);
    swirl.scale_over_velocity_min = 0.0F;
    swirl.scale_over_velocity_max = 4.0F;
    swirl.scale_over_velocity_curve.axes[0] = {{0.0F, 1.0F}, {1.0F, 2.0F}};
    processes.push_back(swirl);

    ParticleProcess3D flat = busy_process();
    flat.disable_z = true;
    flat.turbulence_enabled = true;
    flat.turbulence_noise_strength = 2.0F;
    flat.turbulence_noise_scale = 4.0F;
    flat.turbulence_noise_speed = {0.2F, 0.0F, 0.1F};
    set_range(flat, ParticleParam::TurbulenceInfluence, 0.1F, 0.3F);
    set_range(flat, ParticleParam::TurbulenceDisplacement, 0.0F, 0.2F);
    processes.push_back(flat);
    return processes;
}

std::vector<ParticleStep3D> run_steps(int count, float delta, float lifetime,
                                      float explosiveness = 0.0F) {
    std::vector<ParticleStep3D> steps;
    double phase = 0.0;
    for (int i = 0; i < count; ++i) {
        ParticleStep3D step;
        step.prev_system_phase = static_cast<float>(phase);
        phase += delta / lifetime;
        if (phase >= 1.0) {
            phase -= 1.0;
            ++step.cycle;
        }
        step.cycle += steps.empty() ? 0U : steps.back().cycle;
        step.system_phase = static_cast<float>(phase);
        step.delta = delta;
        step.lifetime = lifetime;
        step.explosiveness = explosiveness;
        step.randomness = 0.2F;
        step.time = delta * static_cast<float>(i + 1);
        step.seed = 11;
        step.clear = i == 0;
        steps.push_back(step);
    }
    return steps;
}

bool close(const Particle3D& a, const Particle3D& b) {
    if (a.flags != b.flags) {
        return false;
    }
    if (!a.active()) {
        return true;
    }
    const auto near = [](std::initializer_list<float> x, std::initializer_list<float> y) {
        float apart = 0.0F;
        float size = 0.0F;
        for (auto i = x.begin(), j = y.begin(); i != x.end(); ++i, ++j) {
            apart += (*i - *j) * (*i - *j);
            size += *i * *i;
        }
        return std::sqrt(apart) <= 0.02F * std::max(1.0F, std::sqrt(size));
    };
    const auto near4 = [&](const Vec4& p, const Vec4& q) {
        return near({p.x, p.y, p.z, p.w}, {q.x, q.y, q.z, q.w});
    };
    return near4(a.x, b.x) && near4(a.y, b.y) && near4(a.z, b.z) && near4(a.origin, b.origin) &&
           near({a.velocity.x, a.velocity.y, a.velocity.z},
                {b.velocity.x, b.velocity.y, b.velocity.z}) &&
           near4(a.color, b.color) && near({a.custom.x}, {b.custom.x}) &&
           near({a.custom.y}, {b.custom.y}) && near({a.custom.z}, {b.custom.z}) &&
           near({a.custom.w}, {b.custom.w});
}

std::string describe(const Particle3D& p) {
    return "flags " + std::to_string(p.flags) + " origin " + std::to_string(p.origin.x) + "," +
           std::to_string(p.origin.y) + "," + std::to_string(p.origin.z) + " velocity " +
           std::to_string(p.velocity.x) + "," + std::to_string(p.velocity.y) + "," +
           std::to_string(p.velocity.z) + " color " + std::to_string(p.color.x) + "," +
           std::to_string(p.color.w) + " custom " + std::to_string(p.custom.x) + "," +
           std::to_string(p.custom.y) + "," + std::to_string(p.custom.z);
}

std::vector<Vertex3D> card(float size) {
    const float h = size * 0.5F;
    const auto corner = [&](float x, float y, float u, float v) {
        return Vertex3D{.position = {x, y, 0.0F},
                        .normal = {0.0F, 0.0F, 1.0F},
                        .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                        .uv = {u, v}};
    };
    return {corner(-h, h, 0, 0), corner(h, h, 1, 0),  corner(h, -h, 1, 1),
            corner(-h, h, 0, 0), corner(h, -h, 1, 1), corner(-h, -h, 0, 1)};
}

std::vector<std::uint8_t> sheet() {
    const std::array<std::array<std::uint8_t, 4>, 4> colors{
        {{255, 64, 64, 255}, {64, 255, 64, 255}, {64, 64, 255, 255}, {255, 255, 64, 255}}};
    std::vector<std::uint8_t> texels;
    for (std::uint32_t y = 0; y < 4; ++y) {
        for (std::uint32_t x = 0; x < 4; ++x) {
            const auto& c = colors.at(((y / 2) * 2) + (x / 2));
            texels.insert(texels.end(), c.begin(), c.end());
        }
    }
    return texels;
}

std::vector<ParticleMeshDraw3D> varied_draws(const render::ParticleTransform& camera) {
    ParticleMeshDraw3D base;
    base.camera = camera;
    base.sort_direction = {0.0F, 0.0F, 1.0F};
    base.align_up = {0.0F, 1.0F, 0.0F};
    base.box_low = {-6.0F, -6.0F, -6.0F};
    base.box_high = {6.0F, 6.0F, 6.0F};
    std::vector<ParticleMeshDraw3D> draws;
    ParticleMeshDraw3D depth = base;
    depth.order = render::ParticleOrder3D::ViewDepth;
    depth.billboard = render::ParticleBillboard::Enabled;
    depth.keep_scale = true;
    draws.push_back(depth);
    ParticleMeshDraw3D frames = base;
    frames.order = render::ParticleOrder3D::Lifetime;
    frames.lifetime_split = 5;
    frames.billboard = render::ParticleBillboard::Particles;
    frames.h_frames = 2;
    frames.v_frames = 2;
    frames.anim_loop = true;
    draws.push_back(frames);
    ParticleMeshDraw3D velocity = base;
    velocity.order = render::ParticleOrder3D::ReverseLifetime;
    velocity.align = render::ParticleAlign::ZBillboardYToVelocity;
    velocity.remainder = 0.01F;
    draws.push_back(velocity);
    ParticleMeshDraw3D turned = base;
    turned.align = render::ParticleAlign::YToVelocity;
    turned.billboard = render::ParticleBillboard::FixedY;
    turned.transform = {0.8F, 0.0F, -0.6F, 0.0F, 1.0F, 0.0F, 0.6F, 0.0F, 0.8F, 0.3F, -0.2F, 0.0F};
    draws.push_back(turned);
    ParticleMeshDraw3D facing = base;
    facing.align = render::ParticleAlign::ZBillboard;
    facing.uv_scale = {2.0F, 2.0F};
    facing.uv_offset = {0.25F, 0.0F};
    draws.push_back(facing);
    return draws;
}

Image draw_particles(RenderDevice& device, std::uint32_t size) {
    constexpr std::uint32_t kAmount = 40;
    ParticleProcess3D process = busy_process();
    process.emission_sphere_radius = 1.5F;
    process.gravity = {0.0F, 0.0F, 0.0F};
    set_range(process, ParticleParam::InitialVelocity, 0.2F, 0.6F);
    set_range(process, ParticleParam::AnimOffset, 0.0F, 1.0F);
    set_range(process, ParticleParam::AnimSpeed, 0.0F, 0.0F);
    process.alpha_curve.clear();
    process.color_ramp.clear();
    process.color_initial_ramp = {{.offset = 0.0F, .color = {1.0F, 0.2F, 0.2F, 0.7F}},
                                  {.offset = 0.5F, .color = {0.2F, 1.0F, 0.2F, 0.7F}},
                                  {.offset = 1.0F, .color = {0.2F, 0.4F, 1.0F, 0.7F}}};
    const std::vector<ParticleStep3D> steps = run_steps(12, 1.0F / 30.0F, 4.0F, 1.0F);

    auto system = device.create_particles_3d(kAmount);
    REQUIRE_MESSAGE(system.ok(), error_of(system));
    REQUIRE(device.process_particles_3d(system.value(), process, steps).ok());
    {
        INFO("processing");
        const auto read = device.read_particles_3d(system.value());
        REQUIRE_MESSAGE(read.ok(), error_of(read));
    }
    auto target = device.create_texture({.width = size, .height = size, .render_target = true});
    REQUIRE(target.ok());
    auto texture = device.create_texture(
        {.width = 4, .height = 4, .filter = render::Filter::Nearest}, sheet());
    REQUIRE(texture.ok());

    const slash::Vec3 eye{0.0F, 0.0F, 6.0F};
    const render::ParticleTransform camera{1,
                                           0,
                                           0,
                                           0,
                                           1,
                                           0,
                                           0,
                                           0,
                                           1,
                                           static_cast<float>(eye.x),
                                           static_cast<float>(eye.y),
                                           static_cast<float>(eye.z)};
    const std::vector<Vertex3D> source = card(0.5F);
    const std::vector<ParticleMeshDraw3D> draws = varied_draws(camera);
    std::vector<render::MeshId> meshes(draws.size());
    for (const std::size_t i : std::array<std::size_t, 5>{1, 2, 3, 4, 0}) {
        INFO("draw ", i);
        auto mesh = device.create_mesh(std::vector<Vertex3D>(source.size() * kAmount), {});
        REQUIRE(mesh.ok());
        const auto filled =
            device.fill_particle_mesh(system.value(), mesh.value(), source, draws[i]);
        REQUIRE_MESSAGE(filled.ok(), error_of(filled));
        const auto read = device.read_particles_3d(system.value());
        REQUIRE_MESSAGE(read.ok(), error_of(read));
        meshes[i] = mesh.value();
    }
    render::Scene3D scene;
    scene.camera = render::look_at(
        {static_cast<float>(eye.x), static_cast<float>(eye.y), static_cast<float>(eye.z)},
        {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(70.0F, 1.0F, 0.1F, 100.0F);
    REQUIRE(device
                .begin_frame(
                    {.target = target.value(), .clear = {0.05F, 0.05F, 0.1F, 1.0F}, .scene = scene})
                .ok());
    for (std::size_t i = 0; i < meshes.size(); ++i) {
        const float x = (static_cast<float>(i) - 2.0F) * 2.2F;
        const std::array<float, 16> placed{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, 0, 0, 1};
        render::Material3D material{.albedo = {1.0F, 1.0F, 1.0F, 1.0F},
                                    .vertex_color_use_as_albedo = true,
                                    .unshaded = true,
                                    .transparency = render::Transparency::Alpha,
                                    .cull = render::CullMode::Disabled};
        if (draws[i].billboard == render::ParticleBillboard::Particles) {
            material.albedo_texture = {.texture = texture.value()};
        }
        CHECK(device.draw_mesh(meshes[i], placed, material).ok());
    }
    REQUIRE(device.end_frame().ok());
    auto image = device.read_texture(target.value());
    REQUIRE_MESSAGE(image.ok(), error_of(image));
    for (const render::MeshId mesh : meshes) {
        device.destroy_mesh(mesh);
    }
    device.destroy_texture(texture.value());
    device.destroy_texture(target.value());
    device.destroy_particles_3d(system.value());
    return image.value();
}

std::array<int, 4> pixel(const Image& image, std::uint32_t x, std::uint32_t y) {
    const std::size_t at = (std::size_t{y} * image.width + x) * 4;
    return {image.pixels.at(at), image.pixels.at(at + 1), image.pixels.at(at + 2),
            image.pixels.at(at + 3)};
}

}

TEST_CASE("the 3D particle shaders' sort and groups cover every slot") {
    using render::detail::bitonic_steps;
    using render::detail::mesh_groups;
    using render::detail::sort_size;
    CHECK(sort_size(1) == 1);
    CHECK(sort_size(5) == 8);
    CHECK(sort_size(1024) == 1024);
    const auto steps = bitonic_steps(8);
    REQUIRE(steps.size() == 6);
    CHECK(steps.front() == std::array<std::uint32_t, 2>{1, 2});
    CHECK(steps.back() == std::array<std::uint32_t, 2>{1, 8});
    CHECK(bitonic_steps(1).empty());
    CHECK(mesh_groups(0) == std::array<std::uint32_t, 2>{1, 1});
    CHECK(mesh_groups(65) == std::array<std::uint32_t, 2>{2, 1});
    CHECK(mesh_groups(64 * 70000) == std::array<std::uint32_t, 2>{65535, 2});
}

TEST_CASE("every device steps 3D particles as the CPU twin does") {
    constexpr std::uint32_t kAmount = 100;
    std::vector<ParticleStep3D> steps = run_steps(45, 0.02F, 0.6F);
    for (std::size_t i = 30; i < steps.size(); ++i) {
        steps[i].emission = {0.8F, 0.6F, 0.0F, -0.6F, 0.8F, 0.0F,
                             0.0F, 0.0F, 1.0F, 1.0F,  2.0F, -0.5F};
        steps[i].emitter_velocity = {1.0F, -0.5F, 0.25F};
        steps[i].interp_to_end = i > 40 ? 0.25F : 0.0F;
        steps[i].amount_ratio = 0.7F;
    }
    std::vector<std::unique_ptr<RenderDevice>> devices = slash::test::hardware_devices();
    devices.push_back(render::create_software_device());
    for (auto& device : devices) {
        CAPTURE(render::backend_name(device->backend()));
        int which = 0;
        for (const ParticleProcess3D& process : varied_processes()) {
            const int index = which++;
            CAPTURE(index);
            std::vector<Particle3D> twin(kAmount);
            render::process_particles_3d(twin, process, steps);

            auto system = device->create_particles_3d(kAmount);
            REQUIRE_MESSAGE(system.ok(), error_of(system));
            REQUIRE(
                device->process_particles_3d(system.value(), process, std::span(steps).first(20))
                    .ok());
            REQUIRE(
                device->process_particles_3d(system.value(), process, std::span(steps).subspan(20))
                    .ok());
            auto read = device->read_particles_3d(system.value());
            REQUIRE_MESSAGE(read.ok(), error_of(read));
            REQUIRE(read.value().size() == kAmount);
            int live = 0;
            for (std::uint32_t i = 0; i < kAmount; ++i) {
                live += twin[i].active() ? 1 : 0;
                CHECK_MESSAGE(close(read.value()[i], twin[i]), "particle ", i, ": device ",
                              describe(read.value()[i]), ", twin ", describe(twin[i]));
            }
            CHECK(live > 20);
            device->destroy_particles_3d(system.value());
        }
    }
}

TEST_CASE("every device pulls 3D particles with attractors as the CPU twin does") {
    constexpr std::uint32_t kAmount = 100;
    auto field = std::make_shared<render::ParticleField3D>();
    field->width = 3;
    field->height = 2;
    field->depth = 2;
    for (std::uint32_t i = 0; i < 12; ++i) {
        const auto f = static_cast<float>(i);
        field->texels.push_back({std::fmod(f * 0.37F, 1.0F), std::fmod(f * 0.61F, 1.0F),
                                 std::fmod(0.2F + (f * 0.13F), 1.0F), 1.0F});
    }
    std::vector<render::ParticleAttractor3D> attractors;
    attractors.push_back({.shape = render::AttractorShape3D::Sphere,
                          .transform = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0.5F, 1.0F, 0.0F},
                          .extents = {2.0F, 2.0F, 2.0F},
                          .strength = 3.0F,
                          .attenuation = 2.0F,
                          .field = nullptr});
    attractors.push_back(
        {.shape = render::AttractorShape3D::Box,
         .transform = {0.8F, 0.6F, 0.0F, -0.6F, 0.8F, 0.0F, 0.0F, 0.0F, 1.0F, -0.5F, 0.5F, 0.0F},
         .extents = {1.5F, 1.0F, 2.0F},
         .strength = -2.0F,
         .attenuation = 0.5F,
         .directionality = 0.5F,
         .field = nullptr});
    attractors.push_back({.shape = render::AttractorShape3D::VectorField,
                          .transform = {1, 0, 0, 0, 0, -1, 0, 1, 0, 0.0F, 1.5F, 0.0F},
                          .extents = {2.0F, 2.0F, 2.0F},
                          .strength = 4.0F,
                          .attenuation = 1.0F,
                          .directionality = 0.25F,
                          .field = field});
    std::vector<ParticleStep3D> steps = run_steps(45, 0.02F, 0.6F);
    for (std::size_t i = 5; i < steps.size(); ++i) {
        steps[i].attractors = attractors;
        if (i > 30) {
            steps[i].attractors.pop_back();
        }
    }
    ParticleProcess3D process = busy_process();
    ParticleProcess3D flat = busy_process();
    flat.disable_z = true;
    ParticleProcess3D ignoring = busy_process();
    ignoring.attractor_interaction = false;

    std::vector<Particle3D> pulled(kAmount);
    render::process_particles_3d(pulled, process, steps);
    std::vector<ParticleStep3D> plain = steps;
    for (ParticleStep3D& step : plain) {
        step.attractors.clear();
    }
    std::vector<Particle3D> unpulled(kAmount);
    render::process_particles_3d(unpulled, process, plain);
    std::vector<Particle3D> ignored(kAmount);
    render::process_particles_3d(ignored, ignoring, steps);
    int moved = 0;
    for (std::uint32_t i = 0; i < kAmount; ++i) {
        CHECK(close(ignored[i], unpulled[i]));
        moved += close(pulled[i], unpulled[i]) ? 0 : 1;
    }
    CHECK(moved > 20);

    std::vector<std::unique_ptr<RenderDevice>> devices = slash::test::hardware_devices();
    devices.push_back(render::create_software_device());
    for (auto& device : devices) {
        CAPTURE(render::backend_name(device->backend()));
        int which = 0;
        for (const ParticleProcess3D& rules : {process, flat}) {
            const int index = which++;
            CAPTURE(index);
            std::vector<Particle3D> twin(kAmount);
            render::process_particles_3d(twin, rules, steps);
            auto system = device->create_particles_3d(kAmount);
            REQUIRE_MESSAGE(system.ok(), error_of(system));
            const auto ran = device->process_particles_3d(system.value(), rules, steps);
            REQUIRE_MESSAGE(ran.ok(), error_of(ran));
            auto read = device->read_particles_3d(system.value());
            REQUIRE_MESSAGE(read.ok(), error_of(read));
            REQUIRE(read.value().size() == kAmount);
            for (std::uint32_t i = 0; i < kAmount; ++i) {
                CHECK_MESSAGE(close(read.value()[i], twin[i]), "particle ", i, ": device ",
                              describe(read.value()[i]), ", twin ", describe(twin[i]));
            }
            device->destroy_particles_3d(system.value());
        }
    }
}

TEST_CASE("every device collides 3D particles with spheres and boxes as the CPU twin does") {
    constexpr std::uint32_t kAmount = 100;
    std::vector<render::ParticleCollider3D> colliders(3);
    colliders[0].shape = render::ColliderShape3D::Box;
    colliders[0].transform = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0.0F, -1.05F, 0.0F};
    colliders[0].extents = {3.0F, 1.0F, 3.0F};
    colliders[1].transform = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0.6F, 1.0F, 0.0F};
    colliders[1].extents = {0.5F, 0.5F, 0.5F};
    colliders[2].shape = render::ColliderShape3D::Box;
    colliders[2].transform = {0.8F, 0.6F, 0.0F, -0.6F, 0.8F, 0.0F,
                              0.0F, 0.0F, 1.0F, -1.0F, 0.6F, 0.2F};
    colliders[2].extents = {0.4F, 0.3F, 0.6F};
    std::vector<ParticleStep3D> steps = run_steps(45, 0.02F, 0.6F);
    for (std::size_t i = 0; i < steps.size(); ++i) {
        steps[i].colliders = colliders;
        steps[i].collision_size = 0.05F;
        if (i > 30) {
            steps[i].colliders.erase(steps[i].colliders.begin() + 1);
        }
    }
    ParticleProcess3D rigid = busy_process();
    rigid.collision_mode = render::ParticleCollision::Rigid;
    rigid.collision_bounce = 0.6F;
    rigid.collision_friction = 0.2F;
    ParticleProcess3D scaled = rigid;
    scaled.collision_use_scale = true;
    scaled.turbulence_enabled = true;
    scaled.collision_bounce = 0.0F;
    ParticleProcess3D hide = busy_process();
    hide.collision_mode = render::ParticleCollision::HideOnContact;

    std::vector<ParticleStep3D> plain = steps;
    for (ParticleStep3D& step : plain) {
        step.colliders.clear();
    }
    std::vector<Particle3D> free(kAmount);
    render::process_particles_3d(free, busy_process(), plain);
    std::vector<Particle3D> ignored(kAmount);
    render::process_particles_3d(ignored, busy_process(), steps);
    std::vector<Particle3D> bounced(kAmount);
    render::process_particles_3d(bounced, rigid, steps);
    std::vector<Particle3D> hidden(kAmount);
    render::process_particles_3d(hidden, hide, steps);
    int moved = 0;
    int free_live = 0;
    int hidden_live = 0;
    for (std::uint32_t i = 0; i < kAmount; ++i) {
        CHECK(close(ignored[i], free[i]));
        moved += close(bounced[i], free[i]) ? 0 : 1;
        free_live += free[i].active() ? 1 : 0;
        hidden_live += hidden[i].active() ? 1 : 0;
        if (bounced[i].active()) {
            CHECK(bounced[i].origin.y > -0.15F);
        }
    }
    CHECK(moved > 20);
    CHECK(hidden_live < free_live);

    std::vector<std::unique_ptr<RenderDevice>> devices = slash::test::hardware_devices();
    devices.push_back(render::create_software_device());
    for (auto& device : devices) {
        CAPTURE(render::backend_name(device->backend()));
        int which = 0;
        for (const ParticleProcess3D& rules : {rigid, scaled, hide}) {
            const int index = which++;
            CAPTURE(index);
            std::vector<Particle3D> twin(kAmount);
            render::process_particles_3d(twin, rules, steps);
            auto system = device->create_particles_3d(kAmount);
            REQUIRE_MESSAGE(system.ok(), error_of(system));
            const auto ran = device->process_particles_3d(system.value(), rules, steps);
            REQUIRE_MESSAGE(ran.ok(), error_of(ran));
            auto read = device->read_particles_3d(system.value());
            REQUIRE_MESSAGE(read.ok(), error_of(read));
            REQUIRE(read.value().size() == kAmount);
            for (std::uint32_t i = 0; i < kAmount; ++i) {
                CHECK_MESSAGE(close(read.value()[i], twin[i]), "particle ", i, ": device ",
                              describe(read.value()[i]), ", twin ", describe(twin[i]));
            }
            device->destroy_particles_3d(system.value());
        }
    }
}

TEST_CASE("every device collides 3D particles with SDFs and height fields as the CPU twin does") {
    constexpr std::uint32_t kAmount = 100;
    auto sdf = std::make_shared<render::ParticleSdf3D>();
    sdf->width = 8;
    sdf->height = 8;
    sdf->depth = 8;
    for (std::uint32_t z = 0; z < 8; ++z) {
        for (std::uint32_t y = 0; y < 8; ++y) {
            for (std::uint32_t x = 0; x < 8; ++x) {
                const auto at = [](std::uint32_t i) {
                    return ((static_cast<float>(i) + 0.5F) / 4.0F) - 1.0F;
                };
                const Vec3 p{at(x), at(y), at(z)};
                sdf->distances.push_back(render::float_to_half(
                    std::sqrt((p.x * p.x) + (p.y * p.y) + (p.z * p.z)) - 0.5F));
            }
        }
    }
    auto heights = std::make_shared<render::ParticleHeightField3D>();
    heights->width = 16;
    heights->height = 8;
    for (std::uint32_t z = 0; z < 8; ++z) {
        for (std::uint32_t x = 0; x < 16; ++x) {
            heights->heights.push_back(
                0.25F + (0.5F * std::fmod(static_cast<float>((x * 3) + (z * 5)) * 0.137F, 1.0F)));
        }
    }
    std::vector<render::ParticleCollider3D> colliders(2);
    colliders[0].shape = render::ColliderShape3D::HeightField;
    colliders[0].transform = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0.0F, 0.0F, 0.0F};
    colliders[0].extents = {3.0F, 1.0F, 1.5F};
    colliders[0].heights = heights;
    colliders[1].shape = render::ColliderShape3D::Sdf;
    colliders[1].transform = {0.8F, 0.6F, 0.0F, -0.6F, 0.8F, 0.0F,
                              0.0F, 0.0F, 1.0F, 0.1F,  0.5F, 0.0F};
    colliders[1].extents = {1.0F, 1.0F, 1.0F};
    colliders[1].scale = 1.0F;
    colliders[1].sdf = sdf;
    std::vector<ParticleStep3D> steps = run_steps(45, 0.02F, 0.6F);
    for (std::size_t i = 0; i < steps.size(); ++i) {
        steps[i].colliders = colliders;
        steps[i].collision_size = 0.05F;
        if (i > 40) {
            steps[i].colliders.pop_back();
        }
    }
    ParticleProcess3D rigid = busy_process();
    rigid.collision_mode = render::ParticleCollision::Rigid;
    rigid.collision_bounce = 0.6F;
    rigid.collision_friction = 0.2F;
    ParticleProcess3D hide = busy_process();
    hide.collision_mode = render::ParticleCollision::HideOnContact;

    std::vector<ParticleStep3D> plain = steps;
    for (ParticleStep3D& step : plain) {
        step.colliders.clear();
    }
    std::vector<Particle3D> free(kAmount);
    render::process_particles_3d(free, rigid, plain);
    std::vector<Particle3D> bounced(kAmount);
    render::process_particles_3d(bounced, rigid, steps);
    std::vector<ParticleStep3D> ball_only = steps;
    for (ParticleStep3D& step : ball_only) {
        step.colliders.erase(step.colliders.begin());
    }
    std::vector<Particle3D> balled(kAmount);
    render::process_particles_3d(balled, rigid, ball_only);
    int moved = 0;
    int by_ball = 0;
    for (std::uint32_t i = 0; i < kAmount; ++i) {
        moved += close(bounced[i], free[i]) ? 0 : 1;
        by_ball += close(balled[i], free[i]) ? 0 : 1;
    }
    CHECK(moved > 20);
    CHECK(by_ball > 20);

    std::vector<std::unique_ptr<RenderDevice>> devices = slash::test::hardware_devices();
    devices.push_back(render::create_software_device());
    for (auto& device : devices) {
        CAPTURE(render::backend_name(device->backend()));
        int which = 0;
        for (const ParticleProcess3D& rules : {rigid, hide}) {
            const int index = which++;
            CAPTURE(index);
            std::vector<Particle3D> twin(kAmount);
            render::process_particles_3d(twin, rules, steps);
            auto system = device->create_particles_3d(kAmount);
            REQUIRE_MESSAGE(system.ok(), error_of(system));
            const auto ran = device->process_particles_3d(system.value(), rules, steps);
            REQUIRE_MESSAGE(ran.ok(), error_of(ran));
            auto read = device->read_particles_3d(system.value());
            REQUIRE_MESSAGE(read.ok(), error_of(read));
            REQUIRE(read.value().size() == kAmount);
            for (std::uint32_t i = 0; i < kAmount; ++i) {
                CHECK_MESSAGE(close(read.value()[i], twin[i]), "particle ", i, ": device ",
                              describe(read.value()[i]), ", twin ", describe(twin[i]));
            }
            device->destroy_particles_3d(system.value());
        }
    }
}

ParticleProcess3D flock_process(bool flat) {
    ParticleProcess3D process;
    process.emission_shape = EmissionShape::Box;
    process.emission_box_extents = {1.0F, 1.0F, flat ? 0.0F : 1.0F};
    process.direction = {1.0F, 0.0F, 0.0F};
    process.spread = 180.0F;
    process.gravity = {0.0F, 0.0F, 0.0F};
    process.disable_z = flat;
    set_range(process, ParticleParam::InitialVelocity, 0.5F, 1.0F);
    return process;
}

render::ParticleStages3D flock_stages() {
    render::ParticleStages3D stages;
    stages.neighbor_radius = 0.6F;
    stages.max_neighbors = 8;
    stages.separation = 2.0F;
    stages.cohesion = 1.0F;
    stages.alignment = 2.0F;
    stages.curl_strength = 1.5F;
    stages.curl_scale = 0.8F;
    stages.curl_speed = 0.5F;
    stages.drag = 0.3F;
    stages.max_speed = 1.2F;
    return stages;
}

TEST_CASE("every device runs simulation stages over 3D particles as the CPU twin does") {
    constexpr std::uint32_t kAmount = 64;
    std::vector<ParticleStep3D> steps = run_steps(25, 0.02F, 4.0F, 1.0F);
    const render::ParticleStages3D flock = flock_stages();
    render::ParticleStages3D drifting;
    drifting.curl_strength = 2.0F;
    drifting.min_speed = 0.9F;
    drifting.neighbor_radius = 0.4F;
    drifting.separation = 1.0F;

    struct Case {
        ParticleProcess3D process;
        render::ParticleStages3D stages;
    };
    const std::vector<Case> cases{{flock_process(false), flock}, {flock_process(true), drifting}};
    for (const Case& c : cases) {
        std::vector<Particle3D> plain(kAmount);
        render::process_particles_3d(plain, c.process, steps);
        std::vector<ParticleStep3D> staged = steps;
        for (ParticleStep3D& step : staged) {
            step.stages = c.stages;
        }
        std::vector<Particle3D> twin(kAmount);
        render::process_particles_3d(twin, c.process, staged);
        int changed = 0;
        int counted = 0;
        for (std::uint32_t i = 0; i < kAmount; ++i) {
            REQUIRE(twin[i].active());
            changed += close(twin[i], plain[i]) ? 0 : 1;
            counted += twin[i].userdata.x > 0.0F ? 1 : 0;
            CHECK(twin[i].userdata.x <= static_cast<float>(c.stages.max_neighbors));
            if (c.process.disable_z) {
                CHECK(twin[i].velocity.z == 0.0F);
            }
            const float speed = std::sqrt((twin[i].velocity.x * twin[i].velocity.x) +
                                          (twin[i].velocity.y * twin[i].velocity.y) +
                                          (twin[i].velocity.z * twin[i].velocity.z));
            if (c.stages.max_speed > 0.0F) {
                CHECK(speed <= c.stages.max_speed * 1.001F);
            }
            if (c.stages.min_speed > 0.0F) {
                CHECK(speed >= c.stages.min_speed * 0.999F);
            }
        }
        CHECK(changed > static_cast<int>(kAmount / 2));
        CHECK(counted > static_cast<int>(kAmount / 2));
    }

    std::vector<std::unique_ptr<RenderDevice>> devices = slash::test::hardware_devices();
    devices.push_back(render::create_software_device());
    for (auto& device : devices) {
        CAPTURE(render::backend_name(device->backend()));
        int which = 0;
        for (const Case& c : cases) {
            const int index = which++;
            CAPTURE(index);
            std::vector<ParticleStep3D> staged = steps;
            for (ParticleStep3D& step : staged) {
                step.stages = c.stages;
            }
            std::vector<Particle3D> twin(kAmount);
            render::process_particles_3d(twin, c.process, staged);
            auto system = device->create_particles_3d(kAmount);
            REQUIRE_MESSAGE(system.ok(), error_of(system));
            auto ran = device->process_particles_3d(system.value(), c.process,
                                                    std::span(staged).first(10));
            REQUIRE_MESSAGE(ran.ok(), error_of(ran));
            ran = device->process_particles_3d(system.value(), c.process,
                                               std::span(staged).subspan(10));
            REQUIRE_MESSAGE(ran.ok(), error_of(ran));
            auto read = device->read_particles_3d(system.value());
            REQUIRE_MESSAGE(read.ok(), error_of(read));
            REQUIRE(read.value().size() == kAmount);
            int counts_apart = 0;
            for (std::uint32_t i = 0; i < kAmount; ++i) {
                CHECK_MESSAGE(close(read.value()[i], twin[i]), "particle ", i, ": device ",
                              describe(read.value()[i]), ", twin ", describe(twin[i]));
                counts_apart += read.value()[i].userdata.x == twin[i].userdata.x ? 0 : 1;
            }
            CHECK(counts_apart <= 2);
            device->destroy_particles_3d(system.value());
        }
    }
}

TEST_CASE("every device places 3D particles' meshes as the software device does") {
    const auto software = render::create_software_device();
    const Image expected = draw_particles(*software, 128);
    int lit = 0;
    for (std::uint32_t y = 0; y < expected.height; ++y) {
        for (std::uint32_t x = 0; x < expected.width; ++x) {
            lit += pixel(expected, x, y)[0] > 40 ? 1 : 0;
        }
    }
    CHECK(lit > 400);
    for (auto& device : slash::test::hardware_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const bool opengl = device->backend() == render::Backend::OpenGl ||
                            device->backend() == render::Backend::OpenGlEs;
        if (opengl) {
            continue;
        }
        const Image image = draw_particles(*device, 128);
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
        CHECK(differing <= 40);
        if (differing > 40) {
            auto drawn = render::encode_png(image);
            auto wanted = render::encode_png(expected);
            REQUIRE(drawn.ok());
            REQUIRE(wanted.ok());
            MESSAGE("drawn, as a base64 PNG: " << slash::base64_encode(drawn.value()));
            MESSAGE("expected, as a base64 PNG: " << slash::base64_encode(wanted.value()));
        }
    }
}

TEST_CASE("every device refuses the same 3D particle mistakes") {
    std::vector<std::unique_ptr<RenderDevice>> devices = slash::test::hardware_devices();
    devices.push_back(render::create_software_device());
    devices.push_back(render::create_null_device());
    const std::vector<ParticleStep3D> steps = run_steps(3, 0.02F, 1.0F);
    for (auto& device : devices) {
        CAPTURE(render::backend_name(device->backend()));
        CHECK_FALSE(device->create_particles_3d(0).ok());
        CHECK_FALSE(device->create_particles_3d(render::kMaxParticles3D + 1).ok());
        auto system = device->create_particles_3d(4);
        REQUIRE(system.ok());

        ParticleProcess3D long_curve;
        for (int i = 0; i < 33; ++i) {
            long_curve.alpha_curve.push_back({static_cast<float>(i) / 32.0F, 1.0F});
        }
        CHECK_FALSE(device->process_particles_3d(system.value(), long_curve, steps).ok());
        ParticleProcess3D backwards;
        backwards.scale_curve.axes[2] = {{0.5F, 1.0F}, {0.2F, 1.0F}};
        CHECK_FALSE(device->process_particles_3d(system.value(), backwards, steps).ok());
        std::vector<ParticleStep3D> bad = steps;
        bad[1].lifetime = 0.0F;
        CHECK_FALSE(device->process_particles_3d(system.value(), {}, bad).ok());
        bad = steps;
        bad[2].delta = -1.0F;
        CHECK_FALSE(device->process_particles_3d(system.value(), {}, bad).ok());
        bad = steps;
        bad[1].attractors.resize(render::kMaxParticleAttractors3D + 1);
        CHECK_FALSE(device->process_particles_3d(system.value(), {}, bad).ok());
        bad = steps;
        bad[1].attractors.push_back({});
        bad[1].attractors.back().shape = render::AttractorShape3D::VectorField;
        CHECK_FALSE(device->process_particles_3d(system.value(), {}, bad).ok());
        bad[1].attractors.back().field = std::make_shared<render::ParticleField3D>(
            render::ParticleField3D{.width = 2, .height = 2, .depth = 2, .texels = {{}}});
        CHECK_FALSE(device->process_particles_3d(system.value(), {}, bad).ok());
        bad = steps;
        bad[1].colliders.resize(render::kMaxParticleColliders3D + 1);
        CHECK_FALSE(device->process_particles_3d(system.value(), {}, bad).ok());
        bad = steps;
        bad[1].colliders.push_back({});
        bad[1].colliders.back().shape = render::ColliderShape3D::Sdf;
        bad[1].colliders.back().sdf = std::make_shared<render::ParticleSdf3D>(
            render::ParticleSdf3D{.width = 2, .height = 2, .depth = 2, .distances = {0}});
        CHECK_FALSE(device->process_particles_3d(system.value(), {}, bad).ok());
        bad = steps;
        bad[1].colliders.resize(2);
        for (render::ParticleCollider3D& collider : bad[1].colliders) {
            collider.shape = render::ColliderShape3D::HeightField;
            collider.heights = std::make_shared<render::ParticleHeightField3D>(
                render::ParticleHeightField3D{.width = 1, .height = 1, .heights = {0.5F}});
        }
        CHECK_FALSE(device->process_particles_3d(system.value(), {}, bad).ok());
        bad[1].colliders.pop_back();
        CHECK(device->process_particles_3d(system.value(), {}, bad).ok());
        bad = steps;
        bad[2].collision_size = -0.5F;
        CHECK_FALSE(device->process_particles_3d(system.value(), {}, bad).ok());
        bad = steps;
        bad[1].stages.neighbor_radius = -1.0F;
        CHECK_FALSE(device->process_particles_3d(system.value(), {}, bad).ok());
        bad = steps;
        bad[1].stages.max_neighbors = render::kMaxParticleNeighbors3D + 1;
        CHECK_FALSE(device->process_particles_3d(system.value(), {}, bad).ok());
        bad[1].stages.max_neighbors = 0;
        CHECK_FALSE(device->process_particles_3d(system.value(), {}, bad).ok());
        bad = steps;
        bad[1].stages.cohesion = std::nanf("");
        CHECK_FALSE(device->process_particles_3d(system.value(), {}, bad).ok());
        bad = steps;
        bad[1].stages.drag = 0.5F;
        CHECK(device->process_particles_3d(system.value(), {}, bad).ok());
        CHECK_FALSE(device->process_particles_3d(render::Particles3DId{999}, {}, steps).ok());
        CHECK(device->process_particles_3d(system.value(), {}, steps).ok());

        const std::vector<Vertex3D> source = card(1.0F);
        auto small = device->create_mesh(std::vector<Vertex3D>(source.size()), {});
        REQUIRE(small.ok());
        CHECK_FALSE(device->fill_particle_mesh(system.value(), small.value(), source, {}).ok());
        auto mesh = device->create_mesh(std::vector<Vertex3D>(source.size() * 4), {});
        REQUIRE(mesh.ok());
        CHECK_FALSE(device->fill_particle_mesh(system.value(), mesh.value(), {}, {}).ok());
        CHECK_FALSE(
            device->fill_particle_mesh(system.value(), render::MeshId{999}, source, {}).ok());
        CHECK_FALSE(
            device->fill_particle_mesh(render::Particles3DId{999}, mesh.value(), source, {}).ok());
        CHECK(device->fill_particle_mesh(system.value(), mesh.value(), source, {}).ok());
        CHECK_FALSE(device->read_particles_3d(render::Particles3DId{999}).ok());

        auto target = device->create_texture({.width = 4, .height = 4, .render_target = true});
        REQUIRE(target.ok());
        REQUIRE(device->begin_frame({.target = target.value(), .clear = {}}).ok());
        CHECK_FALSE(device->fill_particle_mesh(system.value(), mesh.value(), source, {}).ok());
        REQUIRE(device->end_frame().ok());

        device->destroy_mesh(small.value());
        device->destroy_mesh(mesh.value());
        device->destroy_texture(target.value());
        device->destroy_particles_3d(system.value());
        CHECK_FALSE(device->read_particles_3d(system.value()).ok());
    }
}

TEST_CASE("devices destroyed with live 3D particle systems shut down, and new ones work after") {
    constexpr std::uint32_t kAmount = 64;
    const ParticleProcess3D process = flock_process(false);
    std::vector<ParticleStep3D> steps = run_steps(2, 0.02F, 4.0F, 1.0F);
    for (ParticleStep3D& step : steps) {
        step.stages = flock_stages();
    }
    for (int round = 0; round < 2; ++round) {
        CAPTURE(round);
        std::vector<std::unique_ptr<RenderDevice>> devices = slash::test::hardware_devices();
        devices.push_back(render::create_software_device());
        for (auto& device : devices) {
            CAPTURE(render::backend_name(device->backend()));
            auto system = device->create_particles_3d(kAmount);
            REQUIRE_MESSAGE(system.ok(), error_of(system));
            const auto ran = device->process_particles_3d(system.value(), process, steps);
            REQUIRE_MESSAGE(ran.ok(), error_of(ran));
            const auto read = device->read_particles_3d(system.value());
            REQUIRE_MESSAGE(read.ok(), error_of(read));
            CHECK(read.value().size() == kAmount);
            device.reset();
        }
    }
}

#if !defined(__EMSCRIPTEN__) && defined(SLASH_RENDER_TEST_HOOKS)
TEST_CASE("3D particle meshes through the copy-pass path match the software device") {
    struct CopyPassGuard {
        bool previous;
        explicit CopyPassGuard(bool forced) noexcept
            : previous(render::detail::vertex_copy_pass_forced_for_test()) {
            render::detail::set_vertex_copy_pass_forced_for_test(forced);
        }
        CopyPassGuard(const CopyPassGuard&) = delete;
        CopyPassGuard& operator=(const CopyPassGuard&) = delete;
        CopyPassGuard(CopyPassGuard&&) = delete;
        CopyPassGuard& operator=(CopyPassGuard&&) = delete;
        ~CopyPassGuard() { render::detail::set_vertex_copy_pass_forced_for_test(previous); }
    };

    struct StageAllocFailGuard {
        bool previous;
        explicit StageAllocFailGuard(bool fail) noexcept
            : previous(render::detail::vertex_stage_alloc_fail_for_test()) {
            render::detail::set_vertex_stage_alloc_fail_for_test(fail);
        }
        StageAllocFailGuard(const StageAllocFailGuard&) = delete;
        StageAllocFailGuard& operator=(const StageAllocFailGuard&) = delete;
        StageAllocFailGuard(StageAllocFailGuard&&) = delete;
        StageAllocFailGuard& operator=(StageAllocFailGuard&&) = delete;
        ~StageAllocFailGuard() { render::detail::set_vertex_stage_alloc_fail_for_test(previous); }
    };

    auto diff_pixels = [](const Image& a, const Image& b) {
        REQUIRE(a.pixels.size() == b.pixels.size());
        int count = 0;
        for (std::size_t at = 0; at < a.pixels.size(); at += 4) {
            for (std::size_t c = 0; c < 4; ++c) {
                if (std::abs(int{a.pixels.at(at + c)} - int{b.pixels.at(at + c)}) > 2) {
                    ++count;
                    break;
                }
            }
        }
        return count;
    };

    auto draw_single = [](RenderDevice& device, render::MeshId mesh) {
        auto target = device.create_texture({.width = 64, .height = 64, .render_target = true});
        REQUIRE(target.ok());
        render::Scene3D scene;
        scene.camera = render::look_at({0.0F, 0.0F, 3.2F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 100.0F);
        scene.ambient = {0.2F, 0.2F, 0.25F};
        scene.lights = {{.type = render::LightType::Directional,
                         .color = {1.0F, 0.95F, 0.9F},
                         .direction = {-0.5F, -0.3F, -0.8F}}};
        REQUIRE(
            device.begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        const std::array<float, 16> identity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        CHECK(device
                  .draw_mesh(mesh, identity,
                             {.albedo = {0.9F, 0.6F, 0.3F, 1.0F},
                              .roughness = 0.5F,
                              .cull = render::CullMode::Disabled})
                  .ok());
        REQUIRE(device.end_frame().ok());
        auto image = device.read_texture(target.value());
        REQUIRE(image.ok());
        device.destroy_texture(target.value());
        return image.value();
    };

    auto draw_motion = [](RenderDevice& device, render::TextureId target, render::MeshId mesh) {
        render::Scene3D scene;
        scene.camera = render::look_at({0.0F, 0.0F, 3.2F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 100.0F);
        scene.ambient = {0.2F, 0.2F, 0.25F};
        scene.post.motion_blur = 1.0F;
        scene.post.motion_blur_max = 0.25F;
        scene.lights = {{.type = render::LightType::Directional,
                         .color = {1.0F, 0.95F, 0.9F},
                         .direction = {-0.5F, -0.3F, -0.8F}}};
        REQUIRE(device.begin_frame({.target = target, .clear = {0, 0, 0, 1}, .scene = scene}).ok());
        const std::array<float, 16> identity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        CHECK(device
                  .draw_mesh(mesh, identity,
                             {.albedo = {0.9F, 0.6F, 0.3F, 1.0F},
                              .roughness = 0.5F,
                              .cull = render::CullMode::Disabled})
                  .ok());
        REQUIRE(device.end_frame().ok());
        auto image = device.read_texture(target);
        REQUIRE(image.ok());
        return image.value();
    };

    auto place_one = [](RenderDevice& device, render::Particles3DId system, float x) {
        ParticleProcess3D process;
        process.emission_shape = EmissionShape::Point;
        process.emission_shape_offset = {x, 0.0F, 0.0F};
        process.direction = {1.0F, 0.0F, 0.0F};
        process.spread = 0.0F;
        process.gravity = {0.0F, 0.0F, 0.0F};
        set_range(process, ParticleParam::InitialVelocity, 0.0F, 0.0F);
        set_range(process, ParticleParam::Scale, 1.0F, 1.0F);
        ParticleStep3D step;
        step.delta = 0.01F;
        step.lifetime = 1.0F;
        step.system_phase = 1.0F;
        step.prev_system_phase = 0.0F;
        step.emitting = true;
        step.clear = true;
        REQUIRE(device.process_particles_3d(system, process, std::span(&step, 1)).ok());
    };

    const auto software = render::create_software_device();
    const Image expected = draw_particles(*software, 128);
    const CopyPassGuard guard(true);
    bool tested_any = false;
    bool saw_d3d12 = false;
    for (auto& device : slash::test::hardware_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const bool opengl = device->backend() == render::Backend::OpenGl ||
                            device->backend() == render::Backend::OpenGlEs;
        if (opengl) {
            continue;
        }
        if (device->backend() == render::Backend::D3D12) {
            saw_d3d12 = true;
            CHECK(device->gpu_skinning());
        }
        tested_any = true;

        const std::vector<Vertex3D> strip_source = card(0.6F);
        {
            auto system = device->create_particles_3d(1);
            REQUIRE(system.ok());
            auto mesh = device->create_mesh(strip_source, {});
            REQUIRE(mesh.ok());
            const Image original = draw_single(*device, mesh.value());
            ParticleMeshDraw3D draw;
            draw.box_low = {-5.0F, -5.0F, -5.0F};
            draw.box_high = {5.0F, 5.0F, 5.0F};
            {
                const StageAllocFailGuard fail(true);
                CHECK_FALSE(
                    device->fill_particle_mesh(system.value(), mesh.value(), strip_source, draw)
                        .ok());
            }
            CHECK(diff_pixels(draw_single(*device, mesh.value()), original) == 0);
            REQUIRE(
                device->fill_particle_mesh(system.value(), mesh.value(), strip_source, draw).ok());
            device->destroy_mesh(mesh.value());
            device->destroy_particles_3d(system.value());
        }

        const Image image = draw_particles(*device, 128);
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
        CHECK(differing <= 40);

        constexpr std::uint32_t kBigAmount = 300;
        {
            auto big_system = device->create_particles_3d(kBigAmount);
            REQUIRE(big_system.ok());
            auto big_mesh = device->create_mesh(
                std::vector<Vertex3D>(strip_source.size() * kBigAmount, strip_source[0]), {});
            REQUIRE(big_mesh.ok());
            const std::vector<Vertex3D> seed(strip_source.size() * kBigAmount, strip_source[0]);
            REQUIRE(device->update_mesh(big_mesh.value(), seed).ok());
            const Image original_big = draw_single(*device, big_mesh.value());
            ParticleMeshDraw3D draw;
            draw.box_low = {-5.0F, -5.0F, -5.0F};
            draw.box_high = {5.0F, 5.0F, 5.0F};
            {
                const StageAllocFailGuard fail(true);
                CHECK_FALSE(device
                                ->fill_particle_mesh(big_system.value(), big_mesh.value(),
                                                     strip_source, draw)
                                .ok());
            }
            CHECK(diff_pixels(draw_single(*device, big_mesh.value()), original_big) == 0);
            REQUIRE(
                device->fill_particle_mesh(big_system.value(), big_mesh.value(), strip_source, draw)
                    .ok());
            device->destroy_mesh(big_mesh.value());
            device->destroy_particles_3d(big_system.value());
        }

        constexpr std::uint32_t kAmount = 16;
        auto system = device->create_particles_3d(kAmount);
        REQUIRE(system.ok());
        const std::vector<ParticleStep3D> steps = run_steps(4, 1.0F / 60.0F, 2.0F, 1.0F);
        REQUIRE(device->process_particles_3d(system.value(), flock_process(false), steps).ok());
        const std::vector<Vertex3D> source = card(0.4F);
        auto mesh = device->create_mesh(std::vector<Vertex3D>(source.size() * kAmount), {});
        REQUIRE(mesh.ok());
        ParticleMeshDraw3D draw;
        draw.box_low = {-5.0F, -5.0F, -5.0F};
        draw.box_high = {5.0F, 5.0F, 5.0F};
        REQUIRE(device->fill_particle_mesh(system.value(), mesh.value(), source, draw).ok());
        draw.order = render::ParticleOrder3D::ViewDepth;
        draw.sort_direction = {0.0F, 0.0F, 1.0F};
        REQUIRE(device->fill_particle_mesh(system.value(), mesh.value(), source, draw).ok());
        auto target = device->create_texture({.width = 32, .height = 32, .render_target = true});
        REQUIRE(target.ok());
        render::Scene3D scene;
        scene.camera = render::look_at({0.0F, 0.0F, 5.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 100.0F);
        scene.use_taa = true;
        REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        const std::array<float, 16> identity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        CHECK(device
                  ->draw_mesh(mesh.value(), identity,
                              {.albedo = {1.0F, 1.0F, 1.0F, 1.0F},
                               .unshaded = true,
                               .cull = render::CullMode::Disabled})
                  .ok());
        REQUIRE(device->end_frame().ok());
        device->destroy_texture(target.value());
        device->destroy_mesh(mesh.value());
        device->destroy_particles_3d(system.value());

        {
            auto one = device->create_particles_3d(1);
            REQUIRE(one.ok());
            auto skin_ref_mesh = device->create_mesh(strip_source, {});
            auto part_ref_mesh = device->create_mesh(strip_source, {});
            auto seq_mesh = device->create_mesh(strip_source, {});
            auto skin = device->create_skin({.vertices = strip_source});
            REQUIRE(skin_ref_mesh.ok());
            REQUIRE(part_ref_mesh.ok());
            REQUIRE(seq_mesh.ok());
            REQUIRE(skin.ok());
            ParticleMeshDraw3D box_draw;
            box_draw.box_low = {-5.0F, -5.0F, -5.0F};
            box_draw.box_high = {5.0F, 5.0F, 5.0F};

            REQUIRE(device
                        ->skin_mesh(skin_ref_mesh.value(), skin.value(), {}, {}, box_draw.box_low,
                                    box_draw.box_high)
                        .ok());
            const Image skin_only = draw_single(*device, skin_ref_mesh.value());

            REQUIRE(
                device
                    ->fill_particle_mesh(one.value(), part_ref_mesh.value(), strip_source, box_draw)
                    .ok());
            const Image particle_only = draw_single(*device, part_ref_mesh.value());

            REQUIRE(device
                        ->skin_mesh(seq_mesh.value(), skin.value(), {}, {}, box_draw.box_low,
                                    box_draw.box_high)
                        .ok());
            REQUIRE(
                device->fill_particle_mesh(one.value(), seq_mesh.value(), strip_source, box_draw)
                    .ok());
            CHECK(diff_pixels(draw_single(*device, seq_mesh.value()), particle_only) == 0);

            REQUIRE(
                device->fill_particle_mesh(one.value(), seq_mesh.value(), strip_source, box_draw)
                    .ok());
            REQUIRE(device
                        ->skin_mesh(seq_mesh.value(), skin.value(), {}, {}, box_draw.box_low,
                                    box_draw.box_high)
                        .ok());
            CHECK(diff_pixels(draw_single(*device, seq_mesh.value()), skin_only) == 0);

            REQUIRE(device
                        ->skin_mesh(seq_mesh.value(), skin.value(), {}, {}, box_draw.box_low,
                                    box_draw.box_high)
                        .ok());
            const std::vector<Vertex3D> wrong_source(strip_source.begin(),
                                                     strip_source.begin() + 3);
            CHECK_FALSE(
                device->fill_particle_mesh(one.value(), seq_mesh.value(), wrong_source, box_draw)
                    .ok());
            CHECK(diff_pixels(draw_single(*device, seq_mesh.value()), skin_only) == 0);

            {
                constexpr std::uint32_t kFailAmount = 400;
                const std::vector<Vertex3D> fail_vertices(strip_source.size() * kFailAmount,
                                                          strip_source[0]);
                std::vector<Vertex3D> tiled_vertices;
                tiled_vertices.reserve(strip_source.size() * kFailAmount);
                for (std::uint32_t i = 0; i < kFailAmount; ++i) {
                    tiled_vertices.insert(tiled_vertices.end(), strip_source.begin(),
                                          strip_source.end());
                }
                auto fail_system = device->create_particles_3d(kFailAmount);
                auto fail_skin = device->create_skin({.vertices = tiled_vertices});
                auto fail_mesh = device->create_mesh(fail_vertices, {});
                auto fail_ref = device->create_mesh(fail_vertices, {});
                REQUIRE(fail_system.ok());
                REQUIRE(fail_skin.ok());
                REQUIRE(fail_mesh.ok());
                REQUIRE(fail_ref.ok());
                REQUIRE(device
                            ->skin_mesh(fail_mesh.value(), fail_skin.value(), {}, {},
                                        box_draw.box_low, box_draw.box_high)
                            .ok());
                {
                    const StageAllocFailGuard fail(true);
                    CHECK_FALSE(device
                                    ->fill_particle_mesh(fail_system.value(), fail_mesh.value(),
                                                         strip_source, box_draw)
                                    .ok());
                }
                const Image fail_skinned = draw_single(*device, fail_mesh.value());
                REQUIRE(device
                            ->skin_mesh(fail_ref.value(), fail_skin.value(), {}, {},
                                        box_draw.box_low, box_draw.box_high)
                            .ok());
                const Image fail_skin_only = draw_single(*device, fail_ref.value());
                CHECK(diff_pixels(fail_skinned, fail_skin_only) == 0);
                device->destroy_mesh(fail_ref.value());
                device->destroy_mesh(fail_mesh.value());
                device->destroy_skin(fail_skin.value());
                device->destroy_particles_3d(fail_system.value());
            }

            device->destroy_skin(skin.value());
            device->destroy_mesh(seq_mesh.value());
            device->destroy_mesh(part_ref_mesh.value());
            device->destroy_mesh(skin_ref_mesh.value());
            device->destroy_particles_3d(one.value());
        }

        for (const bool forced : {false, true}) {
            CAPTURE(forced);
            const CopyPassGuard mode(forced);
            const std::vector<Vertex3D> quad = card(0.8F);
            ParticleMeshDraw3D box_draw;
            box_draw.box_low = {-5.0F, -5.0F, -5.0F};
            box_draw.box_high = {5.0F, 5.0F, 5.0F};

            auto mover = device->create_particles_3d(1);
            REQUIRE(mover.ok());
            place_one(*device, mover.value(), -0.5F);
            auto live_prev = device->read_particles_3d(mover.value());
            REQUIRE(live_prev.ok());
            std::vector<Vertex3D> ref_prev(quad.size());
            render::particle_mesh_vertices_3d(live_prev.value(), quad, box_draw, ref_prev);

            auto gpu_mesh = device->create_mesh(quad, {});
            auto ref_mesh = device->create_mesh(ref_prev, {});
            auto still_mesh = device->create_mesh(quad, {});
            auto target_gpu =
                device->create_texture({.width = 64, .height = 64, .render_target = true});
            auto target_ref =
                device->create_texture({.width = 64, .height = 64, .render_target = true});
            auto target_still =
                device->create_texture({.width = 64, .height = 64, .render_target = true});
            REQUIRE(gpu_mesh.ok());
            REQUIRE(ref_mesh.ok());
            REQUIRE(still_mesh.ok());
            REQUIRE(target_gpu.ok());
            REQUIRE(target_ref.ok());
            REQUIRE(target_still.ok());

            REQUIRE(
                device->fill_particle_mesh(mover.value(), gpu_mesh.value(), quad, box_draw).ok());
            place_one(*device, mover.value(), 0.0F);
            auto live_curr = device->read_particles_3d(mover.value());
            REQUIRE(live_curr.ok());
            std::vector<Vertex3D> ref_curr(quad.size());
            render::particle_mesh_vertices_3d(live_curr.value(), quad, box_draw, ref_curr);
            REQUIRE(device->update_mesh(still_mesh.value(), ref_curr).ok());

            (void)draw_motion(*device, target_gpu.value(), gpu_mesh.value());
            (void)draw_motion(*device, target_ref.value(), ref_mesh.value());
            (void)draw_motion(*device, target_still.value(), still_mesh.value());

            place_one(*device, mover.value(), 0.13F);
            REQUIRE(
                device->fill_particle_mesh(mover.value(), gpu_mesh.value(), quad, box_draw).ok());
            place_one(*device, mover.value(), 0.0F);
            REQUIRE(
                device->fill_particle_mesh(mover.value(), gpu_mesh.value(), quad, box_draw).ok());
            REQUIRE(device->update_mesh(ref_mesh.value(), ref_curr).ok());
            REQUIRE(device->update_mesh(still_mesh.value(), ref_curr).ok());

            const Image gpu_img = draw_motion(*device, target_gpu.value(), gpu_mesh.value());
            const Image ref_img = draw_motion(*device, target_ref.value(), ref_mesh.value());
            const Image still_img = draw_motion(*device, target_still.value(), still_mesh.value());
            CHECK(diff_pixels(gpu_img, ref_img) <= 6);
            CHECK(diff_pixels(gpu_img, still_img) > 100);

            device->destroy_texture(target_still.value());
            device->destroy_texture(target_ref.value());
            device->destroy_texture(target_gpu.value());
            device->destroy_mesh(still_mesh.value());
            device->destroy_mesh(ref_mesh.value());
            device->destroy_mesh(gpu_mesh.value());
            device->destroy_particles_3d(mover.value());
        }
    }
    if (!slash::platform::environment_variable("SLASH_EXPECT_GPU").empty()) {
        CHECK(tested_any);
    }
    if (slash::platform::environment_variable("SDL_GPU_DRIVER") == "direct3d12") {
        CHECK(saw_d3d12);
    }
}
#endif
