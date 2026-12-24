// Music: playlist, synchronized and interactive streams and their playbacks.
// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#include "slash/audio/audio.hpp"
#include "slash/audio/spsc_ring.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace slash::audio {

namespace {

std::uint32_t next_seed(std::uint32_t& state) {
    state ^= state << 13U;
    state ^= state >> 17U;
    state ^= state << 5U;
    return state;
}

Frame operator*(Frame a, float s) {
    return {a.left * s, a.right * s};
}

Frame& operator+=(Frame& a, Frame b) {
    a.left += b.left;
    a.right += b.right;
    return a;
}

double beat_length(const Stream& stream) {
    const double bpm = stream.bpm();
    const int beat_count = stream.beat_count();
    if (bpm > 0.0 && beat_count > 0) {
        return beat_count * 60.0 / bpm;
    }
    return stream.length();
}

std::vector<std::unique_ptr<Playback>>
instantiate_all(const std::vector<std::shared_ptr<const Stream>>& streams, int mix_rate,
                std::uint32_t& random) {
    std::vector<std::unique_ptr<Playback>> playbacks;
    playbacks.reserve(streams.size());
    for (const auto& stream : streams) {
        playbacks.push_back(stream->instantiate(mix_rate, next_seed(random)));
    }
    return playbacks;
}

struct PlaylistChangeEvent {
    int index = -1;
    int from = -1;
};

struct InteractiveChangeEvent {
    int clip = -1;
    int from = -1;
    int transition = -1;
    bool filler = false;
    bool automatic = false;
    double waited = 0.0;
};

static_assert(std::atomic<std::uint64_t>::is_always_lock_free);

#ifdef SLASH_AUDIO_TEST_HOOKS
thread_local void (*g_interactive_before_exchange_hook)(void*) = nullptr;
thread_local void* g_interactive_before_exchange_ctx = nullptr;
thread_local void (*g_interactive_before_claim_cas_hook)(void*) = nullptr;
thread_local void* g_interactive_before_claim_cas_ctx = nullptr;
thread_local void (*g_interactive_after_claim_cas_hook)(void*) = nullptr;
thread_local void* g_interactive_after_claim_cas_ctx = nullptr;
thread_local void (*g_interactive_before_publish_claim_hook)(void*) = nullptr;
thread_local void* g_interactive_before_publish_claim_ctx = nullptr;
thread_local void (*g_interactive_exchange_hook)(void*) = nullptr;
thread_local void* g_interactive_exchange_ctx = nullptr;
thread_local void (*g_interactive_ctrl_hook)(void*) = nullptr;
thread_local void* g_interactive_ctrl_ctx = nullptr;
thread_local void (*g_interactive_between_loads_hook)(void*) = nullptr;
thread_local void* g_interactive_between_loads_ctx = nullptr;
thread_local void (*g_interactive_post_queue_hook)(void*) = nullptr;
thread_local void* g_interactive_post_queue_ctx = nullptr;
thread_local void (*g_interactive_query_hook)(void*) = nullptr;
thread_local void* g_interactive_query_ctx = nullptr;
#endif

constexpr std::uint64_t kClaimedMask = std::uint64_t{0xFFFFU} << 16U;

[[nodiscard]] constexpr std::uint64_t
pack_switch_state(std::uint32_t version, std::uint16_t claimed, std::uint16_t pending) noexcept {
    return (static_cast<std::uint64_t>(version) << 32U) |
           (static_cast<std::uint64_t>(claimed) << 16U) | static_cast<std::uint64_t>(pending);
}

[[nodiscard]] constexpr std::uint32_t switch_version(std::uint64_t state) noexcept {
    return static_cast<std::uint32_t>(state >> 32U);
}

[[nodiscard]] constexpr std::uint16_t switch_claimed(std::uint64_t state) noexcept {
    return static_cast<std::uint16_t>((state >> 16U) & 0xFFFFU);
}

[[nodiscard]] constexpr std::uint16_t switch_pending(std::uint64_t state) noexcept {
    return static_cast<std::uint16_t>(state & 0xFFFFU);
}

[[nodiscard]] constexpr std::uint32_t next_switch_version(std::uint64_t state) noexcept {
    const std::uint32_t next = switch_version(state) + 1U;
    return next == 0U ? 1U : next;
}

[[nodiscard]] constexpr std::uint64_t pack_playlist_event(int index, int from) noexcept {
    const auto enc_idx = static_cast<std::uint32_t>(index + 1);
    const auto enc_from = static_cast<std::uint32_t>(from + 1);
    return (static_cast<std::uint64_t>(enc_idx) << 32U) | static_cast<std::uint64_t>(enc_from);
}

[[nodiscard]] constexpr PlaylistChangeEvent unpack_playlist_event(std::uint64_t word0) noexcept {
    return {
        .index = static_cast<int>(static_cast<std::uint32_t>(word0 >> 32U)) - 1,
        .from = static_cast<int>(static_cast<std::uint32_t>(word0 & 0xFFFFFFFFU)) - 1,
    };
}

[[nodiscard]] inline std::uint64_t
pack_interactive_word0(const InteractiveChangeEvent& e) noexcept {
    const auto clip = static_cast<std::uint64_t>(static_cast<std::uint16_t>(e.clip + 1));
    const auto from = static_cast<std::uint64_t>(static_cast<std::uint16_t>(e.from + 1));
    const auto tr =
        static_cast<std::uint64_t>(static_cast<std::uint32_t>(e.transition + 1) & 0x00FFFFFFU);
    const std::uint64_t filler = e.filler ? std::uint64_t{1} : std::uint64_t{0};
    const std::uint64_t automatic = e.automatic ? std::uint64_t{1} : std::uint64_t{0};
    return (clip << 48U) | (from << 32U) | (tr << 8U) | (filler << 1U) | automatic;
}

[[nodiscard]] inline InteractiveChangeEvent unpack_interactive_event(std::uint64_t word0,
                                                                     std::uint64_t word1) noexcept {
    return {
        .clip = static_cast<int>((word0 >> 48U) & 0xFFFFU) - 1,
        .from = static_cast<int>((word0 >> 32U) & 0xFFFFU) - 1,
        .transition = static_cast<int>((word0 >> 8U) & 0x00FFFFFFU) - 1,
        .filler = ((word0 >> 1U) & 1U) != 0U,
        .automatic = (word0 & 1U) != 0U,
        .waited = std::bit_cast<double>(word1),
    };
}

constexpr std::uint64_t kQueryInFlightBit = std::uint64_t{1} << 32U;

[[nodiscard]] constexpr std::uint64_t
pack_query_state(int current, int queued, bool in_flight = false, int claimed_clip = -1) noexcept {
    const auto c = static_cast<std::uint64_t>(static_cast<std::uint16_t>(current + 1));
    const auto q = static_cast<std::uint64_t>(static_cast<std::uint16_t>(queued + 1));
    const auto f = static_cast<std::uint64_t>(static_cast<std::uint16_t>(claimed_clip + 1));
    return (f << 33U) | (in_flight ? kQueryInFlightBit : std::uint64_t{0}) | (q << 16U) | c;
}

[[nodiscard]] constexpr int unpack_query_current(std::uint64_t packed) noexcept {
    return static_cast<int>(static_cast<std::uint16_t>(packed & 0xFFFFU)) - 1;
}

[[nodiscard]] constexpr int unpack_query_queued(std::uint64_t packed) noexcept {
    return static_cast<int>(static_cast<std::uint16_t>((packed >> 16U) & 0xFFFFU)) - 1;
}

[[nodiscard]] constexpr bool unpack_query_in_flight(std::uint64_t packed) noexcept {
    return (packed & kQueryInFlightBit) != 0U;
}

[[nodiscard]] constexpr int query_heading(std::uint64_t packed) noexcept {
    const int queued = unpack_query_queued(packed);
    return queued != -1 ? queued : unpack_query_current(packed);
}

class PlaylistPlayback final : public Playback {
public:
    PlaylistPlayback(std::vector<std::shared_ptr<const Stream>> streams,
                     std::vector<std::string> names, bool shuffle, bool loop, float fade_time,
                     int mix_rate, std::uint32_t random)
        : streams_(std::move(streams)), names_(std::move(names)), shuffle_(shuffle), loop_(loop),
          fade_time_(fade_time), mix_rate_(mix_rate), random_(random == 0 ? 0x9E3779B9U : random),
          playbacks_(instantiate_all(streams_, mix_rate, random_)), play_order_(streams_.size()),
          prefetched_(streams_.size(), 0U) {}

    void attach(Server& server) override {
        for (const auto& playback : playbacks_) {
            if (playback != nullptr) {
                playback->attach(server);
            }
        }
    }

    void set_stream_async(bool enabled) override {
        for (const auto& playback : playbacks_) {
            if (playback != nullptr) {
                playback->set_stream_async(enabled);
            }
        }
    }

