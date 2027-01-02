#include "slash/render/frame_pacer.hpp"

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <limits>
#include <thread>
#include <vector>

namespace {

using namespace slash::render;

TEST_CASE("AsyncFramePacer virtual pacing, HDR metadata sanitization, and backpressure drops") {
    FramePacerConfig cfg;
    cfg.target_fps = 120.0;
    cfg.max_queued_presents = 2U;
    cfg.generated_frames_per_real = 1U;
    cfg.async_queue_enabled = false;
    cfg.vendor = LowLatencyVendor::NvidiaReflex;
    cfg.hdr.transfer = HdrTransferMode::Hdr10Pq;
    cfg.hdr.max_luminance_nits = 1500.0F;
    cfg.hdr.min_luminance_nits = 0.005F;
    cfg.hdr.paper_white_nits = 250.0F;
    cfg.hdr.wide_color_gamut = true;

    AsyncFramePacer pacer(cfg);
    CHECK(low_latency_vendor_name(cfg.vendor) == "nvidia_reflex");

    std::vector<PacedFrameTicket> presented;
    pacer.set_present_callback([&](const PacedFrameTicket& t) { presented.push_back(t); });

    const double t0 = 1.0e9;
    const std::size_t q1 = pacer.submit_real_frame(1U, t0);
    CHECK(q1 == 2U);
    CHECK(pacer.pending_count() == 2U);

    const auto r0 = pacer.drain_due_virtual(t0);
    REQUIRE(r0.size() == 1U);
    CHECK(r0[0].frame_index == 1U);
    CHECK(r0[0].generated_subframe == 0U);
    CHECK(r0[0].total_subframes == 2U);
    CHECK(r0[0].hdr.transfer == HdrTransferMode::Hdr10Pq);
    CHECK(r0[0].hdr.max_luminance_nits == doctest::Approx(1500.0));
    CHECK(pacer.pending_count() == 1U);

    const double half_period_ns = 1.0e9 / 120.0;
    const auto r1 = pacer.drain_due_virtual(t0 + half_period_ns);
    REQUIRE(r1.size() == 1U);
    CHECK(r1[0].generated_subframe == 1U);
    CHECK(pacer.pending_count() == 0U);
    CHECK(presented.size() == 2U);

    (void)pacer.submit_real_frame(2U, t0 + 2.0 * half_period_ns);
    CHECK(pacer.stats().ema_frame_ms ==
          doctest::Approx(2.0 * half_period_ns * 1.0e-6).epsilon(0.01));
    (void)pacer.submit_real_frame(3U, t0 + 2.1 * half_period_ns);
    (void)pacer.submit_real_frame(4U, t0 + 6.0 * half_period_ns);
    CHECK(pacer.stats().dropped_frames == 2U);
    CHECK(pacer.stats().submitted_frames == 4U);
    CHECK(pacer.stats().presented_frames == 2U);
    CHECK(pacer.stats().p99_frame_ms >= pacer.stats().ema_frame_ms);

    const auto remaining = pacer.drain_due_virtual(t0 + 100.0 * half_period_ns);
    REQUIRE(remaining.size() == 4U);
    CHECK(remaining[0].frame_index == 3U);
    CHECK(remaining[0].generated_subframe == 0U);
    for (std::size_t i = 1U; i < remaining.size(); ++i) {
        CHECK(remaining[i].target_present_ns > remaining[i - 1U].target_present_ns);
    }

    HdrFrameGenMetadata bad_hdr;
    bad_hdr.max_luminance_nits = std::numeric_limits<float>::quiet_NaN();
    bad_hdr.min_luminance_nits = 99999.0F;
    bad_hdr.paper_white_nits = -10.0F;
    const HdrFrameGenMetadata clean = sanitize_hdr_metadata(bad_hdr);
    CHECK(clean.max_luminance_nits == doctest::Approx(1000.0));
    CHECK(clean.min_luminance_nits <= clean.max_luminance_nits);
    CHECK(clean.paper_white_nits >= 80.0F);

    HdrFrameGenMetadata low_max;
    low_max.max_luminance_nits = 80.0F;
    low_max.paper_white_nits = std::numeric_limits<float>::quiet_NaN();
    const HdrFrameGenMetadata clean_low = sanitize_hdr_metadata(low_max);
    CHECK(clean_low.paper_white_nits <= clean_low.max_luminance_nits);
}

#if !defined(__EMSCRIPTEN__) || defined(__EMSCRIPTEN_PTHREADS__)
TEST_CASE("AsyncFramePacer background worker presents queued frames off main thread") {
    FramePacerConfig cfg;
    cfg.target_fps = 1000.0;
    cfg.generated_frames_per_real = 0U;
    AsyncFramePacer pacer(cfg);

    std::atomic<int> count{0};
    pacer.set_present_callback(
        [&](const PacedFrameTicket&) { count.fetch_add(1, std::memory_order_relaxed); });
    pacer.start_async_worker();
    CHECK(pacer.worker_running());

    (void)pacer.submit_real_frame(1U, 0.0);
    (void)pacer.submit_real_frame(2U, 0.0);
    for (int i = 0; i < 100 && count.load(std::memory_order_relaxed) < 2; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    pacer.stop_async_worker();
    CHECK_FALSE(pacer.worker_running());
    CHECK(count.load(std::memory_order_relaxed) == 2);
}
#endif

TEST_CASE("AdaptiveLatencyReducer records markers, computes sleep, and registers hooks") {
    double fake_clock_ns = 0.0;
    AdaptiveLatencyReducer reducer(LowLatencyVendor::AmdAntiLag2, 120.0,
                                   [&]() { return fake_clock_ns; });
    CHECK(reducer.vendor() == LowLatencyVendor::AmdAntiLag2);

    reducer.sleep(1U);
    const double initial_sleep = reducer.last_computed_sleep_ms();
    CHECK(initial_sleep > 0.0);
    reducer.mark(LatencyMarker::SimulationStart, 1U);
    fake_clock_ns += 6.0e6;
    reducer.mark(LatencyMarker::SimulationEnd, 1U);
    reducer.sleep(2U);
    CHECK(reducer.last_computed_sleep_ms() < initial_sleep);
    fake_clock_ns += 1.0e6;
    reducer.mark(LatencyMarker::RenderSubmitStart, 1U);
    reducer.mark(LatencyMarker::RenderSubmitEnd, 1U);
    reducer.mark(LatencyMarker::PresentStart, 1U);
    reducer.mark(LatencyMarker::PresentEnd, 1U);

    const auto rec = reducer.last_record();
    REQUIRE(rec.has_value());
    CHECK(rec->frame == 2U);
    CHECK(reducer.history_size() == 2U);

    clear_added_latency_reducers();
    REQUIRE(register_low_latency_hooks().ok());
    CHECK(find_latency_reducer("reflex_hook").has_value());
    CHECK(find_latency_reducer("antilag2_hook").has_value());
    CHECK(find_latency_reducer("xell_hook").has_value());
    CHECK(find_latency_reducer("adaptive_pacer").has_value());
    clear_added_latency_reducers();
}

}
