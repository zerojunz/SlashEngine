// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#include "slash/audio/audio.hpp"
#include "slash/audio/spsc_ring.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <string>
#include <vector>

namespace slash::audio {

namespace {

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

void convert_speaker_frames(std::span<const Frame> src, SpeakerMode src_mode, std::span<Frame> dst,
                            SpeakerMode dst_mode, std::size_t frames) noexcept {
    const auto src_pairs = static_cast<std::size_t>(channel_count(src_mode));
    const auto dst_pairs = static_cast<std::size_t>(sdl_pairs(dst_mode));
    const auto overlap = std::min(src_pairs, dst_pairs);
    for (std::size_t i = 0; i < frames; ++i) {
        const Frame* in = src.data() + (i * src_pairs);
        Frame* out = dst.data() + (i * dst_pairs);
        for (std::size_t k = 0; k < dst_pairs; ++k) {
            out[k] = k < overlap ? in[k] : Frame{};
        }
        if (dst_mode == SpeakerMode::Surround31 && dst_pairs >= 3) {
            out[2] = Frame{};
        }
        for (std::size_t k = dst_pairs; k < src_pairs; ++k) {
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
    if (!server.try_bind_consumer()) {
        return make_error(ErrorCode::InvalidArgument,
                          "audio server already has a consumer or exceeds real-time voice limit");
    }
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        server.unbind_consumer();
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
    const std::string latency_hint = std::to_string(latency_frames);
    static_cast<void>(SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, latency_hint.c_str()));

    std::unique_ptr<SdlOutput> output(new SdlOutput());
    output->server_ = &server;
    output->device_speakers_ = device_speakers;
    output->stream_speakers_ = active_speakers;
    output->pull_mode_ = true;
    output->latency_frames_ = latency_frames;
    output->pull_chunk_.resize(static_cast<std::size_t>(Server::kMixStep) * kMaxChannels);
    output->pull_expanded_.resize(static_cast<std::size_t>(Server::kMixStep) * kMaxChannels);

    const SDL_AudioSpec spec{SDL_AUDIO_F32, sdl_channels(active_speakers), server.mix_rate()};
    SDL_AudioStream* stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec,
                                                        &SdlOutput::audio_callback, output.get());
    if (stream == nullptr) {
        std::string message = std::string("no audio output device: ") + SDL_GetError();
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        output->server_ = nullptr;
        server.unbind_consumer();
        return make_error(ErrorCode::PlatformFailure, std::move(message));
    }
    output->stream_ = stream;
    if (!SDL_ResumeAudioStreamDevice(stream)) {
        std::string message = std::string("can't resume audio output device: ") + SDL_GetError();
        output->close();
        return make_error(ErrorCode::PlatformFailure, std::move(message));
    }
    return output;
}

void SdlOutput::audio_callback(void* userdata, SDL_AudioStream* stream, int additional_amount,
                               int /*total_amount*/) {
    auto* self = static_cast<SdlOutput*>(userdata);
    if (self == nullptr || self->server_ == nullptr || stream == nullptr ||
        additional_amount <= 0) {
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
        const Server::MixResult result = self->server_->mix_realtime_chunk(mix_out);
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
        if (!SDL_PutAudioStreamData(stream, submit, got * frame_bytes)) {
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
        server_ = nullptr;
        srv->unbind_consumer();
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
namespace detail {
void convert_speaker_frames_for_testing(std::span<const Frame> src, SpeakerMode src_mode,
                                        std::span<Frame> dst, SpeakerMode dst_mode,
                                        std::size_t frames) noexcept {
    convert_speaker_frames(src, src_mode, dst, dst_mode, frames);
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
