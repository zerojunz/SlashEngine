// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#include "slash/audio/audio.hpp"
#include "slash/audio/spsc_ring.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <string>
#include <vector>

namespace slash::audio {

namespace {

#ifdef SLASH_AUDIO_TEST_HOOKS
thread_local bool g_fail_resume = false;
thread_local bool g_fail_put = false;
#endif

constexpr int kBytesPerFrame = static_cast<int>(sizeof(Frame));
constexpr float kMinus3Db = 0.70710678F;

SDL_AudioStream* as_stream(void* stream) {
    return static_cast<SDL_AudioStream*>(stream);
}

int sdl_channels(SpeakerMode speakers) {
    return speakers == SpeakerMode::Surround31 ? 6 : 2 * channel_count(speakers);
}

int sdl_pairs(SpeakerMode speakers) {
    return sdl_channels(speakers) / 2;
}

int sdl_hint_sample_frames(int mix_rate, float output_latency_ms, bool emscripten) noexcept {
    if (emscripten) {
        return 0;
    }
    return std::max(1,
                    static_cast<int>(static_cast<double>(output_latency_ms) * mix_rate / 1000.0));
}

class ScopedHint {
public:
    ScopedHint(const char* name, int sample_frames) : name_(name) {
        if (sample_frames <= 0) {
            return;
        }
        if (const char* prev = SDL_GetHint(name_)) {
            had_prev_ = true;
            prev_ = prev;
        }
        const std::string value = std::to_string(sample_frames);
        active_ = SDL_SetHint(name_, value.c_str());
    }
    ~ScopedHint() {
        if (!active_) {
            return;
        }
        if (had_prev_) {
            static_cast<void>(SDL_SetHint(name_, prev_.c_str()));
        } else {
            static_cast<void>(SDL_ResetHint(name_));
        }
    }
    ScopedHint(const ScopedHint&) = delete;
    ScopedHint& operator=(const ScopedHint&) = delete;
    ScopedHint(ScopedHint&&) = delete;
    ScopedHint& operator=(ScopedHint&&) = delete;

private:
    const char* name_;
    std::string prev_;
    bool had_prev_ = false;
    bool active_ = false;
};

void convert_speaker_frames(std::span<const Frame> src, SpeakerMode src_mode, std::span<Frame> dst,
                            SpeakerMode dst_mode, std::size_t frames) noexcept {
    const auto src_pairs = static_cast<std::size_t>(channel_count(src_mode));
    const auto dst_pairs = static_cast<std::size_t>(sdl_pairs(dst_mode));
    const auto logical_dst_pairs = dst_mode == SpeakerMode::Surround31 ? std::size_t{2} : dst_pairs;
    const auto overlap = std::min(src_pairs, logical_dst_pairs);
    for (std::size_t i = 0; i < frames; ++i) {
        const Frame* in = src.data() + (i * src_pairs);
        Frame* out = dst.data() + (i * dst_pairs);
        for (std::size_t k = 0; k < dst_pairs; ++k) {
            out[k] = k < overlap ? in[k] : Frame{};
        }
        for (std::size_t k = logical_dst_pairs; k < src_pairs; ++k) {
            if (k == 1) {
                out[0].left += kMinus3Db * in[k].left;
                out[0].right += kMinus3Db * in[k].left;
            } else {
                out[0].left += kMinus3Db * in[k].left;
                out[0].right += kMinus3Db * in[k].right;
            }
        }
    }
}

}

Result<std::unique_ptr<SdlOutput>> SdlOutput::open(int mix_rate, float output_latency_ms) {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        return make_error(ErrorCode::PlatformFailure,
                          std::string("SDL can't start audio: ") + SDL_GetError());
    }
    SDL_AudioSpec device{};
    const SpeakerMode speakers =
        SDL_GetAudioDeviceFormat(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &device, nullptr)
            ? speaker_mode_for_channels(device.channels)
            : SpeakerMode::Stereo;
    const SDL_AudioSpec spec{SDL_AUDIO_F32, sdl_channels(speakers), mix_rate};
    SDL_AudioStream* stream =
        SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    if (stream == nullptr) {
        std::string message = std::string("no audio output device: ") + SDL_GetError();
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return make_error(ErrorCode::PlatformFailure, std::move(message));
    }
    if (!SDL_ResumeAudioStreamDevice(stream)) {
        std::string message = std::string("can't resume audio output device: ") + SDL_GetError();
        SDL_DestroyAudioStream(stream);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return make_error(ErrorCode::PlatformFailure, std::move(message));
    }
    std::unique_ptr<SdlOutput> output(new SdlOutput());
    output->stream_ = stream;
    output->device_speakers_ = speakers;
    output->stream_speakers_ = speakers;
    output->pull_mode_ = false;
    output->latency_frames_ =
        std::max(1, static_cast<int>(static_cast<double>(output_latency_ms) * mix_rate / 1000.0));
    return output;
}

