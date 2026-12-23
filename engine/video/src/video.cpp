#include "slash/video/video.hpp"

#include "demux_internal.hpp"

#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
// clang-format off
#include <windows.h>
#include <process.h>
// clang-format on
#elif !defined(__EMSCRIPTEN__) || defined(__EMSCRIPTEN_PTHREADS__)
#include <pthread.h>
#endif

namespace slash::video {
namespace {

#ifdef SLASH_VIDEO_TEST_HOOKS
std::atomic<std::uint32_t> g_worker_launch_fail_mask{0};
std::atomic<std::uint32_t> g_worker_launch_fail_hits{0};
std::atomic<const detail::WorkerInFlightHook*> g_worker_in_flight_hook{nullptr};
#endif

constexpr std::size_t kNoFrame = std::numeric_limits<std::size_t>::max();
constexpr std::size_t kDecodeRingCapacity = 4;
constexpr std::size_t kMaxPoolWorkers = 2;
constexpr auto kTickWaitBudget = std::chrono::milliseconds(8);

std::atomic<std::uint64_t> g_next_player_generation{1};

#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
constexpr bool kCanUseThreads = false;
#else
constexpr bool kCanUseThreads = true;
#endif

std::string key_of(const world::World& world, entt::entity entity) {
    const std::string_view id = world.id_of(entity);
    return id.empty() ? "#" + std::to_string(entt::to_integral(entity)) : std::string(id);
}

struct Slot {
    std::size_t frame = kNoFrame;
    std::uint64_t seek_gen = 0;
    std::uint64_t file_version = 0;
    YuvFrame yuv;
    std::string error;
};

struct PlayerQueue {
    std::shared_ptr<const VideoFile> file;
    std::uint64_t file_version = 0;
    std::uint64_t seek_gen = 0;
    std::atomic<std::uint64_t> cancel_gen{0};
    std::size_t target_frame = 0;
    std::size_t decode_cursor = 0;
    bool has_cached_frame_target = false;
    bool has_target_time = false;
    double target_seconds = 0.0;
    std::uint64_t resolved_time_gen = 0;
    std::size_t resolved_target_frame = kNoFrame;
    std::uint64_t target_time_error_gen = 0;
    std::string target_time_error;
    bool playing = false;
    bool removed = false;
    bool in_flight = false;
    bool in_flight_resolving_time = false;
    std::uint64_t in_flight_seek_gen = 0;
    std::size_t in_flight_frame = kNoFrame;
    std::size_t error_frame = kNoFrame;
    std::string last_error;
    std::size_t failed_target_frame = kNoFrame;
    std::string failed_target_error;
    std::size_t retry_frame = kNoFrame;
    std::uint8_t retry_count = 0;
    static constexpr std::uint8_t kMaxFrameErrorRetries = 2;
    std::array<Slot, kDecodeRingCapacity> ring{};
    std::size_t head = 0;
    std::size_t count = 0;
    std::atomic<std::uint64_t> ring_bytes{0};
    std::atomic<std::size_t> ring_frames{0};

    void update_metrics_locked() noexcept {
        std::uint64_t bytes = 0;
        for (const Slot& slot : ring) {
            bytes += slot.yuv.bytes();
        }
        ring_bytes.store(bytes, std::memory_order_relaxed);
        ring_frames.store(count, std::memory_order_relaxed);
    }

    void pop_head_locked() noexcept {
        if (count == 0) {
            return;
        }
        ring[head].frame = kNoFrame;
        ring[head].error.clear();
        head = (head + 1) % kDecodeRingCapacity;
        --count;
        update_metrics_locked();
    }

    void clear_ring_locked() noexcept {
        for (Slot& slot : ring) {
            slot.frame = kNoFrame;
            slot.error.clear();
        }
        head = 0;
        count = 0;
        update_metrics_locked();
    }

    [[nodiscard]] bool needs_decode_locked() const noexcept {
        if (removed || !file) {
            return false;
        }
        if (has_target_time) {
            return target_time_error_gen != seek_gen && resolved_time_gen != seek_gen;
        }
        const std::optional<std::size_t> known_total = detail::known_video_frame_count(*file);
        if (known_total.has_value() && *known_total == 0) {
            return false;
        }
        const std::size_t max_ahead = playing ? kDecodeRingCapacity : 1;
        if (count >= max_ahead) {
            return false;
        }
        const std::size_t end = known_total.has_value()
                                    ? std::min(*known_total, target_frame + max_ahead)
                                    : (target_frame + max_ahead);
        return decode_cursor < end && error_frame != decode_cursor;
    }

    bool publish_time_locked(const std::shared_ptr<const VideoFile>& next_file,
                             std::uint64_t next_version, double next_seconds, bool active_play,
                             bool is_seek, bool is_wrap, bool backward_jump) {
        const bool file_changed = next_version != file_version || next_file != file;
        const bool cold_no_frames =
            next_file && next_file->is_streamed() && !detail::has_cached_video_frames(*next_file);
        const bool explicit_discontinuity =
            is_seek || backward_jump || (is_wrap && !cold_no_frames);
        const bool same_time = !file_changed && !explicit_discontinuity &&
                               (has_target_time || resolved_time_gen == seek_gen ||
                                target_time_error_gen == seek_gen) &&
                               std::abs(next_seconds - target_seconds) <= 1e-9;
        const bool forward_advance = !file_changed && !explicit_discontinuity && active_play &&
                                     has_target_time && next_seconds >= target_seconds;
        const bool cold_wrap_keep = !file_changed && !is_seek && !backward_jump && is_wrap &&
                                    active_play && has_target_time && cold_no_frames;
        const bool in_flight_frame_keep = !file_changed && !explicit_discontinuity && in_flight &&
                                          !in_flight_resolving_time &&
                                          in_flight_seek_gen == seek_gen;
        bool wake = false;
        if (forward_advance || cold_wrap_keep) {
            target_seconds = next_seconds;
        } else if (in_flight_frame_keep) {
            has_target_time = true;
            has_cached_frame_target = false;
            target_seconds = next_seconds;
            resolved_time_gen = 0;
            resolved_target_frame = kNoFrame;
            target_time_error_gen = 0;
            target_time_error.clear();
            wake = true;
        } else if (file_changed || !same_time) {
            file = next_file;
            file_version = next_version;
            ++seek_gen;
            cancel_gen.fetch_add(1, std::memory_order_release);
            has_cached_frame_target = false;
            has_target_time = true;
            target_seconds = next_seconds;
            resolved_time_gen = 0;
            resolved_target_frame = kNoFrame;
            target_time_error_gen = 0;
            target_time_error.clear();
            clear_ring_locked();
            error_frame = kNoFrame;
            last_error.clear();
            if (file_changed || explicit_discontinuity) {
                failed_target_frame = kNoFrame;
                failed_target_error.clear();
                retry_frame = kNoFrame;
                retry_count = 0;
            }
            wake = true;
        }
        if (playing != active_play) {
            playing = active_play;
            wake = true;
        }
        return wake;
    }

