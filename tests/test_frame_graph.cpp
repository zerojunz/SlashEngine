
#include "../engine/render/src/frame_graph.hpp"
#include "../engine/render/src/gpu_device.hpp"
#include "devices.hpp"

#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/mesh.hpp"
#ifndef __EMSCRIPTEN__
#include "slash/shader_compiler/shader_compiler.hpp"
#endif

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

using slash::render::detail::FrameGraph;
using slash::render::detail::GraphContext;
using slash::render::detail::GraphPassKind;
using slash::render::detail::GraphShape;

namespace render = slash::render;

namespace {

constexpr GraphShape kHalf{.key = 1, .bytes = 1000};
constexpr GraphShape kFull{.key = 2, .bytes = 4000};

}

TEST_CASE("the frame graph leaves out passes nothing kept reads, and runs the rest in order") {
    FrameGraph graph;
    const auto target = graph.import("target");
    const auto depth = graph.transient("depth", kFull);
    const auto unused = graph.transient("unused", kHalf);
    const auto glow = graph.transient("glow", kHalf);
    std::vector<std::string> ran;
    const auto record = [&](const char* name) {
        return [&ran, name](const GraphContext&) { ran.emplace_back(name); };
    };
    graph.add_pass(
        {.name = "prepass", .kind = GraphPassKind::Render, .reads = {}, .writes = {depth}},
        record("prepass"));
    graph.add_pass(
        {.name = "orphan", .kind = GraphPassKind::Compute, .reads = {depth}, .writes = {unused}},
        record("orphan"));
    graph.add_pass(
        {.name = "glow", .kind = GraphPassKind::Render, .reads = {depth}, .writes = {glow}},
        record("glow"));
    graph.add_pass(
        {.name = "tonemap", .kind = GraphPassKind::Render, .reads = {glow}, .writes = {target}},
        record("tonemap"));
    graph.add_pass({.name = "stats",
                    .kind = GraphPassKind::Cpu,
                    .reads = {},
                    .writes = {},
                    .side_effects = true},
                   record("stats"));
    const auto compiled = graph.compile();
    REQUIRE(compiled.ok());
    CHECK(compiled.value().culled == std::vector<std::uint32_t>{1});
    graph.execute(compiled.value());
    CHECK(ran == std::vector<std::string>{"prepass", "glow", "tonemap", "stats"});
    CHECK(compiled.value().transient_bytes == kFull.bytes + kHalf.bytes);
    const auto report = graph.report(compiled.value());
    CHECK(report.passes.at(1).culled);
    CHECK_FALSE(report.passes.at(2).culled);
}

TEST_CASE(
    "the frame graph shares allocations between transient resources whose uses don't overlap") {
    FrameGraph graph;
    const auto target = graph.import("target");
    const auto a = graph.transient("a", kHalf);
    const auto b = graph.transient("b", kHalf);
    const auto c = graph.transient("c", kHalf);
    const auto d = graph.transient("d", kFull);
    graph.add_pass({.name = "1", .kind = GraphPassKind::Render, .reads = {}, .writes = {a}});
    graph.add_pass({.name = "2", .kind = GraphPassKind::Render, .reads = {a}, .writes = {b}});
    graph.add_pass({.name = "3", .kind = GraphPassKind::Render, .reads = {b}, .writes = {c, d}});
    graph.add_pass(
        {.name = "4", .kind = GraphPassKind::Render, .reads = {c, d}, .writes = {target}});
    const auto compiled = graph.compile();
    REQUIRE(compiled.ok());
    const auto& slots = compiled.value().slots;
    CHECK(slots[a] == slots[c]);
    CHECK(slots[a] != slots[b]);
    CHECK(slots[d] != slots[a]);
    CHECK(compiled.value().allocations.size() == 3);
    CHECK(compiled.value().transient_bytes == (3 * kHalf.bytes) + kFull.bytes);
    CHECK(compiled.value().allocated_bytes == (2 * kHalf.bytes) + kFull.bytes);
}

TEST_CASE("the frame graph merges compute passes that touch nothing another in the group writes") {
    FrameGraph graph;
    const auto target = graph.import("target");
    const auto cells = graph.transient("cells", kFull);
    const auto light = graph.transient("light", kFull);
    const auto probes = graph.transient("probes", kHalf);
    const auto spare = graph.transient("spare", kHalf);
    graph.add_pass(
        {.name = "cells", .kind = GraphPassKind::Compute, .reads = {}, .writes = {cells}});
    graph.add_pass(
        {.name = "probes", .kind = GraphPassKind::Compute, .reads = {}, .writes = {probes}});
    graph.add_pass(
        {.name = "light", .kind = GraphPassKind::Compute, .reads = {cells}, .writes = {light}});
    graph.add_pass(
        {.name = "spare", .kind = GraphPassKind::Compute, .reads = {probes}, .writes = {spare}});
    graph.add_pass({.name = "draw",
                    .kind = GraphPassKind::Render,
                    .reads = {light, spare},
                    .writes = {target}});
    const auto compiled = graph.compile();
    REQUIRE(compiled.ok());
    const auto& passes = compiled.value().passes;
    REQUIRE(passes.size() == 5);
    CHECK(passes[0].group == passes[1].group);
    CHECK(passes[2].group == passes[1].group + 1);
    CHECK(passes[3].group == passes[2].group);
    CHECK(passes[4].group == passes[3].group + 1);
    CHECK(compiled.value().groups == 3);
    CHECK(compiled.value().slots[probes] != compiled.value().slots[spare]);
    std::vector<std::uint32_t> opened;
    std::vector<std::uint32_t> closed;
    graph.execute(
        compiled.value(), [&](std::uint32_t group) { opened.push_back(group); },
        [&](std::uint32_t group) { closed.push_back(group); });
    CHECK(opened == std::vector<std::uint32_t>{0, 1});
    CHECK(closed == std::vector<std::uint32_t>{0, 1});
}

TEST_CASE("the frame graph refuses a pass reading a transient resource nothing wrote") {
    FrameGraph graph;
    const auto target = graph.import("target");
    const auto history = graph.transient("history", kHalf);
    graph.add_pass(
        {.name = "resolve", .kind = GraphPassKind::Render, .reads = {history}, .writes = {target}});
    const auto compiled = graph.compile();
    REQUIRE_FALSE(compiled.ok());
    CHECK(compiled.error().message.find("'history'") != std::string::npos);
    FrameGraph other;
    other.add_pass({.name = "bad", .kind = GraphPassKind::Render, .reads = {}, .writes = {7}});
    CHECK_FALSE(other.compile().ok());
}

TEST_CASE("a transient pool keeps allocations from frame to frame and drops those left unused") {
    slash::render::detail::TransientPool<int> pool;
    int made = 0;
    std::vector<int> dropped;
    const auto make = [&](const GraphShape&) -> slash::Result<int> { return ++made; };
    const auto drop = [&](int handle) { dropped.push_back(handle); };
    slash::render::detail::CompiledGraph two;
    two.allocations = {kHalf, kHalf};
    slash::render::detail::CompiledGraph one;
    one.allocations = {kFull};
    pool.next_frame(drop);
    const auto first = pool.acquire(two, make, drop);
    REQUIRE(first.ok());
    CHECK(first.value() == std::vector<int>{1, 2});
    const auto again = pool.acquire(two, make, drop);
    REQUIRE(again.ok());
    CHECK(again.value() == std::vector<int>{1, 2});
    CHECK(pool.frame_bytes() == 2 * kHalf.bytes);
    pool.next_frame(drop);
    const auto second = pool.acquire(two, make, drop);
    REQUIRE(second.ok());
    CHECK(second.value() == std::vector<int>{1, 2});
    CHECK(made == 2);
    CHECK(pool.bytes() == 2 * kHalf.bytes);
    for (int frame = 0; frame < 3; ++frame) {
        pool.next_frame(drop);
        REQUIRE(pool.acquire(one, make, drop).ok());
    }
    CHECK(dropped == std::vector<int>{1, 2});
    CHECK(pool.bytes() == kFull.bytes);
    CHECK(pool.frame_bytes() == kFull.bytes);
    pool.clear(drop);
    CHECK(dropped == std::vector<int>{1, 2, 3});
}

TEST_CASE("a frame's graph reports add up, numbering the later graph's groups after the first's") {
    using slash::render::detail::FrameGraphReport;
    FrameGraphReport first;
    first.passes = {{.name = "a", .kind = GraphPassKind::Render, .culled = false, .group = 0},
                    {.name = "b", .kind = GraphPassKind::Render, .culled = false, .group = 1}};
    first.groups = 2;
    first.resources = 1;
    first.transient_bytes = 10;
    FrameGraphReport second;
    second.passes = {{.name = "c", .kind = GraphPassKind::Copy, .culled = false, .group = 0},
                     {.name = "d", .kind = GraphPassKind::Render, .culled = true, .group = 0}};
    second.groups = 1;
    second.resources = 2;
    second.transient_bytes = 5;
    first.add(second);
    REQUIRE(first.passes.size() == 4);
    CHECK(first.passes[2].name == "c");
    CHECK(first.passes[2].group == 2);
    CHECK(first.passes[3].group == 0);
    CHECK(first.groups == 3);
    CHECK(first.resources == 3);
    CHECK(first.transient_bytes == 15);
}

TEST_CASE("execute_if runs selected passes in order and balances compute group callbacks") {
    FrameGraph graph;
    const auto target = graph.import("target");
    const auto a = graph.transient("a", kHalf);
    const auto b = graph.transient("b", kHalf);
    const auto c = graph.transient("c", kHalf);
    const auto dead = graph.transient("dead", kHalf);
    std::vector<std::string> events;
    const auto record = [&](const char* name) {
        return [&events, name](const GraphContext&) { events.emplace_back(name); };
    };
    const auto p0 = graph.add_pass(
        {.name = "c0", .kind = GraphPassKind::Compute, .reads = {}, .writes = {a}}, record("c0"));
    const auto p1 = graph.add_pass(
        {.name = "c1", .kind = GraphPassKind::Compute, .reads = {}, .writes = {b}}, record("c1"));
    const auto p_dead = graph.add_pass(
        {.name = "dead", .kind = GraphPassKind::Render, .reads = {a}, .writes = {dead}},
        record("dead"));
    const auto p2 = graph.add_pass(
        {.name = "c2", .kind = GraphPassKind::Compute, .reads = {}, .writes = {c}}, record("c2"));
    const auto p3 = graph.add_pass(
        {.name = "out", .kind = GraphPassKind::Render, .reads = {a, b, c}, .writes = {target}},
        record("out"));
    const auto compiled = graph.compile();
    REQUIRE(compiled.ok());
    CHECK(compiled.value().culled == std::vector<std::uint32_t>{p_dead});
    const auto begin_group = [&](std::uint32_t g) {
        events.push_back("begin:" + std::to_string(g));
    };
    const auto end_group = [&](std::uint32_t g) { events.push_back("end:" + std::to_string(g)); };
    graph.execute_if(
        compiled.value(), [&](std::uint32_t pass) { return pass == p0 || pass == p2; }, begin_group,
        end_group);
    CHECK(events == std::vector<std::string>{"begin:0", "c0", "end:0", "begin:0", "c2", "end:0"});
    events.clear();
    graph.execute_if(
        compiled.value(), [&](std::uint32_t pass) { return pass == p1 || pass == p3; }, begin_group,
        end_group);
    CHECK(events == std::vector<std::string>{"begin:0", "c1", "end:0", "out"});
}