Result<std::unique_ptr<SdlOutput>> SdlOutput::open(Server& server, float output_latency_ms,
                                                   std::optional<SpeakerMode> forced_speakers) {
    const std::uint64_t token = server.bind_consumer();
    if (token == 0U) {
        return make_error(ErrorCode::InvalidArgument,
                          "audio server already has a consumer or exceeds real-time voice limit");
    }
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        static_cast<void>(server.unbind_consumer(token));
        return make_error(ErrorCode::PlatformFailure,
                          std::string("SDL can't start audio: ") + SDL_GetError());
    }
    SDL_AudioSpec device{};
    const SpeakerMode device_speakers =
        SDL_GetAudioDeviceFormat(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &device, nullptr)
            ? speaker_mode_for_channels(device.channels)
            : SpeakerMode::Stereo;
    const SpeakerMode active_speakers = forced_speakers.value_or(device_speakers);
    static_cast<void>(server.set_speaker_mode(active_speakers));

    const int latency_frames = std::max(
        1, static_cast<int>(static_cast<double>(output_latency_ms) * server.mix_rate() / 1000.0));
#ifdef __EMSCRIPTEN__
    const int hint_frames = sdl_hint_sample_frames(server.mix_rate(), output_latency_ms, true);
#else
    const int hint_frames = sdl_hint_sample_frames(server.mix_rate(), output_latency_ms, false);
#endif

    std::unique_ptr<SdlOutput> output(new SdlOutput());
    output->server_ = &server;
    output->consumer_token_ = token;
    output->device_speakers_ = device_speakers;
    output->stream_speakers_ = active_speakers;
    output->pull_mode_ = true;
    output->latency_frames_ = latency_frames;
    output->pull_chunk_.resize(static_cast<std::size_t>(Server::kMixStep) * kMaxChannels);
    output->pull_expanded_.resize(static_cast<std::size_t>(Server::kMixStep) * kMaxChannels);

    const SDL_AudioSpec spec{SDL_AUDIO_F32, sdl_channels(active_speakers), server.mix_rate()};
    SDL_AudioStream* stream = nullptr;
    {
        const ScopedHint hint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, hint_frames);
        stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec,
                                           &SdlOutput::audio_callback, output.get());
    }
    if (stream == nullptr) {
        std::string message = std::string("no audio output device: ") + SDL_GetError();
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        output->server_ = nullptr;
        output->consumer_token_ = 0;
        static_cast<void>(server.unbind_consumer(token));
        return make_error(ErrorCode::PlatformFailure, std::move(message));
    }
    output->stream_ = stream;
    bool resumed = SDL_ResumeAudioStreamDevice(stream);
#ifdef SLASH_AUDIO_TEST_HOOKS
    if (g_fail_resume) {
        resumed = false;
    }
#endif
    if (!resumed) {
        std::string message = std::string("can't resume audio output device: ") + SDL_GetError();
        output->close();
        return make_error(ErrorCode::PlatformFailure, std::move(message));
    }
    return output;
}

