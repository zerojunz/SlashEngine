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

[[nodiscard]] RenderThreadConfig sanitize_config(const RenderThreadConfig& in) noexcept {
    RenderThreadConfig cfg = in;
    cfg.max_in_flight_frames = std::clamp<std::size_t>(cfg.max_in_flight_frames, 1U, 4U);
    if constexpr (!kHasThreads) {
        cfg.threaded = false;
    }
    return cfg;
}

[[nodiscard]] double elapsed_ms(std::chrono::steady_clock::time_point start,
                                std::chrono::steady_clock::time_point end) noexcept {
    return std::max(0.0, std::chrono::duration<double, std::milli>(end - start).count());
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
    std::unique_lock lock(mutex_);
    cv_stop_.wait(lock, [this] { return !stopping_; });
    if (running_ || worker_.joinable()) {
        return make_error(ErrorCode::Conflict, "PipelinedRenderThread is already running");
    }
    executor_ = std::make_shared<const ExecuteCallback>(std::move(executor));
    queue_.clear();
    executing_ = false;
    stats_ = {};
    ++worker_generation_;
#if !defined(__EMSCRIPTEN__) || defined(__EMSCRIPTEN_PTHREADS__)
    if (config_.threaded) {
        const std::uint64_t gen = worker_generation_;
        worker_ = std::thread([this, gen] { worker_loop(gen); });
        worker_id_ = worker_.get_id();
    }
#endif
    running_ = true;
    running_atomic_.store(true, std::memory_order_release);
    return {};
}

void PipelinedRenderThread::stop() {
    std::thread to_join;
    std::uint64_t stop_gen = 0U;
    {
        std::unique_lock lock(mutex_);
        if (stopping_) {
            if (worker_id_ != std::this_thread::get_id()) {
                cv_stop_.wait(lock, [this] { return !stopping_; });
            }
            return;
        }
        if (!running_ && !worker_.joinable()) {
            return;
        }
        stopping_ = true;
        running_ = false;
        stop_gen = ++worker_generation_;
        running_atomic_.store(false, std::memory_order_release);
        to_join = std::move(worker_);
        cv_work_.notify_all();
        cv_space_.notify_all();
        cv_idle_.notify_all();
    }
    if (to_join.joinable()) {
        if (to_join.get_id() == std::this_thread::get_id()) {
            to_join.detach();
        } else {
            to_join.join();
        }
    }
    {
        const std::scoped_lock lock(mutex_);
        if (worker_generation_ == stop_gen) {
            queue_.clear();
            executing_ = false;
            executor_.reset();
            worker_id_ = {};
        }
        stopping_ = false;
        cv_idle_.notify_all();
        cv_stop_.notify_all();
    }
}

bool PipelinedRenderThread::running() const noexcept {
    return running_atomic_.load(std::memory_order_acquire);
}

Result<void> PipelinedRenderThread::submit(RenderFramePacket packet) {
    if (!config_.threaded) {
        std::shared_ptr<const ExecuteCallback> cb;
        std::uint64_t gen = 0U;
        {
            const std::scoped_lock lock(mutex_);
            if (!running_) {
                return make_error(ErrorCode::InvalidArgument,
                                  "PipelinedRenderThread is not running");
            }
            gen = worker_generation_;
            cb = executor_;
            ++stats_.submitted_frames;
        }
        const auto t0 = std::chrono::steady_clock::now();
        if (cb && *cb) {
            (*cb)(packet);
        }
        const auto t1 = std::chrono::steady_clock::now();
        const std::scoped_lock lock(mutex_);
        if (worker_generation_ == gen) {
            ++stats_.executed_frames;
            stats_.last_extract_to_submit_ms = 0.0;
            stats_.last_render_exec_ms = elapsed_ms(t0, t1);
        }
        return {};
    }

    {
        std::unique_lock lock(mutex_);
        if (!running_) {
            return make_error(ErrorCode::InvalidArgument, "PipelinedRenderThread is not running");
        }
        const std::uint64_t gen = worker_generation_;
        const auto in_flight = [this]() noexcept -> std::size_t {
            return queue_.size() + (executing_ ? 1U : 0U);
        };
        if (in_flight() >= config_.max_in_flight_frames) {
            ++stats_.backpressure_waits;
            cv_space_.wait(lock, [&] {
                return !running_ || worker_generation_ != gen ||
                       in_flight() < config_.max_in_flight_frames;
            });
        }
        if (!running_ || worker_generation_ != gen) {
            return make_error(ErrorCode::InvalidArgument,
                              "PipelinedRenderThread stopped during submit");
        }
        queue_.push_back(QueuedEntry{.packet = std::move(packet),
                                     .enqueue_time = std::chrono::steady_clock::now()});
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
    const std::uint64_t gen = worker_generation_;
    cv_idle_.wait(lock, [this, gen] {
        return !running_ || worker_generation_ != gen || (queue_.empty() && !executing_);
    });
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
        std::shared_ptr<const ExecuteCallback> cb;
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
        }

        const auto t0 = std::chrono::steady_clock::now();
        if (cb && *cb) {
            (*cb)(entry.packet);
        }
        const auto t1 = std::chrono::steady_clock::now();

        {
            const std::scoped_lock lock(mutex_);
            if (worker_generation_ != gen) {
                break;
            }
            executing_ = false;
            ++stats_.executed_frames;
            stats_.last_extract_to_submit_ms = elapsed_ms(entry.enqueue_time, t0);
            stats_.last_render_exec_ms = elapsed_ms(t0, t1);
            cv_space_.notify_one();
            if (queue_.empty()) {
                cv_idle_.notify_all();
            }
        }
    }
}

}
