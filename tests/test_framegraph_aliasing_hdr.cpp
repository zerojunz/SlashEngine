#include "../engine/render/src/frame_graph.hpp"

#include "slash/render/gpu_profiler.hpp"

#include <doctest/doctest.h>

#include <limits>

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
    const HeapAllocation& ha_gbuf = compiled.value().heap_allocations[gbuf];
    const HeapAllocation& ha_bloom = compiled.value().heap_allocations[bloom];
    CHECK(ha_gbuf.heap_index == ha_bloom.heap_index);
    CHECK((ha_gbuf.offset_bytes % 65536ULL) == 0ULL);
    CHECK((ha_bloom.offset_bytes % 65536ULL) == 0ULL);
    CHECK((ha_gbuf.offset_bytes + ha_gbuf.size_bytes <= ha_bloom.offset_bytes ||
           ha_bloom.offset_bytes + ha_bloom.size_bytes <= ha_gbuf.offset_bytes));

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
    CHECK(compiled2.value().aliased_bytes == 3ULL * 1024ULL * 1024ULL);
    CHECK(compiled2.value().aliased_bytes < compiled2.value().allocated_bytes);
    CHECK(compiled2.value().heap_allocations[a].heap_index == 0U);
    CHECK(compiled2.value().heap_allocations[a].offset_bytes == 0U);
    CHECK(compiled2.value().heap_allocations[b].heap_index == 1U);
    CHECK(compiled2.value().heap_allocations[b].offset_bytes == 0U);
    CHECK(compiled2.value().heap_allocations[c].heap_index == 0U);
    CHECK(compiled2.value().heap_allocations[c].offset_bytes == 0U);

    FrameGraph overflow_graph;
    const GraphResource ov_out = overflow_graph.import("out");
    const GraphResource huge = overflow_graph.transient(
        "huge", GraphShape{.key = 1U, .bytes = std::numeric_limits<std::uint64_t>::max()});
    overflow_graph.add_pass({.name = "w",
                             .kind = GraphPassKind::Render,
                             .reads = {},
                             .writes = {huge},
                             .side_effects = false});
    overflow_graph.add_pass({.name = "p",
                             .kind = GraphPassKind::Render,
                             .reads = {huge},
                             .writes = {ov_out},
                             .side_effects = true});
    CHECK_FALSE(overflow_graph.compile().ok());
}

TEST_CASE("Swapchain HDR color space negotiation falls back cleanly and GpuTimestampProfiler "
          "accumulates pass timings") {
    const SwapchainCapabilities sdr_only;
    CHECK(negotiate_swapchain_color_space(SwapchainColorSpace::Hdr10Pq, sdr_only) ==
          SwapchainColorSpace::Sdr);

    SwapchainCapabilities hdr_caps;
    hdr_caps.hdr_edr = true;
    hdr_caps.max_luminance_nits = 1000.0F;
    CHECK(negotiate_swapchain_color_space(SwapchainColorSpace::Hdr10Pq, hdr_caps) ==
          SwapchainColorSpace::HdrEdr);
    CHECK(negotiate_swapchain_color_space(SwapchainColorSpace::HdrScRgb, hdr_caps) ==
          SwapchainColorSpace::HdrEdr);
    CHECK(negotiate_swapchain_color_space(SwapchainColorSpace::Sdr, hdr_caps) ==
          SwapchainColorSpace::Sdr);
    CHECK(swapchain_color_space_name(SwapchainColorSpace::HdrEdr) == "hdr_edr");

    SwapchainCapabilities bad_lum = hdr_caps;
    bad_lum.max_luminance_nits = std::numeric_limits<float>::quiet_NaN();
    CHECK(negotiate_swapchain_color_space(SwapchainColorSpace::HdrEdr, bad_lum) ==
          SwapchainColorSpace::Sdr);
    bad_lum.max_luminance_nits = 80.0F;
    CHECK(negotiate_swapchain_color_space(SwapchainColorSpace::HdrEdr, bad_lum) ==
          SwapchainColorSpace::Sdr);
    bad_lum.max_luminance_nits = 1000.0F;
    bad_lum.min_luminance_nits = 1200.0F;
    CHECK(negotiate_swapchain_color_space(SwapchainColorSpace::HdrEdr, bad_lum) ==
          SwapchainColorSpace::Sdr);

    GpuTimestampProfiler profiler;
    profiler.begin_frame();
    const std::uint32_t p0 = profiler.begin_pass("shadow", 1000000ULL);
    profiler.end_pass(p0, 2500000ULL);
    profiler.end_pass(p0, 9999999ULL);
    const std::uint32_t p1 = profiler.begin_pass("gbuffer", 2500000ULL);
    profiler.end_pass(p1, 4500000ULL);
    const std::uint32_t p_inv = profiler.begin_pass("inverted", 5000000ULL);
    profiler.end_pass(p_inv, 4000000ULL);
    const std::uint32_t p_open = profiler.begin_pass("unclosed", 6000000ULL);
    (void)p_open;

    const GpuFrameTimingSummary summary = profiler.resolve_frame();
    REQUIRE(summary.pass_count == 4U);
    CHECK(summary.passes[0].valid);
    CHECK(summary.passes[0].duration_ms == doctest::Approx(1.5));
    CHECK(summary.passes[1].valid);
    CHECK(summary.passes[1].duration_ms == doctest::Approx(2.0));
    CHECK(summary.passes[2].completed);
    CHECK_FALSE(summary.passes[2].valid);
    CHECK(summary.passes[2].duration_ms == doctest::Approx(0.0));
    CHECK_FALSE(summary.passes[3].completed);
    CHECK_FALSE(summary.passes[3].valid);
    CHECK(summary.total_gpu_ms == doctest::Approx(3.5));

    profiler.set_enabled(false);
    CHECK(profiler.begin_pass("disabled", 100ULL) == GpuTimestampProfiler::kInvalidPass);
    CHECK(profiler.resolve_frame().pass_count == 0U);
    profiler.set_enabled(true);
    const std::uint32_t fresh = profiler.begin_pass("fresh", 1000000ULL);
    profiler.end_pass(GpuTimestampProfiler::kInvalidPass, 9000000ULL);
    profiler.end_pass(fresh, 2000000ULL);
    CHECK(profiler.resolve_frame().total_gpu_ms == doctest::Approx(1.0));
}

}