void SdlOutput::audio_callback(void* userdata, SDL_AudioStream* stream, int additional_amount,
                               int /*total_amount*/) {
    auto* self = static_cast<SdlOutput*>(userdata);
    if (self == nullptr || self->server_ == nullptr || self->consumer_token_ == 0U ||
        stream == nullptr || additional_amount <= 0) {
        return;
    }
    const SpeakerMode target_speakers = self->stream_speakers_;
    const int frame_bytes = sdl_pairs(target_speakers) * kBytesPerFrame;
    if (frame_bytes <= 0) {
        return;
    }
    int remaining = additional_amount / frame_bytes;
    while (remaining > 0) {
        const int want = std::min(remaining, Server::kMixStep);
        const std::span<Frame> mix_out(self->pull_chunk_.data(),
                                       static_cast<std::size_t>(want) * kMaxChannels);
        const Server::MixResult result =
            self->server_->mix_realtime_chunk(self->consumer_token_, mix_out, want);
        if (result.frames == 0) {
            break;
        }
        const auto got = static_cast<int>(result.frames);
        const void* submit = mix_out.data();
        if (result.speakers != target_speakers || target_speakers == SpeakerMode::Surround31) {
            convert_speaker_frames(mix_out, result.speakers, self->pull_expanded_, target_speakers,
                                   result.frames);
            submit = self->pull_expanded_.data();
        }
        bool put_ok = true;
#ifdef SLASH_AUDIO_TEST_HOOKS
        if (g_fail_put) {
            put_ok = false;
        } else {
            put_ok = SDL_PutAudioStreamData(stream, submit, got * frame_bytes);
        }
#else
        put_ok = SDL_PutAudioStreamData(stream, submit, got * frame_bytes);
#endif
        if (!put_ok) {
            self->put_failures_.fetch_add(1, std::memory_order_relaxed);
        }
        remaining -= got;
    }
}