    bool publish_locked(const std::shared_ptr<const VideoFile>& next_file,
                        std::uint64_t next_version, std::size_t target, bool active_play,
                        bool discontinuity) {
        bool wake = false;
        const bool file_changed = next_version != file_version || next_file != file;
        const bool was_time_job = has_target_time;
        const bool in_flight_time_job =
            in_flight && in_flight_resolving_time && in_flight_seek_gen == seek_gen;
        has_target_time = false;
        has_cached_frame_target = true;
        if (file_changed) {
            file = next_file;
            file_version = next_version;
            ++seek_gen;
            cancel_gen.fetch_add(1, std::memory_order_release);
            target_frame = target;
            decode_cursor = target;
            resolved_time_gen = 0;
            resolved_target_frame = kNoFrame;
            target_time_error_gen = 0;
            target_time_error.clear();
            clear_ring_locked();
            error_frame = kNoFrame;
            last_error.clear();
            failed_target_frame = kNoFrame;
            failed_target_error.clear();
            retry_frame = kNoFrame;
            retry_count = 0;
            wake = true;
        } else if (discontinuity) {
            failed_target_frame = kNoFrame;
            failed_target_error.clear();
            retry_frame = kNoFrame;
            retry_count = 0;
            const bool already_ready_in_ring =
                !in_flight_time_job && !was_time_job && count > 0 && target >= ring[head].frame &&
                target <= ring[(head + count - 1) % kDecodeRingCapacity].frame;
            if (!already_ready_in_ring) {
                ++seek_gen;
                cancel_gen.fetch_add(1, std::memory_order_release);
                target_frame = target;
                decode_cursor = target;
                resolved_time_gen = 0;
                resolved_target_frame = kNoFrame;
                target_time_error_gen = 0;
                target_time_error.clear();
                clear_ring_locked();
                error_frame = kNoFrame;
                last_error.clear();
                wake = true;
            } else {
                while (count > 0 && ring[head].frame < target) {
                    pop_head_locked();
                }
                target_frame = target;
                wake = true;
            }
        } else if (failed_target_frame == target && retry_frame == target &&
                   retry_count >= kMaxFrameErrorRetries) {
            if (in_flight_time_job || (in_flight && in_flight_frame != target)) {
                ++seek_gen;
                cancel_gen.fetch_add(1, std::memory_order_release);
            }
            if (count > 0 && ring[head].frame != target) {
                clear_ring_locked();
            }
            target_frame = target;
            if (decode_cursor <= target) {
                decode_cursor = target + 1;
            }
        } else if (in_flight_time_job) {
            target_frame = target;
            wake = true;
        } else {
            const bool in_ring = count > 0 && target >= ring[head].frame &&
                                 target <= ring[(head + count - 1) % kDecodeRingCapacity].frame;
            const bool in_flight_compatible =
                in_flight && in_flight_seek_gen == seek_gen && in_flight_frame != kNoFrame &&
                (target == in_flight_frame || (active_play && target >= in_flight_frame &&
                                               target < in_flight_frame + kDecodeRingCapacity));
            const bool near_ahead = active_play && !was_time_job && target >= decode_cursor &&
                                    target < decode_cursor + kDecodeRingCapacity;
            const bool target_failed = failed_target_frame == target;
            const bool retry_budget_exhausted =
                target_failed && retry_frame == target && retry_count >= kMaxFrameErrorRetries;
            const bool retry_missing_error = target_failed && !retry_budget_exhausted;
            const bool in_flight_for_target =
                in_flight && in_flight_seek_gen == seek_gen && in_flight_frame == target;
            const bool has_undelivered_error_slot =
                count > 0 && ring[head].frame == target && !ring[head].error.empty();
            if (retry_missing_error && !in_flight_for_target && !has_undelivered_error_slot) {
                if (retry_frame == target) {
                    ++retry_count;
                } else {
                    retry_frame = target;
                    retry_count = 1;
                }
                failed_target_frame = kNoFrame;
                failed_target_error.clear();
                ++seek_gen;
                cancel_gen.fetch_add(1, std::memory_order_release);
                target_frame = target;
                decode_cursor = target;
                resolved_time_gen = 0;
                resolved_target_frame = kNoFrame;
                target_time_error_gen = 0;
                target_time_error.clear();
                clear_ring_locked();
                error_frame = kNoFrame;
                last_error.clear();
                wake = true;
            } else if (in_ring || in_flight_compatible || near_ahead) {
                while (count > 0 && ring[head].frame < target) {
                    pop_head_locked();
                }
                if (target != target_frame || was_time_job) {
                    if (target != target_frame) {
                        failed_target_frame = kNoFrame;
                        failed_target_error.clear();
                        retry_frame = kNoFrame;
                        retry_count = 0;
                    }
                    target_frame = target;
                    wake = true;
                }
            } else if (target != target_frame || was_time_job) {
                if (target != target_frame) {
                    failed_target_frame = kNoFrame;
                    failed_target_error.clear();
                    retry_frame = kNoFrame;
                    retry_count = 0;
                }
                ++seek_gen;
                cancel_gen.fetch_add(1, std::memory_order_release);
                target_frame = target;
                decode_cursor = target;
                resolved_time_gen = 0;
                resolved_target_frame = kNoFrame;
                target_time_error_gen = 0;
                target_time_error.clear();
                clear_ring_locked();
                error_frame = kNoFrame;
                last_error.clear();
                wake = true;
            }
        }
        if (playing != active_play) {
            playing = active_play;
            const bool target_exhausted = failed_target_frame == target && retry_frame == target &&
                                          retry_count >= kMaxFrameErrorRetries;
            if (!active_play) {
                if (target_exhausted) {
                    if (count > 0 && ring[head].frame != target) {
                        clear_ring_locked();
                    }
                    if (in_flight && in_flight_frame != target) {
                        cancel_gen.fetch_add(1, std::memory_order_release);
                    }
                    if (decode_cursor <= target) {
                        decode_cursor = target + 1;
                    }
                } else if (count > 0 && ring[head].frame != target) {
                    ++seek_gen;
                    cancel_gen.fetch_add(1, std::memory_order_release);
                    decode_cursor = target;
                    clear_ring_locked();
                    error_frame = kNoFrame;
                    last_error.clear();
                } else if (count == 0 && decode_cursor != target) {
                    ++seek_gen;
                    cancel_gen.fetch_add(1, std::memory_order_release);
                    decode_cursor = target;
                    error_frame = kNoFrame;
                    last_error.clear();
                } else if (in_flight && in_flight_frame != target) {
                    cancel_gen.fetch_add(1, std::memory_order_release);
                }
            }
            wake = true;
        }
        if (!active_play && count == 0 && decode_cursor < target_frame) {
            decode_cursor = target_frame;
            wake = true;
        }
        return wake;
    }
};

class DecodePool {
public:
    enum class TakeStatus : std::uint8_t { Ready, Pending, Error };

