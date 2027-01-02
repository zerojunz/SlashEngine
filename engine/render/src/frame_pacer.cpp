#include "slash/render/frame_pacer.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ranges>
#include <utility>

namespace slash::render {
namespace {

constexpr std::size_t kMaxFrameSamples = 256U;
constexpr std::size_t kMaxLatencyHistory = 128U;

[[nodiscard]] double monotonic_now_ns() noexcept {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

[[nodiscard]] double sanitize_fps(double fps) noexcept {
    if (!std::isfinite(fps) || fps <= 0.0) {
        return 60.0;
    }
    return std::clamp(fps, 10.0, 1000.0);
}

[[nodiscard]] float sanitize_nits(float v, float lo, float hi, float fallback) noexcept {
    if (!std::isfinite(v)) {
        return std::clamp(fallback, lo, hi);
    }
    return std::clamp(v, lo, hi);
}

[[nodiscard]] FramePacerConfig sanitize_config(const FramePacerConfig& in) noexcept {
    FramePacerConfig cfg = in;
    cfg.target_fps = sanitize_fps(cfg.target_fps);
    cfg.max_queued_presents = std::clamp(cfg.max_queued_presents, 1U, 32U);
    cfg.generated_frames_per_real = std::clamp(cfg.generated_frames_per_real, 0U, 4U);
    cfg.hdr = sanitize_hdr_metadata(cfg.hdr);
    return cfg;
}

}

std::string_view low_latency_vendor_name(LowLatencyVendor vendor) noexcept {
    switch (vendor) {
    case LowLatencyVendor::Auto:
        return "auto";
    case LowLatencyVendor::Software:
        return "software";
    case LowLatencyVendor::NvidiaReflex:
        return "nvidia_reflex";
    case LowLatencyVendor::AmdAntiLag2:
        return "amd_antilag2";
    case LowLatencyVendor::IntelXeLL:
        return "intel_xell";
    }
    return "software";
}

HdrFrameGenMetadata sanitize_hdr_metadata(const HdrFrameGenMetadata& meta) noexcept {
    HdrFrameGenMetadata out = meta;
    out.min_luminance_nits = sanitize_nits(out.min_luminance_nits, 0.0001F, 10.0F, 0.001F);
    out.max_luminance_nits = sanitize_nits(out.max_luminance_nits, 80.0F, 10000.0F, 1000.0F);
    out.paper_white_nits =
        sanitize_nits(out.paper_white_nits, 80.0F, out.max_luminance_nits, 200.0F);
    return out;
}

AsyncFramePacer::AsyncFramePacer(const FramePacerConfig& config)
    : config_(sanitize_config(config)) {}

AsyncFramePacer::~AsyncFramePacer() {
    stop_async_worker();
}

void AsyncFramePacer::set_present_callback(PresentCallback callback) {
    const std::scoped_lock lock(mutex_);
    present_cb_ = std::move(callback);
}

void AsyncFramePacer::update_config(const FramePacerConfig& config) {
    const std::scoped_lock lock(mutex_);
    config_ = sanitize_config(config);
    cv_.notify_one();
}

FramePacerConfig AsyncFramePacer::config() const {
    const std::scoped_lock lock(mutex_);
    return config_;
}

void AsyncFramePacer::start_async_worker() {
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
    return;
#else
    const std::scoped_lock lock(mutex_);
    if (running_ || !config_.async_queue_enabled) {
        return;
    }
    const std::uint64_t gen = ++worker_generation_;
    worker_ = std::thread([this, gen] { worker_loop(gen); });
    running_ = true;
    running_atomic_.store(true, std::memory_order_release);
#endif
}

void AsyncFramePacer::stop_async_worker() {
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
        cv_.notify_all();
    }
    if (to_join.joinable()) {
        to_join.join();
    }
}

bool AsyncFramePacer::worker_running() const noexcept {
    return running_atomic_.load(std::memory_order_acquire);
}

std::size_t AsyncFramePacer::submit_real_frame(std::uint64_t frame_index, double now_ns) {
    const double base_ns = std::isfinite(now_ns) ? now_ns : monotonic_now_ns();
    std::size_t enqueued = 0U;
    {
        const std::scoped_lock lock(mutex_);
        const std::uint32_t total_subframes = 1U + config_.generated_frames_per_real;
        const double subframe_step_ns = 1.0e9 / config_.target_fps;

        if (last_submit_ns_.has_value() && base_ns >= *last_submit_ns_) {
            const double frame_ms = (base_ns - *last_submit_ns_) * 1.0e-6;
            if (recent_frame_ms_.empty()) {
                stats_.ema_frame_ms = frame_ms;
            } else {
                stats_.ema_frame_ms = stats_.ema_frame_ms * 0.9 + frame_ms * 0.1;
            }
            recent_frame_ms_.push_back(frame_ms);
            if (recent_frame_ms_.size() > kMaxFrameSamples) {
                recent_frame_ms_.pop_front();
            }
            scratch_sorted_.assign(recent_frame_ms_.begin(), recent_frame_ms_.end());
            std::ranges::sort(scratch_sorted_);
            const auto rank = static_cast<std::size_t>(
                std::ceil(0.99 * static_cast<double>(scratch_sorted_.size())));
            const std::size_t idx =
                rank > 0U ? std::min(scratch_sorted_.size() - 1U, rank - 1U) : 0U;
            stats_.p99_frame_ms = scratch_sorted_[idx];
        }
        last_submit_ns_ = base_ns;
        ++stats_.submitted_frames;

        const std::size_t max_q = static_cast<std::size_t>(config_.max_queued_presents) *
                                  static_cast<std::size_t>(total_subframes);
        while (queue_.size() + static_cast<std::size_t>(total_subframes) > max_q &&
               !queue_.empty()) {
            const std::uint64_t evict_frame = queue_.front().frame_index;
            while (!queue_.empty() && queue_.front().frame_index == evict_frame) {
                queue_.pop_front();
                ++stats_.dropped_frames;
            }
        }

        double first_present_ns = base_ns;
        if (last_scheduled_present_ns_.has_value()) {
            const double earliest_next = *last_scheduled_present_ns_ + subframe_step_ns;
            if (earliest_next > first_present_ns) {
                first_present_ns = earliest_next;
            }
        }
        for (std::uint32_t sub = 0U; sub < total_subframes; ++sub) {
            PacedFrameTicket ticket;
            ticket.frame_index = frame_index;
            ticket.generated_subframe = sub;
            ticket.total_subframes = total_subframes;
            ticket.target_present_ns =
                first_present_ns + subframe_step_ns * static_cast<double>(sub);
            ticket.hdr = config_.hdr;
            queue_.push_back(ticket);
            last_scheduled_present_ns_ = ticket.target_present_ns;
            ++enqueued;
        }
        cv_.notify_one();
    }
    return enqueued;
}

std::vector<PacedFrameTicket> AsyncFramePacer::drain_due_virtual(double now_ns) {
    const double cur_ns = std::isfinite(now_ns) ? now_ns : 0.0;
    std::vector<PacedFrameTicket> ready;
    PresentCallback cb;
    {
        const std::scoped_lock lock(mutex_);
        cb = present_cb_;
        while (!queue_.empty() && queue_.front().target_present_ns <= cur_ns + 1.0e-3) {
            const PacedFrameTicket ticket = queue_.front();
            queue_.pop_front();
            record_presented_locked(ticket, cur_ns);
            ready.push_back(ticket);
        }
    }
    if (cb) {
        for (const PacedFrameTicket& t : ready) {
            cb(t);
        }
    }
    return ready;
}

std::size_t AsyncFramePacer::pending_count() const {
    const std::scoped_lock lock(mutex_);
    return queue_.size();
}

FramePacingStats AsyncFramePacer::stats() const {
    const std::scoped_lock lock(mutex_);
    return stats_;
}

void AsyncFramePacer::reset_stats() {
    const std::scoped_lock lock(mutex_);
    stats_ = {};
    recent_frame_ms_.clear();
    last_submit_ns_.reset();
    last_present_ns_.reset();
    if (queue_.empty()) {
        last_scheduled_present_ns_.reset();
    } else {
        last_scheduled_present_ns_ = queue_.back().target_present_ns;
    }
    total_sleep_ms_ = 0.0;
    sleep_samples_ = 0U;
}

void AsyncFramePacer::record_presented_locked(const PacedFrameTicket& ticket, double actual_ns) {
    ++stats_.presented_frames;
    stats_.last_present_jitter_ms = std::fabs(actual_ns - ticket.target_present_ns) * 1.0e-6;
    if (last_present_ns_.has_value() && actual_ns >= *last_present_ns_) {
        const double sleep_ms =
            std::max(0.0, (ticket.target_present_ns - *last_present_ns_) * 1.0e-6);
        total_sleep_ms_ += sleep_ms;
        ++sleep_samples_;
        stats_.avg_sleep_ms = total_sleep_ms_ / static_cast<double>(sleep_samples_);
    }
    last_present_ns_ = actual_ns;
}

void AsyncFramePacer::worker_loop(std::uint64_t gen) {
    for (;;) {
        PacedFrameTicket next{};
        PresentCallback cb;
        {
            std::unique_lock lock(mutex_);
            cv_.wait(lock, [this, gen] {
                return !running_ || worker_generation_ != gen || !queue_.empty();
            });
            if (!running_ || worker_generation_ != gen) {
                break;
            }
            const double now_ns = monotonic_now_ns();
            const double wait_ns = queue_.front().target_present_ns - now_ns;
            if (wait_ns > 50000.0) {
                const auto wait_dur =
                    std::chrono::nanoseconds(static_cast<std::int64_t>(std::min(wait_ns, 5.0e7)));
                cv_.wait_for(lock, wait_dur,
                             [this, gen] { return !running_ || worker_generation_ != gen; });
                continue;
            }
            next = queue_.front();
            queue_.pop_front();
            cb = present_cb_;
            record_presented_locked(next, monotonic_now_ns());
        }
        if (cb) {
            cb(next);
        }
    }
}

AdaptiveLatencyReducer::AdaptiveLatencyReducer(LowLatencyVendor vendor, double target_fps,
                                               ClockFn clock_ns)
    : vendor_(vendor), target_frame_ms_(1000.0 / sanitize_fps(target_fps)),
      clock_ns_(std::move(clock_ns)) {}

double AdaptiveLatencyReducer::now_ns() const {
    if (clock_ns_) {
        const double t = clock_ns_();
        return std::isfinite(t) ? t : 0.0;
    }
    return monotonic_now_ns();
}

void AdaptiveLatencyReducer::sleep(std::uint64_t frame) {
    const std::scoped_lock lock(mutex_);
    const double budget_ms = std::max(0.0, target_frame_ms_ - ema_sim_ms_);
    const double sleep_ms = std::clamp(budget_ms * 0.5, 0.0, target_frame_ms_ * 0.75);
    last_sleep_ms_ = sleep_ms;
    LatencyFrameRecord rec;
    rec.frame = frame;
    rec.computed_sleep_ms = sleep_ms;
    if (history_.size() >= kMaxLatencyHistory) {
        history_.pop_front();
    }
    history_.push_back(rec);
}

void AdaptiveLatencyReducer::mark(LatencyMarker marker, std::uint64_t frame) {
    const double t_ns = now_ns();
    const std::scoped_lock lock(mutex_);
    LatencyFrameRecord* rec = nullptr;
    for (LatencyFrameRecord& item : std::ranges::reverse_view(history_)) {
        if (item.frame == frame) {
            rec = &item;
            break;
        }
    }
    if (rec == nullptr) {
        if (history_.size() >= kMaxLatencyHistory) {
            history_.pop_front();
        }
        LatencyFrameRecord fresh;
        fresh.frame = frame;
        history_.push_back(fresh);
        rec = &history_.back();
    }
    switch (marker) {
    case LatencyMarker::SimulationStart:
        rec->has_simulation_start = true;
        rec->simulation_start_ns = t_ns;
        break;
    case LatencyMarker::SimulationEnd:
        rec->simulation_end_ns = t_ns;
        if (rec->has_simulation_start && t_ns >= rec->simulation_start_ns) {
            const double raw_sim_ms = (t_ns - rec->simulation_start_ns) * 1.0e-6;
            const double sim_ms = std::clamp(raw_sim_ms, 0.0, target_frame_ms_ * 4.0);
            ema_sim_ms_ = ema_sim_ms_ * 0.8 + sim_ms * 0.2;
        }
        break;
    case LatencyMarker::RenderSubmitStart:
        rec->render_submit_start_ns = t_ns;
        break;
    case LatencyMarker::RenderSubmitEnd:
        rec->render_submit_end_ns = t_ns;
        break;
    case LatencyMarker::PresentStart:
        rec->present_start_ns = t_ns;
        break;
    case LatencyMarker::PresentEnd:
        rec->present_end_ns = t_ns;
        break;
    case LatencyMarker::InputSample:
        rec->input_sample_ns = t_ns;
        break;
    }
}

double AdaptiveLatencyReducer::last_computed_sleep_ms() const {
    const std::scoped_lock lock(mutex_);
    return last_sleep_ms_;
}

std::optional<LatencyFrameRecord> AdaptiveLatencyReducer::last_record() const {
    const std::scoped_lock lock(mutex_);
    if (history_.empty()) {
        return std::nullopt;
    }
    return history_.back();
}

std::size_t AdaptiveLatencyReducer::history_size() const {
    const std::scoped_lock lock(mutex_);
    return history_.size();
}

Result<void> register_low_latency_hooks() {
    struct Entry {
        const char* name;
        LowLatencyVendor vendor;
    };
    constexpr Entry kHooks[] = {
        {"adaptive_pacer", LowLatencyVendor::Software},
        {"reflex_hook", LowLatencyVendor::NvidiaReflex},
        {"antilag2_hook", LowLatencyVendor::AmdAntiLag2},
        {"xell_hook", LowLatencyVendor::IntelXeLL},
    };
    for (const Entry& e : kHooks) {
        if (find_latency_reducer(e.name).has_value()) {
            continue;
        }
        LatencyReducerInfo info;
        info.name = e.name;
        info.supports = [](const RenderDevice&) { return true; };
        const LowLatencyVendor v = e.vendor;
        info.make = [v](const NativeDevice&) {
            return std::make_unique<AdaptiveLatencyReducer>(v, 120.0);
        };
        if (Result<void> r = add_latency_reducer(std::move(info)); !r) {
            return r;
        }
    }
    return {};
}

}