void SdlOutput::close() {
    if (stream_ != nullptr) {
        SDL_DestroyAudioStream(as_stream(stream_));
        stream_ = nullptr;
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
    if (server_ != nullptr) {
        Server* srv = server_;
        const std::uint64_t token = consumer_token_;
        server_ = nullptr;
        consumer_token_ = 0;
        static_cast<void>(srv->unbind_consumer(token));
    }
    pull_mode_ = false;
}

SdlOutput::~SdlOutput() {
    close();
}

void SdlOutput::push(std::span<const Frame> frames, SpeakerMode speakers) {
    if (pull_mode_ || stream_ == nullptr || frames.empty()) {
        return;
    }
    SDL_AudioStream* stream = as_stream(stream_);
    if (speakers != stream_speakers_) {
        SDL_AudioSpec spec{};
        if (!SDL_GetAudioStreamFormat(stream, &spec, nullptr)) {
            return;
        }
        spec.channels = sdl_channels(speakers);
        if (!SDL_SetAudioStreamFormat(stream, &spec, nullptr)) {
            return;
        }
        stream_speakers_ = speakers;
    }
    const auto pairs = static_cast<std::size_t>(channel_count(speakers));
    const auto count = static_cast<int>(frames.size() / pairs);
    if (speakers == SpeakerMode::Surround31) {
        constexpr std::size_t k51 = 3;
        push_expanded_.assign(static_cast<std::size_t>(count) * k51, Frame{});
        for (std::size_t i = 0; i < static_cast<std::size_t>(count); ++i) {
            push_expanded_[i * k51] = frames[i * pairs];
            push_expanded_[(i * k51) + 1] = frames[(i * pairs) + 1];
        }
        frames = push_expanded_;
    }
    const int frame_bytes = sdl_channels(speakers) / 2 * kBytesPerFrame;
    const int queued = SDL_GetAudioStreamQueued(stream) / frame_bytes;
    if (queued == 0) {
        const std::vector<char> silence(static_cast<std::size_t>(latency_frames_ * frame_bytes));
        if (!SDL_PutAudioStreamData(stream, silence.data(), latency_frames_ * frame_bytes)) {
            put_failures_.fetch_add(1, std::memory_order_relaxed);
        }
    } else if (queued > latency_frames_ + 4 * count) {
        return;
    }
    if (!SDL_PutAudioStreamData(stream, frames.data(), count * frame_bytes)) {
        put_failures_.fetch_add(1, std::memory_order_relaxed);
    }
}

Sink SdlOutput::sink() {
    if (pull_mode_) {
        return {};
    }
    return [this](std::span<const Frame> frames, SpeakerMode speakers) { push(frames, speakers); };
}

#ifdef SLASH_AUDIO_TEST_HOOKS
struct SdlTestHooksAccess {
    static void invoke_callback(SdlOutput& output, SDL_AudioStream* stream,
                                int additional_amount) noexcept {
        SdlOutput::audio_callback(&output, stream, additional_amount, additional_amount);
    }
    static Result<std::unique_ptr<SdlOutput>> open_isolated(Server& server, SpeakerMode speakers) {
        const std::uint64_t token = server.bind_consumer();
        if (token == 0U) {
            return make_error(ErrorCode::InvalidArgument, "audio server already has a consumer");
        }
        static_cast<void>(server.set_speaker_mode(speakers));
        std::unique_ptr<SdlOutput> output(new SdlOutput());
        output->server_ = &server;
        output->consumer_token_ = token;
        output->device_speakers_ = speakers;
        output->stream_speakers_ = speakers;
        output->pull_mode_ = true;
        output->pull_chunk_.resize(static_cast<std::size_t>(Server::kMixStep) * kMaxChannels);
        output->pull_expanded_.resize(static_cast<std::size_t>(Server::kMixStep) * kMaxChannels);
        return output;
    }
};
namespace detail {
void convert_speaker_frames_for_testing(std::span<const Frame> src, SpeakerMode src_mode,
                                        std::span<Frame> dst, SpeakerMode dst_mode,
                                        std::size_t frames) noexcept {
    convert_speaker_frames(src, src_mode, dst, dst_mode, frames);
}
int sdl_hint_sample_frames_for_testing(int mix_rate, float output_latency_ms,
                                       bool emscripten) noexcept {
    return sdl_hint_sample_frames(mix_rate, output_latency_ms, emscripten);
}
void set_sdl_fail_resume_for_testing(bool fail) noexcept {
    g_fail_resume = fail;
}
void set_sdl_fail_put_for_testing(bool fail) noexcept {
    g_fail_put = fail;
}
void invoke_sdl_audio_callback_for_testing(SdlOutput& output, SDL_AudioStream* stream,
                                           int additional_amount) noexcept {
    SdlTestHooksAccess::invoke_callback(output, stream, additional_amount);
}
Result<std::unique_ptr<SdlOutput>> open_sdl_output_isolated_for_testing(Server& server,
                                                                        SpeakerMode speakers) {
    return SdlTestHooksAccess::open_isolated(server, speakers);
}
}
#endif

SdlInput::~SdlInput() {
    close();
}

Result<void> SdlInput::start(int mix_rate) {
    if (stream_ != nullptr) {
        return {};
    }
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        return make_error(ErrorCode::PlatformFailure,
                          std::string("SDL can't start audio: ") + SDL_GetError());
    }
    const SDL_AudioSpec spec{SDL_AUDIO_F32, 2, mix_rate};
    SDL_AudioStream* stream =
        SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_RECORDING, &spec, nullptr, nullptr);
    if (stream == nullptr) {
        std::string message = std::string("no microphone to record: ") + SDL_GetError();
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return make_error(ErrorCode::PlatformFailure, std::move(message));
    }
    if (const char* name = SDL_GetAudioDeviceName(SDL_GetAudioStreamDevice(stream));
        name != nullptr && *name != '\0') {
        name_ = name;
    }
    SDL_ResumeAudioStreamDevice(stream);
    stream_ = stream;
    latency_frames_ = std::max(1, mix_rate * 3 / 100);
    primed_ = false;
    return {};
}

void SdlInput::stop() {
    close();
}

void SdlInput::close() {
    if (stream_ != nullptr) {
        SDL_DestroyAudioStream(as_stream(stream_));
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        stream_ = nullptr;
    }
}

void SdlInput::read(std::span<Frame> frames) {
    std::ranges::fill(frames, Frame{});
    if (stream_ == nullptr || frames.empty()) {
        return;
    }
    SDL_AudioStream* stream = as_stream(stream_);
    const auto count = static_cast<int>(frames.size());
    int available = SDL_GetAudioStreamAvailable(stream) / kBytesPerFrame;
    if (available > latency_frames_ + 4 * count) {
        std::vector<Frame> dropped(static_cast<std::size_t>(available - latency_frames_ - count));
        SDL_GetAudioStreamData(stream, dropped.data(),
                               static_cast<int>(dropped.size()) * kBytesPerFrame);
        available = latency_frames_ + count;
    }
    if (!primed_ && available < latency_frames_ + count) {
        return;
    }
    primed_ = available >= count;
    SDL_GetAudioStreamData(stream, frames.data(), std::min(count, available) * kBytesPerFrame);
}

}
