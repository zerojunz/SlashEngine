#include "slash/runtime/render_thread.hpp"

#include <algorithm>
#include <chrono>
#include <utility>

namespace slash::runtime {
namespace {

#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
constexpr bool kHasThreads = false;
#else
constexpr bool kHasThreads = true;
#endif

[[nodiscard]] double steady_now_ns() noexcept {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

[[nodiscard]] RenderThreadConfig sanitize_config(const RenderThreadConfig& in) noexcept {
    RenderThreadConfig cfg = in;
    cfg.max_in_flight_frames = std::clamp<std::size_t>(cfg.max_in_flight_frames, 1U, 4U);
    if constexpr (!kHasThreads) {
        cfg.threaded = false;
    }
    return cfg;
}

}

PipelinedRenderThread::PipelinedRenderThread(const RenderThreadConfig& config)
    : config_(sanitize_config(config)) {}

PipelinedRenderThread::~PipelinedRenderThread() {
    stop();
}

Result<void> PipelinedRenderThread::start(ExecuteCallback executor) {
    if (!executor) {
        return make_error(ErrorCode::InvalidArgument,
                          "PipelinedRenderThread requires a valid executor callback");
    }
    const std::scoped_lock lock(mutex_);
    if (running_ || worker_.joinable()) {
        return make_error(ErrorCode::Conflict, "PipelinedRenderThread is already running");
    }
    executor_ = std::move(executor);
    queue_.clear();
    executing_ = false;
    stats_ = {};
    const std::uint64_t gen = ++worker_generation_;
#if !defined(__EMSCRIPTEN__) || defined(__EMSCRIPTEN_PTHREADS__)
    if (config_.threaded) {
        worker_ = std::thread([this, gen] { worker_loop(gen); });
    }
#else
    (void)gen;
#endif
    running_ = true;
    running_atomic_.store(true, std::memory_order_release);
    return {};
}

void PipelinedRenderThread::stop() {
    std::thread to_join;
    {
        const std::scoped_lock lock(mutex_);
        if (!running_ && !worker_.joinable()) {
            return;
        }
        running_ = false;
        ++worker_generation_;
        running_atomic_.store(false, std::memory_order_release);
        to_join = std::move(worker_);
        cv_work_.notify_all();
        cv_space_.notify_all();
        cv_idle_.notify_all();
    }
    if (to_join.joinable()) {
        to_join.join();
    }
    const std::scoped_lock lock(mutex_);
    queue_.clear();
    executing_ = false;
    executor_ = {};
    cv_idle_.notify_all();
}

bool PipelinedRenderThread::running() const noexcept {
    return running_atomic_.load(std::memory_order_acquire);
}

Result<void> PipelinedRenderThread::submit(RenderFramePacket packet) {
    if (!config_.threaded) {
        ExecuteCallback cb;
        {
            const std::scoped_lock lock(mutex_);
            if (!running_) {
                return make_error(ErrorCode::InvalidArgument,
                                  "PipelinedRenderThread is not running");
            }
            cb = executor_;
            ++stats_.submitted_frames;
        }
        const double t0 = steady_now_ns();
        if (cb) {
            cb(packet);
        }
        const double t1 = steady_now_ns();
        const std::scoped_lock lock(mutex_);
        ++stats_.executed_frames;
        stats_.last_extract_to_submit_ms = 0.0;
        stats_.last_render_exec_ms = std::max(0.0, (t1 - t0) * 1.0e-6);
        return {};
    }

    {
        std::unique_lock lock(mutex_);
        if (!running_) {
            return make_error(ErrorCode::InvalidArgument, "PipelinedRenderThread is not running");
        }
        while (running_ && queue_.size() >= config_.max_in_flight_frames) {
            ++stats_.backpressure_waits;
            cv_space_.wait(lock);
        }
        if (!running_) {
            return make_error(ErrorCode::InvalidArgument,
                              "PipelinedRenderThread stopped during submit");
        }
        queue_.push_back(QueuedEntry{.packet = std::move(packet), .enqueue_ns = steady_now_ns()});
        ++stats_.submitted_frames;
        cv_work_.notify_one();
    }
    return {};
}

void PipelinedRenderThread::flush() {
    if (!config_.threaded) {
        return;
    }
    std::unique_lock lock(mutex_);
    cv_idle_.wait(lock, [this] { return !running_ || (queue_.empty() && !executing_); });
}

std::size_t PipelinedRenderThread::queued_frames() const {
    const std::scoped_lock lock(mutex_);
    return queue_.size();
}

RenderThreadStats PipelinedRenderThread::stats() const {
    const std::scoped_lock lock(mutex_);
    return stats_;
}

void PipelinedRenderThread::worker_loop(std::uint64_t gen) {
    for (;;) {
        QueuedEntry entry;
        ExecuteCallback cb;
        {
            std::unique_lock lock(mutex_);
            cv_work_.wait(lock, [this, gen] {
                return !running_ || worker_generation_ != gen || !queue_.empty();
            });
            if (!running_ || worker_generation_ != gen) {
                break;
            }
            if (queue_.empty()) {
                continue;
            }
            entry = std::move(queue_.front());
            queue_.pop_front();
            executing_ = true;
            cb = executor_;
            cv_space_.notify_one();
        }

        const double t0 = steady_now_ns();
        if (cb) {
            cb(entry.packet);
        }
        const double t1 = steady_now_ns();

        {
            const std::scoped_lock lock(mutex_);
            executing_ = false;
            ++stats_.executed_frames;
            stats_.last_extract_to_submit_ms = std::max(0.0, (t0 - entry.enqueue_ns) * 1.0e-6);
            stats_.last_render_exec_ms = std::max(0.0, (t1 - t0) * 1.0e-6);
            if (queue_.empty()) {
                cv_idle_.notify_all();
            }
        }
    }
}

}
