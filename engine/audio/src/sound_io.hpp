#pragma once

#include "slash/audio/audio.hpp"
#include "slash/audio/spsc_ring.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <miniaudio.h>
#include <mutex>
#include <span>
#include <vector>

#if !defined(__EMSCRIPTEN__) || defined(__EMSCRIPTEN_PTHREADS__)
#include <thread>
#define SLASH_AUDIO_HAS_DECODE_THREAD 1
#else
#define SLASH_AUDIO_HAS_DECODE_THREAD 0
#endif

namespace slash::audio::detail {

inline ma_encoding_format encoding_format_of(Sound::Format format) noexcept {
    switch (format) {
    case Sound::Format::Vorbis:
        return ma_encoding_format_vorbis;
    case Sound::Format::Mp3:
        return ma_encoding_format_mp3;
    case Sound::Format::Wav:
        return ma_encoding_format_wav;
    }
    return ma_encoding_format_wav;
}

class StreamDecoder {
public:
    StreamDecoder() = default;
    ~StreamDecoder() { close(); }
    StreamDecoder(const StreamDecoder&) = delete;
    StreamDecoder& operator=(const StreamDecoder&) = delete;
    StreamDecoder(StreamDecoder&&) = delete;
    StreamDecoder& operator=(StreamDecoder&&) = delete;

    bool open(std::unique_ptr<platform::ReadStream> stream, Sound::Format format,
              ma_format output_format = ma_format_unknown, ma_uint32 output_channels = 0) {
        close();
        if (stream == nullptr || !stream->is_open()) {
            return false;
        }
        if (!stream->seek(0, platform::ReadStream::SeekOrigin::Start)) {
            return false;
        }
        stream_ = std::move(stream);
        ma_decoder_config config = ma_decoder_config_init(output_format, output_channels, 0);
        config.encodingFormat = encoding_format_of(format);
        if (ma_decoder_init(on_read, on_seek, stream_.get(), &config, &decoder_) != MA_SUCCESS) {
            stream_.reset();
            return false;
        }
        ready_ = true;
        return true;
    }

    bool open_pcm_exact(std::unique_ptr<platform::ReadStream> stream, Sound::Format format,
                        int& out_channels, int& out_rate, bool& out_integer) {
        close();
        if (stream == nullptr || !stream->is_open()) {
            return false;
        }
        if (!stream->seek(0, platform::ReadStream::SeekOrigin::Start)) {
            return false;
        }
        ma_decoder_config probe_cfg = ma_decoder_config_init(ma_format_unknown, 0, 0);
        probe_cfg.encodingFormat = encoding_format_of(format);
        ma_decoder probe{};
        if (ma_decoder_init(on_read, on_seek, stream.get(), &probe_cfg, &probe) != MA_SUCCESS) {
            return false;
        }
        ma_format fmt = ma_format_unknown;
        ma_uint32 channels = 0;
        ma_uint32 rate = 0;
        const bool ok =
            ma_decoder_get_data_format(&probe, &fmt, &channels, &rate, nullptr, 0) == MA_SUCCESS &&
            channels > 0 && rate > 0;
        ma_decoder_uninit(&probe);
        if (!ok) {
            return false;
        }
        const bool integer = format == Sound::Format::Wav && fmt != ma_format_f32;
        const ma_uint32 clamped_ch = std::min<ma_uint32>(channels, 2);
        if (!open(std::move(stream), format, integer ? ma_format_s32 : ma_format_f32, clamped_ch)) {
            return false;
        }
        out_channels = static_cast<int>(clamped_ch);
        out_rate = static_cast<int>(rate);
        out_integer = integer;
        return true;
    }

    ma_uint64 read_frames(void* out, ma_uint64 frames) {
        if (!ready_ || frames == 0) {
            return 0;
        }
        ma_uint64 read = 0;
        static_cast<void>(ma_decoder_read_pcm_frames(&decoder_, out, frames, &read));
        return read;
    }

    bool seek_frame(ma_uint64 frame) {
        if (!ready_) {
            return false;
        }
        return ma_decoder_seek_to_pcm_frame(&decoder_, frame) == MA_SUCCESS;
    }

    [[nodiscard]] bool is_open() const noexcept { return ready_; }
    [[nodiscard]] ma_decoder* raw() noexcept { return ready_ ? &decoder_ : nullptr; }