    [[nodiscard]] std::size_t buffer_bytes() const override {
        std::size_t total = 0;
        for (const auto& playback : playbacks_) {
            if (playback != nullptr) {
                total += playback->buffer_bytes();
            }
        }
        return total;
    }

    void start(double from_seconds) override { start_impl(from_seconds, false); }

    void start_rt(double from_seconds) override { start_impl(from_seconds, true); }

    void start_impl(double from_seconds, bool from_rt) {
        if (active_.load(std::memory_order_acquire)) {
            stop();
        }
        from_seconds = std::max(0.0, from_seconds);
        double list_length = 0.0;
        for (const auto& stream : streams_) {
            list_length += beat_length(*stream);
        }
        if (from_seconds >= list_length) {
            if (!loop_ || list_length <= 0.0) {
                return;
            }
            from_seconds = std::fmod(from_seconds, list_length);
        }
        update_order();
        play_index_ = -1;
        double play_ofs = from_seconds;
        for (std::size_t i = 0; i < streams_.size(); ++i) {
            const double length = beat_length(*streams_[static_cast<std::size_t>(play_order_[i])]);
            if (play_ofs < length) {
                play_index_ = static_cast<int>(i);
                stream_todo_ = length - play_ofs;
                break;
            }
            play_ofs -= length;
        }
        if (play_index_ == -1) {
            current_child_index_.store(kInactiveChild, std::memory_order_release);
            return;
        }
        const int current_idx = play_order_[static_cast<std::size_t>(play_index_)];
        std::ranges::fill(prefetched_, std::uint8_t{0});
        if (from_rt) {
            current().start_rt(play_ofs);
        } else {
            current().start(play_ofs);
            constexpr std::size_t kMaxPrefetch = 4;
            const std::size_t count = streams_.size();
            const std::size_t to_prefetch = std::min(kMaxPrefetch, count > 0 ? count - 1 : 0);
            for (std::size_t step = 1; step <= to_prefetch; ++step) {
                const auto order_pos = (static_cast<std::size_t>(play_index_) + step) % count;
                const int next_idx = play_order_[order_pos];
                if (next_idx >= 0 && next_idx != current_idx &&
                    prefetched_[static_cast<std::size_t>(next_idx)] == 0U &&
                    playbacks_[static_cast<std::size_t>(next_idx)] != nullptr) {
                    playbacks_[static_cast<std::size_t>(next_idx)]->start(0.0);
                    prefetched_[static_cast<std::size_t>(next_idx)] = 1U;
                }
            }
        }
        fade_index_ = -1;
        last_rendered_frames_.store(-1, std::memory_order_relaxed);
        last_valid_frames_.store(-1, std::memory_order_relaxed);
        loops_.store(0, std::memory_order_relaxed);
        offset_.store(from_seconds, std::memory_order_relaxed);
        current_child_index_.store(static_cast<std::size_t>(current_idx),
                                   std::memory_order_release);
        active_.store(true, std::memory_order_release);
        record(current_idx, -1);
    }

    void stop() override {
        current_child_index_.store(kInactiveChild, std::memory_order_release);
        active_.store(false, std::memory_order_release);
        last_rendered_frames_.store(-1, std::memory_order_relaxed);
        last_valid_frames_.store(-1, std::memory_order_relaxed);
        std::ranges::fill(prefetched_, std::uint8_t{0});
        for (const auto& playback : playbacks_) {
            playback->stop();
        }
    }

