#pragma once

#include "slash/core/math.hpp"
#include "slash/core/result.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace slash::runtime {

struct RenderPacketDrawItem {
    std::uint64_t entity_id = 0U;
    std::uint64_t mesh_hash = 0U;
    std::uint64_t material_hash = 0U;
    std::array<float, 16> world_transform{1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F,
                                          0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
    std::uint32_t sort_key = 0U;
    bool cast_shadow = true;
};

struct RenderFramePacket {
    std::uint64_t frame_index = 0U;
    double simulation_time_sec = 0.0;
    double interpolation = 1.0;
    std::uint32_t pixel_width = 0U;
    std::uint32_t pixel_height = 0U;
    Vec3 camera_position{};
    std::array<float, 16> view_projection{1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F,
                                          0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
    std::vector<RenderPacketDrawItem> draws;
};

struct RenderThreadConfig {
    bool threaded = true;
    std::size_t max_in_flight_frames = 2U;
};

struct RenderThreadStats {
    std::uint64_t submitted_frames = 0U;
    std::uint64_t executed_frames = 0U;
    std::uint64_t backpressure_waits = 0U;
    double last_extract_to_submit_ms = 0.0;
    double last_render_exec_ms = 0.0;
};

class PipelinedRenderThread {
public:
    using ExecuteCallback = std::function<void(const RenderFramePacket&)>;

    explicit PipelinedRenderThread(const RenderThreadConfig& config = {});
    ~PipelinedRenderThread();

    PipelinedRenderThread(const PipelinedRenderThread&) = delete;
    PipelinedRenderThread& operator=(const PipelinedRenderThread&) = delete;
    PipelinedRenderThread(PipelinedRenderThread&&) = delete;
    PipelinedRenderThread& operator=(PipelinedRenderThread&&) = delete;

    [[nodiscard]] Result<void> start(ExecuteCallback executor);
    void stop();
    [[nodiscard]] bool running() const noexcept;
    [[nodiscard]] bool threaded() const noexcept { return config_.threaded; }

    [[nodiscard]] Result<void> submit(RenderFramePacket packet);
    void flush();

    [[nodiscard]] std::size_t queued_frames() const;
    [[nodiscard]] RenderThreadStats stats() const;

private:
    struct QueuedEntry {
        RenderFramePacket packet{};
        std::chrono::steady_clock::time_point enqueue_time{};
    };

    void worker_loop(std::uint64_t gen);

    RenderThreadConfig config_;
    mutable std::mutex mutex_;
    std::condition_variable cv_work_;
    std::condition_variable cv_space_;
    std::condition_variable cv_idle_;
    std::condition_variable cv_stop_;
    std::shared_ptr<const ExecuteCallback> executor_;
    std::deque<QueuedEntry> queue_;
    bool executing_ = false;
    bool running_ = false;
    bool stopping_ = false;
    std::uint64_t worker_generation_ = 0U;
    std::atomic<bool> running_atomic_{false};
    std::thread::id worker_id_;
    std::thread worker_;
    RenderThreadStats stats_{};
};

}
