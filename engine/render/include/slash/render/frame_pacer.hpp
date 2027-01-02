#pragma once

#include "slash/core/result.hpp"
#include "slash/render/latency.hpp"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace slash::render {

enum class LowLatencyVendor : std::uint8_t {
    Auto,
    Software,
    NvidiaReflex,
    AmdAntiLag2,
    IntelXeLL,
};

enum class HdrTransferMode : std::uint8_t {
    Sdr,
    Hdr10Pq,
    ScRgbLinear,
    AppleEdr,
};

struct HdrFrameGenMetadata {
    HdrTransferMode transfer = HdrTransferMode::Sdr;
    float max_luminance_nits = 1000.0F;
    float min_luminance_nits = 0.001F;
    float paper_white_nits = 200.0F;
    bool wide_color_gamut = false;
};

struct PacedFrameTicket {
    std::uint64_t frame_index = 0U;
    std::uint32_t generated_subframe = 0U;
    std::uint32_t total_subframes = 1U;
    double target_present_ns = 0.0;
    HdrFrameGenMetadata hdr{};
};

struct FramePacingStats {
    std::uint64_t submitted_frames = 0U;
    std::uint64_t presented_frames = 0U;
    std::uint64_t dropped_frames = 0U;
    double ema_frame_ms = 0.0;
    double p99_frame_ms = 0.0;
    double avg_sleep_ms = 0.0;
    double last_present_jitter_ms = 0.0;
};

struct FramePacerConfig {
    double target_fps = 120.0;
    std::uint32_t max_queued_presents = 4U;
    std::uint32_t generated_frames_per_real = 1U;
    bool async_queue_enabled = true;
    LowLatencyVendor vendor = LowLatencyVendor::Auto;
    HdrFrameGenMetadata hdr{};
};

[[nodiscard]] std::string_view low_latency_vendor_name(LowLatencyVendor vendor) noexcept;
[[nodiscard]] HdrFrameGenMetadata sanitize_hdr_metadata(const HdrFrameGenMetadata& meta) noexcept;

class AsyncFramePacer {
public:
    using PresentCallback = std::function<void(const PacedFrameTicket&)>;

    explicit AsyncFramePacer(const FramePacerConfig& config = {});
    ~AsyncFramePacer();

    AsyncFramePacer(const AsyncFramePacer&) = delete;
    AsyncFramePacer& operator=(const AsyncFramePacer&) = delete;
    AsyncFramePacer(AsyncFramePacer&&) = delete;
    AsyncFramePacer& operator=(AsyncFramePacer&&) = delete;

    void set_present_callback(PresentCallback callback);
    void update_config(const FramePacerConfig& config);
    [[nodiscard]] FramePacerConfig config() const;

    void start_async_worker();
    void stop_async_worker();
    [[nodiscard]] bool worker_running() const noexcept;

    [[nodiscard]] std::size_t submit_real_frame(std::uint64_t frame_index, double now_ns);
    [[nodiscard]] std::vector<PacedFrameTicket> drain_due_virtual(double now_ns);
    [[nodiscard]] std::size_t pending_count() const;
    [[nodiscard]] FramePacingStats stats() const;
    void reset_stats();

private:
    void worker_loop(std::uint64_t gen);
    void record_presented_locked(const PacedFrameTicket& ticket, double actual_ns);

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    FramePacerConfig config_{};
    PresentCallback present_cb_;
    std::deque<PacedFrameTicket> queue_;
    std::deque<double> recent_frame_ms_;
    std::vector<double> scratch_sorted_;
    std::optional<double> last_submit_ns_;
    std::optional<double> last_present_ns_;
    std::optional<double> last_scheduled_present_ns_;
    double total_sleep_ms_ = 0.0;
    std::uint64_t sleep_samples_ = 0U;
    FramePacingStats stats_{};
    bool running_ = false;
    std::uint64_t worker_generation_ = 0U;
    std::atomic<bool> running_atomic_{false};
    std::thread worker_;
};

struct LatencyFrameRecord {
    std::uint64_t frame = 0U;
    bool has_simulation_start = false;
    double simulation_start_ns = 0.0;
    double simulation_end_ns = 0.0;
    double render_submit_start_ns = 0.0;
    double render_submit_end_ns = 0.0;
    double present_start_ns = 0.0;
    double present_end_ns = 0.0;
    double input_sample_ns = 0.0;
    double computed_sleep_ms = 0.0;
};

class AdaptiveLatencyReducer final : public LatencyReducer {
public:
    using ClockFn = std::function<double()>;

    explicit AdaptiveLatencyReducer(LowLatencyVendor vendor = LowLatencyVendor::Software,
                                    double target_fps = 120.0, ClockFn clock_ns = {});

    void sleep(std::uint64_t frame) override;
    void mark(LatencyMarker marker, std::uint64_t frame) override;

    [[nodiscard]] LowLatencyVendor vendor() const noexcept { return vendor_; }
    [[nodiscard]] double last_computed_sleep_ms() const;
    [[nodiscard]] std::optional<LatencyFrameRecord> last_record() const;
    [[nodiscard]] std::size_t history_size() const;

private:
    double now_ns() const;

    LowLatencyVendor vendor_ = LowLatencyVendor::Software;
    double target_frame_ms_ = 1000.0 / 120.0;
    ClockFn clock_ns_;
    mutable std::mutex mutex_;
    std::deque<LatencyFrameRecord> history_;
    double ema_sim_ms_ = 2.0;
    double last_sleep_ms_ = 0.0;
};

[[nodiscard]] Result<void> register_low_latency_hooks();

}