TEST_CASE("storage bit in GraphShape key isolates compute transients from render-only ones") {
    constexpr std::uint64_t kFormat = 40U;
    constexpr std::uint64_t kW = 64U;
    constexpr std::uint64_t kH = 32U;
    const GraphShape render_only{.key = (kFormat << 48U) | (kW << 24U) | kH, .bytes = kW * kH * 8U};
    const GraphShape storage_rw{.key = (std::uint64_t{1U} << 56U) | (kFormat << 48U) | (kW << 24U) |
                                       kH,
                                .bytes = kW * kH * 8U};
    CHECK(render_only != storage_rw);

    FrameGraph graph;
    const auto screen = graph.import("screen");
    const auto r0 = graph.transient("r0", render_only);
    const auto s0 = graph.transient("s0", storage_rw);
    const auto s1 = graph.transient("s1", storage_rw);
    graph.add_pass({.name = "p0", .kind = GraphPassKind::Render, .reads = {}, .writes = {r0}});
    graph.add_pass({.name = "p1", .kind = GraphPassKind::Compute, .reads = {r0}, .writes = {s0}});
    graph.add_pass(
        {.name = "p2", .kind = GraphPassKind::Render, .reads = {s0}, .writes = {screen}});
    graph.add_pass({.name = "p3", .kind = GraphPassKind::Compute, .reads = {}, .writes = {s1}});
    graph.add_pass(
        {.name = "p4", .kind = GraphPassKind::Render, .reads = {s1}, .writes = {screen}});
    const auto compiled = graph.compile();
    REQUIRE(compiled.ok());
    CHECK(compiled.value().slots[r0] != compiled.value().slots[s0]);
    CHECK(compiled.value().slots[s0] == compiled.value().slots[s1]);
    CHECK(compiled.value().allocations.size() == 2);
}

TEST_CASE("execute_if aliases transient resources across distinct phase callbacks") {
    FrameGraph graph;
    const auto screen = graph.import("screen");
    const auto t0 = graph.transient("t0", kHalf);
    const auto t1 = graph.transient("t1", kHalf);
    const auto t2 = graph.transient("t2", kHalf);
    std::vector<int> phase_of;
    std::vector<std::string> ran;
    auto add = [&](const char* name, int phase, std::vector<slash::render::detail::GraphResource> r,
                   std::vector<slash::render::detail::GraphResource> w) {
        const auto id =
            graph.add_pass({.name = name,
                            .kind = GraphPassKind::Cpu,
                            .reads = std::move(r),
                            .writes = std::move(w)},
                           [&ran, name](const GraphContext&) { ran.emplace_back(name); });
        if (phase_of.size() <= id) {
            phase_of.resize(id + 1);
        }
        phase_of[id] = phase;
    };
    add("post_opaque", 0, {screen}, {t0});
    add("post_transparent", 1, {screen, t0}, {t1});
    add("post_upscale_a", 2, {screen, t1}, {t2});
    add("post_upscale_b", 2, {screen, t2}, {screen});
    const auto compiled = graph.compile();
    REQUIRE(compiled.ok());
    CHECK(compiled.value().slots[t0] == compiled.value().slots[t2]);
    CHECK(compiled.value().allocated_bytes < compiled.value().transient_bytes);
    for (int phase = 0; phase < 3; ++phase) {
        graph.execute_if(compiled.value(),
                         [&](std::uint32_t pass) { return phase_of[pass] == phase; });
    }
    CHECK(ran == std::vector<std::string>{"post_opaque", "post_transparent", "post_upscale_a",
                                          "post_upscale_b"});
}

TEST_CASE(
    "depth shape keys never alias color shapes and alias only when lifetimes do not overlap") {
    using slash::render::detail::graph_texture_shape;
    using slash::render::detail::GraphTextureUsage;
    constexpr std::uint8_t kFormat = 55U;
    constexpr std::uint32_t kW = 64U;
    constexpr std::uint32_t kH = 32U;
    constexpr auto color_same_fmt =
        graph_texture_shape(kFormat, kW, kH, 4, GraphTextureUsage::Color);
    constexpr auto storage_color =
        graph_texture_shape(kFormat, kW, kH, 4, GraphTextureUsage::Storage);
    constexpr auto depth = graph_texture_shape(kFormat, kW, kH, 4, GraphTextureUsage::Depth);
    CHECK(depth.bytes == 8192U);
    CHECK((depth.key >> 56U) == 2U);
    CHECK((storage_color.key >> 56U) == 1U);
    CHECK(color_same_fmt != storage_color);
    CHECK(color_same_fmt.key == 0x0037000040000020ULL);
    CHECK(depth != color_same_fmt);
    CHECK(depth != storage_color);

    SUBCASE("non-overlapping depth shapes share one slot and never share with color") {
        FrameGraph graph;
        const auto target = graph.import("target");
        const auto color = graph.transient("color", color_same_fmt);
        const auto prepass_depth = graph.transient("prepass_depth", depth);
        const auto scene_depth = graph.transient("scene_depth", depth);
        graph.add_pass({.name = "prepass",
                        .kind = GraphPassKind::Render,
                        .reads = {},
                        .writes = {prepass_depth}});
        graph.add_pass({.name = "ssao",
                        .kind = GraphPassKind::Render,
                        .reads = {prepass_depth},
                        .writes = {color}});
        graph.add_pass({.name = "main",
                        .kind = GraphPassKind::Render,
                        .reads = {color},
                        .writes = {scene_depth, target}});
        const auto compiled = graph.compile();
        REQUIRE(compiled.ok());
        CHECK(compiled.value().slots[prepass_depth] == compiled.value().slots[scene_depth]);
        CHECK(compiled.value().slots[prepass_depth] != compiled.value().slots[color]);
        CHECK(compiled.value().allocations.size() == 2);
        CHECK(compiled.value().allocated_bytes == depth.bytes + color_same_fmt.bytes);
    }

    SUBCASE("overlapping depth shapes get two distinct slots") {
        FrameGraph graph;
        const auto target = graph.import("target");
        const auto prepass_depth = graph.transient("prepass_depth", depth);
        const auto scene_depth = graph.transient("scene_depth", depth);
        graph.add_pass({.name = "prepass",
                        .kind = GraphPassKind::Render,
                        .reads = {},
                        .writes = {prepass_depth}});
        graph.add_pass(
            {.name = "main", .kind = GraphPassKind::Render, .reads = {}, .writes = {scene_depth}});
        graph.add_pass({.name = "taa",
                        .kind = GraphPassKind::Render,
                        .reads = {prepass_depth, scene_depth},
                        .writes = {target}});
        const auto compiled = graph.compile();
        REQUIRE(compiled.ok());
        CHECK(compiled.value().slots[prepass_depth] != compiled.value().slots[scene_depth]);
        CHECK(compiled.value().allocations.size() == 2);
        CHECK(compiled.value().allocated_bytes == 2 * depth.bytes);
    }
}

TEST_CASE("consecutive compute passes writing the same imported resource stay in distinct groups") {
    FrameGraph graph;
    const auto dilated_depth = graph.transient("dilated_depth", kHalf);
    const auto dilated_motion = graph.transient("dilated_motion", kHalf);
    const auto reconstructed = graph.import("fsr_reconstructed");
    const auto output = graph.import("output");
    graph.add_pass({.name = "dilate",
                    .kind = GraphPassKind::Render,
                    .reads = {},
                    .writes = {dilated_depth, dilated_motion}});
    graph.add_pass({.name = "reconstruct_clear",
                    .kind = GraphPassKind::Compute,
                    .reads = {dilated_depth, dilated_motion},
                    .writes = {reconstructed}});
    graph.add_pass({.name = "reconstruct_scatter",
                    .kind = GraphPassKind::Compute,
                    .reads = {dilated_depth, dilated_motion},
                    .writes = {reconstructed}});
    graph.add_pass({.name = "depth_clip",
                    .kind = GraphPassKind::Render,
                    .reads = {reconstructed, dilated_depth},
                    .writes = {output}});
    const auto compiled = graph.compile();
    REQUIRE(compiled.ok());
    REQUIRE(compiled.value().passes.size() == 4);
    CHECK(compiled.value().passes[1].group != compiled.value().passes[2].group);
    CHECK(compiled.value().passes[2].group == compiled.value().passes[1].group + 1);
    CHECK(compiled.value().groups == 4);
}