    DecodePool() = default;
    ~DecodePool() { stop_all(); }

    DecodePool(const DecodePool&) = delete;
    DecodePool& operator=(const DecodePool&) = delete;

    std::shared_ptr<PlayerQueue> add_queue() {
        auto q = std::make_shared<PlayerQueue>();
        const std::lock_guard<std::mutex> lock(mutex_);
        queues_.push_back(q);
        return q;
    }

    void remove_queue(const std::shared_ptr<PlayerQueue>& q) {
        if (!q) {
            return;
        }
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            q->removed = true;
            q->cancel_gen.fetch_add(1, std::memory_order_release);
            q->file.reset();
            q->clear_ring_locked();
            std::erase(queues_, q);
        }
        cv_.notify_all();
        done_cv_.notify_all();
    }

    bool publish(const std::shared_ptr<PlayerQueue>& q,
                 const std::shared_ptr<const VideoFile>& file, std::uint64_t file_version,
                 std::size_t target, bool active_play, bool discontinuity) {
        bool wake = false;
        bool ok = true;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_ || q->removed) {
                return false;
            }
            wake = q->publish_locked(file, file_version, target, active_play, discontinuity);
            const std::size_t active_need = count_active_needed_locked();
            const std::size_t total_need = count_needed_locked();
            std::size_t target_workers = workers_.empty() ? std::size_t{0} : std::size_t{1};
            if (active_need > 0) {
                target_workers = std::min(active_need, kMaxPoolWorkers);
            }
            if (total_need > 0 && workers_.size() < target_workers) {
                ok = start_worker_locked() || !workers_.empty();
            } else if (workers_.empty()) {
                ok = false;
            }
        }
        if (wake) {
            cv_.notify_all();
        }
        return ok;
    }

    bool publish_time(const std::shared_ptr<PlayerQueue>& q,
                      const std::shared_ptr<const VideoFile>& file, std::uint64_t file_version,
                      double target_seconds, bool active_play, bool is_seek, bool is_wrap,
                      bool backward_jump) {
        bool wake = false;
        bool ok = true;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_ || q->removed) {
                return false;
            }
            wake = q->publish_time_locked(file, file_version, target_seconds, active_play, is_seek,
                                          is_wrap, backward_jump);
            const std::size_t active_need = count_active_needed_locked();
            const std::size_t total_need = count_needed_locked();
            std::size_t target_workers = workers_.empty() ? std::size_t{0} : std::size_t{1};
            if (active_need > 0) {
                target_workers = std::min(active_need, kMaxPoolWorkers);
            }
            if (total_need > 0 && workers_.size() < target_workers) {
                ok = start_worker_locked() || !workers_.empty();
            } else if (workers_.empty()) {
                ok = false;
            }
        }
        if (wake) {
            cv_.notify_all();
        }
        return ok;
    }

    TakeStatus take_time(const std::shared_ptr<PlayerQueue>& q, std::uint64_t file_version,
                         YuvFrame& out, std::string& error, std::size_t& out_frame, bool allow_wait,
                         std::chrono::steady_clock::time_point deadline) {
        bool freed = false;
        TakeStatus status = TakeStatus::Pending;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            const auto inspect = [&]() -> TakeStatus {
                if (q->target_time_error_gen == q->seek_gen && !q->target_time_error.empty()) {
                    error = q->target_time_error;
                    return TakeStatus::Error;
                }
                if (q->resolved_time_gen == q->seek_gen && q->resolved_target_frame != kNoFrame) {
                    const std::size_t target = q->resolved_target_frame;
                    while (q->count > 0 && (q->ring[q->head].file_version != file_version ||
                                            q->ring[q->head].seek_gen != q->seek_gen ||
                                            q->ring[q->head].frame < target)) {
                        q->pop_head_locked();
                        freed = true;
                    }
                    if (q->count > 0 && q->ring[q->head].frame == target) {
                        Slot& slot = q->ring[q->head];
                        if (!slot.error.empty()) {
                            error = slot.error;
                            q->failed_target_frame = target;
                            q->failed_target_error = slot.error;
                            q->pop_head_locked();
                            freed = true;
                            return TakeStatus::Error;
                        }
                        std::swap(out, slot.yuv);
                        out_frame = target;
                        error.clear();
                        if (q->failed_target_frame == target) {
                            q->failed_target_frame = kNoFrame;
                            q->failed_target_error.clear();
                        }
                        q->pop_head_locked();
                        freed = true;
                        return TakeStatus::Ready;
                    }
                    if (q->failed_target_frame == target && !q->failed_target_error.empty() &&
                        q->retry_frame == target &&
                        q->retry_count >= PlayerQueue::kMaxFrameErrorRetries) {
                        error = q->failed_target_error;
                        return TakeStatus::Error;
                    }
                }
                return TakeStatus::Pending;
            };

            status = inspect();
            if (status == TakeStatus::Pending && allow_wait && !workers_.empty() &&
                std::chrono::steady_clock::now() < deadline) {
                done_cv_.wait_until(lock, deadline, [&] {
                    if (stopping_ || q->removed) {
                        return true;
                    }
                    status = inspect();
                    return status != TakeStatus::Pending;
                });
                if (status == TakeStatus::Pending) {
                    status = inspect();
                }
            }
        }
        if (freed) {
            cv_.notify_all();
        }
        return status;
    }

    TakeStatus take(const std::shared_ptr<PlayerQueue>& q, std::size_t target,
                    std::uint64_t file_version, YuvFrame& out, std::string& error, bool allow_wait,
                    std::chrono::steady_clock::time_point deadline) {
        bool freed = false;
        TakeStatus status = TakeStatus::Pending;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            const auto inspect = [&]() -> TakeStatus {
                while (q->count > 0 && (q->ring[q->head].file_version != file_version ||
                                        q->ring[q->head].seek_gen != q->seek_gen ||
                                        q->ring[q->head].frame < target)) {
                    q->pop_head_locked();
                    freed = true;
                }
                if (q->count > 0 && q->ring[q->head].frame == target) {
                    Slot& slot = q->ring[q->head];
                    if (!slot.error.empty()) {
                        error = slot.error;
                        q->failed_target_frame = target;
                        q->failed_target_error = slot.error;
                        q->pop_head_locked();
                        freed = true;
                        return TakeStatus::Error;
                    }
                    std::swap(out, slot.yuv);
                    error.clear();
                    if (q->failed_target_frame == target) {
                        q->failed_target_frame = kNoFrame;
                        q->failed_target_error.clear();
                    }
                    q->pop_head_locked();
                    freed = true;
                    return TakeStatus::Ready;
                }
                if (q->error_frame == target && !q->last_error.empty()) {
                    error = q->last_error;
                    q->failed_target_frame = target;
                    q->failed_target_error = q->last_error;
                    return TakeStatus::Error;
                }
                if (q->failed_target_frame == target && !q->failed_target_error.empty() &&
                    q->retry_frame == target &&
                    q->retry_count >= PlayerQueue::kMaxFrameErrorRetries) {
                    error = q->failed_target_error;
                    return TakeStatus::Error;
                }
                return TakeStatus::Pending;
            };

            status = inspect();
            if (status == TakeStatus::Pending && allow_wait && !workers_.empty() &&
                std::chrono::steady_clock::now() < deadline) {
                done_cv_.wait_until(lock, deadline, [&] {
                    if (stopping_ || q->removed) {
                        return true;
                    }
                    status = inspect();
                    return status != TakeStatus::Pending;
                });
                if (status == TakeStatus::Pending) {
                    status = inspect();
                }
            }
        }
        if (freed) {
            cv_.notify_all();
        }
        return status;
    }

    void stop_all() {
        std::vector<WorkerHandle> to_join;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
            for (const auto& q : queues_) {
                q->removed = true;
                q->cancel_gen.fetch_add(1, std::memory_order_release);
                q->file.reset();
                q->clear_ring_locked();
            }
            queues_.clear();
            to_join = std::move(workers_);
            workers_.clear();
        }
        cv_.notify_all();
        done_cv_.notify_all();
        for (WorkerHandle& worker : to_join) {
            worker.join();
        }
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            worker_scratch_bytes_.clear();
            scratch_bytes_.store(0, std::memory_order_relaxed);
            worker_count_.store(0, std::memory_order_relaxed);
        }
    }

    [[nodiscard]] std::uint64_t scratch_bytes() const noexcept {
        return scratch_bytes_.load(std::memory_order_relaxed);
    }

    [[nodiscard]] std::size_t worker_count() const noexcept {
        return worker_count_.load(std::memory_order_relaxed);
    }

