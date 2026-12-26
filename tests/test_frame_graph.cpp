
#include "../engine/render/src/frame_graph.hpp"

#include <doctest/doctest.h>

#include <string>
#include <vector>

using slash::render::detail::FrameGraph;
using slash::render::detail::GraphContext;
using slash::render::detail::GraphPassKind;
using slash::render::detail::GraphShape;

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