    void close() noexcept {
        if (ready_) {
            ma_decoder_uninit(&decoder_);
            ready_ = false;
        }
        stream_.reset();
    }

private:
    static ma_result on_read(ma_decoder* decoder, void* out, size_t bytes, size_t* bytes_read) {
        auto* stream = static_cast<platform::ReadStream*>(decoder->pUserData);
        if (stream == nullptr || !stream->is_open()) {
            if (bytes_read != nullptr) {
                *bytes_read = 0;
            }
            return MA_IO_ERROR;
        }
        const std::size_t got =
            stream->read(std::span<std::byte>(static_cast<std::byte*>(out), bytes));
        if (bytes_read != nullptr) {
            *bytes_read = got;
        }
        if (got == 0) {
            return stream->ok() ? MA_AT_END : MA_IO_ERROR;
        }
        return MA_SUCCESS;
    }

    static ma_result on_seek(ma_decoder* decoder, ma_int64 offset, ma_seek_origin origin) {
        auto* stream = static_cast<platform::ReadStream*>(decoder->pUserData);
        if (stream == nullptr || !stream->is_open()) {
            return MA_IO_ERROR;
        }
        platform::ReadStream::SeekOrigin target = platform::ReadStream::SeekOrigin::Start;
        if (origin == ma_seek_origin_current) {
            target = platform::ReadStream::SeekOrigin::Current;
        } else if (origin == ma_seek_origin_end) {
            target = platform::ReadStream::SeekOrigin::End;
        }
        return stream->seek(static_cast<std::int64_t>(offset), target) ? MA_SUCCESS : MA_IO_ERROR;
    }

    std::unique_ptr<platform::ReadStream> stream_;
    ma_decoder decoder_{};
    bool ready_ = false;
};

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)
#endif
class StreamCore {
public:
    static constexpr std::size_t kRingCapacity = 32768;
    static constexpr std::size_t kPrebufferFrames = 8192;
    static constexpr std::size_t kHighWaterFrames = 24576;
    static constexpr std::size_t kMaxPumpFrames = 4096;
    static constexpr std::size_t kChunkFrames = 512;
    static constexpr int kFadeSize = 256;
    static constexpr int kMaxZeroProgressRetries = 2;
    static constexpr std::uint32_t kNoSlot = 3U;

    struct Slot {
        SpscRing<Frame> ring{kRingCapacity};
        std::atomic<std::uint64_t> gen{0};
        std::atomic<std::uint64_t> start_frame{0};
        std::atomic<std::uint64_t> frames_written{0};
        std::atomic<bool> eof{true};
    };

    StreamCore(std::shared_ptr<const Sound> sound, StreamFile settings)
        : sound_(std::move(sound)), settings_(std::move(settings)), loop_mode_(settings_.loop_mode),
          loop_begin_(std::clamp<std::int64_t>(settings_.loop_begin, 0, sound_->frames)),
          loop_end_(settings_.loop_end < 0 ? sound_->frames
                                           : std::min(settings_.loop_end, sound_->frames)) {
        if (sound_->format == Sound::Format::Wav && loop_end_ <= loop_begin_) {
            loop_mode_ = LoopMode::Disabled;
        }
        if (sound_->format != Sound::Format::Wav && settings_.loop && settings_.bpm > 0.0 &&
            settings_.beat_count > 0) {
            beat_length_frames_ =
                static_cast<std::int64_t>(static_cast<double>(settings_.beat_count) *
                                          sound_->mix_rate * 60.0 / settings_.bpm);
        }
    }

    ~StreamCore() { close(); }
    StreamCore(const StreamCore&) = delete;
    StreamCore& operator=(const StreamCore&) = delete;
    StreamCore(StreamCore&&) = delete;
    StreamCore& operator=(StreamCore&&) = delete;

    void set_async(bool async) noexcept { async_.store(async, std::memory_order_release); }
    [[nodiscard]] bool is_async() const noexcept { return async_.load(std::memory_order_acquire); }