private:
    struct WorkerCtx {
        DecodePool* pool = nullptr;
        std::size_t index = 0;
    };

    struct WorkerHandle {
#if defined(_WIN32)
        HANDLE handle = nullptr;
        void join() noexcept {
            if (handle != nullptr) {
                WaitForSingleObject(handle, INFINITE);
                CloseHandle(handle);
                handle = nullptr;
            }
        }
#elif !defined(__EMSCRIPTEN__) || defined(__EMSCRIPTEN_PTHREADS__)
        pthread_t handle{};
        bool active = false;
        void join() noexcept {
            if (active) {
                pthread_join(handle, nullptr);
                active = false;
            }
        }
#else
        std::thread thread;
        void join() noexcept {
            if (thread.joinable()) {
                thread.join();
            }
        }
#endif
    };

#if defined(_WIN32)
    static unsigned __stdcall worker_entry(void* raw) {
        std::unique_ptr<WorkerCtx> ctx(static_cast<WorkerCtx*>(raw));
        ctx->pool->worker_loop(ctx->index);
        return 0;
    }
#elif !defined(__EMSCRIPTEN__) || defined(__EMSCRIPTEN_PTHREADS__)
    static void* worker_entry(void* raw) {
        std::unique_ptr<WorkerCtx> ctx(static_cast<WorkerCtx*>(raw));
        ctx->pool->worker_loop(ctx->index);
        return nullptr;
    }
#endif

    [[nodiscard]] std::size_t count_needed_locked() const noexcept {
        std::size_t needed = 0;
        for (const auto& q : queues_) {
            if (q->in_flight || q->needs_decode_locked()) {
                ++needed;
            }
        }
        return needed;
    }

    [[nodiscard]] std::size_t count_active_needed_locked() const noexcept {
        std::size_t needed = 0;
        for (const auto& q : queues_) {
            if (q->playing && (q->in_flight || q->needs_decode_locked())) {
                ++needed;
            }
        }
        return needed;
    }

    bool start_worker_locked() {
        const std::size_t index = workers_.size();
#ifdef SLASH_VIDEO_TEST_HOOKS
        const std::uint32_t mask = g_worker_launch_fail_mask.load(std::memory_order_relaxed);
        const std::uint32_t bit = std::uint32_t{1} << std::min<std::size_t>(index, 30);
        if ((mask & bit) != 0U) {
            g_worker_launch_fail_hits.fetch_or(bit, std::memory_order_release);
            return false;
        }
#endif
        worker_scratch_bytes_.push_back(0);
#if defined(_WIN32)
        auto ctx = std::make_unique<WorkerCtx>(WorkerCtx{.pool = this, .index = index});
        const uintptr_t raw = _beginthreadex(nullptr, 0, &worker_entry, ctx.get(), 0, nullptr);
        if (raw == 0U) {
            worker_scratch_bytes_.pop_back();
            return false;
        }
        WorkerCtx* const owned = ctx.release();
        static_cast<void>(owned);
        WorkerHandle handle;
        handle.handle = reinterpret_cast<HANDLE>(raw);
        workers_.push_back(handle);
        worker_count_.store(workers_.size(), std::memory_order_relaxed);
        return true;
#elif !defined(__EMSCRIPTEN__) || defined(__EMSCRIPTEN_PTHREADS__)
        auto ctx = std::make_unique<WorkerCtx>(WorkerCtx{.pool = this, .index = index});
        WorkerHandle handle;
        if (pthread_create(&handle.handle, nullptr, &worker_entry, ctx.get()) != 0) {
            worker_scratch_bytes_.pop_back();
            return false;
        }
        WorkerCtx* const owned = ctx.release();
        static_cast<void>(owned);
        handle.active = true;
        workers_.push_back(handle);
        worker_count_.store(workers_.size(), std::memory_order_relaxed);
        return true;
#else
        WorkerHandle handle;
        handle.thread = std::thread([this, index] { worker_loop(index); });
        workers_.push_back(std::move(handle));
        worker_count_.store(workers_.size(), std::memory_order_relaxed);
        return true;
#endif
    }

    void update_scratch_locked(std::size_t index, std::uint64_t bytes) noexcept {
        if (index < worker_scratch_bytes_.size()) {
            worker_scratch_bytes_[index] = bytes;
        }
        std::uint64_t total = 0;
        for (const std::uint64_t entry : worker_scratch_bytes_) {
            total += entry;
        }
        scratch_bytes_.store(total, std::memory_order_relaxed);
    }

    std::shared_ptr<PlayerQueue> pick_next_locked() noexcept {
        if (queues_.empty()) {
            return {};
        }
        const std::size_t n = queues_.size();
        for (std::size_t offset = 0; offset < n; ++offset) {
            const std::size_t idx = (rr_cursor_ + offset) % n;
            const auto& q = queues_[idx];
            if (!q->in_flight && q->needs_decode_locked()) {
                rr_cursor_ = (idx + 1) % n;
                return q;
            }
        }
        return {};
    }

    void worker_loop(std::size_t worker_index) {
        Decoder decoder(0);
        YuvFrame scratch;
        for (;;) {
            std::shared_ptr<PlayerQueue> q;
            std::shared_ptr<const VideoFile> file;
            std::uint64_t file_version = 0;
            std::uint64_t seek_gen = 0;
            std::uint64_t cancel_expected = 0;
            std::size_t frame = kNoFrame;
            bool resolve_time = false;
            double resolve_seconds = 0.0;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [&] {
                    if (stopping_) {
                        return true;
                    }
                    q = pick_next_locked();
                    return q != nullptr;
                });
                if (stopping_) {
                    return;
                }
                q->in_flight = true;
                resolve_time = q->has_target_time;
                resolve_seconds = q->target_seconds;
                q->in_flight_resolving_time = resolve_time;
                q->in_flight_seek_gen = q->seek_gen;
                q->in_flight_frame = resolve_time ? kNoFrame : q->decode_cursor;
                file = q->file;
                file_version = q->file_version;
                seek_gen = q->seek_gen;
                cancel_expected = q->cancel_gen.load(std::memory_order_acquire);
                frame = q->decode_cursor;
            }

            std::string error;
