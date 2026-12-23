#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace slash::audio {

struct Frame;
enum class SpeakerMode : std::uint8_t;
class Server;
class SdlOutput;

namespace detail {

[[nodiscard]] constexpr std::optional<std::size_t>
try_next_power_of_two(std::size_t value,
                      std::size_t max_value = std::numeric_limits<std::size_t>::max()) noexcept {
    if (value == 0) {
        return std::size_t{0};
    }
    if (value > max_value) {
        return std::nullopt;
    }
    std::size_t power = 1;
    while (power < value) {
        if (power > (std::numeric_limits<std::size_t>::max() >> 1U)) {
            return std::nullopt;
        }
        const std::size_t next = power << 1U;
        if (next > max_value) {
            return std::nullopt;
        }
        power = next;
    }
    return power;
}

[[nodiscard]] constexpr std::size_t next_power_of_two(std::size_t value) noexcept {
    return try_next_power_of_two(value).value_or(0);
}

}

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)
#endif

template <typename T>
class SpscRing {
public:
    explicit SpscRing(std::size_t min_capacity)
        : capacity_(checked_capacity(min_capacity)), mask_(capacity_ > 0 ? capacity_ - 1 : 0),
          buffer_(capacity_) {
        static_assert(!std::is_same_v<std::remove_cv_t<T>, bool>);
        static_assert(std::is_default_constructible_v<T>);
        static_assert(std::is_trivially_copyable_v<T>);
        static_assert(std::is_trivially_copy_assignable_v<T>);
        static_assert(std::atomic<bool>::is_always_lock_free);
        static_assert(std::atomic<int>::is_always_lock_free);
        static_assert(std::atomic<std::uint32_t>::is_always_lock_free);
        static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
        static_assert(std::atomic<std::size_t>::is_always_lock_free);
        static_assert(std::atomic<double>::is_always_lock_free);
    }

    static constexpr std::size_t max_capacity() noexcept {
        const std::size_t limit =
            (std::size_t{1} << (std::numeric_limits<std::size_t>::digits - 1));
        const std::size_t vec_max = std::vector<T>().max_size();
        return std::min(limit, vec_max);
    }

