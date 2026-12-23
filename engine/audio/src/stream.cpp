// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#include "sound_io.hpp"
#include "video_audio_stream.hpp"

#include "slash/audio/audio.hpp"
#include "slash/audio/sound_graph.hpp"
#include "slash/audio/spsc_ring.hpp"
#include "slash/video/video.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <limits>
#include <miniaudio.h>
#include <optional>
#include <utility>

namespace slash::audio {

namespace {

#ifdef SLASH_AUDIO_TEST_HOOKS
thread_local void (*g_generator_mix_hook)(void*, std::size_t) = nullptr;
thread_local void* g_generator_mix_ctx = nullptr;
thread_local void (*g_generator_stage_hook)(void*, int) = nullptr;
thread_local void* g_generator_stage_ctx = nullptr;
thread_local void (*g_generator_start_hook)(void*) = nullptr;
thread_local void* g_generator_start_ctx = nullptr;
thread_local void (*g_poly_before_dequeue_hook)(void*) = nullptr;
thread_local void* g_poly_before_dequeue_ctx = nullptr;
thread_local void (*g_microphone_refill_hook)(void*) = nullptr;
thread_local void* g_microphone_refill_ctx = nullptr;
thread_local void (*g_stream_rt_op_hook)(void*, detail::StreamRtOp) = nullptr;
thread_local void* g_stream_rt_op_ctx = nullptr;
thread_local void (*g_stream_after_req_gen_hook)(void*, std::uint64_t) = nullptr;
thread_local void* g_stream_after_req_gen_ctx = nullptr;
thread_local void (*g_stream_before_fill_hook)(void*) = nullptr;
thread_local void* g_stream_before_fill_ctx = nullptr;
#endif

float next_random(std::uint32_t& state) {
    state ^= state << 13U;
    state ^= state >> 17U;
    state ^= state << 5U;
    return static_cast<float>(state >> 8U) / 16777216.0F;
}

class Resampled : public Playback {
public:
    explicit Resampled(int mix_rate) : mix_rate_(mix_rate) {}

    int mix(Frame* buffer, float rate_scale, int frames) override {
        const auto target_rate = static_cast<float>(mix_rate_);
        const auto mix_increment = static_cast<std::uint64_t>(
            ((stream_rate() * rate_scale) / static_cast<double>(target_rate)) *
            static_cast<double>(kFpLen));
        int mixed_frames_total = -1;
        int i = 0;
        for (; i < frames; ++i) {
            const auto idx = static_cast<std::uint32_t>(kCubicHistory + (mix_offset_ >> kFpBits));
            const float mu = static_cast<float>(mix_offset_ & kFpMask) / static_cast<float>(kFpLen);
            const Frame y0 = internal_[idx - 3];
            const Frame y1 = internal_[idx - 2];
            const Frame y2 = internal_[idx - 1];
            const Frame y3 = internal_[idx - 0];
            if (static_cast<int>(idx) >= internal_end_ && internal_end_ >= 0) {
                mixed_frames_total = i;
                std::fill_n(buffer + i, frames - i, Frame{});
                break;
            }
            const float mu2 = mu * mu;
            const float h11 = mu2 * (mu - 1);
            const float z = mu2 - h11;
            const float h01 = z - h11;
            const float h10 = mu - z;
            buffer[i].left = y1.left + (y2.left - y1.left) * h01 +
                             ((y2.left - y0.left) * h10 + (y3.left - y1.left) * h11) * 0.5F;
            buffer[i].right = y1.right + (y2.right - y1.right) * h01 +
                              ((y2.right - y0.right) * h10 + (y3.right - y1.right) * h11) * 0.5F;
            mix_offset_ += mix_increment;
            while ((mix_offset_ >> kFpBits) >= kInternalLen) {
                on_resample_wrap();
                for (int k = 0; k < kCubicHistory; ++k) {
                    internal_[static_cast<std::size_t>(k)] =
                        internal_[static_cast<std::size_t>(k) + kInternalLen];
                }
                const int mixed = mix_internal(internal_.data() + kCubicHistory, kInternalLen);
                if (internal_end_ >= 0) {
                    internal_end_ = std::max(0, internal_end_ - kInternalLen);
                } else if (mixed != kInternalLen) {
                    internal_end_ = kCubicHistory + mixed + kCubicDelay;
                }
                mix_offset_ -= static_cast<std::uint64_t>(kInternalLen) << kFpBits;
            }
        }
        if (mixed_frames_total == -1 && i == frames) {
            mixed_frames_total = frames;
        }
        if (mixed_frames_total < frames) {
            last_valid_frames_.store(mixed_frames_total, std::memory_order_relaxed);
        } else if (internal_end_ >= 0) {
            last_valid_frames_.store(frames, std::memory_order_relaxed);
        } else {
            last_valid_frames_.store(-1, std::memory_order_relaxed);
        }
        return mixed_frames_total;
    }

    [[nodiscard]] int mix_valid_frames() const override {
        return last_valid_frames_.load(std::memory_order_relaxed);
    }

protected:
    static constexpr int kCubicDelay = 2;
    static constexpr std::size_t kResampleHistory = 4;
    static constexpr std::size_t kResampleInternalLen = 128;
    static constexpr std::size_t kResampleTotalSlots = kResampleInternalLen + kResampleHistory;

    virtual void on_resample_wrap() {}

    void set_last_valid_frames(int value) noexcept {
        last_valid_frames_.store(value, std::memory_order_relaxed);
    }

    void clear_internal_slot(std::size_t idx) noexcept { internal_[idx] = {}; }
    [[nodiscard]] Frame* internal_slot_ptr(std::size_t idx) noexcept { return &internal_[idx]; }

    [[nodiscard]] bool has_buffered_samples() const noexcept {
        return internal_end_ < 0 ||
               static_cast<int>(kCubicHistory + (mix_offset_ >> kFpBits)) < internal_end_;
    }

    void begin_resample() {
        for (int k = 0; k < kCubicHistory; ++k) {
            internal_[static_cast<std::size_t>(k)] = {};
        }
        static_cast<void>(mix_internal(internal_.data() + kCubicHistory, kInternalLen));
        mix_offset_ = 0;
    }

    void begin_resample_fresh() {
        internal_.fill({});
        mix_offset_ = 0;
        internal_end_ = -1;
        last_valid_frames_.store(-1, std::memory_order_relaxed);
        const int mixed = mix_internal(internal_.data() + kCubicHistory, kInternalLen);
        if (mixed == 0) {
            internal_end_ = 0;
        } else if (mixed != kInternalLen) {
            internal_end_ = kCubicHistory + mixed + kCubicDelay;
        } else {
            internal_end_ = -1;
        }
    }

    [[nodiscard]] std::size_t current_resample_index() const noexcept {
        return std::min<std::size_t>(static_cast<std::size_t>(mix_offset_ >> kFpBits),
                                     kInternalLen);
    }

    void clear_resample_int_offset() noexcept { mix_offset_ &= kFpMask; }
    void reset_resample_end() { internal_end_ = -1; }

    void clear_resample_state() noexcept {
        internal_.fill({});
        mix_offset_ = 0;
        internal_end_ = -1;
        last_valid_frames_.store(-1, std::memory_order_relaxed);
    }

    virtual int mix_internal(Frame* buffer, int frames) = 0;
    [[nodiscard]] virtual float stream_rate() const = 0;

private:
    static constexpr int kFpBits = 16;
    static constexpr std::uint64_t kFpLen = 1ULL << kFpBits;
    static constexpr std::uint64_t kFpMask = kFpLen - 1;
    static constexpr int kInternalLen = 128;
    static constexpr int kCubicHistory = 4;

    std::array<Frame, kInternalLen + kCubicHistory> internal_{};
    int internal_end_ = -1;
    std::atomic<int> last_valid_frames_{-1};
    std::uint64_t mix_offset_ = 0;
    int mix_rate_;
};

class PcmPlayback final : public Resampled {
public:
    PcmPlayback(std::shared_ptr<const Sound> sound, const StreamFile& settings, int mix_rate)
        : Resampled(mix_rate), sound_(std::move(sound)), loop_mode_(settings.loop_mode),
          loop_begin_(std::clamp<std::int64_t>(settings.loop_begin, 0, sound_->frames)),
          loop_end_(settings.loop_end < 0 ? sound_->frames
                                          : std::min(settings.loop_end, sound_->frames)) {
        if (loop_end_ <= loop_begin_) {
            loop_mode_ = LoopMode::Disabled;
        }
    }