#ifdef SLASH_VIDEO_TEST_HOOKS
            if (const detail::WorkerInFlightHook* hook =
                    g_worker_in_flight_hook.load(std::memory_order_acquire);
                hook != nullptr && hook->fn != nullptr) {
                hook->fn(hook->ctx);
            }
#endif
            const DecodeCancel cancel{.generation = &q->cancel_gen, .expected = cancel_expected};
            bool cancelled = false;
            bool resolve_failed = false;
            bool skip_decode = false;
            if (resolve_time) {
                auto idx_res = detail::resolve_video_frame_at(*file, resolve_seconds, cancel);
                if (!idx_res) {
                    if (cancel.cancelled() || idx_res.error().code == ErrorCode::Conflict) {
                        cancelled = true;
                    } else {
                        error = idx_res.error().message;
                        resolve_failed = true;
                    }
                } else {
                    frame = idx_res.value();
                }
            }
            if (!cancelled && error.empty() && resolve_time) {
                bool check_latest = false;
                double latest_seconds = resolve_seconds;
                {
                    const std::lock_guard<std::mutex> lock(mutex_);
                    if (!stopping_ && !q->removed && q->seek_gen == seek_gen &&
                        q->file_version == file_version && q->file == file &&
                        q->cancel_gen.load(std::memory_order_acquire) == cancel_expected &&
                        q->has_target_time) {
                        latest_seconds = q->target_seconds;
                        check_latest = std::abs(latest_seconds - resolve_seconds) > 1e-9;
                    }
                }
                if (check_latest) {
                    if (auto cached = file->try_frame_at_cached(latest_seconds);
                        cached.has_value()) {
                        frame = *cached;
                    } else if (latest_seconds < resolve_seconds) {
                        auto idx_res =
                            detail::resolve_video_frame_at(*file, latest_seconds, cancel);
                        if (!idx_res) {
                            if (cancel.cancelled() || idx_res.error().code == ErrorCode::Conflict) {
                                cancelled = true;
                            } else {
                                error = idx_res.error().message;
                                resolve_failed = true;
                            }
                        } else {
                            frame = idx_res.value();
                        }
                    }
                }
            }
            if (!cancelled && error.empty() && resolve_time) {
                const std::lock_guard<std::mutex> lock(mutex_);
                if (stopping_ || q->removed || q->seek_gen != seek_gen ||
                    q->file_version != file_version || q->file != file ||
                    q->cancel_gen.load(std::memory_order_acquire) != cancel_expected) {
                    cancelled = true;
                } else {
                    if (q->has_cached_frame_target) {
                        frame = q->target_frame;
                    }
                    const bool frame_exhausted =
                        q->failed_target_frame == frame && q->retry_frame == frame &&
                        q->retry_count >= PlayerQueue::kMaxFrameErrorRetries;
                    if (frame_exhausted) {
                        q->in_flight_resolving_time = false;
                        q->has_target_time = false;
                        q->resolved_time_gen = seek_gen;
                        q->resolved_target_frame = frame;
                        if (!q->has_cached_frame_target) {
                            q->target_frame = frame;
                        }
                        skip_decode = true;
                        q->in_flight_frame = kNoFrame;
                        if (q->decode_cursor <= frame) {
                            q->decode_cursor = frame + 1;
                        }
                    } else {
                        while (q->count > 0 && (q->ring[q->head].file_version != file_version ||
                                                q->ring[q->head].seek_gen != seek_gen ||
                                                q->ring[q->head].frame < frame)) {
                            q->pop_head_locked();
                        }
                        const bool in_ring = q->count > 0 && q->ring[q->head].frame == frame &&
                                             q->ring[q->head].file_version == file_version &&
                                             q->ring[q->head].seek_gen == seek_gen &&
                                             q->ring[q->head].error.empty();
                        if (!in_ring) {
                            if (q->failed_target_frame == frame) {
                                if (q->retry_frame == frame) {
                                    ++q->retry_count;
                                } else {
                                    q->retry_frame = frame;
                                    q->retry_count = 1;
                                }
                                q->failed_target_frame = kNoFrame;
                                q->failed_target_error.clear();
                            } else if (frame != q->retry_frame) {
                                q->failed_target_frame = kNoFrame;
                                q->failed_target_error.clear();
                                q->retry_frame = kNoFrame;
                                q->retry_count = 0;
                            }
                            if (q->count > 0 && q->ring[q->head].frame == frame &&
                                !q->ring[q->head].error.empty()) {
                                q->pop_head_locked();
                            }
                        }
                        q->in_flight_resolving_time = false;
                        q->has_target_time = false;
                        q->resolved_time_gen = seek_gen;
                        q->resolved_target_frame = frame;
                        if (!q->has_cached_frame_target) {
                            q->target_frame = frame;
                        }
                        if (in_ring) {
                            skip_decode = true;
                            q->in_flight_frame = kNoFrame;
                        } else {
                            if (q->count > 0 && q->ring[q->head].frame > frame) {
                                q->clear_ring_locked();
                            }
                            q->in_flight_frame = frame;
                            q->decode_cursor = frame;
                        }
                    }
                }
            }
            if (!cancelled && error.empty() && !skip_decode) {
                if (auto decoded = decoder.decode_yuv(*file, frame, scratch, cancel); !decoded) {
                    if (cancel.cancelled() || decoded.error().code == ErrorCode::Conflict) {
                        cancelled = true;
                    } else {
                        error = decoded.error().message;
                    }
                }
            }

            {
                const std::lock_guard<std::mutex> lock(mutex_);
                q->in_flight = false;
                q->in_flight_resolving_time = false;
                q->in_flight_seek_gen = 0;
                q->in_flight_frame = kNoFrame;
                if (!stopping_ && !cancelled && !q->removed && q->seek_gen == seek_gen &&
                    q->file_version == file_version && q->file == file &&
                    q->cancel_gen.load(std::memory_order_acquire) == cancel_expected) {
                    if (resolve_failed) {
                        q->has_target_time = false;
                        q->target_time_error_gen = seek_gen;
                        q->target_time_error = std::move(error);
                    } else if (!skip_decode) {
                        if (!error.empty()) {
                            q->error_frame = frame;
                            q->last_error = error;
                            if (frame == q->target_frame || (q->resolved_time_gen == seek_gen &&
                                                             q->resolved_target_frame == frame)) {
                                q->failed_target_frame = frame;
                                q->failed_target_error = error;
                            }
                        }
                        if (q->count < kDecodeRingCapacity) {
                            const std::size_t tail = (q->head + q->count) % kDecodeRingCapacity;
                            Slot& slot = q->ring[tail];
                            slot.frame = frame;
                            slot.seek_gen = seek_gen;
                            slot.file_version = file_version;
                            slot.error = std::move(error);
                            if (slot.error.empty()) {
                                std::swap(slot.yuv, scratch);
                                if (q->failed_target_frame == frame) {
                                    q->failed_target_frame = kNoFrame;
                                    q->failed_target_error.clear();
                                }
                                if (q->retry_frame == frame) {
                                    q->retry_frame = kNoFrame;
                                    q->retry_count = 0;
                                }
                            }
                            ++q->count;
                            q->decode_cursor = frame + 1;
                            q->update_metrics_locked();
                        }
                    }
                }
                update_scratch_locked(worker_index, scratch.bytes() + decoder.buffer_bytes());
            }
            done_cv_.notify_all();
            cv_.notify_all();
        }
    }

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::condition_variable done_cv_;
    bool stopping_ = false;
    std::vector<std::shared_ptr<PlayerQueue>> queues_;
    std::size_t rr_cursor_ = 0;
    std::vector<WorkerHandle> workers_;
    std::vector<std::uint64_t> worker_scratch_bytes_;
    std::atomic<std::uint64_t> scratch_bytes_{0};
    std::atomic<std::size_t> worker_count_{0};
};

