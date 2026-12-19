#pragma once

#include "slash/core/fixed_step.hpp"
#include "slash/core/result.hpp"
#include "slash/platform/platform.hpp"

#include <array>
#include <cstdint>
#include <functional>

namespace slash::platform {

inline constexpr int kMaxFps = 1000;

struct RunOptions {
    double tick_hz = 60.0;
    std::uint64_t max_ticks = 0;
    bool real_time = false;
    int max_fps = 0;
};

struct RunStats {
    std::uint64_t ticks = 0;
    bool quit_requested = false;
};

struct FrameStats {
    static constexpr std::size_t kWindow = 120;

    std::uint64_t frames = 0;
    double fps = 0.0;
    double frame_ms_avg = 0.0;
    double frame_ms_min = 0.0;
    double frame_ms_max = 0.0;
    std::uint64_t catch_up_frames = 0;
};

using TickFn = std::function<void(std::uint64_t tick, double tick_seconds)>;

class Loop {
public:
    [[nodiscard]] static Result<Loop> create(Platform& platform, const RunOptions& options);

    bool frame(const TickFn& on_tick);

    void request_quit() noexcept;

    bool set_max_fps(int max_fps) noexcept;
    [[nodiscard]] int max_fps() const noexcept { return options_.max_fps; }

    [[nodiscard]] const RunStats& stats() const noexcept { return stats_; }
    [[nodiscard]] FrameStats frame_stats() const;
    [[nodiscard]] bool finished() const noexcept { return finished_; }
    [[nodiscard]] double tick_hz() const noexcept { return options_.tick_hz; }
    [[nodiscard]] bool headless() const noexcept { return platform_->headless(); }
    [[nodiscard]] bool real_time() const noexcept {
        return !platform_->headless() || options_.real_time;
    }

    [[nodiscard]] double interpolation() const noexcept;

    void wait_frame_part(std::uint32_t parts);

private:
    Loop(Platform& platform, const RunOptions& options);
    bool tick(const TickFn& on_tick, double tick_seconds);
    double pace();
    void apply_frame_cap() const;
    void record_frame(double start, int ticks);

    Platform* platform_;
    RunOptions options_;
    FixedStep step_;
    double last_seconds_;
    double next_frame_;
    double frame_start_ = -1.0;
    std::array<float, FrameStats::kWindow> frame_ms_{};
    std::uint64_t frames_ = 0;
    std::uint64_t catch_up_frames_ = 0;
    RunStats stats_;
    bool finished_ = false;
};

using FrameFn = std::function<void()>;

RunStats run(Loop& loop, const TickFn& on_tick, const FrameFn& on_frame = {});

Result<RunStats> run(Platform& platform, const RunOptions& options, const TickFn& on_tick,
                     const FrameFn& on_frame = {});

}
