// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#include "sound_io.hpp"

#include "slash/audio/audio.hpp"
#include "slash/audio/sound_graph.hpp"
#include "slash/audio/spsc_ring.hpp"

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
            if (static_cast<int>(idx) >= internal_end_ && internal_end_ >= 0 &&
                mixed_frames_total == -1) {
                mixed_frames_total = i;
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
                for (int k = 0; k < kCubicHistory; ++k) {
                    internal_[static_cast<std::size_t>(k)] =
                        internal_[static_cast<std::size_t>(k) + kInternalLen];
                }
                const int mixed = mix_internal(internal_.data() + kCubicHistory, kInternalLen);
                internal_end_ = mixed != kInternalLen ? mixed : -1;
                mix_offset_ -= static_cast<std::uint64_t>(kInternalLen) << kFpBits;
            }
        }
        if (mixed_frames_total == -1 && i == frames) {
            mixed_frames_total = frames;
        }
        return mixed_frames_total;
    }

protected:
    void begin_resample() {
        for (int k = 0; k < kCubicHistory; ++k) {
            internal_[static_cast<std::size_t>(k)] = {};
        }
        static_cast<void>(mix_internal(internal_.data() + kCubicHistory, kInternalLen));
        mix_offset_ = 0;
    }

    void begin_resample_with_prefix(std::size_t prefix_len) {
        for (int k = 0; k < kCubicHistory; ++k) {
            internal_[static_cast<std::size_t>(k)] = {};
        }
        const std::size_t clamped = std::min<std::size_t>(prefix_len, kInternalLen);
        const auto remaining = static_cast<int>(kInternalLen - clamped);
        if (remaining > 0) {
            static_cast<void>(mix_internal(internal_.data() + kCubicHistory + clamped, remaining));
        }
        mix_offset_ = 0;
        internal_end_ = -1;
    }

    void reset_resample_end() { internal_end_ = -1; }

    void clear_resample_state() noexcept {
        internal_.fill({});
        mix_offset_ = 0;
        internal_end_ = -1;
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
        active_.store(true, std::memory_order_release);
        begin_resample();
    }
    void stop() override { active_.store(false, std::memory_order_release); }
    [[nodiscard]] bool is_playing() const override {
        return active_.load(std::memory_order_acquire);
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
        const std::int64_t loop_begin = loop_begin_;
        const std::int64_t loop_end = loop_end_;
        const bool looping = loop_mode_ != LoopMode::Disabled;
        const std::int64_t begin_limit = looping ? loop_begin : 0;
        const std::int64_t end_limit = looping ? loop_end : len - 1;
        std::int32_t todo = frames;
        if (loop_mode_ == LoopMode::Backward) {
            sign_ = -1;
        }
        auto increment = static_cast<std::int8_t>(sign_ < 0 ? -1 : 1);
        Frame* dst = buffer;
        while (todo > 0) {
            if (increment < 0) {
                if (looping && offset_ < loop_begin) {
                    if (loop_mode_ == LoopMode::PingPong) {
                        offset_ = loop_begin + (loop_begin - offset_);
                        increment = static_cast<std::int8_t>(-increment);
                        sign_ *= -1;
                    } else {
                        offset_ = loop_end - (loop_begin - offset_);
                    }
                } else if (offset_ < 0) {
                    active_.store(false, std::memory_order_release);
                    break;
                }
            } else {
                if (looping && offset_ >= loop_end) {
                    if (loop_mode_ == LoopMode::PingPong) {
                        offset_ = loop_end - (offset_ - loop_end);
                        increment = static_cast<std::int8_t>(-increment);
                        sign_ *= -1;
                    } else {
                        offset_ = loop_begin + (offset_ - loop_end);
                    }
                } else if (offset_ >= len) {
                    active_.store(false, std::memory_order_release);
                    break;
                }
            }
            const std::int64_t limit = increment < 0 ? begin_limit : end_limit;
            const std::int64_t aux = (limit - offset_) / increment + 1;
            const auto target = static_cast<std::int32_t>(std::min<std::int64_t>(aux, todo));
            if (target <= 0) {
                active_.store(false, std::memory_order_release);
                break;
            }
            todo -= target;
            decode(dst, increment, target);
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
};

class DecoderPlayback final : public Resampled {
public:
    DecoderPlayback(std::shared_ptr<const Sound> sound, StreamFile settings, int mix_rate)
        : Resampled(mix_rate), sound_(std::move(sound)), settings_(std::move(settings)) {
        ma_decoder_config config =
            ma_decoder_config_init(ma_format_f32, static_cast<ma_uint32>(sound_->channels), 0);
        config.encodingFormat = sound_->format == Sound::Format::Vorbis ? ma_encoding_format_vorbis
                                                                        : ma_encoding_format_mp3;
        ready_ = ma_decoder_init_memory(sound_->data.data(), sound_->data.size(), &config,
                                        &decoder_) == MA_SUCCESS;
    }
    ~DecoderPlayback() override {
        if (ready_) {
            ma_decoder_uninit(&decoder_);
        }
    }
    DecoderPlayback(const DecoderPlayback&) = delete;
    DecoderPlayback& operator=(const DecoderPlayback&) = delete;
    DecoderPlayback(DecoderPlayback&&) = delete;
    DecoderPlayback& operator=(DecoderPlayback&&) = delete;

    void start(double from_seconds) override {
        active_.store(ready_, std::memory_order_release);
        static_cast<void>(seek(from_seconds));
        loops_.store(0, std::memory_order_relaxed);
        begin_resample();
    }
    void stop() override { active_.store(false, std::memory_order_release); }
    [[nodiscard]] bool is_playing() const override {
        return active_.load(std::memory_order_acquire);
    }
    [[nodiscard]] double position() const override {
        return published_position_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] int loop_count() const override { return loops_.load(std::memory_order_relaxed); }

private:
    void publish_position() noexcept {
        published_position_.store(static_cast<double>(frames_mixed_) / sound_->mix_rate,
                                  std::memory_order_relaxed);
    }

    bool seek(double seconds) {
        if (!active_.load(std::memory_order_acquire)) {
            return false;
        }
        if (seconds >= sound_->length()) {
            seconds = 0;
        }
        frames_mixed_ = static_cast<std::uint32_t>(sound_->mix_rate * seconds);
        publish_position();
        return ma_decoder_seek_to_pcm_frame(&decoder_, frames_mixed_) == MA_SUCCESS;
    }

    int read(Frame* out, int count) {
        std::array<float, static_cast<std::size_t>(kChunk) * 2> chunk{};
        int done = 0;
        while (done < count) {
            const int want = std::min(count - done, kChunk);
            ma_uint64 got = 0;
            ma_decoder_read_pcm_frames(&decoder_, chunk.data(), static_cast<ma_uint64>(want), &got);
            const bool stereo = sound_->channels == 2;
            for (ma_uint64 k = 0; k < got; ++k) {
                Frame& frame = out[done + static_cast<int>(k)];
                frame.left = chunk[stereo ? k * 2 : k];
                frame.right = chunk[stereo ? k * 2 + 1 : k];
            }
            done += static_cast<int>(got);
            if (static_cast<int>(got) < want) {
                break;
            }
        }
        return done;
    }

    int mix_internal(Frame* buffer, int frames) override {
        if (!active_.load(std::memory_order_acquire)) {
            return 0;
        }
        int todo = frames;
        int frames_mixed_this_step = frames;
        int beat_length_frames = -1;
        const bool use_loop = settings_.loop;
        const bool beat_loop = use_loop && settings_.bpm > 0 && settings_.beat_count > 0;
        if (beat_loop) {
            beat_length_frames = static_cast<int>(static_cast<double>(settings_.beat_count) *
                                                  sound_->mix_rate * 60.0 / settings_.bpm);
        }
        int zero_progress_retries = 0;
        while (todo > 0 && active_.load(std::memory_order_acquire)) {
            int want = todo;
            if (beat_loop) {
                want = std::clamp(beat_length_frames - static_cast<int>(frames_mixed_), 1, todo);
            }
            Frame* out = buffer + (frames - todo);
            const int got = read(out, want);
            for (int k = 0; k < got; ++k) {
                if (loop_fade_remaining_ < kFadeSize) {
                    const float weight = static_cast<float>(kFadeSize - loop_fade_remaining_) /
                                         static_cast<float>(kFadeSize);
                    const Frame& faded = loop_fade_[static_cast<std::size_t>(loop_fade_remaining_)];
                    out[k].left += faded.left * weight;
                    out[k].right += faded.right * weight;
                    ++loop_fade_remaining_;
                }
            }
            todo -= got;
            frames_mixed_ += static_cast<std::uint32_t>(got);
            publish_position();
            if (got > 0) {
                zero_progress_retries = 0;
                if (beat_loop && static_cast<int>(frames_mixed_) >= beat_length_frames) {
                    const int faded = read(loop_fade_.data(), kFadeSize);
                    std::fill(loop_fade_.begin() + faded, loop_fade_.end(), Frame{});
                    loop_fade_remaining_ = 0;
                    if (!seek(settings_.loop_offset)) {
                        frames_mixed_this_step = frames - todo;
                        std::fill(buffer + (frames - todo), buffer + frames, Frame{});
                        active_.store(false, std::memory_order_release);
                        break;
                    }
                    loops_.fetch_add(1, std::memory_order_relaxed);
                }
                continue;
            }
            if (use_loop && ++zero_progress_retries <= kMaxZeroProgressRetries &&
                seek(settings_.loop_offset)) {
                loops_.fetch_add(1, std::memory_order_relaxed);
            } else {
                frames_mixed_this_step = frames - todo;
                std::fill(buffer + (frames - todo), buffer + frames, Frame{});
                active_.store(false, std::memory_order_release);
                todo = 0;
            }
        }
        return frames_mixed_this_step;
    }

    [[nodiscard]] float stream_rate() const override {
        return static_cast<float>(sound_->mix_rate);
    }

    static constexpr int kChunk = 512;
    static constexpr int kFadeSize = 256;
    static constexpr int kMaxZeroProgressRetries = 2;

    std::shared_ptr<const Sound> sound_;
    StreamFile settings_;
    ma_decoder decoder_{};
    std::array<Frame, kFadeSize> loop_fade_{};
    int loop_fade_remaining_ = kFadeSize;
    std::uint32_t frames_mixed_ = 0;
    std::atomic<double> published_position_{0.0};
    std::atomic<int> loops_{0};
    bool ready_ = false;
    std::atomic<bool> active_{false};
};

class StreamingPlayback final : public Resampled {
public:
    StreamingPlayback(std::shared_ptr<const Sound> sound, StreamFile settings, int mix_rate)
        : Resampled(mix_rate), sound_(std::move(sound)),
          core_(std::make_shared<detail::StreamCore>(sound_, std::move(settings))),
          loop_mode_(core_->loop_mode()), loop_begin_(core_->loop_begin()),
          loop_end_(core_->loop_end()), beat_length_frames_(core_->beat_length_frames()),
          compressed_loop_(core_->compressed_loop()),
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
    }

    void start(double from_seconds) override {
        std::uint64_t gen = 0;
        std::int64_t start_frame = 0;
        const bool ok = core_->start_seek(from_seconds, gen, start_frame);
        if (!ok) {
            active_.store(false, std::memory_order_release);
            core_->mark_eof_from_stop();
            return;
        }
        core_->clear_stop_flag();
        published_position_.store(
            sound_->mix_rate > 0 ? static_cast<double>(start_frame) / sound_->mix_rate : 0.0,
            std::memory_order_relaxed);
        loops_.store(0, std::memory_order_relaxed);
        active_.store(true, std::memory_order_release);
        if (pool_ != nullptr) {
            pool_->notify();
        }
    }

    void stop() override {
        active_.store(false, std::memory_order_release);
        core_->mark_eof_from_stop();
    }

    [[nodiscard]] bool is_playing() const override {
        return active_.load(std::memory_order_acquire);
    }
    [[nodiscard]] double position() const override {
        return published_position_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] int loop_count() const override { return loops_.load(std::memory_order_relaxed); }

    int mix(Frame* buffer, float rate_scale, int frames) override {
        if (frames <= 0) {
            return 0;
        }
        if (!active_.load(std::memory_order_acquire)) {
            std::fill_n(buffer, frames, Frame{});
            return 0;
        }
        std::uint64_t active_gen = 0;
        detail::StreamCore::Slot* slot = core_->acquire_rt_slot(active_gen);
        if (slot == nullptr) {
            std::fill_n(buffer, frames, Frame{});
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
        if (active_gen != applied_gen_) {
            applied_gen_ = active_gen;
            pos_offset_ =
                static_cast<std::int64_t>(slot->start_frame.load(std::memory_order_relaxed));
            pos_sign_ =
                (sound_->format == Sound::Format::Wav && loop_mode_ == LoopMode::Backward) ? -1 : 1;
            begin_resample();
        }
        const int result = Resampled::mix(buffer, rate_scale, frames);
        active_slot_ = nullptr;
        return result;
    }

protected:
    int mix_internal(Frame* buffer, int frames) override {
        if (!active_.load(std::memory_order_acquire) || active_slot_ == nullptr) {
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
        advance_position(static_cast<std::int64_t>(got));
        if (reached_eof) {
            std::fill_n(buffer + static_cast<std::ptrdiff_t>(got), frames - static_cast<int>(got),
                        Frame{});
            active_.store(false, std::memory_order_release);
            return static_cast<int>(got);
        }
        if (got < static_cast<std::size_t>(frames)) {
            std::fill_n(buffer + static_cast<std::ptrdiff_t>(got), frames - static_cast<int>(got),
                        Frame{});
        }
        return frames;
    }

    [[nodiscard]] float stream_rate() const override {
        return static_cast<float>(sound_->mix_rate);
    }

private:
    void advance_position(std::int64_t got) noexcept {
        if (got <= 0 || sound_->mix_rate <= 0) {
            return;
        }
        if (sound_->format == Sound::Format::Wav) {
            const bool looping = loop_mode_ != LoopMode::Disabled;
            std::int64_t rem = got;
            while (rem > 0) {
                if (looping && pos_sign_ > 0 && pos_offset_ >= loop_end_) {
                    if (loop_mode_ == LoopMode::PingPong) {
                        pos_offset_ = loop_end_ - (pos_offset_ - loop_end_);
                        pos_sign_ = -1;
                    } else {
                        pos_offset_ = loop_begin_ + (pos_offset_ - loop_end_);
                    }
                    loops_.fetch_add(1, std::memory_order_relaxed);
                } else if (looping && pos_sign_ < 0 && pos_offset_ < loop_begin_) {
                    if (loop_mode_ == LoopMode::PingPong) {
                        pos_offset_ = loop_begin_ + (loop_begin_ - pos_offset_);
                        pos_sign_ = 1;
                    } else {
                        pos_offset_ = loop_end_ - (loop_begin_ - pos_offset_);
                    }
                    loops_.fetch_add(1, std::memory_order_relaxed);
                }
                const std::int64_t step =
                    looping
                        ? std::min<std::int64_t>(
                              rem, std::max<std::int64_t>(1, pos_sign_ > 0
                                                                 ? (loop_end_ - pos_offset_)
                                                                 : (pos_offset_ - loop_begin_ + 1)))
                        : rem;
                pos_offset_ += pos_sign_ * step;
                rem -= step;
            }
            pos_offset_ = std::clamp<std::int64_t>(pos_offset_, 0, sound_->frames);
        } else {
            std::int64_t wrap_len = 0;
            if (compressed_loop_) {
                wrap_len = beat_length_frames_ > 0 ? beat_length_frames_ : sound_->frames;
            }
            pos_offset_ += got;
            if (wrap_len > 0) {
                while (pos_offset_ >= wrap_len) {
                    pos_offset_ = loop_offset_frame_ + (pos_offset_ - wrap_len);
                    loops_.fetch_add(1, std::memory_order_relaxed);
                    if (wrap_len <= loop_offset_frame_) {
                        pos_offset_ = loop_offset_frame_;
                        break;
                    }
                }
            } else {
                pos_offset_ = std::min<std::int64_t>(pos_offset_, sound_->frames);
            }
        }
        published_position_.store(static_cast<double>(pos_offset_) /
                                      static_cast<double>(sound_->mix_rate),
                                  std::memory_order_relaxed);
    }

    std::shared_ptr<const Sound> sound_;
    std::shared_ptr<detail::StreamCore> core_;
    std::shared_ptr<StreamDecoderPool> pool_;
    detail::StreamCore::Slot* active_slot_ = nullptr;
    LoopMode loop_mode_ = LoopMode::Disabled;
    std::int64_t loop_begin_ = 0;
    std::int64_t loop_end_ = 0;
    std::int64_t beat_length_frames_ = -1;
    bool compressed_loop_ = false;
    std::int64_t loop_offset_frame_ = 0;
    std::int64_t pos_offset_ = 0;
    std::int8_t pos_sign_ = 1;
    std::uint64_t applied_gen_ = 0;
    std::atomic<double> published_position_{0.0};
    std::atomic<int> loops_{0};
    std::atomic<bool> active_{false};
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
                } else if (tail < range.end) {
                    const std::size_t clamped_begin = std::max(tail, range.begin);
                    if (range.end <= clamped_begin) {
                        clear_generator_resample();
                    } else if (has_staged_ && staged_slot_ == pinned_slot_ &&
                               staged_begin_ == range.begin && staged_end_ == tail &&
                               tail > range.begin) {
                        const std::size_t prefix_len = tail - range.begin;
                        const std::size_t total_limit =
                            std::min<std::size_t>(kPrimeCap, range.end - range.begin);
                        priming_ = true;
                        prime_prefix_ = prefix_len;
                        prime_begin_ = range.begin;
                        prime_limit_ = total_limit > prefix_len ? total_limit - prefix_len : 0;
                        begin_resample_with_prefix(prefix_len);
                        prime_limit_ = 0;
                        prime_prefix_ = 0;
                        prime_begin_ = 0;
                        priming_ = false;
                    } else {
                        priming_ = true;
                        prime_prefix_ = 0;
                        prime_begin_ = clamped_begin;
                        prime_limit_ = std::min<std::size_t>(kPrimeCap, range.end - clamped_begin);
                        begin_resample();
                        prime_limit_ = 0;
                        prime_begin_ = 0;
                        priming_ = false;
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
            staged_slot_ = pinned_slot_;
            staged_begin_ = prime_begin_;
            staged_end_ = tail + got;
            has_staged_ = (prime_prefix_ + got) > 0;
            return frames;
        }
        staged_slot_ = pinned_slot_;
        staged_begin_ = tail;
        staged_end_ = tail + got;
        has_staged_ = got > 0;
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
        staged_begin_ = 0;
        staged_end_ = 0;
        has_staged_ = false;
    }

    std::uint8_t pinned_slot_ = 0;
    std::uint8_t staged_slot_ = 0;
    std::size_t staged_begin_ = 0;
    std::size_t staged_end_ = 0;
    bool has_staged_ = false;
    bool priming_ = false;
    std::size_t prime_limit_ = 0;
    std::size_t prime_prefix_ = 0;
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
            return 0;
        }
        if (!active_) {
            std::fill_n(buffer, frames, Frame{});
            return 0;
        }
        const Server::InputSnapshot snap = server_->input_snapshot();
        if (snap.status == Server::InputSnapshotStatus::Busy) {
            std::fill_n(buffer, frames, Frame{});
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

    void start(double /*from_seconds*/) override {
        if (active_.load(std::memory_order_acquire)) {
            stop();
        }
        active_.store(true, std::memory_order_release);
    }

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
            slot.pending_play = true;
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
                if (slot.pending_play) {
                    retire_rt_slot(si);
                    continue;
                }
                next_volume = 0.0F;
            }
            if (slot.pending_play) {
                slot.child->playback->start(slot.play_offset);
                slot.pending_play = false;
            }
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
            child->stream = std::move(stream);
            child->slot = static_cast<std::uint32_t>(i);
            child->id = id;
            shared_slots_[i].volume_db.store(volume_db, std::memory_order_relaxed);
            shared_slots_[i].pitch_scale.store(pitch_scale, std::memory_order_relaxed);
            shared_slots_[i].stop_id.store(0, std::memory_order_release);
            shared_slots_[i].epoch.store(cur_epoch, std::memory_order_release);
            shared_slots_[i].published.store(pack_status(id, true), std::memory_order_release);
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
            if (dead != nullptr && dead->slot < polyphony_ &&
                main_slots_[dead->slot].id == dead->id) {
                main_slots_[dead->slot].in_use = false;
                main_slots_[dead->slot].id = 0;
                main_slots_[dead->slot].epoch = 0;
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

    void start(double from_seconds) override {
        if (playing_) {
            playing_->start(from_seconds);
        }
    }
    void stop() override {
        if (playing_) {
            playing_->stop();
        }
    }
    [[nodiscard]] bool is_playing() const override { return playing_ && playing_->is_playing(); }
    [[nodiscard]] double position() const override { return playing_ ? playing_->position() : 0.0; }
    [[nodiscard]] int loop_count() const override { return playing_ ? playing_->loop_count() : 0; }
    int mix(Frame* buffer, float rate_scale, int frames) override {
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
    std::unique_ptr<Playback> playing_;
    float pitch_scale_;
    float volume_scale_;
};

class SoundStream final : public Stream {
public:
    SoundStream(std::shared_ptr<const Sound> sound, StreamFile settings)
        : sound_(std::move(sound)), settings_(std::move(settings)) {}

    [[nodiscard]] std::unique_ptr<Playback> instantiate(int mix_rate,
                                                        std::uint32_t /*random*/) const override {
        if (sound_->streamed) {
            return std::make_unique<StreamingPlayback>(sound_, settings_, mix_rate);
        }
        if (sound_->format == Sound::Format::Wav) {
            return std::make_unique<PcmPlayback>(sound_, settings_, mix_rate);
        }
        return std::make_unique<DecoderPlayback>(sound_, settings_, mix_rate);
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

}
