#include "slash/runtime/render_thread.hpp"

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>

namespace {

using namespace slash::runtime;

TEST_CASE("PipelinedRenderThread executes packets in order across worker thread and flush") {
    RenderThreadConfig cfg;
    cfg.threaded = true;
    cfg.max_in_flight_frames = 2U;

    PipelinedRenderThread rt(cfg);
    CHECK_FALSE(rt.running());

    std::mutex order_mu;
    std::vector<std::uint64_t> order;
    std::atomic<std::size_t> total_draws{0U};

    REQUIRE(rt.start([&](const RenderFramePacket& pkt) {
                  std::this_thread::sleep_for(std::chrono::milliseconds(1));
                  total_draws.fetch_add(pkt.draws.size(), std::memory_order_relaxed);
                  const std::scoped_lock lock(order_mu);
                  order.push_back(pkt.frame_index);
              }).ok());
    CHECK(rt.running());

    for (std::uint64_t f = 1U; f <= 6U; ++f) {
        RenderFramePacket pkt;
        pkt.frame_index = f;
        pkt.pixel_width = 1920U;
        pkt.pixel_height = 1080U;
        RenderPacketDrawItem draw;
        draw.entity_id = f * 10U;
        draw.mesh_hash = 0xABCDU;
        draw.material_hash = 0x1234U;
        pkt.draws.push_back(draw);
        REQUIRE(rt.submit(std::move(pkt)).ok());
    }
    rt.flush();

    const RenderThreadStats st = rt.stats();
    CHECK(st.submitted_frames == 6U);
    CHECK(st.executed_frames == 6U);
    CHECK(total_draws.load(std::memory_order_relaxed) == 6U);
    REQUIRE(order.size() == 6U);
    for (std::size_t i = 0U; i < 6U; ++i) {
        CHECK(order[i] == i + 1U);
    }

    rt.stop();
    CHECK_FALSE(rt.running());
    CHECK_FALSE(rt.submit(RenderFramePacket{}).ok());

    CHECK_FALSE(rt.start({}).ok());
    REQUIRE(rt.start([&](const RenderFramePacket&) {}).ok());
    CHECK_FALSE(rt.start([&](const RenderFramePacket&) {}).ok());
    REQUIRE(rt.submit(RenderFramePacket{}).ok());
    rt.flush();
    CHECK(rt.stats().executed_frames == 1U);
    rt.stop();
}

TEST_CASE("PipelinedRenderThread enforces max_in_flight_frames backpressure") {
    RenderThreadConfig cfg;
    cfg.threaded = true;
    cfg.max_in_flight_frames = 0U;

    PipelinedRenderThread rt(cfg);
    std::atomic<int> count{0};
    REQUIRE(rt.start([&](const RenderFramePacket&) {
                  std::this_thread::sleep_for(std::chrono::milliseconds(5));
                  count.fetch_add(1, std::memory_order_relaxed);
              }).ok());
    for (std::uint64_t f = 1U; f <= 3U; ++f) {
        RenderFramePacket pkt;
        pkt.frame_index = f;
        REQUIRE(rt.submit(std::move(pkt)).ok());
    }
    rt.flush();
    CHECK(count.load(std::memory_order_relaxed) == 3);
    CHECK(rt.stats().backpressure_waits >= 1U);
    rt.stop();
}

TEST_CASE("PipelinedRenderThread synchronous fallback runs deterministically on caller thread") {
    RenderThreadConfig cfg;
    cfg.threaded = false;
    PipelinedRenderThread rt(cfg);

    const std::thread::id caller = std::this_thread::get_id();
    std::thread::id exec_id;
    REQUIRE(rt.start([&](const RenderFramePacket&) { exec_id = std::this_thread::get_id(); }).ok());
    RenderFramePacket pkt;
    pkt.frame_index = 42U;
    REQUIRE(rt.submit(std::move(pkt)).ok());
    CHECK(exec_id == caller);
    CHECK(rt.stats().executed_frames == 1U);
    rt.stop();
}

}