struct Player {
    std::string stream;
    asset::Handle<VideoFile> handle;
    std::shared_ptr<const VideoFile> file;
    std::uint64_t file_version = 0;
    Decoder decoder;
    std::shared_ptr<PlayerQueue> queue;
    YuvFrame yuv;
    mutable render::Image image;
    mutable std::uint64_t image_version = 0;
    std::size_t frame = kNoFrame;
    std::uint64_t generation = g_next_player_generation.fetch_add(1, std::memory_order_relaxed);
    std::uint64_t version = 0;
    std::uint64_t seek_serial = 0;
    double last_written_position = 0.0;
    bool have_position = false;
    std::string error;
    bool seen = false;
    bool was_playing = false;
    bool fresh = false;
};

struct AudioClockSlot {
    AudioClockFn fn;
};

struct VideoSystem {
    asset::Assets* assets = nullptr;
    bool real_time = false;
    AudioClockFn audio_clock;
    std::unique_ptr<DecodePool> pool;
    std::map<std::string, Player, std::less<>> players;

    ~VideoSystem() { stop_all_workers(); }

    static void clear_displayed_frame(Player& player) noexcept {
        player.frame = kNoFrame;
        player.yuv.clear();
        player.image.pixels.clear();
        player.image_version = 0;
    }

    void stop_all_workers() {
        for (auto& [key, player] : players) {
            if (pool && player.queue) {
                pool->remove_queue(player.queue);
            }
            player.queue.reset();
        }
        pool.reset();
    }

    void detach_queue(Player& player) const {
        if (pool && player.queue) {
            pool->remove_queue(player.queue);
        }
        player.queue.reset();
    }

    void reset() {
        stop_all_workers();
        players.clear();
    }

    void open(Player& player, const std::string& stream) const {
        player.stream = stream;
        player.handle = {};
        player.file.reset();
        player.file_version = 0;
        player.frame = kNoFrame;
        detach_queue(player);
        player.error.clear();
        ++player.seek_serial;
        if (stream.empty()) {
            return;
        }
        auto loaded = assets->load<VideoFile>(stream);
        if (!loaded) {
            player.error = loaded.error().message;
            return;
        }
        player.handle = std::move(loaded).value();
    }

