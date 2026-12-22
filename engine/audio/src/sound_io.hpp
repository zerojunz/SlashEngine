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

struct WavCursorStep {
    std::int64_t take = 0;
    std::int64_t next_offset = 0;
    std::int8_t next_sign = 1;
    std::int64_t wraps = 0;
    bool eof = false;
};

[[nodiscard]] inline WavCursorStep wav_next_step(std::int64_t offset, std::int8_t sign,
                                                 std::int64_t len, LoopMode loop_mode,
                                                 std::int64_t loop_begin, std::int64_t loop_end,
                                                 std::int64_t max_take) noexcept {
    WavCursorStep out{};
    out.next_offset = offset;
    out.next_sign = sign;
    if (len <= 0 || max_take <= 0) {
        out.eof = true;
        return out;
    }
    const bool looping = loop_mode != LoopMode::Disabled && loop_end > loop_begin;
    while (true) {
        if (out.next_sign < 0) {
            if (looping && out.next_offset < loop_begin) {
                if (loop_mode == LoopMode::PingPong) {
                    const std::int64_t over = loop_begin - out.next_offset;
                    const std::int64_t span = loop_end - loop_begin;
                    out.next_offset =
                        span <= 1 ? loop_begin : std::min(loop_end - 1, loop_begin + over - 1);
                    out.next_sign = 1;
                } else {
                    const std::int64_t span = loop_end - loop_begin;
                    const std::int64_t dist = (loop_begin - out.next_offset - 1) % span;
                    out.next_offset = loop_end - 1 - dist;
                }
                ++out.wraps;
                continue;
            }
            if (out.next_offset < 0) {
                out.eof = true;
                return out;
            }
        } else {
            if (looping && out.next_offset >= loop_end) {
                if (loop_mode == LoopMode::PingPong) {
                    const std::int64_t over = out.next_offset - loop_end;
                    const std::int64_t span = loop_end - loop_begin;
                    out.next_offset =
                        span <= 1 ? loop_begin : std::max(loop_begin, loop_end - 1 - over);
                    out.next_sign = -1;
                } else {
                    const std::int64_t span = loop_end - loop_begin;
                    out.next_offset = loop_begin + ((out.next_offset - loop_end) % span);
                }
                ++out.wraps;
                continue;
            }
            if (out.next_offset >= len) {
                out.eof = true;
                return out;
            }
        }
        break;
    }
    const std::int64_t begin_limit = looping ? loop_begin : 0;
    const std::int64_t end_limit = looping ? (loop_end - 1) : (len - 1);
    const std::int64_t limit = out.next_sign < 0 ? begin_limit : end_limit;
    const std::int64_t aux = (limit - out.next_offset) / out.next_sign + 1;
    out.take = std::min(aux, max_take);
    if (out.take <= 0) {
        out.eof = true;
    }
    return out;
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
        vfs_.cb = make_vfs_callbacks();
        vfs_.stream = stream_.get();
        ma_decoder_config config = ma_decoder_config_init(output_format, output_channels, 0);
        config.encodingFormat = encoding_format_of(format);
        if (ma_decoder_init_vfs(&vfs_, "stream", &config, &decoder_) != MA_SUCCESS) {
            vfs_.stream = nullptr;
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
        Vfs probe_vfs{};
        probe_vfs.cb = make_vfs_callbacks();
        probe_vfs.stream = stream.get();
        ma_decoder_config probe_cfg = ma_decoder_config_init(ma_format_unknown, 0, 0);
        probe_cfg.encodingFormat = encoding_format_of(format);
        ma_decoder probe{};
        if (ma_decoder_init_vfs(&probe_vfs, "stream", &probe_cfg, &probe) != MA_SUCCESS) {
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

    ma_result read_frames_checked(void* out, ma_uint64 frames, ma_uint64& out_read) {
        out_read = 0;
        if (!ready_) {
            return MA_INVALID_OPERATION;
        }
        if (frames == 0) {
            return MA_SUCCESS;
        }
        const ma_result res = ma_decoder_read_pcm_frames(&decoder_, out, frames, &out_read);
        return res;
    }

    ma_uint64 read_frames(void* out, ma_uint64 frames) {
        ma_uint64 read = 0;
        static_cast<void>(read_frames_checked(out, frames, read));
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
    [[nodiscard]] platform::ReadStream* stream() noexcept { return stream_.get(); }

    void close() noexcept {
        if (ready_) {
            ma_decoder_uninit(&decoder_);
            ready_ = false;
        }
        vfs_.stream = nullptr;
        stream_.reset();
    }

private:
    struct Vfs {
        ma_vfs_callbacks cb{};
        platform::ReadStream* stream = nullptr;
    };

    static ma_vfs_callbacks make_vfs_callbacks() noexcept {
        return ma_vfs_callbacks{
            .onOpen = vfs_open,
            .onOpenW = nullptr,
            .onClose = vfs_close,
            .onRead = vfs_read,
            .onWrite = nullptr,
            .onSeek = vfs_seek,
            .onTell = vfs_tell,
            .onInfo = vfs_info,
        };
    }

    static ma_result vfs_open(ma_vfs* pVFS, const char* /*pFilePath*/, ma_uint32 openMode,
                              ma_vfs_file* pFile) {
        auto* vfs = reinterpret_cast<Vfs*>(pVFS);
        if (vfs == nullptr || vfs->stream == nullptr || !vfs->stream->is_open() ||
            pFile == nullptr) {
            return MA_IO_ERROR;
        }
        if ((openMode & MA_OPEN_MODE_WRITE) != 0U) {
            return MA_ACCESS_DENIED;
        }
        if (!vfs->stream->seek(0, platform::ReadStream::SeekOrigin::Start)) {
            return MA_IO_ERROR;
        }
        *pFile = vfs->stream;
        return MA_SUCCESS;
    }

    static ma_result vfs_close(ma_vfs* /*pVFS*/, ma_vfs_file /*file*/) { return MA_SUCCESS; }

    static ma_result vfs_read(ma_vfs* /*pVFS*/, ma_vfs_file file, void* pDst, size_t sizeInBytes,
                              size_t* pBytesRead) {
        auto* stream = static_cast<platform::ReadStream*>(file);
        if (stream == nullptr || !stream->is_open()) {
            if (pBytesRead != nullptr) {
                *pBytesRead = 0;
            }
            return MA_IO_ERROR;
        }
        const std::size_t got =
            stream->read(std::span<std::byte>(static_cast<std::byte*>(pDst), sizeInBytes));
        if (pBytesRead != nullptr) {
            *pBytesRead = got;
        }
        if (got == 0) {
            return stream->ok() ? MA_AT_END : MA_IO_ERROR;
        }
        return MA_SUCCESS;
    }

    static ma_result vfs_seek(ma_vfs* /*pVFS*/, ma_vfs_file file, ma_int64 offset,
                              ma_seek_origin origin) {
        auto* stream = static_cast<platform::ReadStream*>(file);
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

    static ma_result vfs_tell(ma_vfs* /*pVFS*/, ma_vfs_file file, ma_int64* pCursor) {
        auto* stream = static_cast<platform::ReadStream*>(file);
        if (stream == nullptr || !stream->is_open() || pCursor == nullptr) {
            return MA_IO_ERROR;
        }
        const std::int64_t pos = stream->tell();
        if (pos < 0) {
            return MA_IO_ERROR;
        }
        *pCursor = static_cast<ma_int64>(pos);
        return MA_SUCCESS;
    }

    static ma_result vfs_info(ma_vfs* /*pVFS*/, ma_vfs_file file, ma_file_info* pInfo) {
        auto* stream = static_cast<platform::ReadStream*>(file);
        if (stream == nullptr || !stream->is_open() || pInfo == nullptr) {
            return MA_IO_ERROR;
        }
        const std::int64_t size = stream->size();
        if (size < 0) {
            return MA_IO_ERROR;
        }
        pInfo->sizeInBytes = static_cast<ma_uint64>(size);
        return MA_SUCCESS;
    }

    std::unique_ptr<platform::ReadStream> stream_;
    Vfs vfs_{};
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
    static constexpr std::size_t kSpanCapacity = 1024;
    static constexpr std::size_t kPrebufferFrames = 8192;
    static constexpr std::size_t kHighWaterFrames = 24576;
    static constexpr std::size_t kMaxPumpFrames = 4096;
    static constexpr std::size_t kSeekChunkFrames = 2048;
    static constexpr std::size_t kChunkFrames = 512;
    static constexpr int kFadeSize = 256;
    static constexpr int kMaxZeroProgressRetries = 2;
    static constexpr std::uint32_t kNoSlot = 3U;

    struct FrameSpan {
        std::int64_t pos_frame = 0;
        std::int64_t pos_after = 0;
        std::uint32_t count = 0;
        std::uint32_t wraps_after = 0;
        std::int8_t sign = 1;
        std::int8_t sign_after = 1;
    };

    struct Slot {
        SpscRing<Frame> ring{kRingCapacity};
        SpscRing<FrameSpan> spans{kSpanCapacity};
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

    [[nodiscard]] std::int64_t clamp_start_frame(double from_seconds) const noexcept {
        if (sound_->mix_rate <= 0) {
            return 0;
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
        return std::max<std::int64_t>(
            0, static_cast<std::int64_t>(seconds * static_cast<double>(sound_->mix_rate)));
    }

    void request_seek_async(std::uint64_t gen, double from_seconds) noexcept {
        const std::int64_t frame = clamp_start_frame(from_seconds);
        req_seek_frame_.store(frame, std::memory_order_relaxed);
        req_seek_gen_.store(gen, std::memory_order_release);
    }

    bool start_seek_sync(std::uint64_t gen, double from_seconds, std::int64_t& out_start_frame) {
        const std::int64_t target = clamp_start_frame(from_seconds);
        req_seek_frame_.store(target, std::memory_order_relaxed);
        req_seek_gen_.store(gen, std::memory_order_release);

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
        if (!begin_seek_locked(gen, target)) {
            return false;
        }
        while (seeking_ && !closed_.load(std::memory_order_acquire)) {
            if (!advance_seek_locked(kSeekChunkFrames * 64, false)) {
                return false;
            }
        }
        if (seeking_ || closed_.load(std::memory_order_acquire)) {
            return false;
        }
        if (active_seek_slot_ == nullptr) {
            return false;
        }
        Slot& slot = *active_seek_slot_;
        if (!slot.eof.load(std::memory_order_relaxed)) {
            fill_slot_locked(slot, kPrebufferFrames, kPrebufferFrames, false);
        }
        const std::uint64_t next_pub = (gen << 2U) | static_cast<std::uint64_t>(active_seek_idx_);
        published_.store(next_pub, std::memory_order_seq_cst);
        active_seek_slot_ = nullptr;
        out_start_frame = target;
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
        if (closed_.load(std::memory_order_acquire)) {
            return false;
        }
        const std::uint64_t req_gen = req_seek_gen_.load(std::memory_order_acquire);
        if (req_gen != 0U && req_gen != applied_req_gen_) {
            const std::int64_t target = req_seek_frame_.load(std::memory_order_relaxed);
            if (!begin_seek_locked(req_gen, target)) {
                return false;
            }
        }
        if (seeking_) {
            const std::size_t budget = try_lock ? kSeekChunkFrames : (kSeekChunkFrames * 64);
            if (!advance_seek_locked(budget, try_lock)) {
                return false;
            }
            if (seeking_) {
                return true;
            }
        }
        if (active_seek_slot_ != nullptr) {
            Slot& slot = *active_seek_slot_;
            if (!slot.eof.load(std::memory_order_relaxed)) {
                const std::size_t pre_budget = try_lock ? kMaxPumpFrames : kPrebufferFrames;
                fill_slot_locked(slot, kPrebufferFrames, pre_budget, try_lock);
            }
            const std::uint64_t cur_req = req_seek_gen_.load(std::memory_order_acquire);
            if (cur_req == applied_req_gen_ && !closed_.load(std::memory_order_acquire)) {
                const std::uint64_t next_pub =
                    (applied_req_gen_ << 2U) | static_cast<std::uint64_t>(active_seek_idx_);
                published_.store(next_pub, std::memory_order_seq_cst);
            }
            active_seek_slot_ = nullptr;
            return !decoder_eof_ && slot.ring.available_read() < kHighWaterFrames;
        }
        if (!decoder_.is_open() || decoder_eof_) {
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
        if (loop_seeking_) {
            const std::size_t budget = try_lock ? kSeekChunkFrames : (kSeekChunkFrames * 64);
            if (!advance_seek_locked(budget, try_lock)) {
                slot.eof.store(true, std::memory_order_release);
                loop_seeking_ = false;
                return false;
            }
            if (seeking_) {
                return true;
            }
            loop_seeking_ = false;
            decoder_eof_ = false;
            frames_decoded_ = static_cast<std::uint64_t>(seek_target_);
        }
        if (slot.ring.available_read() >= kHighWaterFrames) {
            return false;
        }
        const std::size_t budget = try_lock ? kMaxPumpFrames : kHighWaterFrames;
        const std::size_t produced = fill_slot_locked(slot, kHighWaterFrames, budget, try_lock);
        return (loop_seeking_ || produced > 0) && !decoder_eof_ &&
               slot.ring.available_read() < kHighWaterFrames;
    }

    [[nodiscard]] bool has_pending_seek() const noexcept {
        return req_seek_gen_.load(std::memory_order_acquire) != published_gen();
    }

    [[nodiscard]] std::uint64_t published_gen() const noexcept {
        return published_.load(std::memory_order_acquire) >> 2U;
    }

    void close() noexcept {
        closed_.store(true, std::memory_order_release);
        const std::lock_guard<std::mutex> lock(decode_mutex_);
        decoder_.close();
        decoder_eof_ = true;
        seeking_ = false;
        loop_seeking_ = false;
        active_seek_slot_ = nullptr;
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
    [[nodiscard]] std::size_t buffer_bytes() const noexcept {
        std::size_t total = 0;
        for (const Slot& slot : slots_) {
            total += slot.ring.capacity() * sizeof(Frame);
            total += slot.spans.capacity() * sizeof(FrameSpan);
        }
        return total;
    }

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
        int channels = 0;
        int rate = 0;
        bool integer_pcm = false;
        if (!decoder_.open_pcm_exact(std::move(opened).value(), sound_->format, channels, rate,
                                     integer_pcm)) {
            return false;
        }
        if (channels != sound_->channels || rate != sound_->mix_rate) {
            decoder_.close();
            return false;
        }
        channels_ = channels;
        rate_ = rate;
        integer_pcm_ = integer_pcm;
        return true;
    }

    bool reopen_decoder_at_zero() {
        decoder_.close();
        if (!ensure_decoder()) {
            return false;
        }
        decoder_pos_ = 0;
        return true;
    }

    bool begin_seek_locked(std::uint64_t gen, std::int64_t target) {
        applied_req_gen_ = gen;
        active_seek_slot_ = nullptr;
        seeking_ = false;
        loop_seeking_ = false;
        if (!ensure_decoder()) {
            decoder_eof_ = true;
            return false;
        }
        const std::uint64_t pub = published_.load(std::memory_order_acquire);
        const auto pub_slot = static_cast<std::uint32_t>(pub & 3U);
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
        slot.spans.reset_quiescent();
        slot.gen.store(gen, std::memory_order_relaxed);
        slot.start_frame.store(static_cast<std::uint64_t>(std::max<std::int64_t>(target, 0)),
                               std::memory_order_relaxed);
        slot.frames_written.store(0, std::memory_order_relaxed);
        slot.eof.store(false, std::memory_order_relaxed);

        active_seek_idx_ = free_slot;
        active_seek_slot_ = &slot;
        seek_target_ = std::max<std::int64_t>(target, 0);
        offset_ = seek_target_;
        frames_decoded_ = static_cast<std::uint64_t>(seek_target_);
        sign_ = (sound_->format == Sound::Format::Wav && loop_mode_ == LoopMode::Backward) ? -1 : 1;
        loop_fade_remaining_ = kFadeSize;
        decoder_eof_ = false;
        io_error_ = false;

        if (sound_->format == Sound::Format::Wav) {
            if (!decoder_.seek_frame(static_cast<ma_uint64>(seek_target_))) {
                slot.eof.store(true, std::memory_order_relaxed);
                decoder_eof_ = true;
                io_error_ = true;
                decoder_pos_ = -1;
                active_seek_slot_ = nullptr;
                return false;
            }
            decoder_pos_ = seek_target_;
            seeking_ = false;
            return true;
        }
        if (sound_->format == Sound::Format::Vorbis && seek_target_ > 0) {
            if (decoder_pos_ < 0 || seek_target_ < decoder_pos_) {
                if (!reopen_decoder_at_zero()) {
                    slot.eof.store(true, std::memory_order_relaxed);
                    decoder_eof_ = true;
                    io_error_ = true;
                    active_seek_slot_ = nullptr;
                    return false;
                }
            }
            seeking_ = decoder_pos_ < seek_target_;
            return true;
        }
        if (!decoder_.seek_frame(static_cast<ma_uint64>(seek_target_))) {
            slot.eof.store(true, std::memory_order_relaxed);
            decoder_eof_ = true;
            io_error_ = true;
            decoder_pos_ = -1;
            active_seek_slot_ = nullptr;
            return false;
        }
        decoder_pos_ = seek_target_;
        seeking_ = false;
        return true;
    }

    bool advance_seek_locked(std::size_t budget_frames, bool cancellable) {
        if (!seeking_) {
            return true;
        }
        std::size_t skipped = 0;
        while (decoder_pos_ < seek_target_ && skipped < budget_frames) {
            if (closed_.load(std::memory_order_acquire) ||
                (cancellable &&
                 req_seek_gen_.load(std::memory_order_acquire) != applied_req_gen_)) {
                return true;
            }
            const auto step = static_cast<ma_uint64>(std::min<std::int64_t>(
                {seek_target_ - decoder_pos_, static_cast<std::int64_t>(kChunkFrames),
                 static_cast<std::int64_t>(budget_frames - skipped)}));
            ma_uint64 got = 0;
            const ma_result res = decoder_.read_frames_checked(
                integer_pcm_ ? static_cast<void*>(ints_.data()) : floats_.data(), step, got);
            if (res != MA_SUCCESS && res != MA_AT_END) {
                decoder_eof_ = true;
                io_error_ = true;
                seeking_ = false;
                if (active_seek_slot_ != nullptr) {
                    active_seek_slot_->eof.store(true, std::memory_order_release);
                    active_seek_slot_ = nullptr;
                }
                return false;
            }
            decoder_pos_ += static_cast<std::int64_t>(got);
            skipped += static_cast<std::size_t>(got);
            if (got < step) {
                decoder_eof_ = true;
                seeking_ = false;
                if (active_seek_slot_ != nullptr) {
                    active_seek_slot_->eof.store(true, std::memory_order_release);
                }
                return true;
            }
        }
        if (decoder_pos_ >= seek_target_) {
            seeking_ = false;
        }
        return true;
    }

    int decode_forward_raw(Frame* out, int count, ma_result& out_result) {
        constexpr float kIntegerScale = 1.0F / 2147483648.0F;
        int done = 0;
        out_result = MA_SUCCESS;
        const bool stereo = channels_ == 2;
        while (done < count) {
            const int want = std::min(count - done, static_cast<int>(kChunkFrames));
            ma_uint64 got = 0;
            const ma_result res = decoder_.read_frames_checked(
                integer_pcm_ ? static_cast<void*>(ints_.data()) : floats_.data(),
                static_cast<ma_uint64>(want), got);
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
            if (res != MA_SUCCESS) {
                out_result = res;
                break;
            }
            if (static_cast<int>(got) < want) {
                out_result = MA_AT_END;
                break;
            }
        }
        return done;
    }

    std::size_t decode_wav_locked(Slot& slot, std::size_t target_level, std::size_t max_frames,
                                  bool yield_to_seek) {
        const std::int64_t len = sound_->frames;
        std::size_t total_pushed = 0;
        while (!decoder_eof_ && total_pushed < max_frames &&
               slot.ring.available_read() < target_level &&
               !closed_.load(std::memory_order_acquire)) {
            if (yield_to_seek &&
                (seek_waiters_.load(std::memory_order_acquire) != 0U ||
                 req_seek_gen_.load(std::memory_order_acquire) != applied_req_gen_)) {
                break;
            }
            const std::size_t free_space = slot.ring.available_write();
            const std::size_t span_space = slot.spans.available_write();
            if (free_space == 0 || span_space == 0) {
                break;
            }
            const auto batch = static_cast<int>(std::min<std::size_t>(
                {free_space, kChunkFrames, target_level - slot.ring.available_read(),
                 max_frames - total_pushed}));
            const WavCursorStep step =
                wav_next_step(offset_, sign_, len, loop_mode_, loop_begin_, loop_end_, batch);
            if (step.eof || step.take <= 0) {
                decoder_eof_ = true;
                slot.eof.store(true, std::memory_order_release);
                break;
            }
            offset_ = step.next_offset;
            sign_ = step.next_sign;
            const auto take = static_cast<int>(step.take);
            const std::int64_t span_start_pos = offset_;
            const std::int8_t span_sign = sign_;
            bool short_read = false;
            int got_total = 0;
            if (sign_ > 0) {
                const std::int64_t clamped_pos = std::max<std::int64_t>(offset_, 0);
                if (clamped_pos >= len) {
                    short_read = true;
                } else {
                    const auto readable =
                        static_cast<int>(std::min<std::int64_t>(take, len - clamped_pos));
                    if (decoder_pos_ != clamped_pos) {
                        if (!decoder_.seek_frame(static_cast<ma_uint64>(clamped_pos))) {
                            decoder_eof_ = true;
                            io_error_ = true;
                            slot.eof.store(true, std::memory_order_release);
                            break;
                        }
                        decoder_pos_ = clamped_pos;
                    }
                    ma_result res = MA_SUCCESS;
                    got_total = decode_forward_raw(frames_.data(), readable, res);
                    decoder_pos_ += got_total;
                    if (res != MA_SUCCESS && res != MA_AT_END) {
                        io_error_ = true;
                    }
                    if (got_total < take) {
                        short_read = true;
                    }
                }
                offset_ += got_total;
            } else {
                const std::int64_t end_pos = offset_;
                const std::int64_t start_pos = end_pos - (take - 1);
                if (start_pos >= 0 && end_pos < len) {
                    if (!decoder_.seek_frame(static_cast<ma_uint64>(start_pos))) {
                        decoder_eof_ = true;
                        io_error_ = true;
                        slot.eof.store(true, std::memory_order_release);
                        break;
                    }
                    ma_result res = MA_SUCCESS;
                    got_total = decode_forward_raw(frames_.data(), take, res);
                    decoder_pos_ = start_pos + got_total;
                    if (res != MA_SUCCESS && res != MA_AT_END) {
                        io_error_ = true;
                    }
                    if (got_total > 0) {
                        std::reverse(frames_.data(), frames_.data() + got_total);
                    }
                    if (got_total < take) {
                        short_read = true;
                    }
                } else {
                    for (int i = 0; i < take; ++i) {
                        const std::int64_t p = offset_ - i;
                        if (p >= 0 && p < len) {
                            if (!decoder_.seek_frame(static_cast<ma_uint64>(p))) {
                                io_error_ = true;
                                short_read = true;
                                break;
                            }
                            ma_result res = MA_SUCCESS;
                            const int got = decode_forward_raw(frames_.data() + got_total, 1, res);
                            decoder_pos_ = p + got;
                            if (res != MA_SUCCESS && res != MA_AT_END) {
                                io_error_ = true;
                            }
                            if (got == 0) {
                                short_read = true;
                                break;
                            }
                            ++got_total;
                        } else {
                            short_read = true;
                            break;
                        }
                    }
                }
                offset_ -= got_total;
            }
            if (got_total > 0) {
                std::int64_t next_pos = offset_;
                std::int8_t next_sign = sign_;
                auto wraps = static_cast<std::uint32_t>(step.wraps);
                if (!short_read && loop_mode_ != LoopMode::Disabled && loop_end_ > loop_begin_) {
                    const WavCursorStep peek =
                        wav_next_step(offset_, sign_, len, loop_mode_, loop_begin_, loop_end_, 1);
                    if (!peek.eof && peek.wraps > 0) {
                        wraps += static_cast<std::uint32_t>(peek.wraps);
                        next_pos = peek.next_offset;
                        next_sign = peek.next_sign;
                        offset_ = peek.next_offset;
                        sign_ = peek.next_sign;
                    }
                }
                const FrameSpan span{
                    .pos_frame = span_start_pos,
                    .pos_after = next_pos,
                    .count = static_cast<std::uint32_t>(got_total),
                    .wraps_after = wraps,
                    .sign = span_sign,
                    .sign_after = next_sign,
                };
                static_cast<void>(slot.spans.try_push(span));
                const std::size_t pushed = slot.ring.push(
                    std::span<const Frame>(frames_.data(), static_cast<std::size_t>(got_total)));
                slot.frames_written.fetch_add(pushed, std::memory_order_release);
                total_pushed += pushed;
            }
            if (short_read || io_error_) {
                decoder_eof_ = true;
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
        const ma_uint64 safe_loop_frame =
            settings_.loop_offset >= sound_->length() ? 0 : loop_offset_frame;
        int zero_retries = 0;
        std::size_t total_pushed = 0;
        while (!decoder_eof_ && total_pushed < max_frames &&
               slot.ring.available_read() < target_level &&
               !closed_.load(std::memory_order_acquire)) {
            if (yield_to_seek &&
                (seek_waiters_.load(std::memory_order_acquire) != 0U ||
                 req_seek_gen_.load(std::memory_order_acquire) != applied_req_gen_)) {
                break;
            }
            const std::size_t free_space = slot.ring.available_write();
            const std::size_t span_space = slot.spans.available_write();
            if (free_space == 0 || span_space == 0) {
                break;
            }
            int want = static_cast<int>(std::min<std::size_t>(
                {free_space, kChunkFrames, target_level - slot.ring.available_read(),
                 max_frames - total_pushed}));
            if (beat_loop) {
                want = static_cast<int>(std::clamp<std::int64_t>(
                    beat_length_frames_ - static_cast<std::int64_t>(frames_decoded_), 1, want));
            }
            ma_result res = MA_SUCCESS;
            const int got = decode_forward_raw(frames_.data(), want, res);
            if (res != MA_SUCCESS && res != MA_AT_END) {
                io_error_ = true;
            }
            decoder_pos_ += got;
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
                const auto span_start = static_cast<std::int64_t>(frames_decoded_);
                frames_decoded_ += static_cast<std::uint64_t>(got);
                auto pos_after = static_cast<std::int64_t>(frames_decoded_);
                std::uint32_t wraps_after = 0;
                bool seek_failed = false;
                if (beat_loop &&
                    static_cast<std::int64_t>(frames_decoded_) >= beat_length_frames_) {
                    ma_result fade_res = MA_SUCCESS;
                    const int faded = decode_forward_raw(loop_fade_.data(), kFadeSize, fade_res);
                    decoder_pos_ += faded;
                    std::fill(loop_fade_.begin() + faded, loop_fade_.end(), Frame{});
                    loop_fade_remaining_ = 0;
                    bool seek_ok = true;
                    bool started_inc_seek = false;
                    if (sound_->format == Sound::Format::Vorbis &&
                        safe_loop_frame <
                            static_cast<ma_uint64>(std::max<std::int64_t>(decoder_pos_, 0))) {
                        if (!reopen_decoder_at_zero()) {
                            seek_ok = false;
                        } else if (safe_loop_frame > 0) {
                            seek_target_ = static_cast<std::int64_t>(safe_loop_frame);
                            seeking_ = true;
                            loop_seeking_ = true;
                            started_inc_seek = true;
                        }
                    } else {
                        seek_ok = decoder_.seek_frame(safe_loop_frame);
                    }
                    if (!seek_ok) {
                        seek_failed = true;
                    } else {
                        if (!started_inc_seek) {
                            decoder_pos_ = static_cast<std::int64_t>(safe_loop_frame);
                        }
                        frames_decoded_ = safe_loop_frame;
                        pos_after = static_cast<std::int64_t>(safe_loop_frame);
                        wraps_after = 1U;
                    }
                }
                const FrameSpan span{
                    .pos_frame = span_start,
                    .pos_after = pos_after,
                    .count = static_cast<std::uint32_t>(got),
                    .wraps_after = wraps_after,
                    .sign = 1,
                    .sign_after = 1,
                };
                static_cast<void>(slot.spans.try_push(span));
                const std::size_t pushed = slot.ring.push(
                    std::span<const Frame>(frames_.data(), static_cast<std::size_t>(got)));
                slot.frames_written.fetch_add(pushed, std::memory_order_release);
                total_pushed += pushed;
                zero_retries = 0;
                if (seek_failed || io_error_) {
                    decoder_eof_ = true;
                    slot.eof.store(true, std::memory_order_release);
                    break;
                }
                if (loop_seeking_) {
                    if (yield_to_seek) {
                        break;
                    }
                    if (!advance_seek_locked(kSeekChunkFrames * 64, false)) {
                        decoder_eof_ = true;
                        slot.eof.store(true, std::memory_order_release);
                        loop_seeking_ = false;
                        break;
                    }
                    loop_seeking_ = seeking_;
                    if (loop_seeking_) {
                        break;
                    }
                }
                continue;
            }
            if (io_error_) {
                decoder_eof_ = true;
                slot.eof.store(true, std::memory_order_release);
                break;
            }
            if (use_loop && ++zero_retries <= kMaxZeroProgressRetries) {
                bool seek_ok = true;
                bool started_inc_seek = false;
                if (sound_->format == Sound::Format::Vorbis &&
                    safe_loop_frame <
                        static_cast<ma_uint64>(std::max<std::int64_t>(decoder_pos_, 0))) {
                    if (!reopen_decoder_at_zero()) {
                        seek_ok = false;
                    } else if (safe_loop_frame > 0) {
                        seek_target_ = static_cast<std::int64_t>(safe_loop_frame);
                        seeking_ = true;
                        loop_seeking_ = true;
                        started_inc_seek = true;
                    }
                } else {
                    seek_ok = decoder_.seek_frame(safe_loop_frame);
                }
                if (seek_ok) {
                    if (!started_inc_seek) {
                        decoder_pos_ = static_cast<std::int64_t>(safe_loop_frame);
                    }
                    frames_decoded_ = safe_loop_frame;
                    const FrameSpan wrap_span{
                        .pos_frame = static_cast<std::int64_t>(safe_loop_frame),
                        .pos_after = static_cast<std::int64_t>(safe_loop_frame),
                        .count = 0,
                        .wraps_after = 1U,
                        .sign = 1,
                        .sign_after = 1,
                    };
                    static_cast<void>(slot.spans.try_push(wrap_span));
                    if (loop_seeking_) {
                        if (yield_to_seek) {
                            break;
                        }
                        if (!advance_seek_locked(kSeekChunkFrames * 64, false)) {
                            decoder_eof_ = true;
                            slot.eof.store(true, std::memory_order_release);
                            loop_seeking_ = false;
                            break;
                        }
                        loop_seeking_ = seeking_;
                        if (loop_seeking_) {
                            break;
                        }
                    }
                    continue;
                }
            }
            decoder_eof_ = true;
            slot.eof.store(true, std::memory_order_release);
            break;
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
    std::atomic<std::uint64_t> req_seek_gen_{0};
    std::atomic<std::int64_t> req_seek_frame_{0};

    std::mutex decode_mutex_;
    StreamDecoder decoder_;
    int channels_ = 0;
    int rate_ = 0;
    bool integer_pcm_ = false;
    bool decoder_eof_ = false;
    bool io_error_ = false;
    bool seeking_ = false;
    bool loop_seeking_ = false;
    std::uint64_t applied_req_gen_ = 0;
    std::uint32_t active_seek_idx_ = 0;
    Slot* active_seek_slot_ = nullptr;
    std::int64_t seek_target_ = 0;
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
                    const auto wait_ms = entries_.empty() ? std::chrono::milliseconds(5)
                                                          : std::chrono::milliseconds(1);
                    cv_.wait_for(lock, wait_ms);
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