    bool start_seek(double from_seconds, std::uint64_t& out_gen, std::int64_t& out_start_frame) {
        struct SeekWaitGuard {
            std::atomic<std::uint32_t>& waiters;
            explicit SeekWaitGuard(std::atomic<std::uint32_t>& w) noexcept : waiters(w) {
                waiters.fetch_add(1U, std::memory_order_release);
            }
            ~SeekWaitGuard() noexcept { waiters.fetch_sub(1U, std::memory_order_release); }
            SeekWaitGuard(const SeekWaitGuard&) = delete;
            SeekWaitGuard& operator=(const SeekWaitGuard&) = delete;
            SeekWaitGuard(SeekWaitGuard&&) = delete;
            SeekWaitGuard& operator=(SeekWaitGuard&&) = delete;
        } const wait_guard{seek_waiters_};
        const std::lock_guard<std::mutex> lock(decode_mutex_);
        if (closed_.load(std::memory_order_acquire)) {
            return false;
        }
        if (!ensure_decoder()) {
            return false;
        }
        double seconds = from_seconds;
        const double max_len = sound_->length();
        if (sound_->format == Sound::Format::Wav) {
            if (seconds < 0.0) {
                seconds = 0.0;
            } else if (max_len > 0.0 && seconds >= max_len) {
                seconds = std::max(0.0, max_len - 0.001);
            }
        } else {
            if (seconds < 0.0 || (max_len > 0.0 && seconds >= max_len)) {
                seconds = 0.0;
            }
        }
        const auto start_frame =
            static_cast<std::int64_t>(seconds * static_cast<double>(sound_->mix_rate));
        const std::uint64_t pub = published_.load(std::memory_order_acquire);
        const auto pub_slot = static_cast<std::uint32_t>(pub & 3U);
        const std::uint64_t next_gen = (pub >> 2U) + 1U;
        const std::uint32_t rt_slot = rt_busy_slot_.load(std::memory_order_seq_cst);
        std::uint32_t free_slot = 0U;
        for (std::uint32_t candidate = 0U; candidate < 3U; ++candidate) {
            if (candidate != pub_slot && candidate != rt_slot) {
                free_slot = candidate;
                break;
            }
        }
        Slot& slot = slots_[free_slot];
        slot.ring.reset_quiescent();
        slot.gen.store(next_gen, std::memory_order_relaxed);
        slot.start_frame.store(static_cast<std::uint64_t>(std::max<std::int64_t>(start_frame, 0)),
                               std::memory_order_relaxed);
        slot.frames_written.store(0, std::memory_order_relaxed);
        slot.eof.store(false, std::memory_order_relaxed);

        offset_ = std::max<std::int64_t>(start_frame, 0);
        frames_decoded_ = static_cast<std::uint64_t>(offset_);
        sign_ = (sound_->format == Sound::Format::Wav && loop_mode_ == LoopMode::Backward) ? -1 : 1;
        loop_fade_remaining_ = kFadeSize;
        decoder_eof_ = false;
        if (!decoder_.seek_frame(static_cast<ma_uint64>(offset_))) {
            slot.eof.store(true, std::memory_order_relaxed);
            decoder_eof_ = true;
            decoder_pos_ = -1;
        } else {
            decoder_pos_ = offset_;
        }
        fill_slot_locked(slot, kPrebufferFrames, kPrebufferFrames, false);
        const std::uint64_t next_pub = (next_gen << 2U) | static_cast<std::uint64_t>(free_slot);
        published_.store(next_pub, std::memory_order_seq_cst);
        out_gen = next_gen;
        out_start_frame = offset_;
        return true;
    }

    bool pump(bool try_lock) {
        if (closed_.load(std::memory_order_acquire)) {
            return false;
        }
        if (try_lock && seek_waiters_.load(std::memory_order_acquire) != 0U) {
            return false;
        }
        std::unique_lock<std::mutex> lock(decode_mutex_, std::defer_lock);
        if (try_lock) {
            if (!lock.try_lock()) {
                return false;
            }
        } else {
            lock.lock();
        }
        if (closed_.load(std::memory_order_acquire) || !decoder_.is_open() || decoder_eof_) {
            return false;
        }
        const std::uint64_t pub = published_.load(std::memory_order_acquire);
        if ((pub >> 2U) == 0U) {
            return false;
        }
        Slot& slot = slots_[static_cast<std::size_t>(pub & 3U)];
        if (slot.eof.load(std::memory_order_relaxed)) {
            return false;
        }
        if (slot.ring.available_read() >= kHighWaterFrames) {
            return false;
        }
        const std::size_t budget = try_lock ? kMaxPumpFrames : kHighWaterFrames;
        const std::size_t produced = fill_slot_locked(slot, kHighWaterFrames, budget, try_lock);
        return produced > 0 && !decoder_eof_ && slot.ring.available_read() < kHighWaterFrames;
    }