    ~SpscRing() = default;
    SpscRing(const SpscRing&) = delete;
    SpscRing& operator=(const SpscRing&) = delete;
    SpscRing(SpscRing&&) = delete;
    SpscRing& operator=(SpscRing&&) = delete;

    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }

    [[nodiscard]] std::size_t write_cursor() const noexcept {
        return head_.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::size_t read_cursor() const noexcept {
        return tail_.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::size_t available_read() const noexcept {
        const std::size_t tail = tail_.load(std::memory_order_acquire);
        const std::size_t head = head_.load(std::memory_order_acquire);
        return head - tail;
    }

    [[nodiscard]] std::size_t available_write() const noexcept {
        const std::size_t tail = tail_.load(std::memory_order_acquire);
        const std::size_t head = head_.load(std::memory_order_acquire);
        const std::size_t used = head - tail;
        return used >= capacity_ ? 0 : capacity_ - used;
    }

    [[nodiscard]] bool empty() const noexcept { return available_read() == 0; }

    bool try_push(const T& item) {
        if (capacity_ == 0) {
            return false;
        }
        const std::size_t head = head_.load(std::memory_order_relaxed);
        const std::size_t tail = tail_.load(std::memory_order_acquire);
        if (head - tail >= capacity_) {
            return false;
        }
        buffer_[head & mask_] = item;
        head_.store(head + 1, std::memory_order_release);
        return true;
    }

    bool try_pop(T& item) {
        if (capacity_ == 0) {
            return false;
        }
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        const std::size_t head = head_.load(std::memory_order_acquire);
        if (head == tail) {
            return false;
        }
        item = buffer_[tail & mask_];
        tail_.store(tail + 1, std::memory_order_release);
        return true;
    }

    bool try_peek(T& item) const {
        if (capacity_ == 0) {
            return false;
        }
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        const std::size_t head = head_.load(std::memory_order_acquire);
        if (head == tail) {
            return false;
        }
        item = buffer_[tail & mask_];
        return true;
    }

    void copy_range_to_quiescent(std::size_t begin, std::size_t count, SpscRing<T>& dst) const {
        if (capacity_ == 0 || count == 0 || dst.capacity_ < count) {
            dst.reset_quiescent();
            return;
        }
        const std::size_t first_pos = begin & mask_;
        const std::size_t first = std::min(count, capacity_ - first_pos);
        auto in = std::span<const T>(buffer_);
        auto out = std::span<T>(dst.buffer_);
        std::copy_n(in.subspan(first_pos).begin(), static_cast<std::ptrdiff_t>(first), out.begin());
        if (count > first) {
            std::copy_n(in.begin(), static_cast<std::ptrdiff_t>(count - first),
                        out.subspan(first).begin());
        }
        dst.head_.store(count, std::memory_order_relaxed);
        dst.tail_.store(0, std::memory_order_relaxed);
    }

    std::size_t push(std::span<const T> items) {
        if (capacity_ == 0 || items.empty()) {
            return 0;
        }
        const std::size_t head = head_.load(std::memory_order_relaxed);
        const std::size_t tail = tail_.load(std::memory_order_acquire);
        const std::size_t space = capacity_ - (head - tail);
        const std::size_t count = std::min(items.size(), space);
        if (count == 0) {
            return 0;
        }
        const std::size_t first_pos = head & mask_;
        const std::size_t first = std::min(count, capacity_ - first_pos);
        auto out = std::span<T>(buffer_);
        std::copy_n(items.begin(), static_cast<std::ptrdiff_t>(first),
                    out.subspan(first_pos).begin());
        if (count > first) {
            std::copy_n(items.subspan(first).begin(), static_cast<std::ptrdiff_t>(count - first),
                        out.begin());
        }
        head_.store(head + count, std::memory_order_release);
        return count;
    }

    std::size_t pop(std::span<T> items) {
        if (capacity_ == 0 || items.empty()) {
            return 0;
        }
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        const std::size_t head = head_.load(std::memory_order_acquire);
        const std::size_t avail = head - tail;
        const std::size_t count = std::min(items.size(), avail);
        if (count == 0) {
            return 0;
        }
        const std::size_t first_pos = tail & mask_;
        const std::size_t first = std::min(count, capacity_ - first_pos);
        auto in = std::span<const T>(buffer_);
        std::copy_n(in.subspan(first_pos).begin(), static_cast<std::ptrdiff_t>(first),
                    items.begin());
        if (count > first) {
            std::copy_n(in.begin(), static_cast<std::ptrdiff_t>(count - first),
                        items.subspan(first).begin());
        }
        tail_.store(tail + count, std::memory_order_release);
        return count;
    }

    std::size_t pop_up_to(std::span<T> items, std::size_t max_cursor) {
        if (capacity_ == 0 || items.empty()) {
            return 0;
        }
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        const std::size_t head = head_.load(std::memory_order_acquire);
        const std::size_t avail_head = head - tail;
        const std::size_t avail_cap = max_cursor - tail;
        if (avail_cap > capacity_) {
            return 0;
        }
        const std::size_t avail = std::min(avail_head, avail_cap);
        const std::size_t count = std::min(items.size(), avail);
        if (count == 0) {
            return 0;
        }
        const std::size_t first_pos = tail & mask_;
        const std::size_t first = std::min(count, capacity_ - first_pos);
        auto in = std::span<const T>(buffer_);
        std::copy_n(in.subspan(first_pos).begin(), static_cast<std::ptrdiff_t>(first),
                    items.begin());
        if (count > first) {
            std::copy_n(in.begin(), static_cast<std::ptrdiff_t>(count - first),
                        items.subspan(first).begin());
        }
        tail_.store(tail + count, std::memory_order_release);
        return count;
    }

    void reset_quiescent() noexcept {
        head_.store(0, std::memory_order_relaxed);
        tail_.store(0, std::memory_order_relaxed);
    }

private:
    static std::size_t checked_capacity(std::size_t min_capacity) noexcept {
        return detail::try_next_power_of_two(min_capacity, max_capacity()).value_or(0);
    }

    alignas(64) std::atomic<std::size_t> head_{0};
    std::size_t capacity_ = 0;
    std::size_t mask_ = 0;
    std::vector<T> buffer_;
    alignas(64) std::atomic<std::size_t> tail_{0};
};

#ifdef _MSC_VER
#pragma warning(pop)
#endif

template <std::size_t Capacity>
class LatestEventRing {
public:
    static_assert((Capacity & (Capacity - 1)) == 0 && Capacity > 0);

    static constexpr int kDefaultMaxAttempts = 8;

    void push(std::uint64_t word0, std::uint64_t word1 = 0) noexcept {
        push_impl(word0, word1, [] {});
    }

    template <typename BeforePublish>
    void push_with_hook(std::uint64_t word0, std::uint64_t word1, BeforePublish&& before_publish) {
        push_impl(word0, word1, std::forward<BeforePublish>(before_publish));
    }

    template <typename Fn>
    void drain(Fn&& fn) {
        static_cast<void>(try_drain(std::forward<Fn>(fn), kDefaultMaxAttempts));
    }

    template <typename Fn>
    bool try_drain(Fn&& fn, int max_attempts = kDefaultMaxAttempts) {
        return try_drain_with_hook(std::forward<Fn>(fn), [] {}, max_attempts);
    }

    template <typename Fn, typename OnSlotRead>
    bool try_drain_with_hook(Fn&& fn, OnSlotRead&& on_slot_read,
                             int max_attempts = kDefaultMaxAttempts) {
        struct Entry {
            std::uint64_t word0 = 0;
            std::uint64_t word1 = 0;
        };
        std::array<Entry, Capacity> staged{};
        const int attempts = std::max(max_attempts, 1);
        for (int attempt = 0; attempt < attempts; ++attempt) {
            const std::uint64_t latest = write_seq_.load(std::memory_order_acquire);
            const std::uint64_t diff = latest - read_seq_;
            if (diff == 0) {
                return true;
            }
            const std::size_t count =
                static_cast<std::size_t>(std::min<std::uint64_t>(diff, Capacity));
            const std::uint64_t start = latest - static_cast<std::uint64_t>(count - 1);
            bool ok = true;
            for (std::size_t i = 0; i < count; ++i) {
                const std::uint64_t seq = start + static_cast<std::uint64_t>(i);
                const Slot& slot = slots_[static_cast<std::size_t>(seq) & kMask];
                const std::uint64_t v1 = slot.version.load(std::memory_order_acquire);
                if (v1 == 0 || (v1 & 1U) != 0U) {
                    ok = false;
                    break;
                }
                const std::uint64_t got_seq = slot.seq.load(std::memory_order_relaxed);
                const std::uint64_t w0 = slot.word0.load(std::memory_order_relaxed);
                const std::uint64_t w1 = slot.word1.load(std::memory_order_relaxed);
                std::atomic_thread_fence(std::memory_order_acquire);
                const std::uint64_t v2 = slot.version.load(std::memory_order_relaxed);
                if (v2 != v1 || got_seq != seq) {
                    ok = false;
                    break;
                }
                staged[i] = {w0, w1};
                if (i == 0) {
                    on_slot_read();
                }
            }
            if (!ok) {
                continue;
            }
            bool window_valid = true;
            for (std::size_t i = 0; i < count; ++i) {
                const std::uint64_t seq = start + static_cast<std::uint64_t>(i);
                const Slot& slot = slots_[static_cast<std::size_t>(seq) & kMask];
                const std::uint64_t v = slot.version.load(std::memory_order_acquire);
                const std::uint64_t got_seq = slot.seq.load(std::memory_order_relaxed);
                if (v == 0 || (v & 1U) != 0U || got_seq != seq) {
                    window_valid = false;
                    break;
                }
            }
            if (!window_valid) {
                continue;
            }
            read_seq_ = latest;
            for (std::size_t i = 0; i < count; ++i) {
                fn(staged[i].word0, staged[i].word1);
            }
            return true;
        }
        return false;
    }

private:
    friend struct AudioRtTestAccess;

    static constexpr std::size_t kMask = Capacity - 1;

    template <typename BeforePublish>
    void push_impl(std::uint64_t word0, std::uint64_t word1, BeforePublish&& before_publish) {
        const std::uint64_t seq = write_seq_.load(std::memory_order_relaxed) + 1;
        Slot& slot = slots_[static_cast<std::size_t>(seq) & kMask];
        const std::uint64_t v = slot.version.load(std::memory_order_relaxed);
        slot.version.store(v + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        slot.seq.store(seq, std::memory_order_relaxed);
        slot.word0.store(word0, std::memory_order_relaxed);
        slot.word1.store(word1, std::memory_order_relaxed);
        before_publish();
        const std::uint64_t done_v = (v + 2U) == 0U ? 2U : (v + 2U);
        slot.version.store(done_v, std::memory_order_release);
        write_seq_.store(seq, std::memory_order_release);
    }

    struct Slot {
        std::atomic<std::uint64_t> version{0};
        std::atomic<std::uint64_t> seq{0};
        std::atomic<std::uint64_t> word0{0};
        std::atomic<std::uint64_t> word1{0};
    };

    std::array<Slot, Capacity> slots_{};
    std::atomic<std::uint64_t> write_seq_{0};
    std::uint64_t read_seq_ = 0;
};

#ifdef SLASH_AUDIO_TEST_HOOKS
namespace detail {
void set_interactive_before_exchange_hook_for_testing(void (*fn)(void*), void* ctx) noexcept;
void set_interactive_before_claim_cas_hook_for_testing(void (*fn)(void*), void* ctx) noexcept;
void set_interactive_after_claim_cas_hook_for_testing(void (*fn)(void*), void* ctx) noexcept;
void set_interactive_before_publish_claim_hook_for_testing(void (*fn)(void*), void* ctx) noexcept;
void set_interactive_exchange_hook_for_testing(void (*fn)(void*), void* ctx) noexcept;
void set_interactive_ctrl_hook_for_testing(void (*fn)(void*), void* ctx) noexcept;
void set_interactive_between_loads_hook_for_testing(void (*fn)(void*), void* ctx) noexcept;
void set_interactive_post_queue_hook_for_testing(void (*fn)(void*), void* ctx) noexcept;
void set_interactive_query_hook_for_testing(void (*fn)(void*), void* ctx) noexcept;
void set_generator_mix_hook_for_testing(void (*fn)(void*, std::size_t), void* ctx) noexcept;
void set_generator_stage_hook_for_testing(void (*fn)(void*, int), void* ctx) noexcept;
void set_generator_start_hook_for_testing(void (*fn)(void*), void* ctx) noexcept;
void set_poly_before_dequeue_hook_for_testing(void (*fn)(void*), void* ctx) noexcept;
void set_microphone_refill_hook_for_testing(void (*fn)(void*), void* ctx) noexcept;
void set_server_before_mix_hook_for_testing(void (*fn)(void*), void* ctx) noexcept;
void set_server_before_retire_hook_for_testing(void (*fn)(void*), void* ctx) noexcept;
void set_server_after_retire_hook_for_testing(void (*fn)(void*), void* ctx) noexcept;
void set_server_natural_complete_hook_for_testing(void (*fn)(void*, Server::PlaybackId),
                                                  void* ctx) noexcept;
void set_server_input_active_hook_for_testing(void (*fn)(void*), void* ctx) noexcept;
void set_server_layout_destroy_hook_for_testing(void (*fn)(void*), void* ctx) noexcept;
void set_server_input_release_hook_for_testing(void (*fn)(void*), void* ctx) noexcept;
void set_server_history_read_hook_for_testing(void (*fn)(void*), void* ctx) noexcept;
void set_server_pause_hook_for_testing(void (*fn)(void*, std::uint32_t, bool), void* ctx) noexcept;
void convert_speaker_frames_for_testing(std::span<const Frame> src, SpeakerMode src_mode,
                                        std::span<Frame> dst, SpeakerMode dst_mode,
                                        std::size_t frames) noexcept;
[[nodiscard]] int sdl_hint_sample_frames_for_testing(int mix_rate, float output_latency_ms,
                                                     bool emscripten) noexcept;
void set_sdl_fail_resume_for_testing(bool fail) noexcept;
void set_sdl_fail_put_for_testing(bool fail) noexcept;
void set_server_next_id_for_testing(Server& server, std::uint32_t next_id) noexcept;
void set_server_voice_status_seq_for_testing(Server& server, Server::PlaybackId id,
                                             std::uint64_t seq) noexcept;
[[nodiscard]] std::uint64_t server_voice_status_seq_for_testing(const Server& server,
                                                                Server::PlaybackId id) noexcept;
void set_stream_pool_running_for_testing(Server& server, bool value) noexcept;
enum class StreamRtOp : std::uint8_t {
    DecoderOpen,
    DecoderRead,
    DecoderSeek,
    MutexLock,
    PoolNotify,
};
void set_stream_rt_op_hook_for_testing(void (*fn)(void*, StreamRtOp), void* ctx) noexcept;
void notify_stream_rt_op_for_testing(StreamRtOp op) noexcept;
void set_stream_after_req_gen_hook_for_testing(void (*fn)(void*, std::uint64_t),
                                               void* ctx) noexcept;
void notify_stream_after_req_gen_for_testing(std::uint64_t gen) noexcept;
void set_stream_before_fill_hook_for_testing(void (*fn)(void*), void* ctx) noexcept;
void notify_stream_before_fill_for_testing() noexcept;
[[nodiscard]] std::size_t server_pending_clip_order_size_for_testing(const Server& server) noexcept;
[[nodiscard]] Server::PlaybackId latest_video_voice_id_for_testing(const Server& server) noexcept;
void invoke_sdl_audio_callback_for_testing(SdlOutput& output, SDL_AudioStream* stream,
                                           int additional_amount) noexcept;
[[nodiscard]] Result<std::unique_ptr<SdlOutput>>
open_sdl_output_isolated_for_testing(Server& server, SpeakerMode speakers);
}
#endif

}