TEST_CASE("unified frame graph aliases depth without TAA and keeps two slots with TAA") {
    auto gpu = slash::test::gpu_device();
    if (gpu == nullptr) {
        return;
    }
    const auto software = slash::render::create_software_device();
    slash::render::detail::GpuGraphProbe probe;
    const slash::render::Mat4 kIdentity{1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F,
                                        0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
    const auto make_translation = [kIdentity](float x, float y, float z) {
        slash::render::Mat4 m = kIdentity;
        m[12] = x;
        m[13] = y;
        m[14] = z;
        return m;
    };
    const auto run_scene = [&](slash::render::RenderDevice& dev, bool with_taa, int frames) {
        const std::vector<slash::render::Vertex3D> verts{
            {.position = {-0.5F, -0.5F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}, .uv = {0.0F, 0.0F}},
            {.position = {0.5F, -0.5F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}, .uv = {1.0F, 0.0F}},
            {.position = {0.5F, 0.5F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}, .uv = {1.0F, 1.0F}},
            {.position = {-0.5F, 0.5F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}, .uv = {0.0F, 1.0F}},
        };
        const std::vector<std::uint32_t> indices{0, 1, 2, 0, 2, 3};
        const auto mesh = dev.create_mesh(verts, indices);
        REQUIRE(mesh.ok());
        const auto target =
            dev.create_texture({.width = 64, .height = 64, .render_target = true}, {});
        REQUIRE(target.ok());
        slash::render::Scene3D scene;
        scene.method = slash::render::RenderMethod::ForwardPlus;
        scene.ssao.enabled = true;
        scene.use_taa = with_taa;
        scene.projection = slash::render::orthogonal(1.0F, 1.0F, 0.1F, 10.0F);
        scene.camera = kIdentity;
        scene.lights.push_back(slash::render::Light3D{.type = slash::render::LightType::Directional,
                                                      .color = {1.0F, 1.0F, 1.0F},
                                                      .energy = 1.0F,
                                                      .direction = {0.0F, 0.0F, -1.0F}});
        slash::render::Material3D mat;
        mat.albedo = {0.8F, 0.3F, 0.2F, 1.0F};
        for (int f = 0; f < frames; ++f) {
            const auto before = probe.texture_creations;
            REQUIRE(dev.begin_frame({.target = target.value(),
                                     .clear = {0.05F, 0.05F, 0.1F, 1.0F},
                                     .scene = scene})
                        .ok());
            REQUIRE(dev.draw_mesh(mesh.value(), make_translation(0.0F, 0.0F, -2.0F), mat).ok());
            REQUIRE(dev.end_frame().ok());
            if (&dev == gpu.get()) {
                CHECK(probe.live_frames == 0U);
                REQUIRE(probe.prepass_depth != nullptr);
                REQUIRE(probe.scene_depth != nullptr);
                CHECK((probe.scene_depth == probe.prepass_depth) == (!with_taa || f == 0));
                if (f == frames - 1) {
                    CHECK(probe.texture_creations == before);
                }
            }
        }
        const slash::render::Stats stats = dev.stats();
        const auto img = dev.read_texture(target.value());
        REQUIRE(img.ok());
        dev.destroy_texture(target.value());
        dev.destroy_mesh(mesh.value());
        return std::pair{img.value(), stats};
    };

    const auto [gpu_no_taa, gpu_no_taa_stats] = run_scene(*gpu, false, 2);
    const auto [sw_no_taa, sw_no_taa_stats] = run_scene(*software, false, 2);
    CHECK(gpu_no_taa_stats.transient_allocated_bytes < gpu_no_taa_stats.transient_bytes);
    CHECK(gpu_no_taa_stats.graph_passes == sw_no_taa_stats.graph_passes);
    int max_diff_no_taa = 0;
    for (std::size_t i = 0; i < gpu_no_taa.pixels.size(); ++i) {
        max_diff_no_taa =
            std::max(max_diff_no_taa, std::abs(static_cast<int>(gpu_no_taa.pixels[i]) -
                                               static_cast<int>(sw_no_taa.pixels[i])));
    }
    CHECK(max_diff_no_taa <= 6);

    const auto [gpu_taa, gpu_taa_stats] = run_scene(*gpu, true, 3);
    const auto [sw_taa, sw_taa_stats] = run_scene(*software, true, 3);
    CHECK(gpu_taa_stats.graph_passes == sw_taa_stats.graph_passes);
    CHECK(gpu_taa_stats.transient_bytes == gpu_no_taa_stats.transient_bytes);
    CHECK(gpu_taa_stats.transient_allocated_bytes >=
          gpu_no_taa_stats.transient_allocated_bytes + (64ULL * 64ULL * 4ULL));
    int max_diff_taa = 0;
    for (std::size_t i = 0; i < gpu_taa.pixels.size(); ++i) {
        max_diff_taa = std::max(max_diff_taa, std::abs(static_cast<int>(gpu_taa.pixels[i]) -
                                                       static_cast<int>(sw_taa.pixels[i])));
    }
    CHECK(max_diff_taa <= 8);
}

namespace {

render::MeshId graph_quad(render::RenderDevice& device) {
    const std::array<render::Vertex3D, 4> vertices{{
        {.position = {-0.55F, -0.55F, 0.0F}, .normal = {0, 0, 1}},
        {.position = {0.55F, -0.55F, 0.0F}, .normal = {0, 0, 1}},
        {.position = {0.55F, 0.55F, 0.0F}, .normal = {0, 0, 1}},
        {.position = {-0.55F, 0.55F, 0.0F}, .normal = {0, 0, 1}},
    }};
    const std::array<std::uint32_t, 6> indices{0, 1, 2, 0, 2, 3};
    auto mesh = device.create_mesh(vertices, indices);
    REQUIRE(mesh.ok());
    return mesh.value();
}

render::TextureId graph_target(render::RenderDevice& device, std::uint32_t size) {
    auto target = device.create_texture({.width = size, .height = size, .render_target = true}, {});
    REQUIRE(target.ok());
    return target.value();
}

slash::Result<void> draw_graph_quad(render::RenderDevice& device, render::TextureId target,
                                    render::MeshId mesh, const render::Scene3D& scene,
                                    float x = 0.0F, bool lit = false) {
    render::Mat4 model = render::Scene3D{}.camera;
    model[12] = x;
    model[14] = -2.0F;
    render::Material3D material;
    material.cull = render::CullMode::Disabled;
    material.unshaded = !lit;
    material.albedo = {0.8F, 0.35F, 0.18F, 1.0F};
    if (lit) {
        material.albedo = {1.0F, 1.0F, 1.0F, 1.0F};
        material.roughness = 1.0F;
    }
    auto begun = device.begin_frame({.target = target, .clear = {0, 0, 0, 1}, .scene = scene});
    REQUIRE(begun.ok());
    REQUIRE(begun.value());
    REQUIRE(device.draw_mesh(mesh, model, material).ok());
    return device.end_frame();
}

}

#ifndef __EMSCRIPTEN__
TEST_CASE("a rejected compositor producer cannot publish a previous target's pixels") {
    using Failure = render::detail::GpuGraphProbe::Failure;
    auto gpu = slash::test::gpu_device();
    if (!gpu) {
        return;
    }
    render::detail::GpuGraphProbe probe;
    const auto mesh = graph_quad(*gpu);
    const auto first = graph_target(*gpu, 64);
    const auto next = graph_target(*gpu, 64);
    const auto make_shader = [&](const render::ShaderSource& source) {
        const auto compiled = slash::shader_compiler::compile(source);
        REQUIRE_MESSAGE(compiled.ok(), (compiled.ok() ? "" : compiled.error().message));
        const auto shader = gpu->create_shader(compiled.value());
        REQUIRE(shader.ok());
        return shader.value();
    };
    const auto green =
        make_shader({.path = "green.hlsl",
                     .code = "void fragment() { COLOR = float4(0.0, 1.0, 0.0, 1.0); }",
                     .type = render::ShaderType::Compositor,
                     .params = {}});
    const auto compute =
        make_shader({.path = "fill.hlsl",
                     .code = "void compute() { COLOR = float4(0.0, 1.0, 0.0, 1.0); }",
                     .type = render::ShaderType::Compositor,
                     .params = {}});
    const auto sample =
        make_shader({.path = "sample.hlsl",
                     .code = "void fragment() { COLOR = texture(layer_color, SCREEN_UV); }",
                     .type = render::ShaderType::Compositor,
                     .params = {{.name = "layer_color", .components = 0, .slot = 0}}});
    for (const auto kind : {Failure::Effect, Failure::History, Failure::StageCopy}) {
        CAPTURE(static_cast<int>(kind));
        const auto start = gpu->begin_frame({.target = next, .clear = {0, 0, 1, 1}});
        REQUIRE(start.ok());
        REQUIRE(gpu->end_frame().ok());
        const auto blue = gpu->read_texture(next);
        REQUIRE(blue.ok());
        render::Scene3D seed;
        seed.method = render::RenderMethod::Compatibility;
        seed.post.adjustments = true;
        REQUIRE(gpu->begin_frame({.target = first, .clear = {1, 0, 0, 1}, .scene = seed}).ok());
        REQUIRE(gpu->end_frame().ok());
        const auto red = gpu->read_texture(first);
        REQUIRE(red.ok());
        REQUIRE(red.value().pixels[0] > 200U);
        render::Scene3D scene;
        scene.method = render::RenderMethod::Compatibility;
        scene.projection = render::orthogonal(1.5F, 1.0F, 0.1F, 10.0F);
        scene.effect_textures.push_back({.name = "layer",
                                         .format = render::CompositorTextureFormat::Rgba8,
                                         .history = kind == Failure::History});
        scene.effects.push_back({.shader = kind == Failure::StageCopy ? compute : green,
                                 .callback = render::EffectCallback::PostOpaque,
                                 .outputs = {0, -2, -2, -2}});
        scene.effects.push_back({.shader = sample,
                                 .callback = render::EffectCallback::PostTransparent,
                                 .named_textures = {0, -1, -1, -1}});
        probe.failure = kind;
        const auto rejected = draw_graph_quad(*gpu, next, mesh, scene);
        REQUIRE_FALSE(rejected.ok());
        CHECK(rejected.error().message.starts_with("rejected compositor"));
        CHECK(probe.failure == Failure::None);
        CHECK(probe.live_frames == 0U);
        const auto after = gpu->read_texture(next);
        REQUIRE(after.ok());
        CHECK(after.value().pixels == blue.value().pixels);
        REQUIRE(draw_graph_quad(*gpu, next, mesh, scene).ok());
        const auto retry = gpu->read_texture(next);
        REQUIRE(retry.ok());
        CHECK(retry.value().pixels[0] == 0U);
        CHECK(retry.value().pixels[1] == 255U);
        CHECK(retry.value().pixels[2] == 0U);
    }
    gpu->destroy_shader(sample);
    gpu->destroy_shader(compute);
    gpu->destroy_shader(green);
    gpu->destroy_mesh(mesh);
    gpu->destroy_texture(first);
    gpu->destroy_texture(next);
}
#endif

TEST_CASE("an aborted graph rebuilds its pending radiance on retry") {
    auto gpu = slash::test::gpu_device();
    if (!gpu) {
        return;
    }
    render::detail::GpuGraphProbe probe;
    const auto mesh = graph_quad(*gpu);
    const auto first = graph_target(*gpu, 64);
    const auto next = graph_target(*gpu, 80);
    render::Scene3D scene;
    scene.method = render::RenderMethod::ForwardPlus;
    scene.projection = render::orthogonal(1.5F, 1.0F, 0.1F, 10.0F);
    scene.radiance = {.kind = render::SkyKind::Color, .size = 32, .ambient = true};
    scene.sky.color = {1, 0, 0};
    REQUIRE(draw_graph_quad(*gpu, first, mesh, scene, 0, true).ok());
    scene.sky.color = {0, 1, 0};
    probe.failure = render::detail::GpuGraphProbe::Failure::Allocation;
    REQUIRE_FALSE(draw_graph_quad(*gpu, next, mesh, scene, 0, true).ok());
    const auto draw = [&](const std::array<float, 3>& color) {
        scene.sky.color = color;
        REQUIRE(draw_graph_quad(*gpu, next, mesh, scene, 0, true).ok());
        const auto image = gpu->read_texture(next);
        REQUIRE(image.ok());
        return image.value();
    };
    const auto retry = draw({0, 1, 0});
    const auto cached = draw({0, 1, 0});
    const auto red = draw({1, 0, 0});
    const auto green = draw({0, 1, 0});
    const std::size_t center = (40U * 80U + 40U) * 4U;
    CHECK(red.pixels[center] > 200U);
    CHECK(green.pixels[center + 1U] > 200U);
    CHECK(retry.pixels == green.pixels);
    CHECK(cached.pixels == green.pixels);
    scene.sky.color = {1, 0, 0};
    REQUIRE(gpu->begin_frame({.target = next, .clear = {}, .scene = scene}).ok());
    probe.failure = render::detail::GpuGraphProbe::Failure::MeshPipeline;
    const auto rejected = gpu->draw_mesh(mesh, scene.camera, {.cull = render::CullMode::Front});
    REQUIRE_FALSE(rejected.ok());
    CHECK(rejected.error().message == "rejected mesh pipeline");
    REQUIRE(gpu->end_frame().ok());
    CHECK(draw({1, 0, 0}).pixels == red.pixels);
    CHECK(draw({1, 0, 0}).pixels == red.pixels);
    gpu->destroy_texture(next);
    gpu->destroy_texture(first);
    gpu->destroy_mesh(mesh);
}

TEST_CASE("Compatibility path tracing writes the same HDR result as Forward+") {
    auto device = render::create_software_device();
    const auto mesh = graph_quad(*device);
    const auto run = [&](render::RenderMethod method, bool post) {
        const auto target = graph_target(*device, 32);
        REQUIRE(device->begin_frame({.target = target, .clear = {1, 0, 0, 1}}).ok());
        REQUIRE(device->end_frame().ok());
        render::Scene3D scene;
        scene.method = method;
        scene.projection = render::orthogonal(1.5F, 1.0F, 0.1F, 10.0F);
        scene.path_trace = render::PathTrace3D{.samples = 1, .bounces = 0};
        scene.sky.kind = render::SkyKind::Color;
        scene.sky.color = {0, 0, 1};
        scene.post.glow = post;
        REQUIRE(draw_graph_quad(*device, target, mesh, scene).ok());
        const auto image = device->read_texture(target);
        REQUIRE(image.ok());
        device->destroy_texture(target);
        return image.value();
    };
    for (const bool post : {false, true}) {
        const auto forward = run(render::RenderMethod::ForwardPlus, post);
        const auto compat = run(render::RenderMethod::Compatibility, post);
        CHECK(forward.pixels[2] > 180U);
        CHECK(compat.pixels == forward.pixels);
    }
    device->destroy_mesh(mesh);
}

#ifndef __EMSCRIPTEN__
TEST_CASE("compositor draws bind depth and normals only while their graph reads are live") {
    auto gpu = slash::test::gpu_device();
    if (!gpu) {
        return;
    }
    render::detail::GpuGraphProbe probe;
    const auto mesh = graph_quad(*gpu);
    const auto target = graph_target(*gpu, 64);
    const auto make_effect = [&](const render::ShaderSource& source) {
        auto compiled = slash::shader_compiler::compile(source);
        REQUIRE_MESSAGE(compiled.ok(), (compiled.ok() ? "" : compiled.error().message));
        auto shader = gpu->create_shader(compiled.value());
        REQUIRE(shader.ok());
        return shader.value();
    };
    const auto normals =
        make_effect({.path = "normals.hlsl",
                     .code = "void fragment() { COLOR = normal_roughness_texture(SCREEN_UV); }",
                     .type = render::ShaderType::Compositor,
                     .params = {}});
    const auto copy =
        make_effect({.path = "copy.hlsl",
                     .code = "void fragment() { COLOR = texture(layer_color, SCREEN_UV); }",
                     .type = render::ShaderType::Compositor,
                     .params = {{.name = "layer_color", .components = 0, .slot = 0}}});
    for (const bool compute : {false, true}) {
        CAPTURE(compute);
        const auto fill =
            make_effect({.path = "fill.hlsl",
                         .code = std::string(compute ? "void compute()" : "void fragment()") +
                                 " { COLOR = float4(0.0, 0.75, 0.0, 1.0); }",
                         .type = render::ShaderType::Compositor,
                         .params = {}});
        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.projection = render::orthogonal(1.5F, 1.0F, 0.1F, 10.0F);
        scene.effect_textures.push_back(
            {.name = "layer", .format = render::CompositorTextureFormat::Rgba8});
        scene.effects.push_back({.shader = normals,
                                 .callback = render::EffectCallback::PostOpaque,
                                 .normal_roughness = true,
                                 .outputs = {0, -2, -2, -2}});
        scene.effects.push_back(
            {.shader = fill, .callback = render::EffectCallback::PostTransparent});
        REQUIRE(draw_graph_quad(*gpu, target, mesh, scene).ok());
        const auto& passes = probe.report.passes;
        const auto pass_named = [&](std::string_view name) {
            return std::ranges::find_if(passes,
                                        [name](const auto& pass) { return pass.name == name; });
        };
        const auto normals_pass = pass_named("compositor_0");
        const auto fill_pass = pass_named("compositor_1");
        const auto prepass = pass_named("prepass");
        const auto commit = pass_named("hzb_commit");
        REQUIRE(normals_pass != passes.end());
        REQUIRE(fill_pass != passes.end());
        REQUIRE(prepass != passes.end());
        CHECK(normals_pass->culled);
        CHECK_FALSE(fill_pass->culled);
        CHECK(prepass->culled == (commit == passes.end()));
        if (commit != passes.end()) {
            CHECK_FALSE(commit->culled);
            CHECK(prepass->group < commit->group);
        }
        CHECK(gpu->stats().graph_culled == (commit == passes.end() ? 2U : 1U));
        CHECK(probe.normal_bindings == 0U);
        CHECK(probe.depth_bindings == 1U);
        scene.effects[0].outputs[0] = render::kCompositorOutputScreen;
        scene.effects[1].outputs[0] = 0;
        scene.effects.push_back({.shader = copy,
                                 .callback = render::EffectCallback::PostUpscale,
                                 .named_textures = {0, -1, -1, -1}});
        REQUIRE(draw_graph_quad(*gpu, target, mesh, scene).ok());
        CHECK(probe.normal_bindings == 1U);
        CHECK(probe.depth_bindings == 2U);
        const auto result = gpu->read_texture(target);
        REQUIRE(result.ok());
        CHECK(result.value().pixels[1] > 150U);
        CHECK(result.value().pixels[0] == 0U);
        gpu->destroy_shader(fill);
    }
    gpu->destroy_shader(copy);
    gpu->destroy_shader(normals);
    gpu->destroy_texture(target);
    gpu->destroy_mesh(mesh);
}
#endif

TEST_CASE("a failed graph allocation resets only the affected temporal history") {
    auto gpu = slash::test::gpu_device();
    if (!gpu) {
        return;
    }
    render::detail::GpuGraphProbe probe;
    const auto mesh = graph_quad(*gpu);
    for (const int mode : {0, 2, 3}) {
        CAPTURE(mode);
        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.projection = render::orthogonal(1.5F, 1.0F, 0.1F, 10.0F);
        if (mode == 0) {
            scene.use_taa = true;
        } else {
            scene.fsr2 = render::Fsr2Scaling{.scale = 0.5F, .fsr3 = mode == 3};
        }
        const auto size = static_cast<std::uint32_t>(72 + mode * 12);
        const auto target = graph_target(*gpu, size);
        const auto fresh = graph_target(*gpu, size);
        for (const bool primed : {false, true}) {
            CAPTURE(primed);
            auto rejected = scene;
            if (primed) {
                REQUIRE(draw_graph_quad(*gpu, target, mesh, scene, -0.35F).ok());
                rejected.ssr.enabled = true;
            }
            probe.failure = render::detail::GpuGraphProbe::Failure::Allocation;
            const auto failed = draw_graph_quad(*gpu, target, mesh, rejected, 0.25F);
            REQUIRE_FALSE(failed.ok());
            CHECK(failed.error().message == "rejected graph texture allocation");
            CHECK(probe.failure == render::detail::GpuGraphProbe::Failure::None);
            CHECK(probe.live_frames == 0U);
            REQUIRE(draw_graph_quad(*gpu, target, mesh, scene).ok());
            const auto retry = gpu->read_texture(target);
            REQUIRE(retry.ok());
            const auto passes = gpu->stats().graph_passes;
            if (!primed) {
                REQUIRE(draw_graph_quad(*gpu, fresh, mesh, scene).ok());
                CHECK(passes == gpu->stats().graph_passes);
            }
            const auto reference = gpu->read_texture(fresh);
            REQUIRE(reference.ok());
            CHECK(retry.value().pixels == reference.value().pixels);
            CHECK(probe.live_frames == 0U);
        }
        gpu->destroy_texture(fresh);
        gpu->destroy_texture(target);
    }
    gpu->destroy_mesh(mesh);
}

namespace {

render::TextureId striped_sky(render::RenderDevice& device,
                              render::Filter filter = render::Filter::Nearest) {
    std::vector<std::uint8_t> stripes;
    for (int i = 0; i < 128; ++i) {
        const std::uint8_t value = i % 2 == 0 ? 255 : 0;
        stripes.insert(stripes.end(), {value, value, value, 255});
    }
    const auto panorama =
        device.create_texture({.width = 128, .height = 1, .filter = filter}, stripes);
    REQUIRE(panorama.ok());
    return panorama.value();
}

render::Scene3D panorama_scene(render::TextureId panorama) {
    render::Scene3D scene;
    scene.method = render::RenderMethod::ForwardPlus;
    scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 20.0F);
    scene.sky.kind = render::SkyKind::Panorama;
    scene.sky.panorama.panorama = panorama;
    return scene;
}

}