    void close() noexcept {
        closed_.store(true, std::memory_order_release);
        const std::lock_guard<std::mutex> lock(decode_mutex_);
        decoder_.close();
        decoder_eof_ = true;
    }

    void mark_eof_from_stop() noexcept { closed_for_play_.store(true, std::memory_order_release); }
    void clear_stop_flag() noexcept { closed_for_play_.store(false, std::memory_order_release); }
    [[nodiscard]] bool stopped() const noexcept {
        return closed_for_play_.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::uint64_t published() const noexcept {
        return published_.load(std::memory_order_acquire);
    }

    [[nodiscard]] Slot* acquire_rt_slot(std::uint64_t& out_gen) noexcept {
        for (int attempt = 0; attempt < 2; ++attempt) {
            const std::uint64_t pub = published_.load(std::memory_order_acquire);
            const std::uint64_t gen = pub >> 2U;
            if (gen == 0U) {
                return nullptr;
            }
            const auto slot_idx = static_cast<std::uint32_t>(pub & 3U);
            rt_busy_slot_.store(slot_idx, std::memory_order_seq_cst);
            if (published_.load(std::memory_order_seq_cst) == pub) {
                out_gen = gen;
                return &slots_[slot_idx];
            }
            rt_busy_slot_.store(kNoSlot, std::memory_order_release);
        }
        return nullptr;
    }

    void release_rt_slot() noexcept { rt_busy_slot_.store(kNoSlot, std::memory_order_release); }

    [[nodiscard]] const Sound& sound() const noexcept { return *sound_; }
    [[nodiscard]] LoopMode loop_mode() const noexcept { return loop_mode_; }
    [[nodiscard]] std::int64_t loop_begin() const noexcept { return loop_begin_; }
    [[nodiscard]] std::int64_t loop_end() const noexcept { return loop_end_; }
    [[nodiscard]] std::int64_t beat_length_frames() const noexcept { return beat_length_frames_; }
    [[nodiscard]] bool compressed_loop() const noexcept {
        return sound_->format != Sound::Format::Wav && settings_.loop;
    }
    [[nodiscard]] double loop_offset() const noexcept { return settings_.loop_offset; }

private:
    bool ensure_decoder() {
        if (decoder_.is_open()) {
            return true;
        }
        if (!sound_->open_stream) {
            return false;
        }
        auto opened = sound_->open_stream();
        if (!opened) {
            return false;
        }
        return decoder_.open_pcm_exact(std::move(opened).value(), sound_->format, channels_, rate_,
                                       integer_pcm_);
    }

    int decode_forward_raw(Frame* out, int count) {
        constexpr float kIntegerScale = 1.0F / 2147483648.0F;
        int done = 0;
        const bool stereo = channels_ == 2;
        while (done < count) {
            const int want = std::min(count - done, static_cast<int>(kChunkFrames));
            const ma_uint64 got = decoder_.read_frames(
                integer_pcm_ ? static_cast<void*>(ints_.data()) : floats_.data(),
                static_cast<ma_uint64>(want));
            if (integer_pcm_) {
                for (ma_uint64 k = 0; k < got; ++k) {
                    Frame& frame = out[done + static_cast<int>(k)];
                    frame.left = static_cast<float>(ints_[stereo ? k * 2 : k]) * kIntegerScale;
                    frame.right =
                        stereo ? static_cast<float>(ints_[k * 2 + 1]) * kIntegerScale : frame.left;
                }
            } else {
                for (ma_uint64 k = 0; k < got; ++k) {
                    Frame& frame = out[done + static_cast<int>(k)];
                    frame.left = floats_[stereo ? k * 2 : k];
                    frame.right = stereo ? floats_[k * 2 + 1] : frame.left;
                }
            }
            done += static_cast<int>(got);
            if (static_cast<int>(got) < want) {
                break;
            }
        }
        return done;
    }

    std::size_t decode_wav_locked(Slot& slot, std::size_t target_level, std::size_t max_frames,
                                  bool yield_to_seek) {
        const std::int64_t len = sound_->frames;
        const bool looping = loop_mode_ != LoopMode::Disabled;
        const std::int64_t begin_limit = looping ? loop_begin_ : 0;
        const std::int64_t end_limit = looping ? loop_end_ : len - 1;
        std::size_t total_pushed = 0;
        while (!decoder_eof_ && total_pushed < max_frames &&
               slot.ring.available_read() < target_level &&
               !closed_.load(std::memory_order_acquire)) {
            if (yield_to_seek && seek_waiters_.load(std::memory_order_acquire) != 0U) {
                break;
            }
            const std::size_t free_space = slot.ring.available_write();
            if (free_space == 0) {
                break;
            }
            const auto batch = static_cast<int>(std::min<std::size_t>(
                {free_space, kChunkFrames, target_level - slot.ring.available_read(),
                 max_frames - total_pushed}));
            int filled = 0;
            while (filled < batch) {
                if (sign_ < 0) {
                    if (looping && offset_ < loop_begin_) {
                        if (loop_mode_ == LoopMode::PingPong) {
                            offset_ = loop_begin_ + (loop_begin_ - offset_);
                            sign_ = 1;
                        } else {
                            offset_ = loop_end_ - (loop_begin_ - offset_);
                        }
                    } else if (offset_ < 0) {
                        decoder_eof_ = true;
                        break;
                    }
                } else {
                    if (looping && offset_ >= loop_end_) {
                        if (loop_mode_ == LoopMode::PingPong) {
                            offset_ = loop_end_ - (offset_ - loop_end_);
                            sign_ = -1;
                        } else {
                            offset_ = loop_begin_ + (offset_ - loop_end_);
                        }
                    } else if (offset_ >= len) {
                        decoder_eof_ = true;
                        break;
                    }
                }
                const std::int64_t limit = sign_ < 0 ? begin_limit : end_limit;
                const std::int64_t aux = (limit - offset_) / sign_ + 1;
                const auto take = static_cast<int>(std::min<std::int64_t>(
                    {aux, batch - filled, static_cast<std::int64_t>(kChunkFrames)}));
                if (take <= 0) {
                    decoder_eof_ = true;
                    break;
                }
                if (sign_ > 0) {
                    const std::int64_t clamped_pos = std::max<std::int64_t>(offset_, 0);
                    if (offset_ < 0 || clamped_pos >= len) {
                        std::fill_n(frames_.data() + filled, take, Frame{});
                    } else {
                        const auto readable =
                            static_cast<int>(std::min<std::int64_t>(take, len - clamped_pos));
                        if (decoder_pos_ != clamped_pos) {
                            static_cast<void>(
                                decoder_.seek_frame(static_cast<ma_uint64>(clamped_pos)));
                            decoder_pos_ = clamped_pos;
                        }
                        const int got = decode_forward_raw(frames_.data() + filled, readable);
                        decoder_pos_ += got;
                        if (got < take) {
                            std::fill_n(frames_.data() + filled + got, take - got, Frame{});
                        }
                    }
                    offset_ += take;
                } else {
                    const std::int64_t end_pos = offset_;
                    const std::int64_t start_pos = end_pos - (take - 1);
                    if (start_pos >= 0 && end_pos < len) {
                        static_cast<void>(decoder_.seek_frame(static_cast<ma_uint64>(start_pos)));
                        const int got = decode_forward_raw(frames_.data() + filled, take);
                        decoder_pos_ = start_pos + got;
                        std::reverse(frames_.data() + filled, frames_.data() + filled + got);
                        if (got < take) {
                            std::fill_n(frames_.data() + filled + got, take - got, Frame{});
                        }
                    } else {
                        for (int i = 0; i < take; ++i) {
                            const std::int64_t p = offset_ - i;
                            if (p >= 0 && p < len) {
                                static_cast<void>(decoder_.seek_frame(static_cast<ma_uint64>(p)));
                                const int got = decode_forward_raw(frames_.data() + filled + i, 1);
                                decoder_pos_ = p + got;
                            } else {
                                frames_[static_cast<std::size_t>(filled) +
                                        static_cast<std::size_t>(i)] = {};
                            }
                        }
                    }
                    offset_ -= take;
                }
                filled += take;
            }
            if (filled > 0) {
                const std::size_t pushed = slot.ring.push(
                    std::span<const Frame>(frames_.data(), static_cast<std::size_t>(filled)));
                slot.frames_written.fetch_add(pushed, std::memory_order_release);
                total_pushed += pushed;
            }
            if (decoder_eof_) {
                slot.eof.store(true, std::memory_order_release);
                break;
            }
        }
        return total_pushed;
    }

    std::size_t decode_compressed_locked(Slot& slot, std::size_t target_level,
                                         std::size_t max_frames, bool yield_to_seek) {
        const bool use_loop = settings_.loop;
        const bool beat_loop = use_loop && beat_length_frames_ > 0;
        const auto loop_offset_frame = static_cast<ma_uint64>(
            std::max(0.0, settings_.loop_offset) * static_cast<double>(sound_->mix_rate));
        int zero_retries = 0;
        std::size_t total_pushed = 0;
        while (!decoder_eof_ && total_pushed < max_frames &&
               slot.ring.available_read() < target_level &&
               !closed_.load(std::memory_order_acquire)) {
            if (yield_to_seek && seek_waiters_.load(std::memory_order_acquire) != 0U) {
                break;
            }
            const std::size_t free_space = slot.ring.available_write();
            if (free_space == 0) {
                break;
            }
            int want = static_cast<int>(std::min<std::size_t>(
                {free_space, kChunkFrames, target_level - slot.ring.available_read(),
                 max_frames - total_pushed}));
            if (beat_loop) {
                want = static_cast<int>(std::clamp<std::int64_t>(
                    beat_length_frames_ - static_cast<std::int64_t>(frames_decoded_), 1, want));
            }
            const int got = decode_forward_raw(frames_.data(), want);
            for (int k = 0; k < got; ++k) {
                if (loop_fade_remaining_ < kFadeSize) {
                    const float weight = static_cast<float>(kFadeSize - loop_fade_remaining_) /
                                         static_cast<float>(kFadeSize);
                    const Frame& faded = loop_fade_[static_cast<std::size_t>(loop_fade_remaining_)];
                    frames_[static_cast<std::size_t>(k)].left += faded.left * weight;
                    frames_[static_cast<std::size_t>(k)].right += faded.right * weight;
                    ++loop_fade_remaining_;
                }
            }
            if (got > 0) {
                const std::size_t pushed = slot.ring.push(
                    std::span<const Frame>(frames_.data(), static_cast<std::size_t>(got)));
                slot.frames_written.fetch_add(pushed, std::memory_order_release);
                total_pushed += pushed;
                frames_decoded_ += static_cast<std::uint64_t>(got);
                zero_retries = 0;
                if (beat_loop &&
                    static_cast<std::int64_t>(frames_decoded_) >= beat_length_frames_) {
                    const int faded = decode_forward_raw(loop_fade_.data(), kFadeSize);
                    std::fill(loop_fade_.begin() + faded, loop_fade_.end(), Frame{});
                    loop_fade_remaining_ = 0;
                    const double target_sec =
                        settings_.loop_offset >= sound_->length() ? 0.0 : settings_.loop_offset;
                    const auto target_frame =
                        static_cast<ma_uint64>(std::max(0.0, target_sec) * sound_->mix_rate);
                    if (!decoder_.seek_frame(target_frame)) {
                        decoder_eof_ = true;
                        slot.eof.store(true, std::memory_order_release);
                        break;
                    }
                    frames_decoded_ = target_frame;
                }
                continue;
            }
            if (use_loop && ++zero_retries <= kMaxZeroProgressRetries &&
                decoder_.seek_frame(
                    settings_.loop_offset >= sound_->length() ? 0 : loop_offset_frame)) {
                frames_decoded_ = settings_.loop_offset >= sound_->length() ? 0 : loop_offset_frame;
            } else {
                decoder_eof_ = true;
                slot.eof.store(true, std::memory_order_release);
                break;
            }
        }
        return total_pushed;
    }

    std::size_t fill_slot_locked(Slot& slot, std::size_t target_level, std::size_t max_frames,
                                 bool yield_to_seek) {
        if (sound_->format == Sound::Format::Wav) {
            return decode_wav_locked(slot, target_level, max_frames, yield_to_seek);
        }
        return decode_compressed_locked(slot, target_level, max_frames, yield_to_seek);
    }

    std::shared_ptr<const Sound> sound_;
    StreamFile settings_;
    LoopMode loop_mode_ = LoopMode::Disabled;
    std::int64_t loop_begin_ = 0;
    std::int64_t loop_end_ = 0;
    std::int64_t beat_length_frames_ = -1;

    std::array<Slot, 3> slots_;
    std::atomic<std::uint64_t> published_{0};
    std::atomic<std::uint32_t> rt_busy_slot_{kNoSlot};
    std::atomic<bool> closed_{false};
    std::atomic<bool> closed_for_play_{true};
    std::atomic<bool> async_{false};
    std::atomic<std::uint32_t> seek_waiters_{0};

    std::mutex decode_mutex_;
    StreamDecoder decoder_;
    int channels_ = 0;
    int rate_ = 0;
    bool integer_pcm_ = false;
    bool decoder_eof_ = false;
    std::int64_t offset_ = 0;
    std::int64_t decoder_pos_ = -1;
    std::uint64_t frames_decoded_ = 0;
    std::int8_t sign_ = 1;
    std::array<Frame, kFadeSize> loop_fade_{};
    int loop_fade_remaining_ = kFadeSize;
    std::array<float, kChunkFrames * 2> floats_{};
    std::array<std::int32_t, kChunkFrames * 2> ints_{};
    std::array<Frame, kChunkFrames> frames_{};
};
#ifdef _MSC_VER
#pragma warning(pop)
#endif

}