    void start(double from_seconds) override {
        seek(from_seconds);
        sign_ = 1;
        active_.store(!sound_->samples.empty(), std::memory_order_release);
        begin_resample_fresh();
        primed_ready_.store(!sound_->samples.empty() &&
                                (active_.load(std::memory_order_acquire) || has_buffered_samples()),
                            std::memory_order_release);
    }
    void stop() override {
        active_.store(false, std::memory_order_release);
        primed_ready_.store(false, std::memory_order_release);
    }
    [[nodiscard]] bool is_playing() const override {
        return active_.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool is_ready() const override {
        return primed_ready_.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool is_failed() const override {
        return !primed_ready_.load(std::memory_order_acquire);
    }
    int mix(Frame* buffer, float rate_scale, int frames) override {
        if (!primed_ready_.load(std::memory_order_acquire)) {
            std::fill_n(buffer, frames, Frame{});
            set_last_valid_frames(0);
            return 0;
        }
        const int mixed = Resampled::mix(buffer, rate_scale, frames);
        if (mixed < frames) {
            primed_ready_.store(false, std::memory_order_release);
        }
        return mixed;
    }
    [[nodiscard]] double position() const override {
        return published_position_.load(std::memory_order_relaxed);
    }

private:
    void publish_position() noexcept {
        published_position_.store(static_cast<double>(offset_) / sound_->mix_rate,
                                  std::memory_order_relaxed);
    }

    void seek(double seconds) {
        const double max = sound_->length();
        if (seconds < 0) {
            seconds = 0;
        } else if (seconds >= max) {
            seconds = max - 0.001;
        }
        offset_ = static_cast<std::int64_t>(seconds * sound_->mix_rate);
        publish_position();
    }

    void decode(Frame* dst, std::int8_t increment, std::int32_t amount) {
        const float* data = sound_->samples.data();
        const bool stereo = sound_->channels == 2;
        while (amount > 0) {
            --amount;
            if (offset_ >= 0 && offset_ < sound_->frames) {
                const std::int64_t pos = stereo ? offset_ * 2 : offset_;
                dst->left = data[pos];
                dst->right = stereo ? data[pos + 1] : dst->left;
            } else {
                *dst = {};
            }
            ++dst;
            offset_ += increment;
        }
    }

    int mix_internal(Frame* buffer, int frames) override {
        if (sound_->samples.empty() || !active_.load(std::memory_order_acquire)) {
            std::fill(buffer, buffer + frames, Frame{});
            return 0;
        }
        const std::int64_t len = sound_->frames;
        std::int32_t todo = frames;
        if (loop_mode_ == LoopMode::Backward) {
            sign_ = -1;
        }
        Frame* dst = buffer;
        while (todo > 0) {
            const detail::WavCursorStep step =
                detail::wav_next_step(offset_, static_cast<std::int8_t>(sign_ < 0 ? -1 : 1), len,
                                      loop_mode_, loop_begin_, loop_end_, todo);
            if (step.eof || step.take <= 0) {
                active_.store(false, std::memory_order_release);
                break;
            }
            offset_ = step.next_offset;
            sign_ = step.next_sign < 0 ? -1 : 1;
            const auto target = static_cast<std::int32_t>(step.take);
            todo -= target;
            decode(dst, static_cast<std::int8_t>(sign_), target);
            dst += target;
        }
        publish_position();
        if (todo > 0) {
            std::fill(buffer + (frames - todo), buffer + frames, Frame{});
            return frames - todo;
        }
        return frames;
    }

    [[nodiscard]] float stream_rate() const override {
        return static_cast<float>(sound_->mix_rate);
    }

    std::shared_ptr<const Sound> sound_;
    LoopMode loop_mode_;
    std::int64_t loop_begin_;
    std::int64_t loop_end_;
    std::int64_t offset_ = 0;
    std::atomic<double> published_position_{0.0};
    int sign_ = 1;
    std::atomic<bool> active_{false};
    std::atomic<bool> primed_ready_{false};
};

class StreamingPlayback final : public Resampled {
public:
    StreamingPlayback(std::shared_ptr<const Sound> sound, StreamFile settings, int mix_rate,
                      detail::VideoAudioOpener video_opener = nullptr)
        : Resampled(mix_rate), sound_(std::move(sound)),
          core_(std::make_shared<detail::StreamCore>(sound_, std::move(settings),
                                                     std::move(video_opener))),
          loop_mode_(core_->loop_mode()), loop_begin_(core_->loop_begin()),
          loop_end_(core_->loop_end()),
          loop_offset_frame_(static_cast<std::int64_t>(std::max(0.0, core_->loop_offset()) *
                                                       static_cast<double>(sound_->mix_rate))) {
        if (loop_offset_frame_ >= sound_->frames) {
            loop_offset_frame_ = 0;
        }
    }

    ~StreamingPlayback() override {
        core_->mark_eof_from_stop();
        core_->close();
    }
    StreamingPlayback(const StreamingPlayback&) = delete;
    StreamingPlayback& operator=(const StreamingPlayback&) = delete;
    StreamingPlayback(StreamingPlayback&&) = delete;
    StreamingPlayback& operator=(StreamingPlayback&&) = delete;

    void attach(Server& server) override {
        pool_ = server.stream_decoder_pool();
        core_->set_async(server.real_time());
        if (pool_ != nullptr) {
            pool_->register_stream(core_);
        }
        std::uint64_t cur = active_word_.load(std::memory_order_acquire);
        for (;;) {
            if ((cur & kServerOwnedBit) != 0U) {
                return;
            }
            if (active_word_.compare_exchange_weak(cur, cur | kServerOwnedBit,
                                                   std::memory_order_seq_cst,
                                                   std::memory_order_acquire)) {
                return;
            }
        }
    }

    void set_stream_async(bool enabled) override {
        core_->set_async(enabled);
        if (!enabled) {
            finish_pending_if_active();
        }
    }

    void start(double from_seconds) override {
        std::uint64_t gen = 0;
        if (!begin_generation(from_seconds, gen)) {
            return;
        }
        if (core_->is_async()) {
            constexpr std::int64_t kSyncStartVorbisLimit =
                static_cast<std::int64_t>(detail::StreamCore::kSeekChunkFrames) * 4;
            std::int64_t start_frame = 0;
            const detail::StreamCore::StartSyncResult prep = core_->start_seek_sync_bounded(
                gen, from_seconds, kSyncStartVorbisLimit, start_frame);
            if (prep == detail::StreamCore::StartSyncResult::Error) {
                failed_on_mix_.store(true, std::memory_order_release);
                deactivate_generation(gen);
                core_->mark_eof_from_stop();
                return;
            }
            if (prep == detail::StreamCore::StartSyncResult::Ready) {
                publish_init_clock(gen, start_frame);
            }
            core_->clear_stop_flag();
            if (pool_ != nullptr) {
                pool_->notify();
            }
            return;
        }
        std::int64_t start_frame = 0;
        const bool ok = core_->start_seek_sync(gen, from_seconds, start_frame);
        if (!ok) {
            failed_on_mix_.store(true, std::memory_order_release);
            deactivate_generation(gen);
            core_->mark_eof_from_stop();
            return;
        }
        core_->clear_stop_flag();
        publish_init_clock(gen, start_frame);
    }

    void start_rt(double from_seconds) override {
        if (!core_->is_async()) {
            start(from_seconds);
            return;
        }
        std::uint64_t gen = 0;
        if (!begin_generation(from_seconds, gen)) {
            return;
        }
        core_->request_seek_async(gen, from_seconds);
        core_->clear_stop_flag();
    }

    void stop() override {
        std::uint64_t cur = active_word_.load(std::memory_order_acquire);
        for (;;) {
            const std::uint64_t next_gen = next_generation(gen_of(cur));
            const std::uint64_t keep = cur & (kServerOwnedBit | kRetiredBit);
            const std::uint64_t next = (next_gen << kGenShift) | keep;
            if (active_word_.compare_exchange_weak(cur, next, std::memory_order_seq_cst,
                                                   std::memory_order_acquire)) {
                break;
            }
        }
        core_->mark_eof_from_stop();
    }

    [[nodiscard]] bool is_playing() const override {
        return (active_word_.load(std::memory_order_acquire) & kActiveBit) != 0U;
    }

    [[nodiscard]] bool is_ready() const override {
        const std::uint64_t word = active_word_.load(std::memory_order_acquire);
        if ((word & kActiveBit) == 0U) {
            return false;
        }
        const std::uint64_t gen = gen_of(word);
        if (core_->has_error_for(gen)) {
            return false;
        }
        return core_->published_gen() == gen;
    }

    [[nodiscard]] bool is_failed() const override {
        const std::uint64_t word = active_word_.load(std::memory_order_acquire);
        if ((word & kActiveBit) == 0U) {
            return true;
        }
        return core_->has_error_for(gen_of(word));
    }

    [[nodiscard]] bool has_error() const noexcept override {
        return failed_on_mix_.load(std::memory_order_acquire) ||
               core_->has_error_for(gen_of(active_word_.load(std::memory_order_acquire)));
    }

    [[nodiscard]] std::string error_message() const override { return core_->error_message(); }

    [[nodiscard]] double position() const override {
        const std::uint64_t expected_gen = gen_of(active_word_.load(std::memory_order_acquire));
        if (expected_gen == 0U) {
            return 0.0;
        }
        for (int attempt = 0; attempt < 8; ++attempt) {
            const std::uint64_t s1 = clock_seq_.load(std::memory_order_acquire);
            if ((s1 & 1U) != 0U) {
                continue;
            }
            const std::uint64_t gen = clock_gen_.load(std::memory_order_relaxed);
            const std::uint64_t pos_bits = clock_pos_bits_.load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (clock_seq_.load(std::memory_order_relaxed) == s1) {
                if (gen_of(active_word_.load(std::memory_order_acquire)) != expected_gen) {
                    return 0.0;
                }
                if (gen == expected_gen) {
                    return std::bit_cast<double>(pos_bits);
                }
                break;
            }
        }
        const std::uint64_t init = init_clock_.load(std::memory_order_acquire);
        if ((init >> kInitFrameBits) == (expected_gen & kInitGenMask) &&
            gen_of(active_word_.load(std::memory_order_acquire)) == expected_gen &&
            sound_->mix_rate > 0) {
            return static_cast<double>(init & kInitFrameMask) /
                   static_cast<double>(sound_->mix_rate);
        }
        return 0.0;
    }

    [[nodiscard]] int loop_count() const override {
        const std::uint64_t expected_gen = gen_of(active_word_.load(std::memory_order_acquire));
        if (expected_gen == 0U) {
            return 0;
        }
        for (int attempt = 0; attempt < 8; ++attempt) {
            const std::uint64_t s1 = clock_seq_.load(std::memory_order_acquire);
            if ((s1 & 1U) != 0U) {
                continue;
            }
            const std::uint64_t gen = clock_gen_.load(std::memory_order_relaxed);
            const int loops = clock_loops_.load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (clock_seq_.load(std::memory_order_relaxed) == s1) {
                if (gen != expected_gen ||
                    gen_of(active_word_.load(std::memory_order_acquire)) != expected_gen) {
                    return 0;
                }
                return loops;
            }
        }
        return 0;
    }

    [[nodiscard]] std::uint64_t reset_epoch() const override {
        return gen_of(active_word_.load(std::memory_order_acquire));
    }

    [[nodiscard]] std::uint64_t produced_epoch() const override { return produced_epoch_; }

    bool try_retire_on_short_mix() override {
        std::uint64_t expected = last_short_word_;
        if ((expected & kActiveBit) != 0U) {
            return false;
        }
        const std::uint64_t desired = expected | kRetiredBit;
        return active_word_.compare_exchange_strong(expected, desired, std::memory_order_seq_cst,
                                                    std::memory_order_acquire);
    }

    [[nodiscard]] std::size_t buffer_bytes() const override { return core_->buffer_bytes(); }

    int mix(Frame* buffer, float rate_scale, int frames) override {
        if (frames <= 0) {
            set_last_valid_frames(0);
            return 0;
        }
        const std::uint64_t word = active_word_.load(std::memory_order_acquire);
        if ((word & kActiveBit) == 0U) {
            last_short_word_ = word;
            std::fill_n(buffer, frames, Frame{});
            set_last_valid_frames(0);
            return 0;
        }
        const std::uint64_t my_gen = gen_of(word);
        if (!core_->is_async() && (core_->has_pending_seek() || core_->has_incomplete_seek()) &&
            !core_->has_error_for(my_gen)) {
            static_cast<void>(core_->finish_pending_sync());
        }
        if (core_->has_error_for(my_gen)) {
            failed_on_mix_.store(true, std::memory_order_release);
            produced_epoch_ = my_gen;
            std::fill_n(buffer, frames, Frame{});
            set_last_valid_frames(0);
            last_short_word_ = deactivate_generation(my_gen);
            return 0;
        }
        std::uint64_t slot_gen = 0;
        detail::StreamCore::Slot* slot = core_->acquire_rt_slot(slot_gen);
        if (slot == nullptr || slot_gen != my_gen) {
            if (slot != nullptr) {
                core_->release_rt_slot();
            }
            if (core_->has_error_for(my_gen)) {
                failed_on_mix_.store(true, std::memory_order_release);
                produced_epoch_ = my_gen;
                std::fill_n(buffer, frames, Frame{});
                set_last_valid_frames(0);
                last_short_word_ = deactivate_generation(my_gen);
                return 0;
            }
            produced_epoch_ = 0U;
            std::fill_n(buffer, frames, Frame{});
            set_last_valid_frames(-1);
            return frames;
        }
        struct SlotRelease {
            detail::StreamCore& core;
            explicit SlotRelease(detail::StreamCore& c) noexcept : core(c) {}
            ~SlotRelease() noexcept { core.release_rt_slot(); }
            SlotRelease(const SlotRelease&) = delete;
            SlotRelease& operator=(const SlotRelease&) = delete;
            SlotRelease(SlotRelease&&) = delete;
            SlotRelease& operator=(SlotRelease&&) = delete;
        } const release{*core_};
        active_slot_ = slot;
        pinned_gen_ = my_gen;
        produced_epoch_ = my_gen;
        if (slot_gen != applied_gen_) {
            applied_gen_ = slot_gen;
            pos_offset_ =
                static_cast<std::int64_t>(slot->start_frame.load(std::memory_order_relaxed));
            pos_sign_ =
                (sound_->format == Sound::Format::Wav && loop_mode_ == LoopMode::Backward) ? -1 : 1;
            gen_loops_ = 0;
            loop_rem_ = 0;
            cur_span_ = {};
            source_eof_ = false;
            if (sound_->mix_rate > 0) {
                const std::int64_t clamped =
                    std::clamp<std::int64_t>(pos_offset_, 0, sound_->frames);
                publish_mixer_clock(
                    pinned_gen_,
                    static_cast<double>(clamped) / static_cast<double>(sound_->mix_rate), 0);
            }
            begin_resample_fresh();
        }
        const int result = Resampled::mix(buffer, rate_scale, frames);
        active_slot_ = nullptr;
        if (result < frames) {
            if (core_->has_error_for(my_gen)) {
                failed_on_mix_.store(true, std::memory_order_release);
            }
            last_short_word_ = deactivate_generation(my_gen);
        }
        return result;
    }

protected:
    int mix_internal(Frame* buffer, int frames) override {
        if (active_slot_ == nullptr || source_eof_) {
            std::fill_n(buffer, frames, Frame{});
            return 0;
        }
        if (!core_->is_async() && (pool_ == nullptr || !pool_->running())) {
            core_->pump(false);
        }
        auto out = std::span<Frame>(buffer, static_cast<std::size_t>(frames));
        std::size_t got = active_slot_->ring.pop(out);
        bool reached_eof = false;
        if (got < static_cast<std::size_t>(frames)) {
            if (active_slot_->eof.load(std::memory_order_acquire)) {
                got += active_slot_->ring.pop(out.subspan(got));
                reached_eof = got < static_cast<std::size_t>(frames);
            }
        }
        consume_spans(got, reached_eof);
        if (got < static_cast<std::size_t>(frames)) {
            std::fill_n(buffer + static_cast<std::ptrdiff_t>(got), frames - static_cast<int>(got),
                        Frame{});
        }
        if (reached_eof) {
            source_eof_ = true;
            return static_cast<int>(got);
        }
        return frames;
    }

    [[nodiscard]] float stream_rate() const override {
        return static_cast<float>(sound_->mix_rate);
    }

private:
    static constexpr std::uint64_t kActiveBit = std::uint64_t{1} << 0U;
    static constexpr std::uint64_t kRetiredBit = std::uint64_t{1} << 1U;
    static constexpr std::uint64_t kServerOwnedBit = std::uint64_t{1} << 2U;
    static constexpr std::uint64_t kServerRetiredMask = kServerOwnedBit | kRetiredBit;
    static constexpr unsigned kGenShift = 3U;
    static constexpr unsigned kInitFrameBits = 40U;
    static constexpr std::uint64_t kInitFrameMask = (std::uint64_t{1} << kInitFrameBits) - 1U;
    static constexpr std::uint64_t kInitGenMask = (std::uint64_t{1} << (64U - kInitFrameBits)) - 1U;

    [[nodiscard]] static constexpr int saturating_add_loops(int cur, std::uint64_t delta) noexcept {
        constexpr auto kMax = static_cast<std::uint64_t>(std::numeric_limits<int>::max());
        const auto cur_u = cur > 0 ? static_cast<std::uint64_t>(cur) : 0U;
        if (delta >= kMax || cur_u >= kMax - delta) {
            return std::numeric_limits<int>::max();
        }
        return static_cast<int>(cur_u + delta);
    }

    [[nodiscard]] static constexpr std::uint64_t gen_of(std::uint64_t word) noexcept {
        return word >> kGenShift;
    }

    [[nodiscard]] static constexpr std::uint64_t next_generation(std::uint64_t gen) noexcept {
        const std::uint64_t next = (gen + 1U) & ((std::uint64_t{1} << (64U - kGenShift)) - 1U);
        return next == 0U ? 1U : next;
    }

    void publish_init_clock(std::uint64_t gen, std::int64_t frame) noexcept {
        const std::uint64_t gen_tag = gen & kInitGenMask;
        const std::uint64_t clamped_frame = static_cast<std::uint64_t>(
            std::clamp<std::int64_t>(frame, 0, static_cast<std::int64_t>(kInitFrameMask)));
        const std::uint64_t desired = (gen_tag << kInitFrameBits) | clamped_frame;
        std::uint64_t cur = init_clock_.load(std::memory_order_acquire);
        for (;;) {
            const std::uint64_t cur_tag = cur >> kInitFrameBits;
            if (cur_tag != 0U && cur_tag != gen_tag) {
                const auto diff = static_cast<std::int64_t>((gen_tag - cur_tag) << kInitFrameBits);
                if (diff < 0) {
                    return;
                }
            }
            if (init_clock_.compare_exchange_weak(cur, desired, std::memory_order_release,
                                                  std::memory_order_acquire)) {
                return;
            }
        }
    }

    void finish_pending_if_active() {
        const std::uint64_t word = active_word_.load(std::memory_order_acquire);
        if ((word & kActiveBit) == 0U || core_->stopped()) {
            return;
        }
        const std::uint64_t cur_gen = gen_of(word);
        if (!core_->finish_pending_sync() && core_->has_error_for(cur_gen)) {
            failed_on_mix_.store(true, std::memory_order_release);
            static_cast<void>(deactivate_generation(cur_gen));
            core_->mark_eof_from_stop();
        }
    }

    bool begin_generation(double from_seconds, std::uint64_t& out_gen) noexcept {
        failed_on_mix_.store(false, std::memory_order_release);
        std::uint64_t cur = active_word_.load(std::memory_order_acquire);
        for (;;) {
            if ((cur & kServerRetiredMask) == kServerRetiredMask) {
                return false;
            }
            const std::uint64_t next_gen = next_generation(gen_of(cur));
            const std::uint64_t keep = cur & kServerOwnedBit;
            const std::uint64_t next = (next_gen << kGenShift) | keep | kActiveBit;
            if (active_word_.compare_exchange_weak(cur, next, std::memory_order_seq_cst,
                                                   std::memory_order_acquire)) {
                out_gen = next_gen;
                publish_init_clock(next_gen, core_->clamp_start_frame(from_seconds));
                return true;
            }
        }
    }

    std::uint64_t deactivate_generation(std::uint64_t gen) noexcept {
        std::uint64_t cur = active_word_.load(std::memory_order_acquire);
        while (gen_of(cur) == gen && (cur & kActiveBit) != 0U) {
            const std::uint64_t next = cur & ~kActiveBit;
            if (active_word_.compare_exchange_weak(cur, next, std::memory_order_seq_cst,
                                                   std::memory_order_acquire)) {
                return next;
            }
        }
        return cur;
    }

    void publish_mixer_clock(std::uint64_t gen, double pos_sec, int loops) noexcept {
        const std::uint64_t s = clock_seq_.load(std::memory_order_relaxed);
        clock_seq_.store(s + 1U, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        clock_gen_.store(gen, std::memory_order_relaxed);
        clock_pos_bits_.store(std::bit_cast<std::uint64_t>(pos_sec), std::memory_order_relaxed);
        clock_loops_.store(loops, std::memory_order_relaxed);
        clock_seq_.store(s + 2U, std::memory_order_release);
    }

    void consume_spans(std::size_t got, bool drain_zero_wraps) noexcept {
        std::size_t rem = got;
        bool updated = false;
        while (rem > 0) {
            if (cur_span_.count == 0U) {
                detail::StreamCore::FrameSpan next{};
                if (!active_slot_->spans.try_pop(next)) {
                    break;
                }
                if (next.wraps_before > 0U) {
                    gen_loops_ = saturating_add_loops(gen_loops_, next.wraps_before);
                    updated = true;
                }
                if (next.count == 0U) {
                    if (next.wraps_after > 0U) {
                        gen_loops_ = saturating_add_loops(gen_loops_, next.wraps_after);
                        pos_offset_ = next.pos_after;
                        pos_sign_ = next.sign_after;
                        updated = true;
                    }
                    continue;
                }
                cur_span_ = next;
                loop_rem_ = next.loop_period;
                pos_offset_ = next.pos_frame;
                pos_sign_ = next.sign;
            }
            const auto take = static_cast<std::uint32_t>(
                std::min<std::size_t>(rem, static_cast<std::size_t>(cur_span_.count)));
            if (cur_span_.loop_period > 0U) {
                const std::uint64_t total_steps =
                    static_cast<std::uint64_t>(cur_span_.loop_period - loop_rem_) + take;
                const std::uint64_t completed_wraps = total_steps / cur_span_.loop_period;
                const auto new_phase =
                    static_cast<std::uint32_t>(total_steps % cur_span_.loop_period);
                if (completed_wraps > 0U) {
                    gen_loops_ = saturating_add_loops(gen_loops_, completed_wraps);
                }
                loop_rem_ = cur_span_.loop_period - new_phase;
                if (cur_span_.ping_pong != 0U) {
                    if ((completed_wraps & 1U) != 0U) {
                        cur_span_.sign = static_cast<std::int8_t>(-cur_span_.sign);
                    }
                    pos_sign_ = cur_span_.sign;
                    pos_offset_ = cur_span_.sign > 0
                                      ? (loop_begin_ + static_cast<std::int64_t>(new_phase))
                                      : (loop_end_ - 1 - static_cast<std::int64_t>(new_phase));
                } else {
                    pos_offset_ = cur_span_.pos_frame + static_cast<std::int64_t>(cur_span_.sign) *
                                                            static_cast<std::int64_t>(new_phase);
                }
            } else {
                pos_offset_ += static_cast<std::int64_t>(cur_span_.sign) * take;
            }
            cur_span_.count -= take;
            rem -= take;
            updated = true;
            if (cur_span_.count == 0U) {
                pos_offset_ = cur_span_.pos_after;
                pos_sign_ = cur_span_.sign_after;
                loop_rem_ = 0U;
                if (cur_span_.wraps_after > 0U) {
                    gen_loops_ = saturating_add_loops(gen_loops_, cur_span_.wraps_after);
                }
            }
        }
        if (drain_zero_wraps && cur_span_.count == 0U) {
            detail::StreamCore::FrameSpan peek{};
            while (active_slot_->spans.try_peek(peek) && peek.count == 0U) {
                static_cast<void>(active_slot_->spans.try_pop(peek));
                if (peek.wraps_before > 0U) {
                    gen_loops_ = saturating_add_loops(gen_loops_, peek.wraps_before);
                    updated = true;
                }
                if (peek.wraps_after > 0U) {
                    gen_loops_ = saturating_add_loops(gen_loops_, peek.wraps_after);
                    pos_offset_ = peek.pos_after;
                    pos_sign_ = peek.sign_after;
                    updated = true;
                }
            }
        }
        if (updated && sound_->mix_rate > 0 &&
            gen_of(active_word_.load(std::memory_order_acquire)) == pinned_gen_) {
            const std::int64_t clamped = std::clamp<std::int64_t>(pos_offset_, 0, sound_->frames);
            publish_mixer_clock(
                pinned_gen_, static_cast<double>(clamped) / static_cast<double>(sound_->mix_rate),
                gen_loops_);
        }
    }

    std::shared_ptr<const Sound> sound_;
    std::shared_ptr<detail::StreamCore> core_;
    std::shared_ptr<StreamDecoderPool> pool_;
    detail::StreamCore::Slot* active_slot_ = nullptr;
    LoopMode loop_mode_ = LoopMode::Disabled;
    std::int64_t loop_begin_ = 0;
    std::int64_t loop_end_ = 0;
    std::int64_t loop_offset_frame_ = 0;
    detail::StreamCore::FrameSpan cur_span_{};
    std::uint32_t loop_rem_ = 0;
    std::int64_t pos_offset_ = 0;
    std::int8_t pos_sign_ = 1;
    int gen_loops_ = 0;
    bool source_eof_ = false;
    std::atomic<bool> failed_on_mix_{false};
    std::uint64_t applied_gen_ = 0;
    std::uint64_t pinned_gen_ = 0;
    std::uint64_t produced_epoch_ = 0;
    std::uint64_t last_short_word_ = 0;
    std::atomic<std::uint64_t> active_word_{0};
    std::atomic<std::uint64_t> init_clock_{0};
    std::atomic<std::uint64_t> clock_seq_{0};
    std::atomic<std::uint64_t> clock_gen_{0};
    std::atomic<std::uint64_t> clock_pos_bits_{0};
    std::atomic<int> clock_loops_{0};
};

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)
#endif
class GeneratorPlaybackImpl final : public Resampled, public GeneratorPlayback {
public:
    GeneratorPlaybackImpl(float rate, std::size_t size, int mix_rate)
        : Resampled(mix_rate), max_frames_(logical_capacity(size)),
          rings_{SpscRing<Frame>(max_frames_ + kPrimeCap + 1),
                 SpscRing<Frame>(max_frames_ + kPrimeCap + 1)},
          rate_(rate) {
        if (rings_[0].capacity() <= kPrimeCap + 1) {
            max_frames_ = 0;
        } else {
            max_frames_ = std::min(max_frames_, rings_[0].capacity() - kPrimeCap - 1);
        }
        static_assert(std::atomic<std::size_t>::is_always_lock_free);
        static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
        static_assert(std::atomic<std::uint8_t>::is_always_lock_free);
    }

    void attach(Server& /*server*/) override {
        control_.fetch_or(kServerOwnedBit, std::memory_order_release);
    }

    void start(double /*from_seconds*/) override {
        std::uint64_t cur = control_.load(std::memory_order_acquire);
        for (;;) {
            if ((cur & kServerRetiredMask) == kServerRetiredMask) {
                return;
            }
            if ((cur & kCompactingBit) != 0U) {
                cur = control_.load(std::memory_order_acquire);
                continue;
            }
            const bool was_active = (cur & kActiveBit) != 0U;
            const std::uint8_t slot = slot_of(cur);
            const std::uint64_t clear_ep = cur >> kClearEpochShift;
            const std::uint64_t start_ep = next_start_epoch(cur);
            const std::uint64_t cur_pos_ep = pos_epoch_of(cur);
            const bool staged = cur_pos_ep != 0U && staged_refill_token_[slot].load(
                                                        std::memory_order_acquire) == cur_pos_ep;
            const SpscRing<Frame>& ring = rings_[slot];
            const std::size_t head = ring.write_cursor();
            const std::size_t tail = ring.read_cursor();
            const std::size_t prev_end = prime_end_[slot].load(std::memory_order_acquire);
            const bool pending_prime = prev_end > tail;
            PrimeAction action = PrimeAction::ClearResampler;
            std::size_t begin = 0;
            std::size_t end = 0;
            bool preserve_pending = false;
            if (staged) {
                action = PrimeAction::KeepStaged;
            } else if (was_active) {
                action = PrimeAction::PrimeRange;
                begin = pending_prime ? prev_end : tail;
                const std::size_t unprimed = head > begin ? head - begin : 0;
                end = begin + std::min<std::size_t>(kPrimeCap, unprimed);
                if (pending_prime && ring.available_write() < max_frames_) {
                    std::uint64_t compact_expected = cur;
                    if (!control_.compare_exchange_strong(compact_expected, cur | kCompactingBit,
                                                          std::memory_order_seq_cst,
                                                          std::memory_order_acquire)) {
                        cur = compact_expected;
                        continue;
                    }
                    if (mixer_guard_.load(std::memory_order_seq_cst) == 0U) {
#ifdef SLASH_AUDIO_TEST_HOOKS
                        if (g_generator_stage_hook != nullptr) {
                            g_generator_stage_hook(g_generator_stage_ctx, 7);
                        }
#endif
                        const std::size_t c_head = rings_[slot].write_cursor();
                        const std::size_t c_tail = rings_[slot].read_cursor();
                        const std::size_t c_prev_end =
                            prime_end_[slot].load(std::memory_order_acquire);
                        const bool c_staged =
                            cur_pos_ep != 0U && staged_refill_token_[slot].load(
                                                    std::memory_order_acquire) == cur_pos_ep;
                        if (!c_staged && c_prev_end > c_tail) {
                            const std::size_t c_unprimed =
                                c_head > c_prev_end ? c_head - c_prev_end : 0;
                            const std::size_t c_prime_len =
                                std::min<std::size_t>(kPrimeCap, c_unprimed);
                            const auto next_slot = static_cast<std::uint8_t>(slot ^ 1U);
                            rings_[slot].copy_range_to_quiescent(c_prev_end, c_unprimed,
                                                                 rings_[next_slot]);
                            rings_[slot].reset_quiescent();
                            prime_end_[slot].store(0, std::memory_order_relaxed);
                            staged_refill_token_[slot].store(0, std::memory_order_relaxed);
                            prime_end_[next_slot].store(c_prime_len, std::memory_order_relaxed);
                            staged_refill_token_[next_slot].store(0, std::memory_order_relaxed);
                            store_prime_range(next_slot, PrimeAction::PrimeRange, 0, c_prime_len,
                                              start_ep);
                            producer_slot_.store(next_slot, std::memory_order_release);
                            const std::uint64_t next_ctrl =
                                (clear_ep << kClearEpochShift) | (start_ep << kStartEpochShift) |
                                (cur & kServerOwnedBit) |
                                (static_cast<std::uint64_t>(next_slot) << 1U) | kActiveBit;
#ifdef SLASH_AUDIO_TEST_HOOKS
                            if (g_generator_start_hook != nullptr) {
                                g_generator_start_hook(g_generator_start_ctx);
                            }
#endif
                            control_.store(next_ctrl, std::memory_order_seq_cst);
                            return;
                        }
                        control_.fetch_and(~kCompactingBit, std::memory_order_seq_cst);
                        cur = control_.load(std::memory_order_acquire);
                        continue;
                    }
                    control_.fetch_and(~kCompactingBit, std::memory_order_seq_cst);
                }
            } else if (pending_prime) {
                const PrimeRange prev = load_prime_range(slot);
                if (prev.valid && prev.action == PrimeAction::PrimeRange) {
                    action = PrimeAction::PrimeRange;
                    begin = prev.begin;
                    end = prev.end;
                    preserve_pending = true;
                }
            }
            store_prime_range(slot, action, begin, end, start_ep);
            const std::uint64_t keep_flags = cur & (kSlotBit | kServerOwnedBit);
            const std::uint64_t next = (clear_ep << kClearEpochShift) |
                                       (start_ep << kStartEpochShift) | keep_flags | kActiveBit;
#ifdef SLASH_AUDIO_TEST_HOOKS
            if (g_generator_start_hook != nullptr) {
                g_generator_start_hook(g_generator_start_ctx);
            }
#endif
            if (control_.compare_exchange_weak(cur, next, std::memory_order_seq_cst,
                                               std::memory_order_acquire)) {
                if (action == PrimeAction::PrimeRange && !preserve_pending) {
                    prime_end_[slot].store(end, std::memory_order_release);
                }
                return;
            }
        }
    }
    void stop() override { control_.fetch_and(~kActiveBit, std::memory_order_seq_cst); }
    [[nodiscard]] bool is_playing() const override {
        return (control_.load(std::memory_order_acquire) & kActiveBit) != 0U;
    }
    [[nodiscard]] double position() const override {
        const std::uint64_t ctrl = control_.load(std::memory_order_acquire);
        const std::uint64_t expected_epoch = pos_epoch_of(ctrl);
        if (expected_epoch == 0U) {
            return 0.0;
        }
        for (int attempt = 0; attempt < 8; ++attempt) {
            const std::uint64_t s1 = pos_seq_.load(std::memory_order_acquire);
            if ((s1 & 1U) != 0U) {
                continue;
            }
            const std::uint64_t ep = pos_stored_epoch_.load(std::memory_order_relaxed);
            const std::uint64_t bits = pos_bits_.load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (pos_seq_.load(std::memory_order_relaxed) == s1) {
                if (ep != expected_epoch ||
                    pos_epoch_of(control_.load(std::memory_order_acquire)) != expected_epoch) {
                    return 0.0;
                }
                return std::bit_cast<double>(bits);
            }
        }
        return 0.0;
    }
    [[nodiscard]] GeneratorPlayback* generator() override { return this; }
    [[nodiscard]] const GeneratorPlayback* generator() const override { return this; }
    [[nodiscard]] std::uint64_t reset_epoch() const override {
        return control_.load(std::memory_order_acquire) >> kClearEpochShift;
    }
    [[nodiscard]] std::uint64_t produced_epoch() const override { return produced_epoch_; }
    bool try_retire_on_short_mix() override {
        std::uint64_t expected = last_short_control_;
        if ((expected & kActiveBit) != 0U) {
            return false;
        }
        const std::uint64_t desired = expected | kRetiredBit;
        return control_.compare_exchange_strong(expected, desired, std::memory_order_seq_cst,
                                                std::memory_order_acquire);
    }

    int mix(Frame* buffer, float rate_scale, int frames) override {
        if (frames <= 0) {
            return 0;
        }
        const std::uint64_t cur = control_.load(std::memory_order_acquire);
        if ((cur & kActiveBit) == 0U) {
            last_short_control_ = cur;
            std::fill_n(buffer, frames, Frame{});
            return std::min(frames, kStoppedMixLimit);
        }
        if ((cur & kCompactingBit) != 0U) {
            std::fill_n(buffer, frames, Frame{});
            return frames;
        }
        mixer_guard_.store(cur, std::memory_order_seq_cst);
#ifdef SLASH_AUDIO_TEST_HOOKS
        if (g_generator_stage_hook != nullptr) {
            g_generator_stage_hook(g_generator_stage_ctx, 1);
        }
#endif
        const std::uint64_t check = control_.load(std::memory_order_seq_cst);
        if ((check & kCompactingBit) != 0U || check != cur) {
            mixer_guard_.store(0, std::memory_order_release);
            std::fill_n(buffer, frames, Frame{});
            if ((check & kActiveBit) == 0U) {
#ifdef SLASH_AUDIO_TEST_HOOKS
                if (g_generator_stage_hook != nullptr) {
                    g_generator_stage_hook(g_generator_stage_ctx, 2);
                }
#endif
                last_short_control_ = check;
                return std::min(frames, kStoppedMixLimit);
            }
            return frames;
        }
        struct GuardRelease {
            explicit GuardRelease(std::atomic<std::uint64_t>& g) noexcept : guard(g) {}
            ~GuardRelease() noexcept { guard.store(0, std::memory_order_release); }
            GuardRelease(const GuardRelease&) = delete;
            GuardRelease& operator=(const GuardRelease&) = delete;
            GuardRelease(GuardRelease&&) = delete;
            GuardRelease& operator=(GuardRelease&&) = delete;
            std::atomic<std::uint64_t>& guard;
        } const release_guard{mixer_guard_};

        const std::uint64_t clear_ep = cur >> kClearEpochShift;
        const std::uint64_t start_ep = (cur >> kStartEpochShift) & kStartEpochMask;
        pinned_control_ = cur;
        pinned_slot_ = slot_of(cur);
        pinned_pos_epoch_ = pos_epoch_of(cur);
        pinned_skips_epoch_ = skips_epoch_of(cur);
        produced_epoch_ = clear_ep;
        if (clear_ep != applied_clear_epoch_) {
            clear_generator_resample();
            applied_clear_epoch_ = clear_ep;
        }
        if (start_ep != applied_start_epoch_) {
            const PrimeRange range = load_prime_range(pinned_slot_);
            if (!range.valid || range.gen != start_ep) {
                std::fill_n(buffer, frames, Frame{});
                return frames;
            }
            if (range.action == PrimeAction::ClearResampler) {
                clear_generator_resample();
            } else if (range.action == PrimeAction::PrimeRange) {
                std::size_t tail = rings_[pinned_slot_].read_cursor();
                while (tail < range.begin) {
                    const std::size_t chunk = std::min<std::size_t>(kPrimeCap, range.begin - tail);
                    const std::size_t got =
                        rings_[pinned_slot_].pop(std::span<Frame>(discard_buf_.data(), chunk));
                    if (got == 0) {
                        break;
                    }
                    tail += got;
                }
                if (range.begin == range.end) {
                    clear_generator_resample();
                } else {
                    const std::size_t consumed = current_resample_index();
                    const std::size_t cur_y1 =
                        kResampleHistory + consumed - static_cast<std::size_t>(kCubicDelay);
                    const std::size_t cur_y0 = cur_y1 - 1;
                    const auto cursor_ge = [](std::size_t a, std::size_t b) noexcept {
                        return static_cast<std::ptrdiff_t>(a - b) >= 0;
                    };
                    const auto cursor_lt = [](std::size_t a, std::size_t b) noexcept {
                        return static_cast<std::ptrdiff_t>(a - b) < 0;
                    };
                    const auto in_range = [&](std::size_t pos) noexcept {
                        return cursor_ge(pos, range.begin) && cursor_lt(pos, range.end);
                    };
                    bool any_unrendered = false;
                    if (staged_slot_ == pinned_slot_) {
                        for (std::size_t idx = cur_y0; idx < kResampleTotalSlots; ++idx) {
                            if (slot_valid_[idx] && in_range(slot_pos_[idx])) {
                                any_unrendered = true;
                                break;
                            }
                        }
                    }
                    if (any_unrendered) {
                        for (std::size_t idx = 0; idx < kResampleTotalSlots; ++idx) {
                            if (slot_valid_[idx] && !in_range(slot_pos_[idx])) {
                                slot_valid_[idx] = false;
                                slot_pos_[idx] = 0;
                                clear_internal_slot(idx);
                            }
                        }
                        std::size_t first_valid = kResampleTotalSlots;
                        for (std::size_t idx = 0; idx < kResampleTotalSlots; ++idx) {
                            if (slot_valid_[idx]) {
                                first_valid = idx;
                                break;
                            }
                        }
                        if (first_valid > kResampleHistory && first_valid < kResampleTotalSlots &&
                            consumed <= 1) {
                            const std::size_t shift = first_valid - kResampleHistory;
                            const std::size_t keep_count = kResampleTotalSlots - first_valid;
                            for (std::size_t i = 0; i < keep_count; ++i) {
                                *internal_slot_ptr(kResampleHistory + i) =
                                    *internal_slot_ptr(first_valid + i);
                                slot_valid_[kResampleHistory + i] = slot_valid_[first_valid + i];
                                slot_pos_[kResampleHistory + i] = slot_pos_[first_valid + i];
                            }
                            for (std::size_t i = kResampleHistory + keep_count;
                                 i < kResampleTotalSlots; ++i) {
                                clear_internal_slot(i);
                                slot_valid_[i] = false;
                                slot_pos_[i] = 0;
                            }
                            block_filled_ = block_filled_ > shift
                                                ? std::max(kResampleHistory, block_filled_ - shift)
                                                : kResampleHistory;
                            clear_resample_int_offset();
                        }
                        if (block_filled_ < kResampleTotalSlots && cursor_lt(tail, range.end)) {
                            const std::size_t room = kResampleTotalSlots - block_filled_;
                            const std::size_t want = std::min<std::size_t>(room, range.end - tail);
                            const std::size_t got = rings_[pinned_slot_].pop(
                                std::span<Frame>(internal_slot_ptr(block_filled_), want));
                            for (std::size_t i = 0; i < got; ++i) {
                                slot_valid_[block_filled_ + i] = true;
                                slot_pos_[block_filled_ + i] = tail + i;
                            }
                            block_filled_ += got;
                        }
                        reset_resample_end();
                    } else if (cursor_lt(tail, range.end)) {
                        const std::size_t clamped_begin =
                            cursor_ge(tail, range.begin) ? tail : range.begin;
                        if (cursor_lt(clamped_begin, range.end)) {
                            priming_ = true;
                            prime_begin_ = clamped_begin;
                            prime_limit_ =
                                std::min<std::size_t>(kPrimeCap, range.end - clamped_begin);
                            begin_resample_fresh();
                            prime_limit_ = 0;
                            prime_begin_ = 0;
                            priming_ = false;
                        } else {
                            clear_generator_resample();
                        }
                    } else {
                        clear_generator_resample();
                    }
                }
            }
            applied_start_epoch_ = start_ep;
        }
        return Resampled::mix(buffer, rate_scale, frames);
    }

    bool push_frame(Frame frame) override {
        if (space_left() < 1) {
            return false;
        }
        return producer_ring().try_push(frame);
    }
    [[nodiscard]] bool can_push_buffer(int frames) const override { return space_left() >= frames; }
    bool push_buffer(std::span<const Frame> frames) override {
        if (static_cast<std::size_t>(space_left()) < frames.size()) {
            return false;
        }
        return producer_ring().push(frames) == frames.size();
    }
    [[nodiscard]] int frames_available() const override { return space_left(); }
    [[nodiscard]] int skips() const override {
        const std::uint64_t ctrl = control_.load(std::memory_order_acquire);
        const std::uint64_t expected_epoch = skips_epoch_of(ctrl);
        if (expected_epoch == 0U) {
            return 0;
        }
        for (int attempt = 0; attempt < 8; ++attempt) {
            const std::uint64_t s1 = skips_seq_.load(std::memory_order_acquire);
            if ((s1 & 1U) != 0U) {
                continue;
            }
            const std::uint64_t ep = skips_stored_epoch_.load(std::memory_order_relaxed);
            const std::uint64_t val = skips_value_.load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (skips_seq_.load(std::memory_order_relaxed) == s1) {
                if (ep != expected_epoch ||
                    skips_epoch_of(control_.load(std::memory_order_acquire)) != expected_epoch) {
                    return 0;
                }
                return static_cast<int>(val);
            }
        }
        return 0;
    }
    void clear_buffer() override {
        std::uint64_t cur = control_.load(std::memory_order_acquire);
        if ((cur & kActiveBit) != 0U || (cur & kServerRetiredMask) == kServerRetiredMask) {
            return;
        }
        const std::uint64_t in_flight = mixer_guard_.load(std::memory_order_seq_cst);
        const std::uint8_t next_slot = in_flight != 0U
                                           ? static_cast<std::uint8_t>(slot_of(in_flight) ^ 1U)
                                           : static_cast<std::uint8_t>(slot_of(cur) ^ 1U);
        rings_[next_slot].reset_quiescent();
        prime_end_[next_slot].store(0, std::memory_order_relaxed);
        staged_refill_token_[next_slot].store(0, std::memory_order_relaxed);
        clear_prime_range(next_slot);
        producer_slot_.store(next_slot, std::memory_order_release);
        for (;;) {
            if ((cur & kActiveBit) != 0U || (cur & kServerRetiredMask) == kServerRetiredMask) {
                return;
            }
            const std::uint64_t clear_ep = next_clear_epoch(cur);
            const std::uint64_t start_ep = (cur >> kStartEpochShift) & kStartEpochMask;
            const std::uint64_t keep_flags = cur & kServerOwnedBit;
            const std::uint64_t next = (clear_ep << kClearEpochShift) |
                                       (start_ep << kStartEpochShift) | keep_flags |
                                       (static_cast<std::uint64_t>(next_slot) << 1U);
            if (control_.compare_exchange_weak(cur, next, std::memory_order_seq_cst,
                                               std::memory_order_acquire)) {
                return;
            }
        }
    }

protected:
    void on_resample_wrap() override {
        for (std::size_t k = 0; k < kResampleHistory; ++k) {
            slot_valid_[k] = slot_valid_[k + kResampleInternalLen];
            slot_pos_[k] = slot_pos_[k + kResampleInternalLen];
        }
        for (std::size_t k = kResampleHistory; k < kResampleTotalSlots; ++k) {
            slot_valid_[k] = false;
            slot_pos_[k] = 0;
        }
        block_filled_ = kResampleHistory;
    }

    int mix_internal(Frame* buffer, int frames) override {
        SpscRing<Frame>& ring = rings_[pinned_slot_];
        const std::size_t head_snap = ring.write_cursor();
#ifdef SLASH_AUDIO_TEST_HOOKS
        if (g_generator_mix_hook != nullptr) {
            g_generator_mix_hook(g_generator_mix_ctx, ring.available_read());
        }
#endif
        const std::size_t want =
            priming_ ? std::min<std::size_t>(static_cast<std::size_t>(frames), prime_limit_)
                     : static_cast<std::size_t>(frames);
        const std::size_t tail = ring.read_cursor();
        std::size_t max_cursor = head_snap;
        if (!priming_) {
            const std::size_t avail_head = head_snap - tail;
            std::size_t limit_frames = avail_head <= ring.capacity() ? avail_head : 0;
            const std::uint64_t cur_ctrl = control_.load(std::memory_order_acquire);
            const std::uint64_t cur_start_ep = (cur_ctrl >> kStartEpochShift) & kStartEpochMask;
            if (cur_start_ep != applied_start_epoch_) {
                const PrimeRange range = load_prime_range(pinned_slot_);
                if (range.valid && range.gen == cur_start_ep) {
                    if (range.action == PrimeAction::PrimeRange) {
                        const std::size_t avail_end = range.end - tail;
                        const std::size_t end_frames = avail_end <= ring.capacity() ? avail_end : 0;
                        limit_frames = std::min(limit_frames, end_frames);
                    } else if (range.action == PrimeAction::ClearResampler) {
                        limit_frames = 0;
                    }
                } else {
                    limit_frames = 0;
                }
            }
            max_cursor = tail + limit_frames;
        }
#ifdef SLASH_AUDIO_TEST_HOOKS
        if (g_generator_stage_hook != nullptr) {
            g_generator_stage_hook(g_generator_stage_ctx, 8);
        }
#endif
        const std::size_t got = ring.pop_up_to(std::span<Frame>(buffer, want), max_cursor);
        if (priming_) {
            if (got < static_cast<std::size_t>(frames)) {
                std::fill(buffer + static_cast<std::ptrdiff_t>(got), buffer + frames, Frame{});
            }
            slot_valid_.fill(false);
            slot_pos_.fill(0);
            for (std::size_t i = 0; i < got; ++i) {
                slot_valid_[kResampleHistory + i] = true;
                slot_pos_[kResampleHistory + i] = prime_begin_ + i;
            }
            block_filled_ = kResampleHistory + got;
            staged_slot_ = pinned_slot_;
            return frames;
        }
        for (std::size_t i = 0; i < got; ++i) {
            slot_valid_[kResampleHistory + i] = true;
            slot_pos_[kResampleHistory + i] = tail + i;
        }
        for (std::size_t i = got; i < static_cast<std::size_t>(frames); ++i) {
            slot_valid_[kResampleHistory + i] = false;
            slot_pos_[kResampleHistory + i] = 0;
        }
        block_filled_ = kResampleHistory + got;
        staged_slot_ = pinned_slot_;
#ifdef SLASH_AUDIO_TEST_HOOKS
        if (g_generator_stage_hook != nullptr) {
            g_generator_stage_hook(g_generator_stage_ctx, 6);
        }
#endif
        staged_refill_token_[pinned_slot_].store(pinned_pos_epoch_, std::memory_order_release);
        if (got < static_cast<std::size_t>(frames)) {
            std::fill(buffer + static_cast<std::ptrdiff_t>(got), buffer + frames, Frame{});
            if (control_.load(std::memory_order_relaxed) == pinned_control_) {
#ifdef SLASH_AUDIO_TEST_HOOKS
                if (g_generator_stage_hook != nullptr) {
                    g_generator_stage_hook(g_generator_stage_ctx, 3);
                }
#endif
                if (skips_epoch_of(control_.load(std::memory_order_acquire)) ==
                    pinned_skips_epoch_) {
                    const std::uint64_t stored_epoch =
                        skips_stored_epoch_.load(std::memory_order_relaxed);
                    const std::uint64_t base = stored_epoch == pinned_skips_epoch_
                                                   ? skips_value_.load(std::memory_order_relaxed)
                                                   : 0U;
                    const std::uint64_t next_val =
                        base < static_cast<std::uint64_t>(std::numeric_limits<int>::max())
                            ? base + 1U
                            : base;
                    const std::uint64_t s = skips_seq_.load(std::memory_order_relaxed);
                    skips_seq_.store(s + 1U, std::memory_order_relaxed);
                    std::atomic_thread_fence(std::memory_order_release);
                    skips_stored_epoch_.store(pinned_skips_epoch_, std::memory_order_relaxed);
                    skips_value_.store(next_val, std::memory_order_relaxed);
                    skips_seq_.store(s + 2U, std::memory_order_release);
                }
            }
        }
        if (control_.load(std::memory_order_relaxed) == pinned_control_) {
#ifdef SLASH_AUDIO_TEST_HOOKS
            if (g_generator_stage_hook != nullptr) {
                g_generator_stage_hook(g_generator_stage_ctx, 4);
            }
#endif
            if (pos_epoch_of(control_.load(std::memory_order_acquire)) == pinned_pos_epoch_) {
                const std::uint64_t stored_epoch =
                    pos_stored_epoch_.load(std::memory_order_relaxed);
                const double base =
                    stored_epoch == pinned_pos_epoch_
                        ? std::bit_cast<double>(pos_bits_.load(std::memory_order_relaxed))
                        : 0.0;
                const auto delta = static_cast<double>(static_cast<float>(frames) / rate_);
                const double next_pos = base + delta;
                const std::uint64_t s = pos_seq_.load(std::memory_order_relaxed);
                pos_seq_.store(s + 1U, std::memory_order_relaxed);
                std::atomic_thread_fence(std::memory_order_release);
#ifdef SLASH_AUDIO_TEST_HOOKS
                if (g_generator_stage_hook != nullptr) {
                    g_generator_stage_hook(g_generator_stage_ctx, 5);
                }
#endif
                pos_stored_epoch_.store(pinned_pos_epoch_, std::memory_order_relaxed);
                pos_bits_.store(std::bit_cast<std::uint64_t>(next_pos), std::memory_order_relaxed);
                pos_seq_.store(s + 2U, std::memory_order_release);
            }
        }
        return frames;
    }
    [[nodiscard]] float stream_rate() const override { return rate_; }

private:
    static constexpr std::size_t kPrimeCap = 128;
    static constexpr std::uint64_t kActiveBit = std::uint64_t{1} << 0U;
    static constexpr std::uint64_t kSlotBit = std::uint64_t{1} << 1U;
    static constexpr std::uint64_t kRetiredBit = std::uint64_t{1} << 2U;
    static constexpr std::uint64_t kServerOwnedBit = std::uint64_t{1} << 3U;
    static constexpr std::uint64_t kCompactingBit = std::uint64_t{1} << 4U;
    static constexpr std::uint64_t kServerRetiredMask = kServerOwnedBit | kRetiredBit;
    static constexpr unsigned kStartEpochShift = 12U;
    static constexpr unsigned kStartEpochBits = 20U;
    static constexpr std::uint64_t kStartEpochMask = (std::uint64_t{1} << kStartEpochBits) - 1U;
    static constexpr unsigned kClearEpochShift = 32U;
    static constexpr std::uint64_t kClearEpochMask = (std::uint64_t{1} << 32U) - 1U;
    static constexpr int kStoppedMixLimit = 128;

    [[nodiscard]] static std::size_t logical_capacity(std::size_t requested) noexcept {
        const std::size_t pow2 = detail::next_power_of_two(requested);
        return pow2 > 0 ? pow2 - 1 : 0;
    }

    [[nodiscard]] static constexpr std::uint8_t slot_of(std::uint64_t control) noexcept {
        return (control & kSlotBit) != 0U ? std::uint8_t{1} : std::uint8_t{0};
    }

    [[nodiscard]] static constexpr std::uint64_t pos_epoch_of(std::uint64_t control) noexcept {
        return ((control >> kClearEpochShift) << kStartEpochBits) |
               ((control >> kStartEpochShift) & kStartEpochMask);
    }

    [[nodiscard]] static constexpr std::uint64_t skips_epoch_of(std::uint64_t control) noexcept {
        return (control >> kStartEpochShift) & kStartEpochMask;
    }

    [[nodiscard]] static constexpr std::uint64_t next_start_epoch(std::uint64_t cur) noexcept {
        const std::uint64_t next = ((cur >> kStartEpochShift) + 1U) & kStartEpochMask;
        return next == 0U ? 1U : next;
    }

    [[nodiscard]] static constexpr std::uint64_t next_clear_epoch(std::uint64_t cur) noexcept {
        const std::uint64_t next = ((cur >> kClearEpochShift) + 1U) & kClearEpochMask;
        return next == 0U ? 1U : next;
    }

    [[nodiscard]] SpscRing<Frame>& producer_ring() noexcept {
        return rings_[producer_slot_.load(std::memory_order_acquire)];
    }

    [[nodiscard]] const SpscRing<Frame>& producer_ring() const noexcept {
        return rings_[producer_slot_.load(std::memory_order_acquire)];
    }

    [[nodiscard]] int space_left() const {
        const std::uint8_t slot = producer_slot_.load(std::memory_order_acquire);
        const SpscRing<Frame>& ring = rings_[slot];
        const std::size_t head = ring.write_cursor();
        const std::size_t tail = ring.read_cursor();
        const std::size_t prime_end = prime_end_[slot].load(std::memory_order_acquire);
        const std::size_t effective_tail = prime_end > tail ? prime_end : tail;
        const std::size_t used = head > effective_tail ? head - effective_tail : 0;
        const std::size_t logical_free = used >= max_frames_ ? 0 : (max_frames_ - used);
        const std::size_t phys_free = ring.available_write();
        return static_cast<int>(std::min(logical_free, phys_free));
    }

    enum class PrimeAction : std::uint8_t {
        KeepStaged = 0,
        ClearResampler = 1,
        PrimeRange = 2,
    };

    struct PrimeState {
        std::atomic<std::uint64_t> seq{0};
        std::atomic<std::uint64_t> gen{0};
        std::atomic<std::uint64_t> action{0};
        std::atomic<std::size_t> begin{0};
        std::atomic<std::size_t> end{0};
    };

    struct PrimeRange {
        bool valid = false;
        std::uint64_t gen = 0;
        PrimeAction action = PrimeAction::KeepStaged;
        std::size_t begin = 0;
        std::size_t end = 0;
    };

    void store_prime_range(std::uint8_t slot, PrimeAction action, std::size_t begin,
                           std::size_t end, std::uint64_t gen) noexcept {
        PrimeState& ps = prime_state_[slot];
        const std::uint64_t s = ps.seq.load(std::memory_order_relaxed);
        ps.seq.store(s + 1U, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        ps.gen.store(gen, std::memory_order_relaxed);
        ps.action.store(static_cast<std::uint64_t>(action), std::memory_order_relaxed);
        ps.begin.store(begin, std::memory_order_relaxed);
        ps.end.store(end, std::memory_order_relaxed);
        const std::uint64_t next_s = (s + 2U) == 0U ? 2U : (s + 2U);
        ps.seq.store(next_s, std::memory_order_release);
    }

    void clear_prime_range(std::uint8_t slot) noexcept {
        PrimeState& ps = prime_state_[slot];
        ps.seq.store(0, std::memory_order_relaxed);
        ps.gen.store(0, std::memory_order_relaxed);
        ps.action.store(0, std::memory_order_relaxed);
        ps.begin.store(0, std::memory_order_relaxed);
        ps.end.store(0, std::memory_order_relaxed);
    }

    [[nodiscard]] PrimeRange load_prime_range(std::uint8_t slot) const noexcept {
        const PrimeState& ps = prime_state_[slot];
        for (int attempt = 0; attempt < 8; ++attempt) {
            const std::uint64_t s1 = ps.seq.load(std::memory_order_acquire);
            if (s1 == 0U || (s1 & 1U) != 0U) {
                continue;
            }
            const std::uint64_t gen = ps.gen.load(std::memory_order_relaxed);
            const auto action = static_cast<PrimeAction>(ps.action.load(std::memory_order_relaxed));
            const std::size_t begin = ps.begin.load(std::memory_order_relaxed);
            const std::size_t end = ps.end.load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (ps.seq.load(std::memory_order_relaxed) == s1) {
                return {.valid = true, .gen = gen, .action = action, .begin = begin, .end = end};
            }
        }
        return {};
    }

    std::size_t max_frames_ = 0;
    std::array<SpscRing<Frame>, 2> rings_;
    std::array<std::atomic<std::size_t>, 2> prime_end_{};
    std::array<std::atomic<std::uint64_t>, 2> staged_refill_token_{};
    std::array<PrimeState, 2> prime_state_{};
    std::array<Frame, kPrimeCap> discard_buf_{};
    std::atomic<std::uint64_t> control_{0};
    std::atomic<std::uint64_t> mixer_guard_{0};
    std::atomic<std::uint8_t> producer_slot_{0};
    std::atomic<std::uint64_t> pos_seq_{0};
    std::atomic<std::uint64_t> pos_stored_epoch_{0};
    std::atomic<std::uint64_t> pos_bits_{0};
    std::atomic<std::uint64_t> skips_seq_{0};
    std::atomic<std::uint64_t> skips_stored_epoch_{0};
    std::atomic<std::uint64_t> skips_value_{0};
    std::uint64_t applied_clear_epoch_ = 0;
    std::uint64_t applied_start_epoch_ = 0;
    std::uint64_t produced_epoch_ = 0;
    std::uint64_t pinned_control_ = 0;
    std::uint64_t pinned_pos_epoch_ = 0;
    std::uint64_t pinned_skips_epoch_ = 0;
    std::uint64_t last_short_control_ = kActiveBit;
    void clear_generator_resample() noexcept {
        clear_resample_state();
        staged_slot_ = 0;
        slot_valid_.fill(false);
        slot_pos_.fill(0);
        block_filled_ = kResampleHistory;
    }

    std::uint8_t pinned_slot_ = 0;
    std::uint8_t staged_slot_ = 0;
    std::array<bool, kResampleTotalSlots> slot_valid_{};
    std::array<std::size_t, kResampleTotalSlots> slot_pos_{};
    std::size_t block_filled_ = kResampleHistory;
    bool priming_ = false;
    std::size_t prime_limit_ = 0;
    std::size_t prime_begin_ = 0;
    float rate_;
};
#ifdef _MSC_VER
#pragma warning(pop)
#endif

class MicrophonePlayback final : public Resampled {
public:
    explicit MicrophonePlayback(int mix_rate)
        : Resampled(mix_rate), rate_(static_cast<float>(mix_rate)) {}
    ~MicrophonePlayback() override { release(); }
    MicrophonePlayback(const MicrophonePlayback&) = delete;
    MicrophonePlayback& operator=(const MicrophonePlayback&) = delete;
    MicrophonePlayback(MicrophonePlayback&&) = delete;
    MicrophonePlayback& operator=(MicrophonePlayback&&) = delete;

    void attach(Server& server) override { server_ = &server; }
    void start(double /*from_seconds*/) override {
        if (active_ || server_ == nullptr || !server_->acquire_input()) {
            return;
        }
        active_ = true;
        cursor_.reset();
        generation_.reset();
        needs_reset_ = false;
        const Server::InputSnapshot snap = server_->input_snapshot();
        active_epoch_ = snap.active ? snap.generation : 0U;
        if (!snap.active || snap.status != Server::InputSnapshotStatus::Ok) {
            clear_resample_state();
        } else {
            begin_resample();
        }
    }
    void stop() override { release(); }
    [[nodiscard]] bool is_playing() const override { return active_; }
    [[nodiscard]] double position() const override { return 0.0; }

    int mix(Frame* buffer, float rate_scale, int frames) override {
        if (frames <= 0) {
            set_last_valid_frames(0);
            return 0;
        }
        if (!active_) {
            std::fill_n(buffer, frames, Frame{});
            set_last_valid_frames(0);
            return 0;
        }
        const Server::InputSnapshot snap = server_->input_snapshot();
        if (snap.status == Server::InputSnapshotStatus::Busy) {
            std::fill_n(buffer, frames, Frame{});
            set_last_valid_frames(-1);
            return frames;
        }
        if (needs_reset_ || !snap.active ||
            (active_epoch_ != 0U && snap.generation != active_epoch_) ||
            (generation_ && *generation_ != snap.generation)) {
            needs_reset_ = false;
            generation_.reset();
            cursor_.reset();
            clear_resample_state();
            if (!snap.active) {
                active_epoch_ = 0U;
                std::fill_n(buffer, frames, Frame{});
                set_last_valid_frames(-1);
                return frames;
            }
        }
        active_epoch_ = snap.generation;
        return Resampled::mix(buffer, rate_scale, frames);
    }

protected:
    int mix_internal(Frame* buffer, int frames) override {
        std::fill(buffer, buffer + frames, Frame{});
        if (!active_) {
            return 0;
        }
#ifdef SLASH_AUDIO_TEST_HOOKS
        if (g_microphone_refill_hook != nullptr) {
            g_microphone_refill_hook(g_microphone_refill_ctx);
        }
#endif
        const Server::InputSnapshot snap = server_->input_snapshot();
        if (snap.status == Server::InputSnapshotStatus::Busy) {
            return frames;
        }
        if (!snap.active || snap.generation != active_epoch_) {
            needs_reset_ = true;
            return frames;
        }
        if (snap.status != Server::InputSnapshotStatus::Ok) {
            return frames;
        }
        if (!generation_) {
            generation_ = snap.generation;
            cursor_.reset();
        }
        const std::uint64_t recorded = snap.recorded;
        const auto length = static_cast<std::uint64_t>(server_->input_buffer_length_frames());
        const auto delay = std::min<std::uint64_t>(
            static_cast<std::uint64_t>(50 * server_->mix_rate() / 1000), length / 2);
        constexpr std::uint64_t kHalfRange = std::uint64_t{1} << 63U;
        if (cursor_) {
            const std::uint64_t behind = recorded - *cursor_;
            if (behind >= kHalfRange || behind > length) {
                cursor_.reset();
            }
        }
        if (!cursor_) {
            if ((recorded - snap.base) < delay) {
                return frames;
            }
            cursor_ = recorded - delay;
        }
        for (int i = 0;
             i < frames && ((recorded - *cursor_) != 0U && (recorded - *cursor_) < kHalfRange);
             ++i) {
            Frame sample{};
            if (server_->try_read_input_frame(*generation_, *cursor_, sample)) {
                buffer[i] = sample;
            }
            ++(*cursor_);
        }
        return frames;
    }
    [[nodiscard]] float stream_rate() const override { return rate_; }

private:
    void release() {
        if (active_) {
            server_->release_input();
            active_ = false;
        }
    }

    Server* server_ = nullptr;
    std::optional<std::uint64_t> cursor_;
    std::optional<std::uint64_t> generation_;
    std::uint64_t active_epoch_ = 0U;
    float rate_;
    bool active_ = false;
    bool needs_reset_ = false;
};

class PolyphonicPlaybackImpl final : public Playback, public PolyphonicPlayback {
public:
    PolyphonicPlaybackImpl(int polyphony, int mix_rate, std::uint32_t random)
        : polyphony_(static_cast<std::size_t>(std::max(polyphony, 1))), main_slots_(polyphony_),
          rt_slots_(polyphony_), shared_slots_(std::make_unique<SharedSlot[]>(polyphony_)),
          cmd_queue_(std::max<std::size_t>(polyphony_ * 4, 64)),
          retire_queue_(std::max<std::size_t>(polyphony_ * 4, 64)), mix_rate_(mix_rate),
          random_(random) {
        pending_retire_.reserve(polyphony_);
    }

    ~PolyphonicPlaybackImpl() override {
        PolyCommand cmd;
        while (cmd_queue_.try_pop(cmd)) {
            delete cmd.child;
        }
        for (RtSlot& slot : rt_slots_) {
            delete slot.child;
            slot.child = nullptr;
            slot.active = false;
        }
        for (PolyChild* child : pending_retire_) {
            delete child;
        }
        pending_retire_.clear();
        PolyChild* retired = nullptr;
        while (retire_queue_.try_pop(retired)) {
            delete retired;
        }
    }

    PolyphonicPlaybackImpl(const PolyphonicPlaybackImpl&) = delete;
    PolyphonicPlaybackImpl& operator=(const PolyphonicPlaybackImpl&) = delete;
    PolyphonicPlaybackImpl(PolyphonicPlaybackImpl&&) = delete;
    PolyphonicPlaybackImpl& operator=(PolyphonicPlaybackImpl&&) = delete;

    void attach(Server& server) override {
        server_ = &server;
        const bool rt = server.real_time();
        rt_mode_.store(rt, std::memory_order_release);
        for (const RtSlot& slot : rt_slots_) {
            if (slot.child != nullptr && slot.child->playback != nullptr) {
                slot.child->playback->attach(server);
                slot.child->playback->set_stream_async(rt);
            }
        }
        std::vector<PolyCommand> drained;
        PolyCommand cmd;
        while (cmd_queue_.try_pop(cmd)) {
            if (cmd.child != nullptr && cmd.child->playback != nullptr) {
                cmd.child->playback->attach(server);
                cmd.child->playback->set_stream_async(rt);
            }
            drained.push_back(cmd);
        }
        for (const PolyCommand& each : drained) {
            if (!cmd_queue_.try_push(each) && each.child != nullptr) {
                delete each.child;
            }
        }
    }

    void set_stream_async(bool enabled) override {
        rt_mode_.store(enabled, std::memory_order_release);
        for (const RtSlot& slot : rt_slots_) {
            if (slot.child != nullptr && slot.child->playback != nullptr) {
                slot.child->playback->set_stream_async(enabled);
            }
        }
        std::vector<PolyCommand> drained;
        PolyCommand cmd;
        while (cmd_queue_.try_pop(cmd)) {
            if (cmd.child != nullptr && cmd.child->playback != nullptr) {
                cmd.child->playback->set_stream_async(enabled);
            }
            drained.push_back(cmd);
        }
        for (const PolyCommand& each : drained) {
            if (!cmd_queue_.try_push(each) && each.child != nullptr) {
                delete each.child;
            }
        }
    }

    [[nodiscard]] std::size_t buffer_bytes() const override {
        return buffer_bytes_.load(std::memory_order_relaxed);
    }

    void start(double /*from_seconds*/) override {
        if (active_.load(std::memory_order_acquire)) {
            stop();
        }
        active_.store(true, std::memory_order_release);
    }

    void start_rt(double from_seconds) override { start(from_seconds); }

    void stop() override {
        if (!active_.load(std::memory_order_acquire)) {
            return;
        }
        active_.store(false, std::memory_order_release);
        reset_epoch_.fetch_add(1U, std::memory_order_acq_rel);
    }

    [[nodiscard]] bool is_playing() const override {
        return active_.load(std::memory_order_acquire);
    }
    [[nodiscard]] double position() const override { return 0.0; }
    [[nodiscard]] PolyphonicPlayback* polyphonic() override { return this; }
    [[nodiscard]] const PolyphonicPlayback* polyphonic() const override { return this; }

    int mix(Frame* buffer, float rate_scale, int frames) override {
        flush_pending_retire();
        const std::uint64_t cur_epoch = reset_epoch_.load(std::memory_order_acquire);
        if (cur_epoch != applied_reset_epoch_) {
            for (std::size_t si = 0; si < polyphony_; ++si) {
                if ((rt_slots_[si].child != nullptr || rt_slots_[si].active) &&
                    rt_slots_[si].epoch < cur_epoch) {
                    retire_rt_slot(si);
                }
            }
            applied_reset_epoch_ = cur_epoch;
        }
#ifdef SLASH_AUDIO_TEST_HOOKS
        if (g_poly_before_dequeue_hook != nullptr) {
            g_poly_before_dequeue_hook(g_poly_before_dequeue_ctx);
        }
#endif
        PolyCommand cmd;
        while (cmd_queue_.try_peek(cmd)) {
            if (cmd.child != nullptr && cmd.slot < polyphony_ && cmd.epoch > cur_epoch) {
                break;
            }
            static_cast<void>(cmd_queue_.try_pop(cmd));
            if (cmd.child == nullptr || cmd.slot >= polyphony_ || cmd.epoch < cur_epoch) {
                if (cmd.child != nullptr) {
                    emit_retire(cmd.child);
                }
                continue;
            }
            RtSlot& slot = rt_slots_[cmd.slot];
            if (slot.child != nullptr) {
                emit_retire(slot.child);
            }
            slot.child = cmd.child;
            slot.play_offset = cmd.play_offset;
            slot.id = cmd.id;
            slot.epoch = cmd.epoch;
            slot.pending_play = false;
            slot.first_mix = true;
            slot.active = true;
        }
        if (!active_.load(std::memory_order_acquire)) {
            return 0;
        }
        std::fill(buffer, buffer + frames, Frame{});
        for (std::size_t si = 0; si < polyphony_; ++si) {
            RtSlot& slot = rt_slots_[si];
            if (!slot.active || slot.child == nullptr) {
                continue;
            }
            const SharedSlot& shared = shared_slots_[si];
            const float volume_db = shared.volume_db.load(std::memory_order_relaxed);
            const float pitch_scale = shared.pitch_scale.load(std::memory_order_relaxed);
            const bool finish_request = shared.stop_id.load(std::memory_order_acquire) == slot.id;
            const float prev_volume = db_to_linear(volume_db);
            float next_volume = prev_volume;
            if (finish_request) {
                if (slot.pending_play || slot.first_mix) {
                    retire_rt_slot(si);
                    continue;
                }
                next_volume = 0.0F;
            }
            if (slot.pending_play) {
                slot.child->playback->start_rt(slot.play_offset);
                slot.pending_play = false;
            }
            slot.first_mix = false;
            const float volume_inc = (next_volume - prev_volume) / static_cast<float>(frames);
            int todo = frames;
            int offset = 0;
            float volume = prev_volume;
            bool stream_done = false;
            while (todo > 0) {
                const int to_mix = std::min(todo, kInternalLen);
                const int mixed =
                    slot.child->playback->mix(internal_.data(), rate_scale * pitch_scale, to_mix);
                for (int i = 0; i < to_mix; ++i) {
                    const Frame& frame = internal_[static_cast<std::size_t>(i)];
                    buffer[offset + i].left += frame.left * volume;
                    buffer[offset + i].right += frame.right * volume;
                    volume += volume_inc;
                }
                if (mixed < to_mix) {
                    retire_rt_slot(si);
                    stream_done = true;
                    break;
                }
                todo -= to_mix;
                offset += to_mix;
            }
            if (!stream_done && finish_request) {
                retire_rt_slot(si);
            }
        }
        return frames;
    }

    StreamId play_stream(std::shared_ptr<const Stream> stream, double from_seconds, float volume_db,
                         float pitch_scale) override {
        pump_retired();
        if (stream == nullptr) {
            return kInvalidId;
        }
        const std::uint64_t cur_epoch = reset_epoch_.load(std::memory_order_acquire);
        for (std::size_t i = 0; i < polyphony_; ++i) {
            MainSlot& slot = main_slots_[i];
            if (slot.in_use) {
                continue;
            }
            static_cast<void>(next_random(random_));
            std::uint32_t id = id_counter_++;
            if (id == 0U) {
                id = id_counter_++;
            }
            auto child = std::make_unique<PolyChild>();
            child->playback = stream->instantiate(mix_rate_, random_);
            if (server_ != nullptr) {
                child->playback->attach(*server_);
                child->playback->set_stream_async(rt_mode_.load(std::memory_order_acquire));
            }
            child->playback->start(from_seconds);
            child->stream = std::move(stream);
            child->slot = static_cast<std::uint32_t>(i);
            child->id = id;
            shared_slots_[i].volume_db.store(volume_db, std::memory_order_relaxed);
            shared_slots_[i].pitch_scale.store(pitch_scale, std::memory_order_relaxed);
            shared_slots_[i].stop_id.store(0, std::memory_order_release);
            shared_slots_[i].epoch.store(cur_epoch, std::memory_order_release);
            shared_slots_[i].published.store(pack_status(id, true), std::memory_order_release);
            const std::size_t child_bytes = child->playback->buffer_bytes();
            PolyChild* raw = child.release();
            if (!cmd_queue_.try_push({.slot = static_cast<std::uint32_t>(i),
                                      .id = id,
                                      .epoch = cur_epoch,
                                      .play_offset = from_seconds,
                                      .child = raw})) {
                shared_slots_[i].published.store(0, std::memory_order_release);
                delete raw;
                return kInvalidId;
            }
            buffer_bytes_.fetch_add(child_bytes, std::memory_order_relaxed);
            slot.id = id;
            slot.epoch = cur_epoch;
            slot.in_use = true;
            return (static_cast<StreamId>(i) << kIndexShift) | static_cast<StreamId>(id);
        }
        return kInvalidId;
    }

    void set_stream_volume(StreamId id, float volume_db) override {
        pump_retired();
        if (const std::optional<std::size_t> index = main_slot_of(id)) {
            shared_slots_[*index].volume_db.store(volume_db, std::memory_order_relaxed);
        }
    }

    void set_stream_pitch_scale(StreamId id, float pitch_scale) override {
        pump_retired();
        if (const std::optional<std::size_t> index = main_slot_of(id)) {
            shared_slots_[*index].pitch_scale.store(pitch_scale, std::memory_order_relaxed);
        }
    }

    [[nodiscard]] bool is_stream_playing(StreamId id) const override {
        if (id < 0 || !active_.load(std::memory_order_acquire)) {
            return false;
        }
        const auto bits = static_cast<std::uint64_t>(id);
        const std::uint64_t index = bits >> kIndexShift;
        if (index >= polyphony_) {
            return false;
        }
        const auto& shared = shared_slots_[static_cast<std::size_t>(index)];
        const std::uint64_t pub = shared.published.load(std::memory_order_acquire);
        const std::uint64_t pub_ep = shared.epoch.load(std::memory_order_acquire);
        const std::uint64_t cur_ep = reset_epoch_.load(std::memory_order_acquire);
        return pub_ep == cur_ep && unpack_active(pub) &&
               unpack_id(pub) == static_cast<std::uint32_t>(bits & 0xFFFFFFFFU);
    }

    void stop_stream(StreamId id) override {
        pump_retired();
        if (const std::optional<std::size_t> index = main_slot_of(id)) {
            shared_slots_[*index].stop_id.store(main_slots_[*index].id, std::memory_order_release);
        }
    }

    [[nodiscard]] int streams_playing() const override {
        if (!active_.load(std::memory_order_acquire)) {
            return 0;
        }
        const std::uint64_t cur_ep = reset_epoch_.load(std::memory_order_acquire);
        int count = 0;
        for (std::size_t i = 0; i < polyphony_; ++i) {
            const std::uint64_t pub = shared_slots_[i].published.load(std::memory_order_acquire);
            const std::uint64_t pub_ep = shared_slots_[i].epoch.load(std::memory_order_acquire);
            if (pub_ep == cur_ep && unpack_active(pub)) {
                ++count;
            }
        }
        return count;
    }

    [[nodiscard]] int polyphony() const override { return static_cast<int>(polyphony_); }

private:
    static constexpr int kInternalLen = 128;
    static constexpr unsigned kIndexShift = 32;

    struct PolyChild {
        std::shared_ptr<const Stream> stream;
        std::unique_ptr<Playback> playback;
        std::uint32_t slot = 0;
        std::uint32_t id = 0;
    };

    struct PolyCommand {
        std::uint32_t slot = 0;
        std::uint32_t id = 0;
        std::uint64_t epoch = 0;
        double play_offset = 0.0;
        PolyChild* child = nullptr;
    };

    struct MainSlot {
        std::uint32_t id = 0;
        std::uint64_t epoch = 0;
        bool in_use = false;
    };

    struct RtSlot {
        PolyChild* child = nullptr;
        double play_offset = 0.0;
        std::uint64_t epoch = 0;
        std::uint32_t id = 0;
        bool pending_play = false;
        bool first_mix = false;
        bool active = false;
    };

    struct SharedSlot {
        std::atomic<std::uint64_t> published{0};
        std::atomic<std::uint64_t> epoch{0};
        std::atomic<std::uint32_t> stop_id{0};
        std::atomic<float> volume_db{0.0F};
        std::atomic<float> pitch_scale{1.0F};
    };

    [[nodiscard]] static constexpr std::uint64_t pack_status(std::uint32_t id,
                                                             bool active) noexcept {
        return (static_cast<std::uint64_t>(id) << 1U) |
               (active ? std::uint64_t{1} : std::uint64_t{0});
    }

    [[nodiscard]] static constexpr std::uint32_t unpack_id(std::uint64_t packed) noexcept {
        return static_cast<std::uint32_t>(packed >> 1U);
    }

    [[nodiscard]] static constexpr bool unpack_active(std::uint64_t packed) noexcept {
        return (packed & 1U) != 0U;
    }

    void emit_retire(PolyChild* child) noexcept {
        if (!retire_queue_.try_push(child) && pending_retire_.size() < pending_retire_.capacity()) {
            pending_retire_.push_back(child);
        }
    }

    void flush_pending_retire() noexcept {
        while (!pending_retire_.empty()) {
            if (!retire_queue_.try_push(pending_retire_.back())) {
                return;
            }
            pending_retire_.pop_back();
        }
    }

    void retire_rt_slot(std::size_t index) noexcept {
        RtSlot& slot = rt_slots_[index];
        PolyChild* dead = slot.child;
        const std::uint32_t id = slot.id;
        slot.child = nullptr;
        slot.active = false;
        slot.pending_play = false;
        slot.first_mix = false;
        slot.id = 0;
        slot.epoch = 0;
        std::uint64_t expected = pack_status(id, true);
        static_cast<void>(shared_slots_[index].published.compare_exchange_strong(
            expected, pack_status(id, false), std::memory_order_release,
            std::memory_order_relaxed));
        if (dead != nullptr) {
            emit_retire(dead);
        }
    }

    void pump_retired() {
        PolyChild* dead = nullptr;
        while (retire_queue_.try_pop(dead)) {
            if (dead != nullptr) {
                if (dead->playback != nullptr) {
                    buffer_bytes_.fetch_sub(dead->playback->buffer_bytes(),
                                            std::memory_order_relaxed);
                }
                if (dead->slot < polyphony_ && main_slots_[dead->slot].id == dead->id) {
                    main_slots_[dead->slot].in_use = false;
                    main_slots_[dead->slot].id = 0;
                    main_slots_[dead->slot].epoch = 0;
                }
            }
            delete dead;
        }
    }

    [[nodiscard]] std::optional<std::size_t> main_slot_of(StreamId id) const {
        if (id < 0 || !active_.load(std::memory_order_acquire)) {
            return std::nullopt;
        }
        const auto bits = static_cast<std::uint64_t>(id);
        const std::uint64_t index = bits >> kIndexShift;
        if (index >= polyphony_) {
            return std::nullopt;
        }
        const auto idx = static_cast<std::size_t>(index);
        if (!main_slots_[idx].in_use ||
            main_slots_[idx].epoch != reset_epoch_.load(std::memory_order_acquire) ||
            main_slots_[idx].id != static_cast<std::uint32_t>(bits & 0xFFFFFFFFU)) {
            return std::nullopt;
        }
        return idx;
    }

    Server* server_ = nullptr;
    std::atomic<bool> rt_mode_{false};
    std::atomic<std::size_t> buffer_bytes_{0};
    std::size_t polyphony_;
    std::vector<MainSlot> main_slots_;
    std::vector<RtSlot> rt_slots_;
    std::unique_ptr<SharedSlot[]> shared_slots_;
    SpscRing<PolyCommand> cmd_queue_;
    SpscRing<PolyChild*> retire_queue_;
    std::vector<PolyChild*> pending_retire_;
    std::array<Frame, kInternalLen> internal_{};
    int mix_rate_;
    std::uint32_t random_;
    std::uint32_t id_counter_ = 1;
    std::uint64_t applied_reset_epoch_ = 0;
    std::atomic<std::uint64_t> reset_epoch_{0};
    std::atomic<bool> active_{false};
};

class RandomizerPlayback final : public Playback {
public:
    RandomizerPlayback(std::unique_ptr<Playback> playing, float pitch_scale, float volume_scale)
        : playing_(std::move(playing)), pitch_scale_(pitch_scale), volume_scale_(volume_scale) {}

    void attach(Server& server) override {
        if (playing_) {
            playing_->attach(server);
        }
    }
    void set_stream_async(bool enabled) override {
        if (playing_) {
            playing_->set_stream_async(enabled);
        }
    }
    void start(double from_seconds) override {
        wrapper_epoch_.fetch_add(1U, std::memory_order_acq_rel);
        if (playing_) {
            playing_->start(from_seconds);
        }
    }
    void start_rt(double from_seconds) override {
        wrapper_epoch_.fetch_add(1U, std::memory_order_acq_rel);
        if (playing_) {
            playing_->start_rt(from_seconds);
        }
    }
    [[nodiscard]] std::uint64_t reset_epoch() const override {
        const std::uint64_t w = wrapper_epoch_.load(std::memory_order_acquire);
        const std::uint64_t c = playing_ ? playing_->reset_epoch() : 0U;
        return combine_epochs(w, c);
    }
    [[nodiscard]] std::uint64_t produced_epoch() const override {
        const std::uint64_t c = playing_ ? playing_->produced_epoch() : 0U;
        return combine_epochs(produced_wrapper_epoch_, c);
    }
    bool try_retire_on_short_mix() override {
        return playing_ ? playing_->try_retire_on_short_mix() : true;
    }
    [[nodiscard]] std::size_t buffer_bytes() const override {
        return playing_ ? playing_->buffer_bytes() : 0;
    }
    void stop() override {
        wrapper_epoch_.fetch_add(1U, std::memory_order_acq_rel);
        if (playing_) {
            playing_->stop();
        }
    }
    [[nodiscard]] bool is_playing() const override { return playing_ && playing_->is_playing(); }
    [[nodiscard]] bool is_ready() const override { return playing_ && playing_->is_ready(); }
    [[nodiscard]] bool is_failed() const override { return !playing_ || playing_->is_failed(); }
    [[nodiscard]] bool is_waiting() const override { return playing_ && playing_->is_waiting(); }
    [[nodiscard]] int mix_rendered_frames() const override {
        return playing_ ? playing_->mix_rendered_frames() : -1;
    }
    [[nodiscard]] int mix_valid_frames() const override {
        return playing_ ? playing_->mix_valid_frames() : -1;
    }
    [[nodiscard]] double position() const override { return playing_ ? playing_->position() : 0.0; }
    [[nodiscard]] int loop_count() const override { return playing_ ? playing_->loop_count() : 0; }
    int mix(Frame* buffer, float rate_scale, int frames) override {
        produced_wrapper_epoch_ = wrapper_epoch_.load(std::memory_order_acquire);
        if (!playing_) {
            std::fill(buffer, buffer + frames, Frame{});
            return frames;
        }
        const int mixed = playing_->mix(buffer, rate_scale * pitch_scale_, frames);
        for (int i = 0; i < mixed; ++i) {
            buffer[i].left *= volume_scale_;
            buffer[i].right *= volume_scale_;
        }
        return mixed;
    }

private:
    [[nodiscard]] static constexpr std::uint64_t combine_epochs(std::uint64_t wrap,
                                                                std::uint64_t child) noexcept {
        return ((wrap & 0xFFFFULL) << 48U) | (child & 0xFFFFFFFFFFFFULL);
    }

    std::unique_ptr<Playback> playing_;
    float pitch_scale_;
    float volume_scale_;
    std::atomic<std::uint64_t> wrapper_epoch_{0};
    std::uint64_t produced_wrapper_epoch_ = 0;
};

class SoundStream final : public Stream {
public:
    SoundStream(std::shared_ptr<const Sound> sound, StreamFile settings)
        : sound_(std::move(sound)), settings_(std::move(settings)) {}

    [[nodiscard]] std::unique_ptr<Playback> instantiate(int mix_rate,
                                                        std::uint32_t /*random*/) const override {
        if (sound_->streamed || (!sound_->data.empty() && sound_->samples.empty())) {
            return std::make_unique<StreamingPlayback>(sound_, settings_, mix_rate);
        }
        return std::make_unique<PcmPlayback>(sound_, settings_, mix_rate);
    }
    [[nodiscard]] double length() const override { return sound_->length(); }
    [[nodiscard]] double bpm() const override { return settings_.bpm; }
    [[nodiscard]] int beat_count() const override { return settings_.beat_count; }
    [[nodiscard]] int bar_beats() const override { return settings_.bar_beats; }
    [[nodiscard]] bool has_loop() const override {
        return sound_->format == Sound::Format::Wav ? settings_.loop_mode != LoopMode::Disabled
                                                    : settings_.loop;
    }

private:
    std::shared_ptr<const Sound> sound_;
    StreamFile settings_;
};

class RandomizerStream final : public Stream {
public:
    RandomizerStream(std::vector<std::pair<std::shared_ptr<const Stream>, float>> pool,
                     const StreamFile& settings)
        : pool_(std::move(pool)), mode_(settings.playback_mode),
          random_pitch_scale_(std::max(1.0F, settings.random_pitch)),
          random_volume_offset_db_(std::max(0.0F, settings.random_volume_offset_db)) {}

    [[nodiscard]] std::unique_ptr<Playback> instantiate(int mix_rate,
                                                        std::uint32_t random) const override {
        std::uint32_t state = random == 0 ? 0x9E3779B9U : random;
        const Stream* picked = nullptr;
        switch (mode_) {
        case PlaybackMode::Random:
            picked = pick_random(state, nullptr);
            break;
        case PlaybackMode::RandomNoRepeats:
            picked = pick_random(state, last_);
            if (picked == nullptr) {
                picked = pick_random(state, nullptr);
            }
            break;
        case PlaybackMode::Sequential:
            picked = pick_next();
            break;
        }
        last_ = picked != nullptr ? picked : last_;
        const float range_from = std::log(1.0F / random_pitch_scale_);
        const float range_to = std::log(random_pitch_scale_);
        const float pitch_scale =
            std::exp(range_from + next_random(state) * (range_to - range_from));
        const float offset_db =
            -random_volume_offset_db_ + next_random(state) * (2.0F * random_volume_offset_db_);
        return std::make_unique<RandomizerPlayback>(
            picked != nullptr ? picked->instantiate(mix_rate, state) : nullptr, pitch_scale,
            db_to_linear(offset_db));
    }

    [[nodiscard]] double length() const override {
        return last_ != nullptr ? last_->length() : 0.0;
    }
    [[nodiscard]] bool is_monophonic() const override {
        return std::ranges::any_of(pool_, [](const auto& entry) {
            return entry.first != nullptr && entry.first->is_monophonic();
        });
    }

private:
    const Stream* pick_random(std::uint32_t& state, const Stream* skip) const {
        double total_weight = 0;
        for (const auto& [stream, weight] : pool_) {
            if (stream.get() != skip && weight > 0) {
                total_weight += weight;
            }
        }
        if (total_weight <= 0) {
            return nullptr;
        }
        const double chosen = next_random(state) * total_weight;
        double cumulative = 0;
        const Stream* last_valid = nullptr;
        for (const auto& [stream, weight] : pool_) {
            if (stream.get() == skip || weight <= 0) {
                continue;
            }
            cumulative += weight;
            last_valid = stream.get();
            if (cumulative > chosen) {
                return stream.get();
            }
        }
        return last_valid;
    }

    const Stream* pick_next() const {
        if (pool_.empty()) {
            return nullptr;
        }
        bool found_last = false;
        for (const auto& [stream, weight] : pool_) {
            if (found_last) {
                return stream.get();
            }
            found_last = stream.get() == last_;
        }
        return pool_.front().first.get();
    }

    std::vector<std::pair<std::shared_ptr<const Stream>, float>> pool_;
    PlaybackMode mode_;
    float random_pitch_scale_;
    float random_volume_offset_db_;
    mutable const Stream* last_ = nullptr;
};

class GeneratorStream final : public Stream {
public:
    explicit GeneratorStream(const StreamFile& settings)
        : mode_(settings.mix_rate_mode), mix_rate_(settings.mix_rate),
          buffer_length_(settings.buffer_length) {}

    [[nodiscard]] std::unique_ptr<Playback> instantiate(int mix_rate,
                                                        std::uint32_t /*random*/) const override {
        const float rate = mode_ == MixRateMode::Custom ? mix_rate_ : static_cast<float>(mix_rate);
        const auto target = static_cast<std::uint32_t>(rate * buffer_length_);
        return std::make_unique<GeneratorPlaybackImpl>(
            rate, std::size_t{1} << static_cast<unsigned>(std::bit_width(target)), mix_rate);
    }
    [[nodiscard]] double length() const override { return 0.0; }
    [[nodiscard]] bool is_monophonic() const override { return true; }

private:
    MixRateMode mode_;
    float mix_rate_;
    float buffer_length_;
};

class PolyphonicStream final : public Stream {
public:
    explicit PolyphonicStream(int polyphony) : polyphony_(polyphony) {}

    [[nodiscard]] std::unique_ptr<Playback> instantiate(int mix_rate,
                                                        std::uint32_t random) const override {
        return std::make_unique<PolyphonicPlaybackImpl>(polyphony_, mix_rate,
                                                        random == 0 ? 0x9E3779B9U : random);
    }
    [[nodiscard]] double length() const override { return 0.0; }
    [[nodiscard]] bool is_monophonic() const override { return true; }

private:
    int polyphony_;
};

class MicrophoneStream final : public Stream {
public:
    [[nodiscard]] std::unique_ptr<Playback> instantiate(int mix_rate,
                                                        std::uint32_t /*random*/) const override {
        return std::make_unique<MicrophonePlayback>(mix_rate);
    }
    [[nodiscard]] double length() const override { return 0.0; }
    [[nodiscard]] bool is_monophonic() const override { return true; }
};

constexpr int kMaxNesting = 8;

Result<std::shared_ptr<const Stream>> load_stream_at(asset::Assets& assets, std::string_view path,
                                                     int depth, LoadedStream& loaded) {
    if (depth > kMaxNesting) {
        return make_error(ErrorCode::InvalidArgument,
                          "\"" + std::string(path) + "\" nests .audio.json files more than " +
                              std::to_string(kMaxNesting) + " deep; does one name itself?");
    }
    const auto load_sound =
        [&](std::string_view sound_path) -> Result<std::shared_ptr<const Sound>> {
        auto sound = assets.load<Sound>(sound_path);
        if (!sound) {
            return sound.error();
        }
        loaded.sounds.push_back(sound.value());
        return sound.value().share();
    };
    if (is_sound_path(path)) {
        auto sound = load_sound(path);
        if (!sound) {
            return sound.error();
        }
        return sound_stream(std::move(sound).value());
    }
    auto file = assets.load<StreamFile>(path);
    if (!file) {
        return file.error();
    }
    loaded.files.push_back(file.value());
    const std::shared_ptr<const StreamFile> settings = file.value().share();
    if (settings->kind == StreamFile::Kind::Generator) {
        return generator_stream(*settings);
    }
    if (settings->kind == StreamFile::Kind::Polyphonic) {
        return polyphonic_stream(*settings);
    }
    if (settings->kind == StreamFile::Kind::Graph) {
        std::vector<std::shared_ptr<const Stream>> waves;
        for (const GraphNode& node : settings->graph->nodes) {
            if (node.type != GraphNodeType::Wave) {
                continue;
            }
            auto sound = load_sound(node.stream);
            if (!sound) {
                return make_error(ErrorCode::InvalidArgument, "\"" + std::string(path) +
                                                                  "\" node \"" + node.name +
                                                                  "\": " + sound.error().message);
            }
            StreamFile loop;
            if (node.loop) {
                loop.loop_mode = LoopMode::Forward;
                loop.loop = true;
            }
            waves.push_back(sound_stream(std::move(sound).value(), loop));
        }
        return graph_stream(settings->graph, std::move(waves));
    }
    if (settings->kind == StreamFile::Kind::Microphone) {
        if (depth > 0) {
            return make_error(ErrorCode::InvalidArgument,
                              "\"" + std::string(path) +
                                  "\" is a microphone, which plays only as a player's own stream");
        }
        return microphone_stream();
    }
    if (!settings->source.empty()) {
        std::string sound_path = settings->source;
        if (settings->load_mode == LoadMode::Memory) {
            sound_path += "::memory";
        } else if (settings->load_mode == LoadMode::Stream) {
            sound_path += "::stream";
        }
        auto sound = load_sound(sound_path);
        if (!sound) {
            return sound.error();
        }
        return sound_stream(std::move(sound).value(), *settings);
    }
    std::vector<std::string_view> paths;
    if (settings->kind == StreamFile::Kind::Interactive) {
        for (const StreamFile::Clip& clip : settings->clips) {
            paths.emplace_back(clip.stream);
        }
    } else {
        for (const StreamFile::Entry& entry : settings->streams) {
            paths.emplace_back(entry.stream);
        }
    }
    std::vector<std::shared_ptr<const Stream>> streams;
    for (const std::string_view each : paths) {
        auto stream = load_stream_at(assets, each, depth + 1, loaded);
        if (!stream) {
            return stream.error();
        }
        streams.push_back(std::move(stream).value());
    }
    switch (settings->kind) {
    case StreamFile::Kind::Playlist:
        return playlist_stream(std::move(streams), *settings);
    case StreamFile::Kind::Synchronized:
        return synchronized_stream(std::move(streams), *settings);
    case StreamFile::Kind::Interactive:
        return interactive_stream(std::move(streams), *settings);
    case StreamFile::Kind::Sound:
    case StreamFile::Kind::Randomizer:
    case StreamFile::Kind::Generator:
    case StreamFile::Kind::Polyphonic:
    case StreamFile::Kind::Microphone:
    case StreamFile::Kind::Graph:
        break;
    }
    std::vector<std::pair<std::shared_ptr<const Stream>, float>> pool;
    for (std::size_t i = 0; i < streams.size(); ++i) {
        pool.emplace_back(std::move(streams[i]), settings->streams[i].weight);
    }
    return randomizer_stream(std::move(pool), *settings);
}

}

#ifdef SLASH_AUDIO_TEST_HOOKS
namespace detail {
void set_generator_mix_hook_for_testing(void (*fn)(void*, std::size_t), void* ctx) noexcept {
    g_generator_mix_hook = fn;
    g_generator_mix_ctx = ctx;
}
void set_generator_stage_hook_for_testing(void (*fn)(void*, int), void* ctx) noexcept {
    g_generator_stage_hook = fn;
    g_generator_stage_ctx = ctx;
}
void set_generator_start_hook_for_testing(void (*fn)(void*), void* ctx) noexcept {
    g_generator_start_hook = fn;
    g_generator_start_ctx = ctx;
}
void set_poly_before_dequeue_hook_for_testing(void (*fn)(void*), void* ctx) noexcept {
    g_poly_before_dequeue_hook = fn;
    g_poly_before_dequeue_ctx = ctx;
}
void set_microphone_refill_hook_for_testing(void (*fn)(void*), void* ctx) noexcept {
    g_microphone_refill_hook = fn;
    g_microphone_refill_ctx = ctx;
}
void set_stream_rt_op_hook_for_testing(void (*fn)(void*, StreamRtOp), void* ctx) noexcept {
    g_stream_rt_op_hook = fn;
    g_stream_rt_op_ctx = ctx;
}
void notify_stream_rt_op_for_testing(StreamRtOp op) noexcept {
    if (g_stream_rt_op_hook != nullptr) {
        g_stream_rt_op_hook(g_stream_rt_op_ctx, op);
    }
}
void set_stream_after_req_gen_hook_for_testing(void (*fn)(void*, std::uint64_t),
                                               void* ctx) noexcept {
    g_stream_after_req_gen_hook = fn;
    g_stream_after_req_gen_ctx = ctx;
}
void notify_stream_after_req_gen_for_testing(std::uint64_t gen) noexcept {
    if (g_stream_after_req_gen_hook != nullptr) {
        g_stream_after_req_gen_hook(g_stream_after_req_gen_ctx, gen);
    }
}
void set_stream_before_fill_hook_for_testing(void (*fn)(void*), void* ctx) noexcept {
    g_stream_before_fill_hook = fn;
    g_stream_before_fill_ctx = ctx;
}
void notify_stream_before_fill_for_testing() noexcept {
    if (g_stream_before_fill_hook != nullptr) {
        g_stream_before_fill_hook(g_stream_before_fill_ctx);
    }
}
}
#endif

std::shared_ptr<const Stream> sound_stream(std::shared_ptr<const Sound> sound,
                                           const StreamFile& settings) {
    return std::make_shared<SoundStream>(std::move(sound), settings);
}

std::shared_ptr<const Stream>
randomizer_stream(std::vector<std::pair<std::shared_ptr<const Stream>, float>> streams,
                  const StreamFile& settings) {
    return std::make_shared<RandomizerStream>(std::move(streams), settings);
}

std::shared_ptr<const Stream> generator_stream(const StreamFile& settings) {
    return std::make_shared<GeneratorStream>(settings);
}

std::shared_ptr<const Stream> polyphonic_stream(const StreamFile& settings) {
    return std::make_shared<PolyphonicStream>(std::clamp(settings.polyphony, 0, 128));
}

std::shared_ptr<const Stream> microphone_stream() {
    return std::make_shared<MicrophoneStream>();
}

bool LoadedStream::stale() const {
    std::size_t i = 0;
    for (const auto& sound : sounds) {
        if (i >= versions.size() || sound.version() != versions[i]) {
            return true;
        }
        ++i;
    }
    for (const auto& file : files) {
        if (i >= versions.size() || file.version() != versions[i]) {
            return true;
        }
        ++i;
    }
    return false;
}

Result<LoadedStream> load_stream(asset::Assets& assets, std::string_view path) {
    LoadedStream loaded;
    auto stream = load_stream_at(assets, path, 0, loaded);
    if (!stream) {
        return stream.error();
    }
    loaded.stream = std::move(stream).value();
    for (const auto& sound : loaded.sounds) {
        loaded.versions.push_back(sound.version());
    }
    for (const auto& file : loaded.files) {
        loaded.versions.push_back(file.version());
    }
    return loaded;
}

namespace {

class VideoAudioReaderAdapter final : public detail::VideoAudioReader {
public:
    explicit VideoAudioReaderAdapter(std::unique_ptr<video::AudioStream> stream)
        : stream_(std::move(stream)) {}

    [[nodiscard]] bool eof() const noexcept override { return stream_->eof(); }
    [[nodiscard]] std::size_t buffer_bytes() const noexcept override {
        return stream_->buffer_bytes();
    }
    bool seek_frame(std::uint64_t target_frame) override {
#ifdef SLASH_AUDIO_TEST_HOOKS
        detail::notify_stream_rt_op_for_testing(detail::StreamRtOp::DecoderSeek);
#endif
        auto res = stream_->seek_frame(target_frame);
        if (!res) {
            last_error_ = res.error().message;
            return false;
        }
        last_error_.clear();
        return true;
    }
    bool read(std::span<float> out_interleaved, std::size_t& out_frames) override {
#ifdef SLASH_AUDIO_TEST_HOOKS
        detail::notify_stream_rt_op_for_testing(detail::StreamRtOp::DecoderRead);
#endif
        auto res = stream_->read(out_interleaved);
        if (!res) {
            out_frames = 0;
            last_error_ = res.error().message;
            return false;
        }
        out_frames = res.value();
        return true;
    }
    [[nodiscard]] std::string last_error() const override { return last_error_; }

private:
    std::unique_ptr<video::AudioStream> stream_;
    std::string last_error_;
};

class VideoAudioStream final : public Stream {
public:
    VideoAudioStream(std::shared_ptr<const Sound> sound,
                     std::shared_ptr<const video::VideoFile> video, std::size_t track,
                     std::unique_ptr<video::AudioStream> initial)
        : sound_(std::move(sound)), video_(std::move(video)), track_(track),
          initial_(std::move(initial)) {}

    [[nodiscard]] std::unique_ptr<Playback> instantiate(int mix_rate,
                                                        std::uint32_t /*random*/) const override {
        std::unique_ptr<video::AudioStream> preopened;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            preopened = std::move(initial_);
        }
        auto shared_preopened =
            std::make_shared<std::unique_ptr<video::AudioStream>>(std::move(preopened));
        auto opener = [video = video_, track = track_,
                       shared_preopened]() -> std::unique_ptr<detail::VideoAudioReader> {
#ifdef SLASH_AUDIO_TEST_HOOKS
            detail::notify_stream_rt_op_for_testing(detail::StreamRtOp::DecoderOpen);
#endif
            if (*shared_preopened != nullptr) {
                return std::make_unique<VideoAudioReaderAdapter>(std::move(*shared_preopened));
            }
            auto opened = video::AudioStream::open(video, track);
            if (!opened) {
                return nullptr;
            }
            return std::make_unique<VideoAudioReaderAdapter>(std::move(opened).value());
        };
        return std::make_unique<StreamingPlayback>(sound_, StreamFile{}, mix_rate,
                                                   std::move(opener));
    }

    [[nodiscard]] double length() const override { return sound_->length(); }

    [[nodiscard]] std::size_t buffer_bytes() const noexcept override {
        const std::lock_guard<std::mutex> lock(mutex_);
        return initial_ ? initial_->buffer_bytes() : 0;
    }

private:
    std::shared_ptr<const Sound> sound_;
    std::shared_ptr<const video::VideoFile> video_;
    std::size_t track_ = 0;
    mutable std::mutex mutex_;
    mutable std::unique_ptr<video::AudioStream> initial_;
};

}

namespace detail {

std::shared_ptr<const Stream> make_video_audio_stream(std::shared_ptr<const Sound> sound,
                                                      std::shared_ptr<const video::VideoFile> video,
                                                      std::size_t track,
                                                      std::unique_ptr<video::AudioStream> initial) {
    return std::make_shared<VideoAudioStream>(std::move(sound), std::move(video), track,
                                              std::move(initial));
}

}

}