    [[nodiscard]] bool is_playing() const override {
        return active_.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool is_ready() const override {
        if (!active_.load(std::memory_order_acquire)) {
            return false;
        }
        const std::size_t idx = current_child_index_.load(std::memory_order_acquire);
        return idx < playbacks_.size() && playbacks_[idx] != nullptr && playbacks_[idx]->is_ready();
    }
    [[nodiscard]] bool is_failed() const override {
        if (!active_.load(std::memory_order_acquire)) {
            return true;
        }
        const std::size_t idx = current_child_index_.load(std::memory_order_acquire);
        return idx >= playbacks_.size() || playbacks_[idx] == nullptr ||
               playbacks_[idx]->is_failed();
    }
    [[nodiscard]] bool is_waiting() const override {
        if (!active_.load(std::memory_order_acquire)) {
            return false;
        }
        const std::size_t idx = current_child_index_.load(std::memory_order_acquire);
        return idx < playbacks_.size() && playbacks_[idx] != nullptr &&
               playbacks_[idx]->is_waiting();
    }
    [[nodiscard]] int mix_rendered_frames() const override {
        return last_rendered_frames_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] int mix_valid_frames() const override {
        return last_valid_frames_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] double position() const override {
        return offset_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] int loop_count() const override { return loops_.load(std::memory_order_relaxed); }

    void take_clip_changes(std::vector<ClipChange>& changes) override {
        const auto name = [&](int i) {
            return i >= 0 && static_cast<std::size_t>(i) < names_.size()
                       ? names_[static_cast<std::size_t>(i)]
                       : std::string();
        };
        changes_.drain([&](std::uint64_t word0, std::uint64_t /*word1*/) {
            const PlaylistChangeEvent event = unpack_playlist_event(word0);
            changes.push_back({.clip = name(event.index),
                               .from = name(event.from),
                               .automatic = event.from >= 0});
        });
    }

    int mix(Frame* buffer, float /*rate_scale*/, int frames) override {
        if (!active_.load(std::memory_order_acquire)) {
            last_rendered_frames_.store(-1, std::memory_order_relaxed);
            last_valid_frames_.store(0, std::memory_order_relaxed);
            return 0;
        }
        const double time_dec = 1.0 / mix_rate_;
        const double fade_dec = fade_time_ > 0.0F ? (1.0 / fade_time_) / mix_rate_ : 1.0;
        bool waiting_this_call = false;
        int call_rendered = frames;
        int call_finite_end = -1;
        int done = 0;
        while (done < frames) {
            const int to_mix = std::min(frames - done, kMixBufferSize);
            Playback& cur = current();
            if (cur.is_waiting()) {
                if (!waiting_this_call) {
                    waiting_this_call = true;
                    call_rendered = done;
                }
                if (fade_index_ != -1) {
                    static_cast<void>(playbacks_[static_cast<std::size_t>(fade_index_)]->mix(
                        fade_buffer_.data(), 1.0F, to_mix));
                }
                for (int i = 0; i < to_mix; ++i) {
                    Frame out{};
                    if (fade_index_ != -1) {
                        out += fade_buffer_[static_cast<std::size_t>(i)] *
                               static_cast<float>(fade_volume_);
                        fade_volume_ -= fade_dec;
                        if (fade_volume_ <= 0.0) {
                            playbacks_[static_cast<std::size_t>(fade_index_)]->stop();
                            fade_index_ = -1;
                        }
                    }
                    buffer[done + i] = out;
                }
                call_finite_end = -1;
                done += to_mix;
                continue;
            }
            const int cur_mixed = cur.mix(mix_buffer_.data(), 1.0F, to_mix);
            const int cur_rendered = cur.mix_rendered_frames();
            int child_limit = to_mix;
            bool child_waited = false;
            if (cur_rendered >= 0 && cur_rendered < to_mix) {
                child_limit = cur_rendered;
                child_waited = true;
            }
            const int cur_finite = cur.mix_valid_frames();
            int cur_valid_end = cur_finite >= 0 ? std::min(cur_finite, to_mix) : cur_mixed;
            bool cur_has_finite_end = cur_finite >= 0 || cur_mixed < to_mix;
            if (child_waited) {
                cur_valid_end = 0;
                cur_has_finite_end = false;
            }
            if (fade_index_ != -1) {
                static_cast<void>(playbacks_[static_cast<std::size_t>(fade_index_)]->mix(
                    fade_buffer_.data(), 1.0F, to_mix));
            }
            int rendered = 0;
            bool ended = false;
            bool waiting = false;
            bool wrapped = false;
            int last_wrap_at = -1;
            auto fill_wait_tail = [&](int start) {
                for (int j = start; j < to_mix; ++j) {
                    Frame tail{};
                    if (fade_index_ != -1) {
                        tail += fade_buffer_[static_cast<std::size_t>(j)] *
                                static_cast<float>(fade_volume_);
                        fade_volume_ -= fade_dec;
                        if (fade_volume_ <= 0.0) {
                            playbacks_[static_cast<std::size_t>(fade_index_)]->stop();
                            fade_index_ = -1;
                        }
                    }
                    buffer[done + j] = tail;
                }
            };
            for (int i = 0; i < to_mix; ++i) {
                if (child_waited && i >= child_limit) {
                    fill_wait_tail(i);
                    rendered = i;
                    waiting = true;
                    break;
                }
                Frame out = mix_buffer_[static_cast<std::size_t>(i)];
                stream_todo_ -= time_dec;
                if (stream_todo_ < 0) {
                    const int cur_idx = play_order_[static_cast<std::size_t>(play_index_)];
                    const Stream& cur_stream = *streams_[static_cast<std::size_t>(cur_idx)];
                    const bool beat_capped = cur_stream.bpm() > 0.0 && cur_stream.beat_count() > 0;
                    const bool preserve_terminal_tail =
                        !loop_ && play_index_ + 1 >= static_cast<int>(streams_.size()) &&
                        !cur_stream.has_loop() && !beat_capped && cur_has_finite_end &&
                        i < cur_valid_end;
                    if (!preserve_terminal_tail) {
                        const NextResult next_res =
                            next_stream(i, to_mix, wrapped, last_wrap_at, child_limit, child_waited,
                                        cur_valid_end, cur_has_finite_end);
                        if (next_res == NextResult::Ended) {
                            rendered = i;
                            ended = true;
                            break;
                        }
                        if (next_res == NextResult::Waiting) {
                            fill_wait_tail(i);
                            rendered = i;
                            waiting = true;
                            break;
                        }
                    }
                }
                if (fade_index_ != -1) {
                    out += fade_buffer_[static_cast<std::size_t>(i)] *
                           static_cast<float>(fade_volume_);
                    fade_volume_ -= fade_dec;
                    if (fade_volume_ <= 0.0) {
                        playbacks_[static_cast<std::size_t>(fade_index_)]->stop();
                        fade_index_ = -1;
                    }
                }
                buffer[done + i] = out;
                rendered = i + 1;
            }
            if (waiting && !waiting_this_call) {
                waiting_this_call = true;
                call_rendered = done + rendered;
            }
            if (!wrapped) {
                offset_.store(offset_.load(std::memory_order_relaxed) + time_dec * rendered,
                              std::memory_order_relaxed);
            } else if (waiting) {
                const int since_wrap = last_wrap_at >= 0 ? std::max(0, rendered - last_wrap_at) : 0;
                offset_.store(time_dec * static_cast<double>(since_wrap),
                              std::memory_order_relaxed);
            }
            if (ended) {
                last_rendered_frames_.store(waiting_this_call ? call_rendered : -1,
                                            std::memory_order_relaxed);
                last_valid_frames_.store(waiting_this_call ? -1 : (done + rendered),
                                         std::memory_order_relaxed);
                std::fill(buffer + done + rendered, buffer + frames, Frame{});
                return done + rendered;
            }
            if (!waiting && !child_waited && !loop_ &&
                play_index_ + 1 >= static_cast<int>(streams_.size()) && cur_has_finite_end) {
                const int cur_idx = play_order_[static_cast<std::size_t>(play_index_)];
                const Stream& cur_stream = *streams_[static_cast<std::size_t>(cur_idx)];
                const bool beat_capped = cur_stream.bpm() > 0.0 && cur_stream.beat_count() > 0;
                if (!cur_stream.has_loop() && !beat_capped) {
                    call_finite_end = done + cur_valid_end;
                } else {
                    call_finite_end = -1;
                }
            } else {
                call_finite_end = -1;
            }
            done += to_mix;
        }
        last_rendered_frames_.store(waiting_this_call ? call_rendered : -1,
                                    std::memory_order_relaxed);
        last_valid_frames_.store(waiting_this_call ? -1 : call_finite_end,
                                 std::memory_order_relaxed);
        return frames;
    }

private:
    static constexpr int kMixBufferSize = 128;
    static constexpr std::size_t kMaxChanges = 64;
    static constexpr std::size_t kInactiveChild = std::numeric_limits<std::size_t>::max();
    enum class NextResult : std::uint8_t { Ready, Waiting, Ended };

    void record(int index, int from) { changes_.push(pack_playlist_event(index, from)); }

    Playback& current() {
        return *playbacks_[static_cast<std::size_t>(
            play_order_[static_cast<std::size_t>(play_index_)])];
    }

    void update_order() {
        const auto count = static_cast<std::uint32_t>(streams_.size());
        for (std::size_t i = 0; i < streams_.size(); ++i) {
            play_order_[i] = static_cast<int>(i);
        }
        if (shuffle_) {
            for (std::size_t i = 0; i < streams_.size(); ++i) {
                std::swap(play_order_[i], play_order_[next_seed(random_) % count]);
            }
        }
    }

    NextResult next_stream(int i, int to_mix, bool& wrapped, int& last_wrap_at, int& child_limit,
                           bool& child_waited, int& cur_valid_end, bool& cur_has_finite_end) {
        const int prev = play_order_[static_cast<std::size_t>(play_index_)];
        ++play_index_;
        if (play_index_ >= static_cast<int>(streams_.size())) {
            if (!loop_) {
                current_child_index_.store(kInactiveChild, std::memory_order_release);
                active_.store(false, std::memory_order_release);
                return NextResult::Ended;
            }
            update_order();
            play_index_ = 0;
            wrapped = true;
            last_wrap_at = i;
            loops_.store(loops_.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
            offset_.store((1.0 / mix_rate_) * (to_mix - i), std::memory_order_relaxed);
        }
        const int idx = play_order_[static_cast<std::size_t>(play_index_)];
        bool restart = true;
        if (prev == idx) {
            restart = !streams_[static_cast<std::size_t>(prev)]->has_loop();
            fade_index_ = -1;
        } else {
            fade_buffer_[static_cast<std::size_t>(i)] = {};
            std::copy(mix_buffer_.begin() + i + 1, mix_buffer_.begin() + to_mix,
                      fade_buffer_.begin() + i + 1);
            fade_index_ = prev;
            fade_volume_ = 1.0;
        }
        bool waiting = false;
        if (restart) {
            Playback& next = *playbacks_[static_cast<std::size_t>(idx)];
            const bool use_prefetched =
                prefetched_[static_cast<std::size_t>(idx)] != 0U && next.is_ready();
            prefetched_[static_cast<std::size_t>(idx)] = 0U;
            if (!use_prefetched) {
                next.start_rt(0);
            }
            if (next.is_waiting()) {
                cur_valid_end = 0;
                cur_has_finite_end = false;
                waiting = true;
            } else {
                const int next_req = to_mix - i;
                const int next_mixed = next.mix(mix_buffer_.data() + i, 1.0F, next_req);
                const int next_rendered = next.mix_rendered_frames();
                if (next_rendered >= 0 && next_rendered < next_req) {
                    const int next_limit = i + next_rendered;
                    if (next_rendered == 0) {
                        waiting = true;
                    } else if (!child_waited || next_limit < child_limit) {
                        child_limit = next_limit;
                        child_waited = true;
                    }
                    cur_valid_end = 0;
                    cur_has_finite_end = false;
                } else {
                    const int next_finite = next.mix_valid_frames();
                    if (next_finite >= 0) {
                        cur_valid_end = i + std::min(next_finite, next_req);
                        cur_has_finite_end = true;
                    } else if (next_mixed < next_req) {
                        cur_valid_end = i + std::max(next_mixed, 0);
                        cur_has_finite_end = true;
                    } else {
                        cur_valid_end = to_mix;
                        cur_has_finite_end = false;
                    }
                }
            }
        }
        current_child_index_.store(static_cast<std::size_t>(idx), std::memory_order_release);
        if (prev != idx) {
            record(idx, prev);
        }
        stream_todo_ = beat_length(*streams_[static_cast<std::size_t>(idx)]);
        return waiting ? NextResult::Waiting : NextResult::Ready;
    }

    std::vector<std::shared_ptr<const Stream>> streams_;
    std::vector<std::string> names_;
    bool shuffle_;
    bool loop_;
    float fade_time_;
    int mix_rate_;
    std::uint32_t random_;
    std::vector<std::unique_ptr<Playback>> playbacks_;
    std::vector<int> play_order_;
    std::vector<std::uint8_t> prefetched_;
    std::array<Frame, kMixBufferSize> mix_buffer_{};
    std::array<Frame, kMixBufferSize> fade_buffer_{};
    int play_index_ = -1;
    int fade_index_ = -1;
    std::atomic<int> last_rendered_frames_{-1};
    std::atomic<int> last_valid_frames_{-1};
    double fade_volume_ = 1.0;
    double stream_todo_ = 0.0;
    std::atomic<std::size_t> current_child_index_{kInactiveChild};
    std::atomic<double> offset_{0.0};
    std::atomic<int> loops_{0};
    std::atomic<bool> active_{false};
    LatestEventRing<kMaxChanges> changes_;
};

class PlaylistStream final : public Stream {
public:
    PlaylistStream(std::vector<std::shared_ptr<const Stream>> streams, const StreamFile& settings)
        : streams_(std::move(streams)), shuffle_(settings.shuffle), loop_(settings.loop),
          fade_time_(settings.fade_time) {
        for (const StreamFile::Entry& entry : settings.streams) {
            names_.push_back(entry.stream);
        }
    }

    [[nodiscard]] std::unique_ptr<Playback> instantiate(int mix_rate,
                                                        std::uint32_t random) const override {
        return std::make_unique<PlaylistPlayback>(streams_, names_, shuffle_, loop_, fade_time_,
                                                  mix_rate, random);
    }
    [[nodiscard]] double length() const override {
        double total = 0.0;
        for (const auto& stream : streams_) {
            total += beat_length(*stream);
        }
        return total;
    }
    [[nodiscard]] double bpm() const override {
        for (const auto& stream : streams_) {
            if (stream->bpm() != 0.0) {
                return stream->bpm();
            }
        }
        return 0.0;
    }
    [[nodiscard]] bool has_loop() const override { return loop_; }
    [[nodiscard]] bool is_monophonic() const override { return true; }

private:
    std::vector<std::shared_ptr<const Stream>> streams_;
    std::vector<std::string> names_;
    bool shuffle_;
    bool loop_;
    float fade_time_;
};

class SynchronizedPlayback final : public Playback {
public:
    SynchronizedPlayback(const std::vector<std::shared_ptr<const Stream>>& streams,
                         const std::vector<float>& volumes_db, int mix_rate, std::uint32_t random)
        : playbacks_(instantiate_all(streams, mix_rate, random)), volume_count_(volumes_db.size()),
          volumes_db_(std::make_unique<std::atomic<float>[]>(volumes_db.size())),
          layer_buffers_(playbacks_.size()), pending_buffers_(playbacks_.size()),
          pending_counts_(playbacks_.size(), 0), layer_valid_(playbacks_.size(), 0),
          layer_active_(playbacks_.size(), 0U) {
        for (std::size_t i = 0; i < volume_count_; ++i) {
            volumes_db_[i].store(volumes_db[i], std::memory_order_relaxed);
            gains_.push_back(db_to_linear(volumes_db[i]));
        }
    }

    void attach(Server& server) override {
        for (const auto& playback : playbacks_) {
            if (playback != nullptr) {
                playback->attach(server);
            }
        }
    }

    void set_stream_async(bool enabled) override {
        for (const auto& playback : playbacks_) {
            if (playback != nullptr) {
                playback->set_stream_async(enabled);
            }
        }
    }

    [[nodiscard]] std::size_t buffer_bytes() const override {
        std::size_t total = 0;
        for (const auto& playback : playbacks_) {
            if (playback != nullptr) {
                total += playback->buffer_bytes();
            }
        }
        return total;
    }

    void start(double from_seconds) override {
        if (active_.load(std::memory_order_acquire)) {
            stop();
        }
        if (playbacks_.empty()) {
            return;
        }
        std::ranges::fill(pending_counts_, 0);
        last_rendered_frames_.store(-1, std::memory_order_relaxed);
        last_valid_frames_.store(-1, std::memory_order_relaxed);
        for (const auto& playback : playbacks_) {
            playback->start(from_seconds);
        }
        active_.store(true, std::memory_order_release);
    }

    void start_rt(double from_seconds) override {
        if (active_.load(std::memory_order_acquire)) {
            stop();
        }
        if (playbacks_.empty()) {
            return;
        }
        std::ranges::fill(pending_counts_, 0);
        last_rendered_frames_.store(-1, std::memory_order_relaxed);
        last_valid_frames_.store(-1, std::memory_order_relaxed);
        for (const auto& playback : playbacks_) {
            playback->start_rt(from_seconds);
        }
        active_.store(true, std::memory_order_release);
    }

    void stop() override {
        active_.store(false, std::memory_order_release);
        std::ranges::fill(pending_counts_, 0);
        last_rendered_frames_.store(-1, std::memory_order_relaxed);
        last_valid_frames_.store(-1, std::memory_order_relaxed);
        for (const auto& playback : playbacks_) {
            playback->stop();
        }
    }

    [[nodiscard]] bool is_playing() const override {
        return active_.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool is_ready() const override {
        if (!active_.load(std::memory_order_acquire) || playbacks_.empty()) {
            return false;
        }
        for (const auto& playback : playbacks_) {
            if (playback == nullptr || !playback->is_ready()) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] bool is_failed() const override {
        if (!active_.load(std::memory_order_acquire) || playbacks_.empty()) {
            return true;
        }
        for (const auto& playback : playbacks_) {
            if (playback == nullptr || playback->is_failed()) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] bool is_waiting() const override {
        if (!active_.load(std::memory_order_acquire) || playbacks_.empty()) {
            return false;
        }
        return std::ranges::any_of(
            playbacks_, [](const auto& pb) { return pb != nullptr && pb->is_waiting(); });
    }

    [[nodiscard]] int mix_rendered_frames() const override {
        return last_rendered_frames_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] int mix_valid_frames() const override {
        return last_valid_frames_.load(std::memory_order_relaxed);
    }

    [[nodiscard]] double position() const override {
        double max_pos = 0.0;
        for (const auto& playback : playbacks_) {
            if (playback->is_playing()) {
                max_pos = std::max(max_pos, playback->position());
            }
        }
        return max_pos;
    }

    [[nodiscard]] int loop_count() const override {
        int min_loops = 0;
        bool found = false;
        for (const auto& playback : playbacks_) {
            if (playback->is_playing() && (!found || playback->loop_count() < min_loops)) {
                min_loops = playback->loop_count();
                found = true;
            }
        }
        return min_loops;
    }

    int mix(Frame* buffer, float rate_scale, int frames) override {
        if (!active_.load(std::memory_order_acquire)) {
            last_rendered_frames_.store(-1, std::memory_order_relaxed);
            last_valid_frames_.store(0, std::memory_order_relaxed);
            return 0;
        }
        bool any_active = false;
        bool waiting_this_call = false;
        int call_rendered = frames;
        int call_finite_end = 0;
        int done = 0;
        while (done < frames) {
            const int to_mix = std::min(frames - done, kMixBufferSize);
            Frame* out = buffer + done;
            std::fill(out, out + to_mix, Frame{});
            bool waiting = false;
            for (const auto& playback : playbacks_) {
                if (playback == nullptr) {
                    continue;
                }
                if (playback->is_waiting()) {
                    waiting = true;
                    any_active = true;
                    break;
                }
            }
            if (waiting) {
                if (!waiting_this_call) {
                    waiting_this_call = true;
                    call_rendered = done;
                }
                done += to_mix;
                continue;
            }
            int limit = to_mix;
            bool entered_wait = false;
            bool block_any_layer = false;
            bool block_has_unended_layer = false;
            int block_finite_end = 0;
            for (std::size_t i = 0; i < playbacks_.size(); ++i) {
                layer_active_[i] = 0U;
                layer_valid_[i] = 0;
                const int carried = std::min(pending_counts_[i], to_mix);
                if (carried > 0) {
                    std::copy_n(pending_buffers_[i].data(), carried, layer_buffers_[i].data());
                    if (carried < pending_counts_[i]) {
                        std::copy(pending_buffers_[i].begin() + carried,
                                  pending_buffers_[i].begin() + pending_counts_[i],
                                  pending_buffers_[i].begin());
                    }
                    pending_counts_[i] -= carried;
                    layer_active_[i] = 1U;
                    layer_valid_[i] = carried;
                    block_any_layer = true;
                    any_active = true;
                }
                const int need = to_mix - carried;
                if (need <= 0) {
                    block_has_unended_layer = true;
                    continue;
                }
                if (playbacks_[i] == nullptr ||
                    (!playbacks_[i]->is_playing() && !playbacks_[i]->is_ready())) {
                    if (carried > 0) {
                        block_finite_end = std::max(block_finite_end, carried);
                    }
                    continue;
                }
                layer_active_[i] = 1U;
                block_any_layer = true;
                any_active = true;
                const int child_mixed =
                    playbacks_[i]->mix(layer_buffers_[i].data() + carried, rate_scale, need);
                const int child_rendered = playbacks_[i]->mix_rendered_frames();
                if (child_rendered >= 0 && child_rendered < need) {
                    layer_valid_[i] = carried + child_rendered;
                    limit = std::min(limit, layer_valid_[i]);
                    entered_wait = true;
                    block_has_unended_layer = true;
                } else {
                    const int child_finite = playbacks_[i]->mix_valid_frames();
                    if (child_finite >= 0) {
                        const int child_end = carried + std::min(child_finite, need);
                        layer_valid_[i] = child_end;
                        block_finite_end = std::max(block_finite_end, child_end);
                    } else if (child_mixed < need) {
                        const int child_end = carried + std::max(child_mixed, 0);
                        layer_valid_[i] = child_end;
                        block_finite_end = std::max(block_finite_end, child_end);
                    } else {
                        layer_valid_[i] = to_mix;
                        block_has_unended_layer = true;
                    }
                }
            }
            for (std::size_t i = 0; i < playbacks_.size(); ++i) {
                if (layer_active_[i] == 0U) {
                    continue;
                }
                const int extra = layer_valid_[i] - limit;
                if (extra > 0) {
                    const int keep = std::min(extra, kMixBufferSize - pending_counts_[i]);
                    if (pending_counts_[i] > 0) {
                        std::copy_backward(pending_buffers_[i].begin(),
                                           pending_buffers_[i].begin() + pending_counts_[i],
                                           pending_buffers_[i].begin() + pending_counts_[i] + keep);
                    }
                    std::copy_n(layer_buffers_[i].data() + limit, keep, pending_buffers_[i].data());
                    pending_counts_[i] += keep;
                }
                const int mix_count = std::min(layer_valid_[i], limit);
                const float from = gains_[i];
                const float to = db_to_linear(volumes_db_[i].load(std::memory_order_relaxed));
                if (mix_count > 0) {
                    const float step = (to - from) / static_cast<float>(to_mix);
                    for (int j = 0; j < mix_count; ++j) {
                        out[j] += layer_buffers_[i][static_cast<std::size_t>(j)] *
                                  (from + step * static_cast<float>(j + 1));
                    }
                    gains_[i] = entered_wait ? (from + step * static_cast<float>(mix_count)) : to;
                }
            }
            if (entered_wait && !waiting_this_call) {
                waiting_this_call = true;
                call_rendered = done + limit;
            }
            if (block_has_unended_layer) {
                call_finite_end = -1;
            } else if (block_any_layer) {
                call_finite_end = done + block_finite_end;
            }
            done += to_mix;
        }
        last_rendered_frames_.store(waiting_this_call ? call_rendered : -1,
                                    std::memory_order_relaxed);
        if (waiting_this_call) {
            last_valid_frames_.store(-1, std::memory_order_relaxed);
        } else if (!any_active) {
            last_valid_frames_.store(0, std::memory_order_relaxed);
        } else {
            last_valid_frames_.store(call_finite_end, std::memory_order_relaxed);
        }
        if (!any_active) {
            active_.store(false, std::memory_order_release);
        }
        return frames;
    }

    void set_parameter(std::string_view name, const json::Value& value) override {
        const std::optional<std::size_t> index = stream_index(name);
        if (index.has_value() && value.is_number()) {
            volumes_db_[*index].store(static_cast<float>(value.as_double()),
                                      std::memory_order_relaxed);
        }
    }

    [[nodiscard]] json::Value parameter(std::string_view name) const override {
        const std::optional<std::size_t> index = stream_index(name);
        return index.has_value() ? json::Value(static_cast<double>(
                                       volumes_db_[*index].load(std::memory_order_relaxed)))
                                 : json::Value();
    }

private:
    static constexpr int kMixBufferSize = 128;

    [[nodiscard]] std::optional<std::size_t> stream_index(std::string_view name) const {
        constexpr std::string_view kPrefix = "stream_";
        constexpr std::string_view kSuffix = "_volume_db";
        if (!name.starts_with(kPrefix) || !name.ends_with(kSuffix) ||
            name.size() <= kPrefix.size() + kSuffix.size()) {
            return std::nullopt;
        }
        const std::string_view digits =
            name.substr(kPrefix.size(), name.size() - kPrefix.size() - kSuffix.size());
        std::size_t index = 0;
        for (const char c : digits) {
            if (c < '0' || c > '9' || digits.size() > 2) {
                return std::nullopt;
            }
            index = index * 10 + static_cast<std::size_t>(c - '0');
        }
        if (index >= volume_count_) {
            return std::nullopt;
        }
        return index;
    }

    std::vector<std::unique_ptr<Playback>> playbacks_;
    std::size_t volume_count_ = 0;
    std::unique_ptr<std::atomic<float>[]> volumes_db_;
    std::vector<float> gains_;
    std::vector<std::array<Frame, kMixBufferSize>> layer_buffers_;
    std::vector<std::array<Frame, kMixBufferSize>> pending_buffers_;
    std::vector<int> pending_counts_;
    std::vector<int> layer_valid_;
    std::vector<std::uint8_t> layer_active_;
    std::atomic<int> last_rendered_frames_{-1};
    std::atomic<int> last_valid_frames_{-1};
    std::atomic<bool> active_{false};
};

class SynchronizedStream final : public Stream {
public:
    SynchronizedStream(std::vector<std::shared_ptr<const Stream>> streams,
                       const StreamFile& settings)
        : streams_(std::move(streams)) {
        for (std::size_t i = 0; i < streams_.size(); ++i) {
            volumes_db_.push_back(i < settings.streams.size() ? settings.streams[i].volume_db
                                                              : 0.0F);
        }
    }

    [[nodiscard]] std::unique_ptr<Playback> instantiate(int mix_rate,
                                                        std::uint32_t random) const override {
        return std::make_unique<SynchronizedPlayback>(streams_, volumes_db_, mix_rate,
                                                      random == 0 ? 0x9E3779B9U : random);
    }
    [[nodiscard]] double length() const override {
        double max_length = 0.0;
        for (const auto& stream : streams_) {
            max_length = std::max(max_length, stream->length());
        }
        return max_length;
    }
    [[nodiscard]] double bpm() const override {
        for (const auto& stream : streams_) {
            if (stream->bpm() != 0.0) {
                return stream->bpm();
            }
        }
        return 0.0;
    }
    [[nodiscard]] int beat_count() const override {
        int max_beats = 0;
        for (const auto& stream : streams_) {
            max_beats = std::max(max_beats, stream->beat_count());
        }
        return max_beats;
    }
    [[nodiscard]] int bar_beats() const override {
        for (const auto& stream : streams_) {
            if (stream->bar_beats() != 0) {
                return stream->bar_beats();
            }
        }
        return 0;
    }
    [[nodiscard]] bool has_loop() const override {
        return std::ranges::any_of(streams_, [](const auto& stream) { return stream->has_loop(); });
    }
    [[nodiscard]] bool is_monophonic() const override { return true; }

private:
    std::vector<std::shared_ptr<const Stream>> streams_;
    std::vector<float> volumes_db_;
};

struct Interactive {
    std::vector<std::shared_ptr<const Stream>> streams;
    std::vector<StreamFile::Clip> clips;
    std::vector<StreamFile::Transition> transitions;
    int initial_clip = 0;

    [[nodiscard]] StreamFile::Transition transition(int from, int to) const {
        const int index = transition_index(transitions, from, to);
        return index >= 0 ? transitions[static_cast<std::size_t>(index)] : StreamFile::Transition{};
    }
};

class InteractivePlayback final : public Playback {
public:
    InteractivePlayback(std::shared_ptr<const Interactive> stream, int mix_rate,
                        std::uint32_t random)
        : stream_(std::move(stream)), mix_rate_(mix_rate), states_(stream_->streams.size()) {
        std::uint32_t state = random == 0 ? 0x9E3779B9U : random;
        for (std::size_t i = 0; i < states_.size(); ++i) {
            states_[i].stream = stream_->streams[i].get();
            states_[i].playback = stream_->streams[i]->instantiate(mix_rate, next_seed(state));
        }
    }

    void attach(Server& server) override {
        for (State& each : states_) {
            if (each.playback != nullptr) {
                each.playback->attach(server);
            }
        }
    }

    void set_stream_async(bool enabled) override {
        for (State& each : states_) {
            if (each.playback != nullptr) {
                each.playback->set_stream_async(enabled);
            }
        }
    }

    [[nodiscard]] std::size_t buffer_bytes() const override {
        std::size_t total = 0;
        for (const State& each : states_) {
            if (each.playback != nullptr) {
                total += each.playback->buffer_bytes();
            }
        }
        return total;
    }

    void start(double /*from_seconds*/) override {
        if (active_.load(std::memory_order_acquire)) {
            stop();
        }
        const int current = stream_->initial_clip;
        if (current < 0 || current >= clip_count()) {
            return;
        }
        active_.store(true, std::memory_order_release);
        queue(current, false, false);
    }

    void start_rt(double /*from_seconds*/) override {
        if (active_.load(std::memory_order_acquire)) {
            stop();
        }
        const int current = stream_->initial_clip;
        if (current < 0 || current >= clip_count()) {
            return;
        }
        active_.store(true, std::memory_order_release);
        queue(current, false, true);
    }

    void stop() override {
        if (!active_.load(std::memory_order_acquire)) {
            return;
        }
        active_.store(false, std::memory_order_release);
        for (State& state : states_) {
            state.playback->stop();
            state.reset_fade();
            state.active = false;
            state.auto_advance = -1;
            state.first_mix = true;
            state.pending.reset();
        }
        playback_current_ = -1;
        queued_ = -1;
        claiming_switch_ = false;
        switch_state_.fetch_and(~kClaimedMask, std::memory_order_seq_cst);
        publish_query_state();
    }

    [[nodiscard]] bool is_playing() const override {
        return active_.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool is_ready() const override {
        if (!active_.load(std::memory_order_acquire)) {
            return false;
        }
        const int cur = unpack_query_current(query_state_.load(std::memory_order_acquire));
        return cur >= 0 && cur < clip_count() &&
               states_[static_cast<std::size_t>(cur)].playback != nullptr &&
               states_[static_cast<std::size_t>(cur)].playback->is_ready();
    }

    [[nodiscard]] bool is_failed() const override {
        if (!active_.load(std::memory_order_acquire)) {
            return true;
        }
        const int cur = unpack_query_current(query_state_.load(std::memory_order_acquire));
        return cur < 0 || cur >= clip_count() ||
               states_[static_cast<std::size_t>(cur)].playback == nullptr ||
               states_[static_cast<std::size_t>(cur)].playback->is_failed();
    }

    [[nodiscard]] double position() const override {
        const int cur = unpack_query_current(query_state_.load(std::memory_order_acquire));
        return cur >= 0 && cur < clip_count() ? state(cur).playback->position() : 0.0;
    }

    int mix(Frame* buffer, float /*rate_scale*/, int frames) override {
        const std::uint64_t s_hint = switch_state_.load(std::memory_order_acquire);
        if (switch_claimed(s_hint) != 0U || switch_pending(s_hint) != 0U) {
#ifdef SLASH_AUDIO_TEST_HOOKS
            if (g_interactive_before_exchange_hook != nullptr) {
                g_interactive_before_exchange_hook(g_interactive_before_exchange_ctx);
            }
#endif
            std::uint64_t s = switch_state_.load(std::memory_order_seq_cst);
            if (switch_claimed(s) != 0U) {
                s = switch_state_.fetch_and(~kClaimedMask, std::memory_order_seq_cst) &
                    ~kClaimedMask;
            }
            const std::uint16_t pending = switch_pending(s);
            if (switch_claimed(s) == 0U && pending != 0U) {
                const std::uint64_t claimed_state =
                    pack_switch_state(next_switch_version(s), pending, 0U);
#ifdef SLASH_AUDIO_TEST_HOOKS
                if (g_interactive_before_claim_cas_hook != nullptr) {
                    g_interactive_before_claim_cas_hook(g_interactive_before_claim_cas_ctx);
                }
#endif
                if (switch_state_.compare_exchange_strong(
                        s, claimed_state, std::memory_order_seq_cst, std::memory_order_seq_cst)) {
#ifdef SLASH_AUDIO_TEST_HOOKS
                    if (g_interactive_after_claim_cas_hook != nullptr) {
                        g_interactive_after_claim_cas_hook(g_interactive_after_claim_cas_ctx);
                    }
#endif
                    const auto target = static_cast<int>(pending) - 1;
                    claiming_switch_ = true;
#ifdef SLASH_AUDIO_TEST_HOOKS
                    if (g_interactive_before_publish_claim_hook != nullptr) {
                        g_interactive_before_publish_claim_hook(
                            g_interactive_before_publish_claim_ctx);
                    }
#endif
                    publish_query_state();
#ifdef SLASH_AUDIO_TEST_HOOKS
                    if (g_interactive_exchange_hook != nullptr) {
                        g_interactive_exchange_hook(g_interactive_exchange_ctx);
                    }
#endif
                    if (target >= 0 && target != heading()) {
                        queue(target, false, true);
                    }
#ifdef SLASH_AUDIO_TEST_HOOKS
                    if (g_interactive_post_queue_hook != nullptr) {
                        g_interactive_post_queue_hook(g_interactive_post_queue_ctx);
                    }
#endif
                    claiming_switch_ = false;
                    publish_query_state();
                    switch_state_.fetch_and(~kClaimedMask, std::memory_order_seq_cst);
                }
            }
        }
        if (!active_.load(std::memory_order_acquire)) {
            return 0;
        }
        int done = 0;
        while (done < frames) {
            const int to_mix = std::min(frames - done, kBufferSize);
            mix_internal(to_mix);
            std::copy_n(mix_buffer_.begin(), to_mix, buffer + done);
            done += to_mix;
        }
        return frames;
    }

    void set_parameter(std::string_view name, const json::Value& value) override {
        if (name != "switch_to_clip" || !value.is_string()) {
            return;
        }
        const std::string& clip = value.as_string();
        if (clip.empty()) {
            std::uint64_t s = switch_state_.load(std::memory_order_seq_cst);
            for (;;) {
                const std::uint64_t next =
                    pack_switch_state(next_switch_version(s), switch_claimed(s), 0U);
                if (switch_state_.compare_exchange_weak(s, next, std::memory_order_seq_cst,
                                                        std::memory_order_seq_cst)) {
                    return;
                }
            }
        }
        for (int i = 0; i < clip_count(); ++i) {
            if (stream_->clips[static_cast<std::size_t>(i)].name == clip) {
                if (i >= 65535) {
                    return;
                }
                const auto code = static_cast<std::uint16_t>(i + 1);
                std::uint64_t s = switch_state_.load(std::memory_order_seq_cst);
                for (;;) {
                    const std::uint16_t claimed = switch_claimed(s);
                    const std::uint16_t pending = switch_pending(s);
#ifdef SLASH_AUDIO_TEST_HOOKS
                    if (g_interactive_between_loads_hook != nullptr) {
                        g_interactive_between_loads_hook(g_interactive_between_loads_ctx);
                    }
#endif
                    const std::uint64_t qs = query_state_.load(std::memory_order_seq_cst);
#ifdef SLASH_AUDIO_TEST_HOOKS
                    if (g_interactive_ctrl_hook != nullptr) {
                        g_interactive_ctrl_hook(g_interactive_ctrl_ctx);
                    }
#endif
                    if (claimed == 0U && !unpack_query_in_flight(qs) && i == query_heading(qs)) {
                        if (pending == 0U) {
                            return;
                        }
                        const std::uint64_t next =
                            pack_switch_state(next_switch_version(s), 0U, 0U);
                        if (switch_state_.compare_exchange_weak(s, next, std::memory_order_seq_cst,
                                                                std::memory_order_seq_cst)) {
                            return;
                        }
                        continue;
                    }
                    const std::uint64_t next =
                        pack_switch_state(next_switch_version(s), claimed, code);
                    if (switch_state_.compare_exchange_weak(s, next, std::memory_order_seq_cst,
                                                            std::memory_order_seq_cst)) {
                        return;
                    }
                }
            }
        }
    }

    [[nodiscard]] json::Value parameter(std::string_view name) const override {
        if (name != "switch_to_clip") {
            return {};
        }
        for (int attempt = 0; attempt < 4; ++attempt) {
            const std::uint64_t s = switch_state_.load(std::memory_order_seq_cst);
#ifdef SLASH_AUDIO_TEST_HOOKS
            if (g_interactive_query_hook != nullptr) {
                g_interactive_query_hook(g_interactive_query_ctx);
            }
#endif
            const std::uint64_t qs = query_state_.load(std::memory_order_seq_cst);
            const std::uint16_t pending = switch_pending(s);
            const std::uint16_t claimed = switch_claimed(s);
            if (claimed != 0U) {
                if (switch_state_.load(std::memory_order_seq_cst) != s) {
                    continue;
                }
                if (pending != 0U) {
                    return clip_name_value(static_cast<int>(pending) - 1);
                }
                return clip_name_value(static_cast<int>(claimed) - 1);
            }
            if (pending != 0U) {
                return clip_name_value(static_cast<int>(pending) - 1);
            }
            return clip_name_value(query_heading(qs));
        }
        const std::uint64_t s = switch_state_.load(std::memory_order_seq_cst);
        const std::uint64_t qs = query_state_.load(std::memory_order_seq_cst);
        const std::uint16_t pending = switch_pending(s);
        if (pending != 0U) {
            return clip_name_value(static_cast<int>(pending) - 1);
        }
        const std::uint16_t claimed = switch_claimed(s);
        if (claimed != 0U) {
            return clip_name_value(static_cast<int>(claimed) - 1);
        }
        return clip_name_value(query_heading(qs));
    }

    [[nodiscard]] std::string_view clip() const override {
        const int cur = unpack_query_current(query_state_.load(std::memory_order_acquire));
        return cur >= 0 && cur < clip_count()
                   ? std::string_view(stream_->clips[static_cast<std::size_t>(cur)].name)
                   : std::string_view{};
    }

    void take_clip_changes(std::vector<ClipChange>& changes) override {
        changes_.drain([&](std::uint64_t word0, std::uint64_t word1) {
            const InteractiveChangeEvent event = unpack_interactive_event(word0, word1);
            changes.push_back({
                .clip = event.clip >= 0 && event.clip < clip_count() ? clip_at(event.clip).name
                                                                     : std::string(),
                .from = event.from >= 0 && event.from < clip_count() ? clip_at(event.from).name
                                                                     : std::string(),
                .transition = event.transition,
                .filler = event.filler,
                .automatic = event.automatic,
                .waited = event.waited,
            });
        });
    }

private:
    static constexpr int kBufferSize = 1024;
    static constexpr std::size_t kMaxChanges = 64;

    struct Pending {
        int from = -1;
        int transition = -1;
        bool filler = false;
        bool automatic = false;
        std::int64_t asked = 0;
    };

    struct State {
        const Stream* stream = nullptr;
        std::unique_ptr<Playback> playback;
        bool active = false;
        double fade_wait = 0;
        double fade_volume = 1.0;
        double fade_speed = 0;
        int auto_advance = -1;
        bool first_mix = true;
        double previous_position = 0;
        std::optional<Pending> pending;

        void reset_fade() {
            fade_wait = 0;
            fade_volume = 1.0;
            fade_speed = 0;
        }
    };

    [[nodiscard]] int clip_count() const { return static_cast<int>(states_.size()); }
    State& state(int index) { return states_[static_cast<std::size_t>(index)]; }
    [[nodiscard]] const State& state(int index) const {
        return states_[static_cast<std::size_t>(index)];
    }
    [[nodiscard]] const StreamFile::Clip& clip_at(int index) const {
        return stream_->clips[static_cast<std::size_t>(index)];
    }
    [[nodiscard]] int heading() const { return queued_ != -1 ? queued_ : playback_current_; }
    [[nodiscard]] json::Value clip_name_value(int idx) const {
        return idx >= 0 && idx < clip_count()
                   ? json::Value(stream_->clips[static_cast<std::size_t>(idx)].name)
                   : json::Value("");
    }
    void publish_query_state() noexcept {
        query_state_.store(pack_query_state(playback_current_, queued_, claiming_switch_),
                           std::memory_order_seq_cst);
    }

    void queue(int to_clip, bool is_auto_advance, bool from_rt = false) {
        if (to_clip < 0 || to_clip >= clip_count()) {
            return;
        }
        queued_ = to_clip;
        if (playback_current_ == -1) {
            State& start_state = state(to_clip);
            start_state.active = true;
            start_state.fade_wait = 0;
            start_state.fade_volume = 1.0;
            start_state.fade_speed = 0;
            start_state.first_mix = true;
            start_state.pending = Pending{.asked = mixed_frames_};
            if (from_rt) {
                start_state.playback->start_rt(0);
            } else {
                start_state.playback->start(0);
            }
            playback_current_ = to_clip;
            publish_query_state();
            const StreamFile::Clip& clip = clip_at(to_clip);
            if (clip.auto_advance == AutoAdvance::Enabled && clip.next_clip >= 0 &&
                clip.next_clip < clip_count() && clip.next_clip != to_clip) {
                start_state.auto_advance = clip.next_clip;
            }
            return;
        }
        publish_query_state();

        for (int i = 0; i < clip_count(); ++i) {
            if (i == playback_current_ || i == to_clip) {
                continue;
            }
            State& waiting = state(i);
            if (waiting.active && waiting.fade_wait > 0) {
                waiting.playback->stop();
                waiting.reset_fade();
                waiting.active = false;
                waiting.pending.reset();
            }
        }

        State& from_state = state(playback_current_);
        State& to_state = state(to_clip);
        const int rule = transition_index(stream_->transitions, playback_current_, to_clip);
        StreamFile::Transition transition = stream_->transition(playback_current_, to_clip);
        const Pending pending{.from = playback_current_,
                              .transition = rule,
                              .automatic = is_auto_advance,
                              .asked = mixed_frames_};

        if (transition.fade_mode == FadeMode::Automatic) {
            transition.fade_mode =
                transition.to_time == TransitionTo::Start ? FadeMode::Out : FadeMode::Cross;
        }
        if (is_auto_advance) {
            transition.from_time = TransitionFrom::End;
            if (transition.to_time == TransitionTo::SamePosition) {
                transition.to_time = TransitionTo::Start;
            }
        }

        const auto current_pos = static_cast<float>(from_state.playback->position());
        float src_fade_wait = 0;
        float dst_seek_to = 0;
        float fade_speed = 0;
        bool src_no_loop = false;
        const float fade_beats = std::max(transition.fade_beats, 0.001F);

        if (from_state.stream->bpm() != 0.0) {
            const float beat_sec = 60 / static_cast<float>(from_state.stream->bpm());
            switch (transition.from_time) {
            case TransitionFrom::Immediate:
                src_fade_wait = 0;
                break;
            case TransitionFrom::NextBeat:
                src_fade_wait = beat_sec - std::fmod(current_pos, beat_sec);
                break;
            case TransitionFrom::NextBar:
                if (from_state.stream->bar_beats() > 0) {
                    const float bar_sec =
                        beat_sec * static_cast<float>(from_state.stream->bar_beats());
                    src_fade_wait = bar_sec - std::fmod(current_pos, bar_sec);
                } else {
                    src_fade_wait = 0;
                }
                break;
            case TransitionFrom::End: {
                const float end =
                    from_state.stream->beat_count() > 0
                        ? static_cast<float>(from_state.stream->beat_count()) * beat_sec
                        : static_cast<float>(from_state.stream->length());
                src_fade_wait = end == 0 ? 0 : std::max(end - current_pos, 0.0F);
                src_no_loop = !from_state.stream->has_loop();
                break;
            }
            }
            fade_speed = 1.0F / (fade_beats * beat_sec);
        } else {
            if (transition.from_time == TransitionFrom::End && from_state.stream->length() > 0) {
                src_fade_wait =
                    std::max(static_cast<float>(from_state.stream->length()) - current_pos, 0.0F);
                src_no_loop = !from_state.stream->has_loop();
            } else {
                src_fade_wait = 0;
            }
            fade_speed = 1.0F / fade_beats;
        }

        if (transition.to_time == TransitionTo::PreviousPosition &&
            to_state.stream->length() > 0.0) {
            dst_seek_to = static_cast<float>(to_state.previous_position);
        } else if (transition.to_time == TransitionTo::SamePosition &&
                   transition.from_time != TransitionFrom::End && to_state.stream->length() > 0.0) {
            dst_seek_to = current_pos + src_fade_wait;
            if (static_cast<double>(dst_seek_to) > beat_length(*to_state.stream)) {
                dst_seek_to = 0;
            }
        } else {
            dst_seek_to = 0.0;
        }

        if (transition.fade_mode == FadeMode::Disabled || transition.fade_mode == FadeMode::In) {
            if (src_no_loop) {
                from_state.fade_wait = 0;
                from_state.fade_speed = 0;
            } else {
                from_state.fade_wait = src_fade_wait;
                from_state.fade_speed = 1.0 / -0.001;
            }
        } else {
            from_state.fade_wait = src_fade_wait;
            from_state.fade_speed = -fade_speed;
        }

        if (from_rt) {
            to_state.playback->start_rt(dst_seek_to);
        } else {
            to_state.playback->start(dst_seek_to);
        }
        to_state.active = true;
        to_state.fade_volume = 0.0;
        to_state.first_mix = true;

        int auto_advance_to = -1;
        const StreamFile::Clip& to = clip_at(to_clip);
        const bool use_filler = transition.filler_clip >= 0;
        if (to.auto_advance == AutoAdvance::Enabled) {
            const int next_clip = to.next_clip;
            if (next_clip >= 0 && next_clip < clip_count() && next_clip != to_clip &&
                (!use_filler || next_clip != transition.filler_clip)) {
                auto_advance_to = next_clip;
            }
        }
        if (transition.hold_previous) {
            return_memory_ = playback_current_;
        }
        if (return_memory_ != -1 && to.auto_advance == AutoAdvance::ReturnToHold) {
            auto_advance_to = return_memory_;
            return_memory_ = -1;
        }

        const bool fade_in =
            transition.fade_mode != FadeMode::Disabled && transition.fade_mode != FadeMode::Out;
        if (use_filler && transition.filler_clip < clip_count() &&
            playback_current_ != transition.filler_clip && to_clip != transition.filler_clip) {
            State& filler_state = state(transition.filler_clip);
            if (from_rt) {
                filler_state.playback->start_rt(0);
            } else {
                filler_state.playback->start(0);
            }
            filler_state.active = true;
            filler_state.fade_volume = 1.0;
            filler_state.fade_speed = 0.0;
            filler_state.fade_wait = src_fade_wait;
            filler_state.first_mix = true;
            filler_state.pending = pending;
            filler_state.pending->filler = true;
            to_state.pending = pending;
            to_state.pending->from = transition.filler_clip;
            const auto filler_end = static_cast<float>(beat_length(*filler_state.stream));
            if (fade_in) {
                to_state.fade_volume = 0.0;
                to_state.fade_speed = fade_speed;
            } else {
                to_state.fade_volume = 1.0;
                to_state.fade_speed = 0.0;
            }
            to_state.fade_wait = src_fade_wait + filler_end;
        } else {
            to_state.pending = pending;
            to_state.fade_wait = src_fade_wait;
            if (fade_in) {
                to_state.fade_volume = 0.0;
                to_state.fade_speed = fade_speed;
            } else {
                to_state.fade_volume = 1.0;
                to_state.fade_speed = 0.0;
            }
            to_state.auto_advance = auto_advance_to;
        }
    }

    void record(int clip, const Pending& pending, std::int64_t frame) {
        const InteractiveChangeEvent event{
            .clip = clip,
            .from = pending.from,
            .transition = pending.transition,
            .filler = pending.filler,
            .automatic = pending.automatic,
            .waited = static_cast<double>(frame - pending.asked) / mix_rate_,
        };
        changes_.push(pack_interactive_word0(event), std::bit_cast<std::uint64_t>(event.waited));
    }

    void mix_internal(int frames) {
        std::fill_n(mix_buffer_.begin(), frames, Frame{});
        bool any_active = false;
        for (int i = 0; i < clip_count(); ++i) {
            if (!state(i).active) {
                continue;
            }
            mix_internal_state(i, frames);
            any_active = state(i).active || any_active;
        }
        if (!any_active) {
            active_.store(false, std::memory_order_release);
            playback_current_ = -1;
            queued_ = -1;
            publish_query_state();
        }
        mixed_frames_ += frames;
    }

    void mix_internal_state(int index, int frames) {
        State& each = state(index);
        const double frame_inc = 1.0 / mix_rate_;
        int from_frame = 0;
        int queue_next = -1;

        if (each.first_mix) {
            const double mix_time = frames * frame_inc;
            if (each.fade_wait < mix_time) {
                from_frame = std::clamp(static_cast<int>(each.fade_wait * mix_rate_), 0, frames);
                each.fade_wait = 0;
                if (each.fade_speed == 0.0) {
                    queue_next = each.auto_advance;
                }
                playback_current_ = index;
                if (queued_ == index) {
                    queued_ = -1;
                }
                publish_query_state();
                each.first_mix = false;
                if (each.pending) {
                    record(index, *each.pending, mixed_frames_ + from_frame);
                    each.pending.reset();
                }
            } else {
                each.fade_wait -= mix_time;
                return;
            }
        }

        each.previous_position = each.playback->position();
        std::fill_n(temp_buffer_.begin(), from_frame, Frame{});
        static_cast<void>(
            each.playback->mix(temp_buffer_.data() + from_frame, 1.0F, frames - from_frame));

        double frame_fade_inc = each.fade_speed * frame_inc;
        for (int i = from_frame; i < frames; ++i) {
            if (each.fade_wait != 0.0) {
                each.fade_wait -= frame_inc;
                if (each.fade_wait < 0.0) {
                    each.fade_wait = 0.0;
                }
            } else if (frame_fade_inc > 0) {
                each.fade_volume += frame_fade_inc;
                if (each.fade_volume >= 1.0) {
                    each.fade_speed = 0.0;
                    frame_fade_inc = 0.0;
                    each.fade_volume = 1.0;
                    queue_next = each.auto_advance;
                }
            } else if (frame_fade_inc < 0.0) {
                each.fade_volume += frame_fade_inc;
                if (each.fade_volume <= 0.0) {
                    each.fade_speed = 0.0;
                    each.fade_volume = 0.0;
                    each.playback->stop();
                    break;
                }
            }
            mix_buffer_[static_cast<std::size_t>(i)] +=
                temp_buffer_[static_cast<std::size_t>(i)] * static_cast<float>(each.fade_volume);
            each.previous_position += frame_inc;
        }

        if (!each.playback->is_playing()) {
            each.active = false;
        }
        if (queue_next != -1) {
            queue(queue_next, true, true);
        }
    }

    std::shared_ptr<const Interactive> stream_;
    int mix_rate_;
    std::vector<State> states_;
    std::array<Frame, kBufferSize> mix_buffer_{};
    std::array<Frame, kBufferSize> temp_buffer_{};
    int playback_current_ = -1;
    int queued_ = -1;
    bool claiming_switch_ = false;
    std::atomic<std::uint64_t> switch_state_{0};
    std::atomic<std::uint64_t> query_state_{pack_query_state(-1, -1)};
    std::atomic<bool> active_{false};
    int return_memory_ = -1;
    std::int64_t mixed_frames_ = 0;
    LatestEventRing<kMaxChanges> changes_;
};

class InteractiveStream final : public Stream {
public:
    explicit InteractiveStream(std::shared_ptr<const Interactive> data) : data_(std::move(data)) {}

    [[nodiscard]] std::unique_ptr<Playback> instantiate(int mix_rate,
                                                        std::uint32_t random) const override {
        return std::make_unique<InteractivePlayback>(data_, mix_rate, random);
    }
    [[nodiscard]] double length() const override { return 0.0; }
    [[nodiscard]] bool is_monophonic() const override { return true; }

private:
    std::shared_ptr<const Interactive> data_;
};

}

#ifdef SLASH_AUDIO_TEST_HOOKS
namespace detail {
void set_interactive_before_exchange_hook_for_testing(void (*fn)(void*), void* ctx) noexcept {
    g_interactive_before_exchange_hook = fn;
    g_interactive_before_exchange_ctx = ctx;
}
void set_interactive_before_claim_cas_hook_for_testing(void (*fn)(void*), void* ctx) noexcept {
    g_interactive_before_claim_cas_hook = fn;
    g_interactive_before_claim_cas_ctx = ctx;
}
void set_interactive_after_claim_cas_hook_for_testing(void (*fn)(void*), void* ctx) noexcept {
    g_interactive_after_claim_cas_hook = fn;
    g_interactive_after_claim_cas_ctx = ctx;
}
void set_interactive_before_publish_claim_hook_for_testing(void (*fn)(void*), void* ctx) noexcept {
    g_interactive_before_publish_claim_hook = fn;
    g_interactive_before_publish_claim_ctx = ctx;
}
void set_interactive_exchange_hook_for_testing(void (*fn)(void*), void* ctx) noexcept {
    g_interactive_exchange_hook = fn;
    g_interactive_exchange_ctx = ctx;
}
void set_interactive_ctrl_hook_for_testing(void (*fn)(void*), void* ctx) noexcept {
    g_interactive_ctrl_hook = fn;
    g_interactive_ctrl_ctx = ctx;
}
void set_interactive_between_loads_hook_for_testing(void (*fn)(void*), void* ctx) noexcept {
    g_interactive_between_loads_hook = fn;
    g_interactive_between_loads_ctx = ctx;
}
void set_interactive_post_queue_hook_for_testing(void (*fn)(void*), void* ctx) noexcept {
    g_interactive_post_queue_hook = fn;
    g_interactive_post_queue_ctx = ctx;
}
void set_interactive_query_hook_for_testing(void (*fn)(void*), void* ctx) noexcept {
    g_interactive_query_hook = fn;
    g_interactive_query_ctx = ctx;
}
}
#endif

int transition_index(std::span<const StreamFile::Transition> transitions, int from, int to) {
    for (const auto& [want_from, want_to] :
         std::array<std::pair<int, int>, 4>{{{from, to}, {from, -1}, {-1, to}, {-1, -1}}}) {
        for (std::size_t i = 0; i < transitions.size(); ++i) {
            if (transitions[i].from_clip == want_from && transitions[i].to_clip == want_to) {
                return static_cast<int>(i);
            }
        }
    }
    return -1;
}

std::shared_ptr<const Stream> playlist_stream(std::vector<std::shared_ptr<const Stream>> streams,
                                              const StreamFile& settings) {
    return std::make_shared<PlaylistStream>(std::move(streams), settings);
}

std::shared_ptr<const Stream>
synchronized_stream(std::vector<std::shared_ptr<const Stream>> streams,
                    const StreamFile& settings) {
    return std::make_shared<SynchronizedStream>(std::move(streams), settings);
}

std::shared_ptr<const Stream> interactive_stream(std::vector<std::shared_ptr<const Stream>> clips,
                                                 const StreamFile& settings) {
    auto data = std::make_shared<Interactive>();
    data->streams = std::move(clips);
    data->clips = settings.clips;
    data->clips.resize(data->streams.size());
    data->transitions = settings.transitions;
    data->initial_clip = settings.initial_clip;
    return std::make_shared<InteractiveStream>(std::move(data));
}

}