namespace slash::audio {

class StreamDecoderPool {
public:
    StreamDecoderPool() = default;
    ~StreamDecoderPool() { shutdown(); }
    StreamDecoderPool(const StreamDecoderPool&) = delete;
    StreamDecoderPool& operator=(const StreamDecoderPool&) = delete;
    StreamDecoderPool(StreamDecoderPool&&) = delete;
    StreamDecoderPool& operator=(StreamDecoderPool&&) = delete;

    void start() {
#if SLASH_AUDIO_HAS_DECODE_THREAD
        const std::lock_guard<std::mutex> lock(mutex_);
        if (running_) {
            return;
        }
        stopping_ = false;
        running_ = true;
        worker_ = std::thread([this] { run_loop(); });
#else
        const std::lock_guard<std::mutex> lock(mutex_);
        running_ = true;
#endif
    }

    void shutdown() {
#if SLASH_AUDIO_HAS_DECODE_THREAD
        std::thread to_join;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (!running_) {
                return;
            }
            stopping_ = true;
            running_ = false;
            to_join = std::move(worker_);
        }
        cv_.notify_all();
        if (to_join.joinable()) {
            to_join.join();
        }
#else
        const std::lock_guard<std::mutex> lock(mutex_);
        running_ = false;
#endif
    }