TEST_CASE("motion blur reprojects a moving panorama without mesh velocity") {
    const auto frames = [](render::RenderDevice& device) {
        const auto target = graph_target(device, 64);
        const auto panorama = striped_sky(device, render::Filter::Linear);
        auto scene = panorama_scene(panorama);
        scene.post.motion_blur = 1.0F;
        scene.post.motion_blur_max = 0.25F;
        const auto draw = [&]() {
            REQUIRE(device.begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
            REQUIRE(device.end_frame().ok());
            auto read = device.read_texture(target);
            REQUIRE_MESSAGE(read.ok(), (read.ok() ? "" : read.error().message));
            return std::move(read).value();
        };
        (void)draw();
        scene.camera = render::look_at({0, 0, 0}, {0.12F, 0, -1}, {0, 1, 0});
        const auto moving = draw();
        const auto still = draw();
        scene.post.motion_blur = 0;
        const auto sharp = draw();
        device.destroy_texture(panorama);
        device.destroy_texture(target);
        std::size_t changed = 0;
        int still_error = 0;
        for (std::size_t i = 0; i < sharp.pixels.size(); i += 4) {
            changed += std::abs(int{moving.pixels[i]} - int{sharp.pixels[i]}) > 16 ? 1U : 0U;
            still_error =
                std::max(still_error, std::abs(int{still.pixels[i]} - int{sharp.pixels[i]}));
        }
        CHECK(changed > 3000U);
        CHECK(still_error <= 1);
        return moving;
    };
    const auto expected = frames(*render::create_software_device());
    if (auto gpu = slash::test::gpu_device()) {
        const auto actual = frames(*gpu);
        std::size_t differing = 0;
        REQUIRE(expected.pixels.size() == actual.pixels.size());
        for (std::size_t i = 0; i < expected.pixels.size(); i += 4) {
            differing += std::abs(int{expected.pixels[i]} - int{actual.pixels[i]}) > 2 ? 1U : 0U;
        }
        CHECK(differing <= 32U);
    }
}

TEST_CASE("panorama and geometry use the same temporal jitter before and after TAA priming") {
    auto gpu = slash::test::gpu_device();
    if (!gpu) {
        return;
    }
    auto software = render::create_software_device();
    const auto frames = [](render::RenderDevice& device) {
        const auto mesh = graph_quad(device);
        const auto target = graph_target(device, 64);
        const auto panorama = striped_sky(device);
        auto scene = panorama_scene(panorama);
        scene.use_taa = true;
        std::array<render::Image, 3> results;
        for (auto& image : results) {
            REQUIRE(draw_graph_quad(device, target, mesh, scene).ok());
            auto read = device.read_texture(target);
            REQUIRE(read.ok());
            image = std::move(read).value();
        }
        device.destroy_texture(panorama);
        device.destroy_texture(target);
        device.destroy_mesh(mesh);
        return results;
    };
    const auto expected = frames(*software);
    const auto actual = frames(*gpu);
    CHECK(expected.front().pixels != expected.back().pixels);
    for (std::size_t frame = 0; frame < expected.size(); ++frame) {
        CAPTURE(frame);
        std::size_t differing = 0;
        for (std::size_t i = 0; i < expected.at(frame).pixels.size(); i += 4) {
            const int delta = static_cast<int>(actual.at(frame).pixels[i]) -
                              static_cast<int>(expected.at(frame).pixels[i]);
            if (std::abs(delta) > 32) {
                ++differing;
            }
        }
        CHECK(differing <= 32);
    }
}

#ifndef __EMSCRIPTEN__
TEST_CASE("combined Forward+ frame runs in one unified graph with culling, aliasing, and parity") {
    auto gpu = slash::test::gpu_device();
    if (gpu == nullptr) {
        return;
    }
    const auto software = slash::render::create_software_device();
    slash::render::detail::GpuGraphProbe probe;
    const slash::render::Mat4 kIdentity{1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F,
                                        0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
    const slash::render::CompiledShader dead_fx_compiled = [&]() {
        const auto compiled = slash::shader_compiler::compile(slash::render::ShaderSource{
            .path = "shaders/rg_dead_fx.hlsl",
            .code = "void fragment() { COLOR = float4(1.0, 0.0, 1.0, 1.0); }\n",
            .type = slash::render::ShaderType::Compositor,
            .params = {}});
        REQUIRE(compiled.ok());
        return compiled.value();
    }();
    const auto live = slash::shader_compiler::compile(
        {.path = "shaders/live.hlsl",
         .code = "void fragment() { COLOR = float4(screen_texture(SCREEN_UV).rg, 1.0, 1.0); }",
         .type = render::ShaderType::Compositor,
         .params = {}});
    REQUIRE(live.ok());
    const auto run_combined = [&](slash::render::RenderDevice& dev, bool use_fsr3, bool scatter) {
        const std::vector<slash::render::Vertex3D> verts{
            {.position = {-0.6F, -0.6F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}, .uv = {0.0F, 0.0F}},
            {.position = {0.6F, -0.6F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}, .uv = {1.0F, 0.0F}},
            {.position = {0.6F, 0.6F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}, .uv = {1.0F, 1.0F}},
            {.position = {-0.6F, 0.6F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}, .uv = {0.0F, 1.0F}},
        };
        const std::vector<std::uint32_t> indices{0, 2, 1, 0, 3, 2};
        const auto mesh = dev.create_mesh(verts, indices);
        REQUIRE(mesh.ok());
        const auto dead_shader = dev.create_shader(dead_fx_compiled);
        REQUIRE(dead_shader.ok());
        const auto live_shader = dev.create_shader(live.value());
        REQUIRE(live_shader.ok());
        const auto target =
            dev.create_texture({.width = 64, .height = 64, .render_target = true}, {});
        REQUIRE(target.ok());
        slash::render::Scene3D scene;
        scene.method = slash::render::RenderMethod::ForwardPlus;
        scene.projection = slash::render::perspective(60.0F, 1.0F, 0.1F, 20.0F);
        scene.camera =
            slash::render::look_at({0.0F, 0.0F, 2.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.ambient = {0.05F, 0.05F, 0.05F};
        scene.ssao.enabled = true;
        scene.ssr.enabled = true;
        scene.subsurface = {.quality = scatter ? render::SubsurfaceQuality::High
                                               : render::SubsurfaceQuality::Disabled,
                            .scale = 0.45F,
                            .depth_scale = 0.0F};
        scene.mesh_blend.quality = slash::render::MeshBlendQuality::Medium;
        scene.fsr2 = slash::render::Fsr2Scaling{.scale = 0.5F, .sharpness = 0.2F, .fsr3 = use_fsr3};
        scene.post.glow = true;
        scene.post.auto_exposure = true;
        scene.post.auto_exposure_scale = 0.06F;
        scene.post.dof_far = true;
        scene.post.dof_far_distance = 4.0F;
        scene.post.dof_far_transition = 2.0F;
        slash::render::CompositorTextureDesc unused_tex;
        unused_tex.name = "dead_out";
        unused_tex.format = slash::render::CompositorTextureFormat::Rgba16f;
        scene.effect_textures.push_back(unused_tex);
        scene.effects.push_back({.shader = dead_shader.value(),
                                 .callback = slash::render::EffectCallback::PostOpaque,
                                 .outputs = {0, -2, -2, -2},
                                 .output_count = 1});
        scene.effects.push_back(
            {.shader = live_shader.value(), .callback = render::EffectCallback::PostTonemap});
        scene.lights.push_back({.type = render::LightType::Omni,
                                .color = {1.0F, 0.12F, 0.08F},
                                .energy = 0.45F,
                                .position = {-0.2F, 0.0F, 0.25F},
                                .range = 0.55F});
        scene.lights.push_back(slash::render::Light3D{.type = slash::render::LightType::Directional,
                                                      .color = {1.0F, 1.0F, 1.0F},
                                                      .energy = 1.0F,
                                                      .direction = {0.0F, 0.0F, -1.0F}});
        slash::render::Material3D mat;
        mat.albedo = {0.7F, 0.4F, 0.2F, 1.0F};
        mat.cull = slash::render::CullMode::Disabled;
        mat.subsurface = 1.0F;
        mat.mesh_blend = {.enabled = true, .id = 1, .size = 0.2F};
        auto other = mat;
        other.albedo = {0.2F, 0.6F, 0.75F, 1.0F};
        other.mesh_blend.id = 2;
        auto offset = kIdentity;
        offset[12] = 0.68F;
        offset[14] = 0.05F;
        for (int f = 0; f < 2; ++f) {
            REQUIRE(dev.begin_frame({.target = target.value(),
                                     .clear = {0.05F, 0.05F, 0.1F, 1.0F},
                                     .scene = scene})
                        .ok());
            REQUIRE(dev.draw_mesh(mesh.value(), kIdentity, mat).ok());
            REQUIRE(dev.draw_mesh(mesh.value(), offset, other).ok());
            REQUIRE(dev.end_frame().ok());
        }
        const slash::render::Stats stats = dev.stats();
        const auto img = dev.read_texture(target.value());
        REQUIRE(img.ok());
        dev.destroy_texture(target.value());
        dev.destroy_shader(dead_shader.value());
        dev.destroy_shader(live_shader.value());
        dev.destroy_mesh(mesh.value());
        return std::pair{img.value(), stats};
    };

    for (const bool use_fsr3 : {false, true}) {
        CAPTURE(use_fsr3);
        const auto gpu_plain = run_combined(*gpu, use_fsr3, false).first;
        const auto sw_plain = run_combined(*software, use_fsr3, false).first;
        const auto [gpu_img, gpu_stats] = run_combined(*gpu, use_fsr3, true);
        const auto [sw_img, sw_stats] = run_combined(*software, use_fsr3, true);
        const auto scatter_signal = [](const render::Image& before, const render::Image& after) {
            int total = 0;
            for (std::size_t y = 20; y < 44; ++y) {
                for (std::size_t x = 14; x < 36; ++x) {
                    const auto red = 4U * (y * before.width + x);
                    total += std::abs(int{before.pixels.at(red)} - int{after.pixels.at(red)});
                }
            }
            return total;
        };
        const int expected_change = scatter_signal(sw_plain, sw_img);
        const int actual_change = scatter_signal(gpu_plain, gpu_img);
        CAPTURE(expected_change);
        CAPTURE(actual_change);
        REQUIRE(expected_change > 500);
        CHECK(actual_change > expected_change / 2);
        CHECK(actual_change < expected_change * 2);
        CHECK(gpu_img.pixels[2] == 255U);
        CHECK(sw_img.pixels[2] == 255U);
        const auto group = [&](std::string_view name) {
            const auto it = std::ranges::find_if(probe.report.passes, [&](const auto& pass) {
                return !pass.culled && pass.name.starts_with(name);
            });
            CAPTURE(name);
            REQUIRE(it != probe.report.passes.end());
            return it->group;
        };
        CHECK(group("ssao ") < group("color_opaque"));
        CHECK(group("ssr ") < group("color_opaque"));
        CHECK(group("subsurface light") < group("mesh blend"));
        CHECK(group("dof") < group("luminance"));
        CHECK(group("luminance") < group("glow"));
        CHECK(group("glow") < group("tonemap"));
        CHECK(group("tonemap") < group("compositor_1"));
        const std::string prefix = use_fsr3 ? "fsr3_" : "fsr2_";
        CHECK(group(prefix + "reconstruct_clear") < group(prefix + "reconstruct_scatter"));
        CHECK(std::ranges::any_of(probe.report.passes, [](const auto& pass) {
            return pass.name == "compositor_0" && pass.culled;
        }));
        CHECK(probe.live_frames == 0U);
        CHECK(gpu_stats.graph_culled >= 1);
        CHECK(sw_stats.graph_culled >= 1);
        CHECK(gpu_stats.transient_allocated_bytes < gpu_stats.transient_bytes);
        CHECK(gpu_stats.graph_passes == sw_stats.graph_passes);
        int differing = 0;
        for (std::size_t i = 0; i < gpu_img.pixels.size(); i += 4) {
            const int dr =
                std::abs(static_cast<int>(gpu_img.pixels[i]) - static_cast<int>(sw_img.pixels[i]));
            const int dg = std::abs(static_cast<int>(gpu_img.pixels[i + 1]) -
                                    static_cast<int>(sw_img.pixels[i + 1]));
            const int db = std::abs(static_cast<int>(gpu_img.pixels[i + 2]) -
                                    static_cast<int>(sw_img.pixels[i + 2]));
            if (std::max({dr, dg, db}) > 24) {
                ++differing;
            }
        }
        CHECK(differing <= static_cast<int>(gpu_img.pixels.size() / 4 / 10));
    }
}

#endif

TEST_CASE("combined Forward+ frame without compositor effects verifies ordering, reuse, and "
          "software parity") {
    auto gpu = slash::test::gpu_device();
    if (gpu == nullptr) {
        return;
    }
    const auto software = slash::render::create_software_device();
    slash::render::detail::GpuGraphProbe probe;
    const slash::render::Mat4 kIdentity{1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F,
                                        0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
    const auto run_combined = [&](slash::render::RenderDevice& dev, bool use_fsr3, bool scatter) {
        const std::vector<slash::render::Vertex3D> verts{
            {.position = {-0.6F, -0.6F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}, .uv = {0.0F, 0.0F}},
            {.position = {0.6F, -0.6F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}, .uv = {1.0F, 0.0F}},
            {.position = {0.6F, 0.6F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}, .uv = {1.0F, 1.0F}},
            {.position = {-0.6F, 0.6F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}, .uv = {0.0F, 1.0F}},
        };
        const std::vector<std::uint32_t> indices{0, 2, 1, 0, 3, 2};
        const auto mesh = dev.create_mesh(verts, indices);
        REQUIRE(mesh.ok());
        const auto target =
            dev.create_texture({.width = 64, .height = 64, .render_target = true}, {});
        REQUIRE(target.ok());
        slash::render::Scene3D scene;
        scene.method = slash::render::RenderMethod::ForwardPlus;
        scene.projection = slash::render::perspective(60.0F, 1.0F, 0.1F, 20.0F);
        scene.camera =
            slash::render::look_at({0.0F, 0.0F, 2.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.ambient = {0.05F, 0.05F, 0.05F};
        scene.ssao.enabled = true;
        scene.ssr.enabled = true;
        scene.subsurface = {.quality = scatter ? render::SubsurfaceQuality::High
                                               : render::SubsurfaceQuality::Disabled,
                            .scale = 0.45F,
                            .depth_scale = 0.0F};
        scene.mesh_blend.quality = slash::render::MeshBlendQuality::Medium;
        scene.fsr2 = slash::render::Fsr2Scaling{.scale = 0.5F, .sharpness = 0.2F, .fsr3 = use_fsr3};
        scene.post.glow = true;
        scene.post.auto_exposure = true;
        scene.post.auto_exposure_scale = 0.06F;
        scene.post.dof_far = true;
        scene.post.dof_far_distance = 4.0F;
        scene.post.dof_far_transition = 2.0F;
        scene.lights.push_back({.type = render::LightType::Omni,
                                .color = {1.0F, 0.12F, 0.08F},
                                .energy = 0.45F,
                                .position = {-0.2F, 0.0F, 0.25F},
                                .range = 0.55F});
        scene.lights.push_back(slash::render::Light3D{.type = slash::render::LightType::Directional,
                                                      .color = {1.0F, 1.0F, 1.0F},
                                                      .energy = 1.0F,
                                                      .direction = {0.0F, 0.0F, -1.0F}});
        slash::render::Material3D mat;
        mat.albedo = {0.7F, 0.4F, 0.2F, 1.0F};
        mat.cull = slash::render::CullMode::Disabled;
        mat.subsurface = 1.0F;
        mat.mesh_blend = {.enabled = true, .id = 1, .size = 0.2F};
        auto other = mat;
        other.albedo = {0.2F, 0.6F, 0.75F, 1.0F};
        other.mesh_blend.id = 2;
        auto offset = kIdentity;
        offset[12] = 0.68F;
        offset[14] = 0.05F;
        std::uint32_t warm_creations = 0;
        for (int f = 0; f < 3; ++f) {
            const auto before = probe.texture_creations;
            REQUIRE(dev.begin_frame({.target = target.value(),
                                     .clear = {0.05F, 0.05F, 0.1F, 1.0F},
                                     .scene = scene})
                        .ok());
            REQUIRE(dev.draw_mesh(mesh.value(), kIdentity, mat).ok());
            REQUIRE(dev.draw_mesh(mesh.value(), offset, other).ok());
            REQUIRE(dev.end_frame().ok());
            if (&dev == gpu.get() && f == 2) {
                warm_creations = probe.texture_creations - before;
            }
        }
        if (&dev == gpu.get()) {
            CHECK(warm_creations == 0U);
        }
        const slash::render::Stats stats = dev.stats();
        const auto img = dev.read_texture(target.value());
        REQUIRE(img.ok());
        dev.destroy_texture(target.value());
        dev.destroy_mesh(mesh.value());
        return std::pair{img.value(), stats};
    };

    for (const bool use_fsr3 : {false, true}) {
        CAPTURE(use_fsr3);
        const auto gpu_plain = run_combined(*gpu, use_fsr3, false).first;
        const auto sw_plain = run_combined(*software, use_fsr3, false).first;
        const auto [gpu_img, gpu_stats] = run_combined(*gpu, use_fsr3, true);
        const auto [sw_img, sw_stats] = run_combined(*software, use_fsr3, true);
        const auto scatter_signal = [](const render::Image& before, const render::Image& after) {
            int total = 0;
            for (std::size_t y = 20; y < 44; ++y) {
                for (std::size_t x = 14; x < 36; ++x) {
                    const auto red = 4U * (y * before.width + x);
                    total += std::abs(int{before.pixels.at(red)} - int{after.pixels.at(red)});
                }
            }
            return total;
        };
        const int expected_change = scatter_signal(sw_plain, sw_img);
        const int actual_change = scatter_signal(gpu_plain, gpu_img);
        REQUIRE(expected_change > 500);
        CHECK(actual_change > expected_change / 2);
        CHECK(actual_change < expected_change * 2);
        const auto group = [&](std::string_view name) {
            const auto it = std::ranges::find_if(probe.report.passes, [&](const auto& pass) {
                return !pass.culled && pass.name.starts_with(name);
            });
            CAPTURE(name);
            REQUIRE(it != probe.report.passes.end());
            return it->group;
        };
        CHECK(group("ssao ") < group("color_opaque"));
        CHECK(group("ssr ") < group("color_opaque"));
        CHECK(group("subsurface light") < group("mesh blend"));
        CHECK(group("dof") < group("luminance"));
        CHECK(group("luminance") < group("glow"));
        CHECK(group("glow") < group("tonemap"));
        const std::string prefix = use_fsr3 ? "fsr3_" : "fsr2_";
        CHECK(group(prefix + "reconstruct_clear") < group(prefix + "reconstruct_scatter"));
        CHECK(probe.live_frames == 0U);
        CHECK(gpu_stats.graph_culled == 0U);
        CHECK(gpu_stats.transient_allocated_bytes < gpu_stats.transient_bytes);
        CHECK(gpu_stats.graph_passes == sw_stats.graph_passes);
        int differing = 0;
        for (std::size_t i = 0; i < gpu_img.pixels.size(); i += 4) {
            const int dr =
                std::abs(static_cast<int>(gpu_img.pixels[i]) - static_cast<int>(sw_img.pixels[i]));
            const int dg = std::abs(static_cast<int>(gpu_img.pixels[i + 1]) -
                                    static_cast<int>(sw_img.pixels[i + 1]));
            const int db = std::abs(static_cast<int>(gpu_img.pixels[i + 2]) -
                                    static_cast<int>(sw_img.pixels[i + 2]));
            if (std::max({dr, dg, db}) > 24) {
                ++differing;
            }
        }
        CHECK(differing <= static_cast<int>(gpu_img.pixels.size() / 4 / 10));
    }
}

#ifdef __EMSCRIPTEN__
namespace {

render::CompiledShader web_comp_frag(std::string_view body) {
    render::CompiledShader shader;
    shader.type = render::ShaderType::Compositor;
    shader.compositor_outputs = 1;
    shader.wgsl_vertex = R"wgsl(
struct Varyings {
    @builtin(position) pos: vec4<f32>,
    @location(0) uv: vec2<f32>,
};
@vertex fn vs_main(@builtin(vertex_index) id: u32) -> Varyings {
    let corner = vec2<f32>(f32((id << 1u) & 2u), f32(id & 2u));
    var out: Varyings;
    out.pos = vec4<f32>(corner * 2.0 - 1.0, 0.0, 1.0);
    out.uv = vec2<f32>(corner.x, 1.0 - corner.y);
    return out;
}
)wgsl";
    shader.wgsl_fragment = std::string(R"wgsl(
@group(2) @binding(0) var screen_tex: texture_2d<f32>;
@group(2) @binding(1) var depth_tex: texture_2d<f32>;
@group(2) @binding(2) var normal_tex: texture_2d<f32>;
@group(2) @binding(3) var layer_tex: texture_2d<f32>;
@group(2) @binding(4) var layer_b: texture_2d<f32>;
@group(2) @binding(5) var layer_c: texture_2d<f32>;
@group(2) @binding(11) var layer_smp: sampler;
@group(2) @binding(12) var layer_b_smp: sampler;
@group(2) @binding(13) var layer_c_smp: sampler;
struct CompositorUniforms {
    constants: array<vec4<f32>, 32>,
    projection: mat4x4<f32>,
    inv_projection: mat4x4<f32>,
    view: mat4x4<f32>,
    inv_view: mat4x4<f32>,
    screen: vec4<f32>,
    target_size: vec4<f32>,
    options: vec4<u32>,
};
@group(3) @binding(0) var<uniform> u: CompositorUniforms;
@fragment fn fs_main(@location(0) uv: vec2<f32>) -> @location(0) vec4<f32> {
)wgsl") + std::string(body) +
                           "\n}\n";
    return shader;
}

render::CompiledShader web_comp_compute(std::string_view body) {
    render::CompiledShader shader;
    shader.type = render::ShaderType::Compositor;
    shader.compositor_compute = true;
    shader.compositor_outputs = 1;
    shader.wgsl_compute = std::string(R"wgsl(
@group(0) @binding(0) var screen_tex: texture_2d<f32>;
@group(0) @binding(1) var depth_tex: texture_2d<f32>;
@group(0) @binding(2) var normal_tex: texture_2d<f32>;
@group(0) @binding(3) var layer_tex: texture_2d<f32>;
@group(0) @binding(11) var layer_smp: sampler;
@group(1) @binding(0) var out0: texture_storage_2d<rgba16float, write>;
struct CompositorUniforms {
    constants: array<vec4<f32>, 32>,
    projection: mat4x4<f32>,
    inv_projection: mat4x4<f32>,
    view: mat4x4<f32>,
    inv_view: mat4x4<f32>,
    screen: vec4<f32>,
    target_size: vec4<f32>,
    options: vec4<u32>,
};
@group(2) @binding(0) var<uniform> u: CompositorUniforms;
@compute @workgroup_size(8, 8, 1)
fn cs_main(@builtin(global_invocation_id) id: vec3<u32>) {
    let dims = textureDimensions(out0);
    if (id.x >= dims.x || id.y >= dims.y) { return; }
)wgsl") + std::string(body) +
                          "\n}\n";
    return shader;
}

}

TEST_CASE("WebGPU unified graph handles compositor culling, compute merging, split mesh passes, "
          "and failure rollback") {
    using Failure = render::detail::GpuGraphProbe::Failure;
    auto gpu = slash::test::gpu_device();
    if (gpu == nullptr || gpu->backend() != render::Backend::WebGpu) {
        return;
    }
    render::detail::GpuGraphProbe probe;
    const auto mesh = graph_quad(*gpu);
    const auto first = graph_target(*gpu, 64);
    const auto next = graph_target(*gpu, 64);
    const auto make = [&](const render::CompiledShader& desc) {
        auto made = gpu->create_shader(desc);
        REQUIRE_MESSAGE(made.ok(), (made.ok() ? "" : made.error().message));
        return made.value();
    };
    const auto green = make(web_comp_frag("    return vec4<f32>(0.0, 1.0, 0.0, 1.0);"));
    const auto compute_green = make(web_comp_compute(
        "    textureStore(out0, vec2<i32>(id.xy), vec4<f32>(0.0, 1.0, 0.0, 1.0));"));
    const auto compute_blue = make(web_comp_compute(
        "    textureStore(out0, vec2<i32>(id.xy), vec4<f32>(0.0, 0.0, 1.0, 1.0));"));
    const auto sample_layer =
        make(web_comp_frag("    return textureSample(layer_tex, layer_smp, uv);"));
    const auto sample_normals =
        make(web_comp_frag("    return textureLoad(normal_tex, vec2<i32>(uv * u.screen.zw), 0);"));
    const auto combine_live =
        make(web_comp_frag("    let s = textureLoad(screen_tex, vec2<i32>(uv * u.screen.zw), 0);"
                           "    return vec4<f32>(s.r, s.g, s.b, 1.0);"));
    const auto combine_both =
        make(web_comp_frag("    let a = textureSample(layer_tex, layer_smp, uv);"
                           "    let b = textureSample(layer_b, layer_b_smp, uv);"
                           "    let c = textureSample(layer_c, layer_c_smp, uv);"
                           "    return vec4<f32>(c.r, a.g, b.b, 1.0);"));

    for (const auto kind : {Failure::Effect, Failure::History, Failure::StageCopy}) {
        CAPTURE(static_cast<int>(kind));
        REQUIRE(gpu->begin_frame({.target = next, .clear = {0, 0, 1, 1}}).ok());
        REQUIRE(gpu->end_frame().ok());
        const auto blue = gpu->read_texture(next);
        REQUIRE(blue.ok());
        render::Scene3D seed;
        seed.method = render::RenderMethod::Compatibility;
        seed.post.adjustments = true;
        REQUIRE(gpu->begin_frame({.target = first, .clear = {1, 0, 0, 1}, .scene = seed}).ok());
        REQUIRE(gpu->end_frame().ok());
        const auto red = gpu->read_texture(first);
        REQUIRE(red.ok());
        REQUIRE(red.value().pixels[0] > 200U);

        render::Scene3D scene;
        scene.method = render::RenderMethod::Compatibility;
        scene.projection = render::orthogonal(1.5F, 1.0F, 0.1F, 10.0F);
        scene.effect_textures.push_back({.name = "layer",
                                         .format = render::CompositorTextureFormat::Rgba8,
                                         .history = kind == Failure::History});
        scene.effects.push_back({.shader = kind == Failure::StageCopy ? compute_green : green,
                                 .callback = render::EffectCallback::PostOpaque,
                                 .outputs = {0, -2, -2, -2}});
        scene.effects.push_back({.shader = sample_layer,
                                 .callback = render::EffectCallback::PostTransparent,
                                 .named_textures = {0, -1, -1, -1}});
        probe.failure = kind;
        const auto rejected = draw_graph_quad(*gpu, next, mesh, scene);
        REQUIRE_FALSE(rejected.ok());
        CHECK(rejected.error().message.starts_with("rejected compositor"));
        CHECK(probe.failure == Failure::None);
        CHECK(probe.live_frames == 0U);
        const auto after = gpu->read_texture(next);
        REQUIRE(after.ok());
        CHECK(after.value().pixels == blue.value().pixels);
        REQUIRE(draw_graph_quad(*gpu, next, mesh, scene).ok());
        const auto retry = gpu->read_texture(next);
        REQUIRE(retry.ok());
        CHECK(retry.value().pixels[0] == 0U);
        CHECK(retry.value().pixels[1] == 255U);
        CHECK(retry.value().pixels[2] == 0U);
    }

    {
        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.projection = render::orthogonal(1.5F, 1.0F, 0.1F, 10.0F);
        scene.effect_textures.push_back(
            {.name = "dead_tex", .format = render::CompositorTextureFormat::Rgba16f});
        scene.effect_textures.push_back(
            {.name = "c_a", .format = render::CompositorTextureFormat::Rgba16f});
        scene.effect_textures.push_back(
            {.name = "c_b", .format = render::CompositorTextureFormat::Rgba16f});
        scene.effect_textures.push_back(
            {.name = "layer_pass", .format = render::CompositorTextureFormat::Rgba8});
        scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                     .layer_mask = 2U,
                                     .output = 3,
                                     .clear_output = true,
                                     .clear_color = {0.0F, 0.0F, 0.0F, 1.0F},
                                     .depth_test = true,
                                     .depth_write = false,
                                     .depth_compare = render::DepthCompare::LessEqual});
        scene.effects.push_back({.shader = sample_normals,
                                 .callback = render::EffectCallback::PostOpaque,
                                 .normal_roughness = true,
                                 .outputs = {0, -2, -2, -2}});
        scene.effects.push_back({.shader = compute_green,
                                 .callback = render::EffectCallback::PostTransparent,
                                 .outputs = {1, -2, -2, -2}});
        scene.effects.push_back({.shader = compute_blue,
                                 .callback = render::EffectCallback::PostTransparent,
                                 .outputs = {2, -2, -2, -2}});
        scene.effects.push_back({.shader = combine_both,
                                 .callback = render::EffectCallback::PostTransparent,
                                 .named_textures = {1, 2, 3, -1}});
        scene.effects.push_back(
            {.shader = combine_live, .callback = render::EffectCallback::PostTonemap});
        render::Mat4 model = render::Scene3D{}.camera;
        model[14] = -2.0F;
        render::Material3D layer_mat;
        layer_mat.cull = render::CullMode::Disabled;
        layer_mat.unshaded = true;
        layer_mat.albedo = {1.0F, 0.0F, 0.0F, 1.0F};
        REQUIRE(gpu->begin_frame({.target = next, .clear = {0, 0, 0, 1}, .scene = scene}).ok());
        REQUIRE(gpu->draw_mesh(mesh, model, layer_mat, 3U).ok());
        REQUIRE(gpu->end_frame().ok());
        CHECK(probe.normal_bindings == 0U);
        CHECK(probe.live_frames == 0U);
        CHECK(gpu->stats().graph_culled >= 1U);
        CHECK(gpu->stats().transient_allocated_bytes < gpu->stats().transient_bytes);
        const auto c0 = std::ranges::find_if(probe.report.passes, [](const auto& pass) {
            return pass.culled && pass.name == "compositor_0";
        });
        const auto c1 = std::ranges::find_if(probe.report.passes, [](const auto& pass) {
            return !pass.culled && pass.name == "compositor_1";
        });
        const auto c2 = std::ranges::find_if(probe.report.passes, [](const auto& pass) {
            return !pass.culled && pass.name == "compositor_2";
        });
        const auto mp0 = std::ranges::find_if(probe.report.passes, [](const auto& pass) {
            return !pass.culled && pass.name == "mesh_pass_0";
        });
        REQUIRE(c0 != probe.report.passes.end());
        REQUIRE(c1 != probe.report.passes.end());
        REQUIRE(c2 != probe.report.passes.end());
        REQUIRE(mp0 != probe.report.passes.end());
        CHECK(c1->group == c2->group);
        const auto img = gpu->read_texture(next);
        REQUIRE(img.ok());
        const std::size_t center = (32U * 64U + 32U) * 4U;
        CHECK(img.value().pixels[center] > 200U);
        CHECK(img.value().pixels[center + 1U] > 200U);
        CHECK(img.value().pixels[center + 2U] > 200U);
        CHECK(img.value().pixels[0] == 0U);
        CHECK(img.value().pixels[1] > 200U);
        CHECK(img.value().pixels[2] > 200U);
    }

    gpu->destroy_shader(combine_both);
    gpu->destroy_shader(combine_live);
    gpu->destroy_shader(sample_normals);
    gpu->destroy_shader(sample_layer);
    gpu->destroy_shader(compute_blue);
    gpu->destroy_shader(compute_green);
    gpu->destroy_shader(green);
    gpu->destroy_texture(first);
    gpu->destroy_texture(next);
    gpu->destroy_mesh(mesh);
}

#endif

#ifndef __EMSCRIPTEN__
TEST_CASE("the frame graph reuses one native world image during SSR priming") {
    auto gpu = slash::test::gpu_device();
    if (!gpu) {
        return;
    }
    render::detail::GpuGraphProbe probe;
    const auto mesh = graph_quad(*gpu);
    const auto target = graph_target(*gpu, 64);
    render::Scene3D scene;
    scene.method = render::RenderMethod::ForwardPlus;
    scene.projection = render::orthogonal(1.5F, 1.0F, 0.1F, 10.0F);
    scene.ssr.enabled = true;
    REQUIRE(draw_graph_quad(*gpu, target, mesh, scene).ok());
    REQUIRE(probe.world_images.size() == 2U);
    REQUIRE(probe.world_images[0] != nullptr);
    CHECK(probe.world_images[0] == probe.world_images[1]);
    REQUIRE(draw_graph_quad(*gpu, target, mesh, scene).ok());
    CHECK(probe.world_images.size() == 1U);
    gpu->destroy_texture(target);
    gpu->destroy_mesh(mesh);
}
#endif

TEST_CASE("GPU retains active target histories until frame end without leaking or transferring "
          "exposure") {
    using Failure = render::detail::GpuGraphProbe::Failure;
    auto gpu = slash::test::gpu_device();
    if (gpu == nullptr) {
        return;
    }
    render::detail::GpuGraphProbe probe;
    const auto mesh = graph_quad(*gpu);
#ifdef __EMSCRIPTEN__
    const auto color =
        gpu->create_shader(web_comp_frag("    return vec4<f32>(1.0, 0.0, 0.0, 1.0);"));
#else
    auto compiled = slash::shader_compiler::compile(
        {.path = "retirement.hlsl",
         .code = "void fragment() { COLOR = float4(1.0, 0.0, 0.0, 1.0); }",
         .type = render::ShaderType::Compositor,
         .params = {}});
    REQUIRE(compiled.ok());
    const auto color = gpu->create_shader(compiled.value());
#endif
    REQUIRE(color.ok());
    render::Mat4 model = render::Scene3D{}.camera;
    model[14] = -2.0F;

    for (const int mode : {0, 2, 3}) {
        CAPTURE(mode);
        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.projection = render::orthogonal(1.5F, 1.0F, 0.1F, 10.0F);
        if (mode != 0) {
            scene.fsr2 = render::Fsr2Scaling{.scale = 0.5F, .fsr3 = mode == 3};
        }
        const auto target = graph_target(*gpu, 64);
        const std::uint32_t textures = gpu->stats().textures;
        REQUIRE(gpu->begin_frame({.target = target, .clear = {0, 1, 0, 1}, .scene = scene}).ok());
        gpu->destroy_texture(target);
        CHECK(gpu->stats().textures == textures - 1U);
        const auto result = gpu->end_frame();
        REQUIRE_MESSAGE(result.ok(), (result.ok() ? "" : result.error().message));
        CHECK(probe.live_frames == 0U);
        CHECK(probe.compositor_history_maps == 0U);
        CHECK(probe.target_history_maps == 0U);
        const auto read = gpu->read_texture(target);
        REQUIRE_FALSE(read.ok());
        CHECK(read.error().message.starts_with("no texture"));
    }

    for (const int mode : {2, 3, 4, 5, 6, 6, 6}) {
        CAPTURE(mode);
        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.projection = render::orthogonal(1.5F, 1.0F, 0.1F, 10.0F);
        if (mode == 2 || mode == 3) {
            scene.fsr2 = render::Fsr2Scaling{.scale = 0.5F, .fsr3 = mode == 3};
        } else if (mode == 4) {
            scene.ssr.enabled = true;
        } else if (mode == 5) {
            scene.ssao.enabled = true;
            scene.use_taa = true;
        } else {
            scene.effect_textures.push_back({.name = "kept",
                                             .format = render::CompositorTextureFormat::Rgba16f,
                                             .history = true});
            scene.effects.push_back({.shader = color.value(),
                                     .callback = render::EffectCallback::PostOpaque,
                                     .outputs = {0, -2, -2, -2}});
        }
        const auto target = graph_target(*gpu, 48);
        const std::uint32_t textures = gpu->stats().textures;
        REQUIRE(gpu->begin_frame({.target = target, .clear = {0, 1, 0, 1}, .scene = scene}).ok());
        REQUIRE(gpu->draw_mesh(mesh, model, {.cull = render::CullMode::Disabled}).ok());
        gpu->destroy_texture(target);
        CHECK(gpu->stats().textures == textures - 1U);
        const auto result = gpu->end_frame();
        REQUIRE_MESSAGE(result.ok(), (result.ok() ? "" : result.error().message));
        CHECK(probe.live_frames == 0U);
        CHECK(probe.compositor_history_maps == 0U);
        CHECK(probe.target_history_maps == 0U);
        const auto read = gpu->read_texture(target);
        REQUIRE_FALSE(read.ok());
        CHECK(read.error().message.starts_with("no texture"));
    }

    {
        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.projection = render::orthogonal(1.5F, 1.0F, 0.1F, 10.0F);
        scene.fsr2 = render::Fsr2Scaling{.scale = 0.5F, .fsr3 = true};
        scene.effect_textures.push_back(
            {.name = "kept", .format = render::CompositorTextureFormat::Rgba16f, .history = true});
        scene.effects.push_back({.shader = color.value(),
                                 .callback = render::EffectCallback::PostOpaque,
                                 .outputs = {0, -2, -2, -2}});
        const auto target = graph_target(*gpu, 48);
        REQUIRE(gpu->begin_frame({.target = target, .clear = {0, 1, 0, 1}, .scene = scene}).ok());
        REQUIRE(gpu->draw_mesh(mesh, model, {.cull = render::CullMode::Disabled}).ok());
        gpu->destroy_texture(target);
        probe.failure = Failure::Allocation;
        const auto failed = gpu->end_frame();
        REQUIRE_FALSE(failed.ok());
        CHECK(failed.error().message == "rejected graph texture allocation");
        CHECK(probe.failure == Failure::None);
        CHECK(probe.live_frames == 0U);
        CHECK(probe.compositor_history_maps == 0U);
        CHECK(probe.target_history_maps == 0U);
        const auto read = gpu->read_texture(target);
        REQUIRE_FALSE(read.ok());
        CHECK(read.error().message.starts_with("no texture"));
    }

    {
        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.projection = render::orthogonal(1.5F, 1.0F, 0.1F, 10.0F);
        scene.use_taa = true;
        scene.ssao.enabled = true;
        const auto survivor = graph_target(*gpu, 64);
        REQUIRE(draw_graph_quad(*gpu, survivor, mesh, scene).ok());
        const auto live = probe.target_history_maps;
        REQUIRE(live > 0U);
        const auto retired = graph_target(*gpu, 80);
        REQUIRE(gpu->begin_frame({.target = retired, .clear = {}, .scene = scene}).ok());
        REQUIRE(gpu->draw_mesh(mesh, model, {.cull = render::CullMode::Disabled}).ok());
        gpu->destroy_texture(retired);
        probe.failure = Failure::Allocation;
        REQUIRE_FALSE(gpu->end_frame().ok());
        CHECK(probe.failure == Failure::None);
        CHECK(probe.target_history_maps == live);
        REQUIRE(draw_graph_quad(*gpu, survivor, mesh, scene).ok());
        CHECK(probe.target_history_maps == live);
        CHECK(gpu->read_texture(survivor).ok());
        gpu->destroy_texture(survivor);
    }

    for (const auto version : {0U, 7U}) {
        CAPTURE(version);
        for (const bool create_before_end : {false, true}) {
            CAPTURE(create_before_end);
            auto isolated = slash::test::gpu_device();
            REQUIRE(isolated != nullptr);
            render::detail::GpuGraphProbe iso_probe;
            const auto iso_mesh = graph_quad(*isolated);
            render::Scene3D scene;
            scene.method = render::RenderMethod::ForwardPlus;
            scene.projection = render::orthogonal(0.5F, 1.0F, 0.1F, 10.0F);
            scene.post = {.auto_exposure = true,
                          .auto_exposure_scale = 0.1F,
                          .auto_exposure_max = 10.0F,
                          .auto_exposure_adjust = 0.5F,
                          .auto_exposure_version = version};
            const auto draw_emissive = [&](render::TextureId dst, float energy) {
                const render::Material3D mat{.albedo = {0.0F, 0.0F, 0.0F, 1.0F},
                                             .emission = {1.0F, 1.0F, 1.0F},
                                             .emission_energy = energy,
                                             .cull = render::CullMode::Disabled};
                REQUIRE(
                    isolated->begin_frame({.target = dst, .clear = {0, 0, 0, 1}, .scene = scene})
                        .ok());
                REQUIRE(isolated->draw_mesh(iso_mesh, model, mat).ok());
            };
            const auto old_target = graph_target(*isolated, 32);
            draw_emissive(old_target, 4.0F);
            REQUIRE(isolated->end_frame().ok());
            const auto warm_read = isolated->read_texture(old_target);
            REQUIRE(warm_read.ok());
            const std::size_t mid = 4U * (16U * 32U + 16U);
            CHECK(std::abs(static_cast<int>(warm_read.value().pixels[mid]) - 89) <= 2);

            draw_emissive(old_target, 4.0F);
            isolated->destroy_texture(old_target);
            render::TextureId replacement = render::TextureId::None;
            if (create_before_end) {
                replacement = graph_target(*isolated, 32);
            }
            REQUIRE(isolated->end_frame().ok());
            CHECK(iso_probe.live_frames == 0U);
            CHECK(iso_probe.target_history_maps == 0U);
            if (!create_before_end) {
                replacement = graph_target(*isolated, 32);
            }
            draw_emissive(replacement, 0.5F);
            REQUIRE(isolated->end_frame().ok());
            const auto fresh_read = isolated->read_texture(replacement);
            REQUIRE(fresh_read.ok());
            CHECK(std::abs(static_cast<int>(fresh_read.value().pixels[mid]) - 89) <= 2);

            draw_emissive(replacement, 4.0F);
            REQUIRE(isolated->end_frame().ok());
            const auto adapted_read = isolated->read_texture(replacement);
            REQUIRE(adapted_read.ok());
            CHECK(std::abs(static_cast<int>(adapted_read.value().pixels[mid]) - 117) <= 2);

            isolated->destroy_texture(replacement);
            isolated->destroy_mesh(iso_mesh);
        }
    }

    gpu->destroy_shader(color.value());
    gpu->destroy_mesh(mesh);
}

#ifdef __EMSCRIPTEN__
TEST_CASE(
    "WebGPU rejects failed custom mesh pipelines without clearing history or caching failures") {
    using Failure = render::detail::GpuGraphProbe::Failure;
    auto gpu = slash::test::gpu_device();
    if (gpu == nullptr || gpu->backend() != render::Backend::WebGpu) {
        return;
    }
    render::detail::GpuGraphProbe probe;
    const auto mesh = graph_quad(*gpu);
    const auto sample =
        gpu->create_shader(web_comp_frag("    return textureSample(layer_tex, layer_smp, uv);"));
    REQUIRE(sample.ok());
    const auto discard_half = gpu->create_shader(web_comp_frag(
        "    if (uv.x < 0.5) { discard; }\n    return vec4<f32>(0.0, 1.0, 0.0, 1.0);"));
    REQUIRE(discard_half.ok());
    const auto target = graph_target(*gpu, 64);

    render::Scene3D scene;
    scene.method = render::RenderMethod::ForwardPlus;
    scene.projection = render::orthogonal(1.5F, 1.0F, 0.1F, 10.0F);
    scene.effect_textures.push_back(
        {.name = "drawn", .format = render::CompositorTextureFormat::Rgba8, .history = true});
    scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                 .output = 0,
                                 .clear_output = true,
                                 .clear_color = {0, 0, 0, 1},
                                 .depth_test = false,
                                 .depth_write = false,
                                 .override_cull = render::CullMode::Disabled});
    scene.effects.push_back({.shader = sample.value(),
                             .callback = render::EffectCallback::PostTransparent,
                             .named_textures = {0, -1, -1, -1}});

    REQUIRE(draw_graph_quad(*gpu, target, mesh, scene).ok());
    const auto initial = gpu->read_texture(target);
    REQUIRE(initial.ok());
    const std::size_t center = 4U * (32U * 64U + 32U);
    CHECK(std::abs(static_cast<int>(initial.value().pixels[center]) - 204) <= 2);

    scene.mesh_passes[0].override_cull = render::CullMode::Front;
    probe.failure = Failure::MeshPipeline;
    const auto rejected = draw_graph_quad(*gpu, target, mesh, scene);
    REQUIRE_FALSE(rejected.ok());
    CHECK(rejected.error().message == "rejected mesh pipeline");
    CHECK(probe.failure == Failure::None);
    CHECK(probe.live_frames == 0U);
    const auto after_reject = gpu->read_texture(target);
    REQUIRE(after_reject.ok());
    CHECK(after_reject.value().pixels == initial.value().pixels);

    render::Mat4 model = render::Scene3D{}.camera;
    model[14] = -2.0F;
    render::Material3D green_mat;
    green_mat.cull = render::CullMode::Disabled;
    green_mat.unshaded = true;
    green_mat.albedo = {0.2F, 0.9F, 0.1F, 1.0F};
    REQUIRE(gpu->begin_frame({.target = target, .clear = {0, 0, 0, 1}, .scene = scene}).ok());
    REQUIRE(gpu->draw_mesh(mesh, model, green_mat).ok());
    REQUIRE(gpu->end_frame().ok());
    const auto retried = gpu->read_texture(target);
    REQUIRE(retried.ok());
    CHECK(retried.value().pixels[center] < 80U);
    CHECK(retried.value().pixels[center + 1U] > 200U);

    {
        render::Scene3D split;
        split.method = render::RenderMethod::ForwardPlus;
        split.projection = render::orthogonal(1.5F, 1.0F, 0.1F, 10.0F);
        split.effects.push_back(
            {.shader = discard_half.value(), .callback = render::EffectCallback::PostOpaque});
        REQUIRE(gpu->begin_frame({.target = target, .clear = {1, 0, 0, 1}, .scene = split}).ok());
        REQUIRE(gpu->end_frame().ok());
        const auto kept = gpu->read_texture(target);
        REQUIRE(kept.ok());
        const std::size_t left = 4U * (32U * 64U + 16U);
        const std::size_t right = 4U * (32U * 64U + 48U);
        CHECK(kept.value().pixels[left] > 200U);
        CHECK(kept.value().pixels[left + 1U] < 20U);
        CHECK(kept.value().pixels[right] < 20U);
        CHECK(kept.value().pixels[right + 1U] > 200U);
    }

    gpu->destroy_texture(target);
    gpu->destroy_shader(discard_half.value());
    gpu->destroy_shader(sample.value());
    gpu->destroy_mesh(mesh);
}

TEST_CASE("WebGPU rejects failed mesh blend pipelines without caching failures") {
    using Failure = render::detail::GpuGraphProbe::Failure;
    auto gpu = slash::test::gpu_device();
    if (gpu == nullptr || gpu->backend() != render::Backend::WebGpu) {
        return;
    }
    render::detail::GpuGraphProbe probe;
    const auto mesh = graph_quad(*gpu);
    const auto target = graph_target(*gpu, 64);
    REQUIRE(gpu->begin_frame({.target = target, .clear = {0, 0, 1, 1}}).ok());
    REQUIRE(gpu->end_frame().ok());
    const auto blue = gpu->read_texture(target);
    REQUIRE(blue.ok());

    render::Scene3D scene;
    scene.method = render::RenderMethod::ForwardPlus;
    scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 20.0F);
    scene.camera = render::look_at({0.0F, 0.0F, 2.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.mesh_blend.quality = render::MeshBlendQuality::Medium;
    render::Material3D a;
    a.albedo = {0.8F, 0.2F, 0.1F, 1.0F};
    a.unshaded = true;
    a.cull = render::CullMode::Disabled;
    a.mesh_blend = {.enabled = true, .id = 1, .size = 0.2F};
    auto b = a;
    b.albedo = {0.1F, 0.8F, 0.2F, 1.0F};
    b.mesh_blend.id = 2;
    render::Mat4 first = render::Scene3D{}.camera;
    render::Mat4 second = render::Scene3D{}.camera;
    second[12] = 0.35F;
    second[14] = 0.05F;

    probe.failure = Failure::MeshBlendPipeline;
    REQUIRE(gpu->begin_frame({.target = target, .clear = {0, 0, 0, 1}, .scene = scene}).ok());
    REQUIRE(gpu->draw_mesh(mesh, first, a).ok());
    REQUIRE(gpu->draw_mesh(mesh, second, b).ok());
    const auto rejected = gpu->end_frame();
    REQUIRE_FALSE(rejected.ok());
    CHECK(rejected.error().message == "rejected mesh blend pipeline");
    CHECK(probe.failure == Failure::None);
    CHECK(probe.live_frames == 0U);
    const auto kept = gpu->read_texture(target);
    REQUIRE(kept.ok());
    CHECK(kept.value().pixels == blue.value().pixels);

    REQUIRE(gpu->begin_frame({.target = target, .clear = {0, 0, 0, 1}, .scene = scene}).ok());
    REQUIRE(gpu->draw_mesh(mesh, first, a).ok());
    REQUIRE(gpu->draw_mesh(mesh, second, b).ok());
    REQUIRE(gpu->end_frame().ok());
    CHECK(probe.live_frames == 0U);
    const auto retried = gpu->read_texture(target);
    REQUIRE(retried.ok());
    CHECK(retried.value().pixels != blue.value().pixels);
    const auto& passes = probe.report.passes;
    auto next = passes.begin();
    for (const std::string_view name : {"mesh blend slots", "mesh blend copy", "mesh blend"}) {
        CAPTURE(name);
        next = std::find_if(next, passes.end(),
                            [name](const auto& pass) { return !pass.culled && pass.name == name; });
        REQUIRE(next != passes.end());
        ++next;
    }

    gpu->destroy_texture(target);
    gpu->destroy_mesh(mesh);
}
#endif