    void run(world::World& world, double tick_seconds) {
        auto& ecs = world.ecs();
        std::set<std::string, std::less<>> seen;
        std::vector<std::string> finished;
        const bool use_workers = real_time && kCanUseThreads;
        const auto wait_deadline = std::chrono::steady_clock::now() + kTickWaitBudget;
        for (const entt::entity entity : ecs.view<world::Video>()) {
            auto& component = ecs.get<world::Video>(entity);
            const std::string key = key_of(world, entity);
            Player& player = players[key];
            seen.insert(key);
            if (!player.seen || player.stream != component.stream) {
                open(player, component.stream);
            }
            if (player.handle && player.handle.version() != player.file_version) {
                player.file = player.handle.share();
                player.file_version = player.handle.version();
                player.frame = kNoFrame;
                player.error.clear();
                ++player.seek_serial;
            }
            bool user_seeked = false;
            if (!player.seen) {
                player.seen = true;
                if (component.autoplay) {
                    component.playing = true;
                    component.stream_position = 0.0;
                    user_seeked = true;
                }
            } else if (player.have_position &&
                       std::abs(component.stream_position - player.last_written_position) > 1e-6) {
                user_seeked = true;
                ++player.seek_serial;
            }
            if (component.playing && !player.was_playing) {
                player.fresh = true;
            }
            std::optional<double> known_length;
            bool is_wrap = false;
            if (component.playing && !component.paused && player.file) {
                bool slaved = false;
                bool live_clock = false;
                bool hold_position = false;
                if (audio_clock) {
                    const AudioClockQuery query{
                        .entity = key,
                        .stream = player.stream,
                        .source_id = player.file->identity,
                        .version = player.file_version,
                        .audio_track = component.audio_track,
                        .seek_serial = player.seek_serial,
                        .seek_pending = user_seeked,
                    };
                    const AudioClock clock = audio_clock(query);
                    live_clock = clock.live;
                    hold_position = clock.hold;
                    if (!user_seeked && clock.active && !clock.paused) {
                        component.stream_position = std::max(clock.position, 0.0);
                        player.fresh = false;
                        slaved = true;
                    }
                }
                if (!slaved) {
                    if (!(user_seeked && live_clock) && !hold_position && !player.fresh) {
                        component.stream_position += tick_seconds * component.speed_scale;
                    }
                    player.fresh = false;
                }
                known_length = detail::known_video_length(*player.file);
                if (known_length.has_value() && component.stream_position >= *known_length) {
                    if (component.loop) {
                        component.stream_position = 0.0;
                        player.fresh = true;
                        ++player.seek_serial;
                        is_wrap = true;
                    } else {
                        component.playing = false;
                        component.stream_position = *known_length;
                        finished.push_back(key);
                    }
                }
            }
            if (player.file) {
                const bool had_position = player.have_position;
                const double prev_position = player.last_written_position;
                const double target_pos = std::max(component.stream_position, 0.0);
                std::optional<std::size_t> cached_index;
                if (use_workers) {
                    cached_index = player.file->try_frame_at_cached(target_pos);
                } else {
                    cached_index = player.file->frame_at(target_pos);
                }
                if (!known_length.has_value() && component.playing && !component.paused) {
                    const std::optional<double> discovered =
                        detail::known_video_length(*player.file);
                    if (discovered.has_value() && component.stream_position >= *discovered) {
                        if (component.loop) {
                            component.stream_position = 0.0;
                            player.fresh = true;
                            ++player.seek_serial;
                            is_wrap = true;
                            cached_index =
                                use_workers
                                    ? player.file->try_frame_at_cached(0.0)
                                    : std::optional<std::size_t>(player.file->frame_at(0.0));
                        } else {
                            component.playing = false;
                            component.stream_position = *discovered;
                            finished.push_back(key);
                        }
                    }
                }
                const double resolved_pos = std::max(component.stream_position, 0.0);
                const bool active_play = component.playing && !component.paused;
                const bool has_cached_frames =
                    !player.file->is_streamed() || detail::has_cached_video_frames(*player.file);
                const bool backward_clock_jump =
                    active_play && !is_wrap && had_position && resolved_pos + 1e-9 < prev_position;
                const bool discontinuity =
                    user_seeked || (is_wrap && has_cached_frames) || backward_clock_jump;
                player.last_written_position = component.stream_position;
                player.have_position = true;
                player.was_playing = component.playing;
                const bool has_workers = pool && pool->worker_count() > 0;
                const bool use_pool = use_workers && (active_play || has_workers);
                if (use_pool) {
                    if (!pool) {
                        pool = std::make_unique<DecodePool>();
                    }
                    if (!player.queue) {
                        player.queue = pool->add_queue();
                    }
                    if (cached_index.has_value()) {
                        const std::size_t index = *cached_index;
                        const bool pool_ok =
                            pool->publish(player.queue, player.file, player.file_version, index,
                                          active_play, discontinuity);
                        if (pool_ok) {
                            if (index != player.frame) {
                                const bool cold_start = player.frame == kNoFrame;
                                std::string error;
                                const DecodePool::TakeStatus status =
                                    pool->take(player.queue, index, player.file_version, player.yuv,
                                               error, cold_start, wait_deadline);
                                if (status == DecodePool::TakeStatus::Ready) {
                                    player.frame = index;
                                    ++player.version;
                                    player.error.clear();
                                } else {
                                    if (status == DecodePool::TakeStatus::Error) {
                                        player.error = std::move(error);
                                    }
                                    if (user_seeked) {
                                        clear_displayed_frame(player);
                                    }
                                }
                            }
                        } else {
                            detach_queue(player);
                            if (index != player.frame) {
                                if (auto decoded =
                                        player.decoder.decode_yuv(*player.file, index, player.yuv);
                                    !decoded) {
                                    player.error = decoded.error().message;
                                    if (user_seeked) {
                                        clear_displayed_frame(player);
                                    }
                                } else {
                                    player.frame = index;
                                    ++player.version;
                                    player.error.clear();
                                }
                            }
                        }
                    } else {
                        const bool pool_ok = pool->publish_time(
                            player.queue, player.file, player.file_version, resolved_pos,
                            active_play, user_seeked, is_wrap, backward_clock_jump);
                        if (pool_ok) {
                            const bool cold_start = player.frame == kNoFrame;
                            std::string error;
                            std::size_t out_frame = kNoFrame;
                            const DecodePool::TakeStatus status =
                                pool->take_time(player.queue, player.file_version, player.yuv,
                                                error, out_frame, cold_start, wait_deadline);
                            if (status == DecodePool::TakeStatus::Ready) {
                                player.frame = out_frame;
                                ++player.version;
                                player.error.clear();
                            } else {
                                if (status == DecodePool::TakeStatus::Error) {
                                    player.error = std::move(error);
                                }
                                if (user_seeked) {
                                    clear_displayed_frame(player);
                                }
                            }
                        } else {
                            detach_queue(player);
                            const std::size_t index = player.file->frame_at(resolved_pos);
                            if (index != player.frame) {
                                if (auto decoded =
                                        player.decoder.decode_yuv(*player.file, index, player.yuv);
                                    !decoded) {
                                    player.error = decoded.error().message;
                                    if (user_seeked) {
                                        clear_displayed_frame(player);
                                    }
                                } else {
                                    player.frame = index;
                                    ++player.version;
                                    player.error.clear();
                                }
                            }
                        }
                    }
                } else {
                    detach_queue(player);
                    const std::size_t index =
                        cached_index.has_value()
                            ? *cached_index
                            : player.file->frame_at(std::max(component.stream_position, 0.0));
                    if (index != player.frame) {
                        if (auto decoded =
                                player.decoder.decode_yuv(*player.file, index, player.yuv);
                            !decoded) {
                            player.error = decoded.error().message;
                            if (user_seeked) {
                                clear_displayed_frame(player);
                            }
                        } else {
                            player.frame = index;
                            ++player.version;
                            player.error.clear();
                        }
                    }
                }
            } else {
                player.last_written_position = component.stream_position;
                player.have_position = true;
                player.was_playing = component.playing;
                detach_queue(player);
            }
        }
        std::erase_if(players, [&](auto& entry) {
            if (!seen.contains(entry.first)) {
                detach_queue(entry.second);
                return true;
            }
            return false;
        });
        for (const std::string& id : finished) {
            world.emit("finished", id, {});
        }
    }

    [[nodiscard]] world::MemoryPart memory() const {
        world::MemoryPart part{"video", 0, {}, {}};
        std::uint64_t decoded = 0;
        std::uint64_t queued = 0;
        std::uint64_t retained_bytes = 0;
        std::set<const void*> counted_indices;
        for (const auto& [key, player] : players) {
            part.bytes += world::kMapNodeBytes<decltype(players)> + json::heap_bytes(key) +
                          json::heap_bytes(player.stream) + player.yuv.bytes() +
                          player.image.pixels.capacity() + player.decoder.buffer_bytes();
            if (player.file && player.file->stream_index &&
                counted_indices.insert(player.file->stream_index.get()).second) {
                const std::uint64_t ibytes = player.file->index_bytes();
                part.bytes += ibytes;
                retained_bytes += ibytes;
            }
            if (player.queue) {
                const std::uint64_t qbytes =
                    player.queue->ring_bytes.load(std::memory_order_relaxed);
                part.bytes += qbytes;
                retained_bytes += qbytes;
                queued += player.queue->ring_frames.load(std::memory_order_relaxed);
            }
            decoded += player.frame != kNoFrame ? 1 : 0;
        }
        std::size_t workers = 0;
        if (pool) {
            const std::uint64_t sbytes = pool->scratch_bytes();
            part.bytes += sbytes;
            retained_bytes += sbytes;
            workers = pool->worker_count();
        }
        part.counts = {{"players", players.size()},
                       {"decoded", decoded},
                       {"queued", queued},
                       {"workers", workers},
                       {"retained_bytes", retained_bytes}};
        return part;
    }
};

