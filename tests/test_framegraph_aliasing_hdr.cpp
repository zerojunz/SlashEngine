#include "../engine/render/src/frame_graph.hpp"

#include "slash/render/gpu_profiler.hpp"

#include <doctest/doctest.h>

namespace {

using namespace slash::render;
using namespace slash::render::detail;

TEST_CASE("FrameGraph aliases disjoint transient resources of different shapes in shared heap") {
    FrameGraph graph;
    const GraphResource color_out = graph.import("swapchain");
    const GraphResource gbuf = graph.transient(
        "gbuf", graph_texture_shape(1U, 1024U, 1024U, 8U, GraphTextureUsage::Color));
    const GraphResource bloom =
        graph.transient("bloom", graph_texture_shape(2U, 512U, 512U, 4U, GraphTextureUsage::Color));

    graph.add_pass({.name = "gbuffer",
                    .kind = GraphPassKind::Render,
                    .reads = {},
                    .writes = {gbuf},
                    .side_effects = false});
    graph.add_pass({.name = "lighting",
                    .kind = GraphPassKind::Render,
                    .reads = {gbuf},
                    .writes = {bloom},
                    .side_effects = false});
    graph.add_pass({.name = "present",
                    .kind = GraphPassKind::Render,
                    .reads = {bloom},
                    .writes = {color_out},
                    .side_effects = true});

    const auto compiled = graph.compile();
    REQUIRE(compiled.ok());
    CHECK(compiled.value().transient_bytes == 1024ULL * 1024ULL * 8ULL + 512ULL * 512ULL * 4ULL);
    CHECK(compiled.value().aliased_bytes == compiled.value().allocated_bytes);

    FrameGraph disjoint;
    const GraphResource out2 = disjoint.import("swapchain");
    const GraphResource a =
        disjoint.transient("a", graph_texture_shape(1U, 512U, 512U, 8U, GraphTextureUsage::Color));
    const GraphResource b = disjoint.transient(
        "b", graph_texture_shape(2U, 256U, 256U, 16U, GraphTextureUsage::Storage));
    const GraphResource c =
        disjoint.transient("c", graph_texture_shape(3U, 512U, 512U, 4U, GraphTextureUsage::Color));
    disjoint.add_pass({.name = "p1",
                       .kind = GraphPassKind::Render,
                       .reads = {},
                       .writes = {a},
                       .side_effects = false});
    disjoint.add_pass({.name = "p2",
                       .kind = GraphPassKind::Render,
                       .reads = {a},
                       .writes = {b},
                       .side_effects = false});
    disjoint.add_pass({.name = "p3",
                       .kind = GraphPassKind::Render,
                       .reads = {b},
                       .writes = {c},
                       .side_effects = false});
    disjoint.add_pass({.name = "p4",
                       .kind = GraphPassKind::Render,
                       .reads = {c},
                       .writes = {out2},
                       .side_effects = true});

    const auto compiled2 = disjoint.compile();
    REQUIRE(compiled2.ok());
    CHECK(compiled2.value().aliased_bytes < compiled2.value().allocated_bytes);
    CHECK(compiled2.value().heap_allocations[c].offset_bytes == 0U);
}

TEST_CASE("Swapchain HDR color space negotiation falls back cleanly and GpuTimestampProfiler "
          "accumulates pass timings") {
    SwapchainCapabilities sdr_only;
    CHECK(negotiate_swapchain_color_space(SwapchainColorSpace::Hdr10Pq, sdr_only) ==
          SwapchainColorSpace::Sdr);

    SwapchainCapabilities hdr_caps;
    hdr_caps.hdr_edr = true;
    hdr_caps.max_luminance_nits = 1000.0F;
    CHECK(negotiate_swapchain_color_space(SwapchainColorSpace::Hdr10Pq, hdr_caps) ==
          SwapchainColorSpace::HdrEdr);
    CHECK(swapchain_color_space_name(SwapchainColorSpace::HdrEdr) == "hdr_edr");

    GpuTimestampProfiler profiler;
    profiler.begin_frame();
    const std::uint32_t p0 = profiler.begin_pass("shadow", 1000000ULL);
    profiler.end_pass(p0, 2500000ULL);
    const std::uint32_t p1 = profiler.begin_pass("gbuffer", 2500000ULL);
    profiler.end_pass(p1, 4500000ULL);

    const GpuFrameTimingSummary summary = profiler.resolve_frame();
    REQUIRE(summary.pass_count == 2U);
    CHECK(summary.passes[0].duration_ms == doctest::Approx(1.5));
    CHECK(summary.passes[1].duration_ms == doctest::Approx(2.0));
    CHECK(summary.total_gpu_ms == doctest::Approx(3.5));
}

}