    [[nodiscard]] bool running() const noexcept {
        return running_flag_.load(std::memory_order_acquire);
    }

    void set_running_flag(bool value) noexcept {
        running_flag_.store(value, std::memory_order_release);
    }

    void register_stream(const std::shared_ptr<detail::StreamCore>& core) {
        if (!core) {
            return;
        }
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            std::erase_if(entries_, [](const std::weak_ptr<detail::StreamCore>& weak) {
                return weak.expired();
            });
            entries_.push_back(core);
        }
        notify();
    }

    void notify() {
#if SLASH_AUDIO_HAS_DECODE_THREAD
        cv_.notify_one();
#endif
    }

    bool pump_all() {
        std::vector<std::shared_ptr<detail::StreamCore>> snapshot;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            std::erase_if(entries_, [](const std::weak_ptr<detail::StreamCore>& weak) {
                return weak.expired();
            });
            snapshot.reserve(entries_.size());
            for (const auto& weak : entries_) {
                if (auto locked = weak.lock()) {
                    snapshot.push_back(std::move(locked));
                }
            }
        }
        bool need_more = false;
        for (const auto& core : snapshot) {
            if (!core->stopped()) {
                need_more = core->pump(true) || need_more;
            }
        }
        return need_more;
    }

private:
#if SLASH_AUDIO_HAS_DECODE_THREAD
    void run_loop() {
        running_flag_.store(true, std::memory_order_release);
        bool need_more = false;
        for (;;) {
            {
                std::unique_lock<std::mutex> lock(mutex_);
                if (stopping_) {
                    break;
                }
                if (!need_more) {
                    cv_.wait_for(lock, std::chrono::milliseconds(5));
                }
                if (stopping_) {
                    break;
                }
            }
            need_more = pump_all();
            if (need_more) {
                std::this_thread::yield();
            }
        }
        running_flag_.store(false, std::memory_order_release);
    }
#endif

    std::mutex mutex_;
#if SLASH_AUDIO_HAS_DECODE_THREAD
    std::condition_variable cv_;
    std::thread worker_;
    bool stopping_ = false;
#endif
    bool running_ = false;
    std::atomic<bool> running_flag_{false};
    std::vector<std::weak_ptr<detail::StreamCore>> entries_;
};

}