VideoSystem* mutable_system_of(world::World& world) {
    auto* system = world.ecs().ctx().find<std::shared_ptr<VideoSystem>>();
    return system != nullptr ? system->get() : nullptr;
}

const VideoSystem* system_of(const world::World& world) {
    const auto* system = world.ecs().ctx().find<std::shared_ptr<VideoSystem>>();
    return system != nullptr ? system->get() : nullptr;
}

}

void add_asset_types(asset::Assets& assets) {
    auto video_bytes = [](const VideoFile& video) {
        std::size_t bytes =
            sizeof(VideoFile) + video.data.capacity() +
            (video.frames.capacity() * sizeof(VideoFile::Frame)) + video.config.capacity() +
            (video.cues.capacity() * sizeof(VideoFile::CuePoint)) + video.opener_bytes;
        for (const AudioTrack& track : video.audio) {
            bytes += track.codec_id.capacity() + track.name.capacity() + track.language.capacity() +
                     track.codec_private.capacity() +
                     (track.packets.capacity() * sizeof(AudioTrack::Packet));
        }
        return bytes;
    };
    assets.add_stream_type<VideoFile>(
        "video", {".ivf", ".webm", ".mkv"},
        [](std::string_view text, std::string_view path) {
            const std::span<const std::uint8_t> bytes{
                reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
            return path.ends_with(".ivf") ? read_ivf(bytes) : read_matroska(bytes);
        },
        [](std::string_view path, const asset::StreamOpener& open) -> Result<VideoFile> {
            auto stream = open(path);
            if (!stream) {
                return stream.error();
            }
            auto probed = probe_stream(std::move(stream).value(), path);
            if (!probed) {
                return probed.error();
            }
            std::string path_copy(path);
            probed.value().opener_bytes = path_copy.capacity() + sizeof(std::string);
            probed.value().open_stream = [open, file_copy = std::move(path_copy)]() {
                return open(file_copy);
            };
            return std::move(probed).value();
        },
        std::move(video_bytes), [](const VideoFile& video) { return video.is_streamed(); });
}

void install(world::World& world, asset::Assets& assets) {
    add_asset_types(assets);
    if (world.ecs().ctx().contains<std::shared_ptr<VideoSystem>>()) {
        return;
    }
    auto system = std::make_shared<VideoSystem>();
    system->assets = &assets;
    if (const auto* slot = world.ecs().ctx().find<AudioClockSlot>(); slot != nullptr) {
        system->audio_clock = slot->fn;
    }
    world.ecs().ctx().emplace<std::shared_ptr<VideoSystem>>(system);
    world.add_reset([system](world::World& /*world*/) { system->reset(); });
    world.add_memory_source("video",
                            [system](const world::World& /*world*/) { return system->memory(); });
    world.add_system(
        "video", [system](world::World& w, double tick_seconds) { system->run(w, tick_seconds); },
        {.doc = "Plays each Video and decodes the frame it shows.", .priority = 1140});
}

void set_real_time(world::World& world, bool enabled) {
    VideoSystem* system = mutable_system_of(world);
    if (system == nullptr) {
        return;
    }
    const bool effective = enabled && kCanUseThreads;
    if (system->real_time == effective) {
        if (!effective) {
            system->stop_all_workers();
        }
        return;
    }
    system->real_time = effective;
    if (!effective) {
        system->stop_all_workers();
    }
}

bool real_time(const world::World& world) {
    const VideoSystem* system = system_of(world);
    return system != nullptr && system->real_time;
}

void set_audio_clock(world::World& world, AudioClockFn fn) {
    if (fn) {
        if (auto* slot = world.ecs().ctx().find<AudioClockSlot>(); slot != nullptr) {
            slot->fn = fn;
        } else {
            world.ecs().ctx().emplace<AudioClockSlot>(AudioClockSlot{fn});
        }
    } else {
        world.ecs().ctx().erase<AudioClockSlot>();
    }
    if (VideoSystem* system = mutable_system_of(world); system != nullptr) {
        system->audio_clock = std::move(fn);
    }
}

Shown shown(const world::World& world, std::string_view entity, bool materialize_image) {
    const VideoSystem* system = system_of(world);
    if (system == nullptr) {
        return {};
    }
    const auto found = system->players.find(entity);
    if (found == system->players.end()) {
        const entt::entity id = world.find(entity);
        Shown none;
        none.player = world.valid(id) && world.ecs().all_of<world::Video>(id);
        return none;
    }
    const Player& player = found->second;
    const bool has_frame = player.frame != kNoFrame && !player.yuv.empty();
    const render::Image* image = nullptr;
    if (has_frame) {
        if (materialize_image && player.image_version != player.version) {
            to_rgba(player.yuv.picture(), player.image);
            player.image_version = player.version;
        }
        if (player.image_version == player.version) {
            image = &player.image;
        }
    }
    return {.image = image,
            .yuv = has_frame ? &player.yuv : nullptr,
            .generation = player.generation,
            .version = player.version,
            .frame = has_frame ? player.frame : 0,
            .error = player.error,
            .player = true};
}

double stream_length(const world::World& world, std::string_view entity) {
    const VideoSystem* system = system_of(world);
    if (system == nullptr) {
        return 0.0;
    }
    const auto found = system->players.find(entity);
    return found != system->players.end() && found->second.file ? found->second.file->length()
                                                                : 0.0;
}

Playing playing(const world::World& world, std::string_view entity) {
    const VideoSystem* system = system_of(world);
    if (system == nullptr) {
        return {};
    }
    const auto found = system->players.find(entity);
    if (found == system->players.end()) {
        return {};
    }
    return {.file = found->second.file,
            .version = found->second.file_version,
            .seek_serial = found->second.seek_serial};
}

#ifdef SLASH_VIDEO_TEST_HOOKS
namespace detail {
void set_worker_launch_fail_mask_for_testing(std::uint32_t mask) noexcept {
    g_worker_launch_fail_hits.store(0U, std::memory_order_release);
    g_worker_launch_fail_mask.store(mask, std::memory_order_relaxed);
}

std::uint32_t worker_launch_fail_hits_for_testing() noexcept {
    return g_worker_launch_fail_hits.load(std::memory_order_acquire);
}

void set_worker_in_flight_hook_for_testing(const WorkerInFlightHook* hook) noexcept {
    g_worker_in_flight_hook.store(hook, std::memory_order_release);
}
}
#endif

}
