// Sound out of the speakers through SDL's audio streams. The engine mixes each tick's frames and
// queues them here; SDL's device thread plays what is queued.
// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#include "slash/audio/audio.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <string>
#include <vector>

namespace slash::audio {

namespace {

constexpr int kBytesPerFrame = static_cast<int>(sizeof(Frame));

SDL_AudioStream* as_stream(void* stream) {
    return static_cast<SDL_AudioStream*>(stream);
}

int sdl_channels(SpeakerMode speakers) {
    return speakers == SpeakerMode::Surround31 ? 6 : 2 * channel_count(speakers);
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
    SDL_ResumeAudioStreamDevice(stream);
    std::unique_ptr<SdlOutput> output(new SdlOutput());
    output->stream_ = stream;
    output->device_speakers_ = speakers;
    output->stream_speakers_ = speakers;
    output->latency_frames_ =
        std::max(1, static_cast<int>(static_cast<double>(output_latency_ms) * mix_rate / 1000.0));
    return output;
}

Result<std::unique_ptr<SdlOutput>> SdlOutput::open(Server& server, float output_latency_ms,
                                                   std::optional<SpeakerMode> forced_speakers) {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        return make_error(ErrorCode::PlatformFailure,
                          std::string("SDL can't start audio: ") + SDL_GetError());
    }
    SDL_AudioSpec device{};
    const SpeakerMode device_speakers =
        SDL_GetAudioDeviceFormat(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &device, nullptr)
            ? speaker_mode_for_channels(device.channels)
            : SpeakerMode::Stereo;
    const SpeakerMode active_speakers = forced_speakers.value_or(device_speakers);
    server.set_speaker_mode(active_speakers);
    server.set_real_time(true);

    std::unique_ptr<SdlOutput> output(new SdlOutput());
    output->server_ = &server;
    output->device_speakers_ = device_speakers;
    output->stream_speakers_ = active_speakers;
    output->latency_frames_ = std::max(
        1, static_cast<int>(static_cast<double>(output_latency_ms) * server.mix_rate() / 1000.0));
    output->pull_chunk_.resize(static_cast<std::size_t>(Server::kMixStep) * kMaxChannels);
    output->expanded_.resize(static_cast<std::size_t>(Server::kMixStep) * 3U);

    const SDL_AudioSpec spec{SDL_AUDIO_F32, sdl_channels(active_speakers), server.mix_rate()};
    SDL_AudioStream* stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec,
                                                        &SdlOutput::audio_callback, output.get());
    if (stream == nullptr) {
        server.set_real_time(false);
        std::string message = std::string("no audio output device: ") + SDL_GetError();
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return make_error(ErrorCode::PlatformFailure, std::move(message));
    }
    output->stream_ = stream;
    SDL_ResumeAudioStreamDevice(stream);
    return output;
}

void SdlOutput::audio_callback(void* userdata, SDL_AudioStream* stream, int additional_amount,
                               int /*total_amount*/) {
    auto* self = static_cast<SdlOutput*>(userdata);
    if (self == nullptr || self->server_ == nullptr || stream == nullptr ||
        additional_amount <= 0) {
        return;
    }
    const SpeakerMode speakers = self->server_->speaker_mode();
    if (speakers != self->stream_speakers_) {
        SDL_AudioSpec spec{};
        if (!SDL_GetAudioStreamFormat(stream, &spec, nullptr)) {
            return;
        }
        spec.channels = sdl_channels(speakers);
        if (!SDL_SetAudioStreamFormat(stream, &spec, nullptr)) {
            return;
        }
        self->stream_speakers_ = speakers;
    }
    const auto pairs = static_cast<std::size_t>(channel_count(speakers));
    const int frame_bytes = (sdl_channels(speakers) / 2) * kBytesPerFrame;
    if (frame_bytes <= 0) {
        return;
    }
    int remaining = additional_amount / frame_bytes;
    while (remaining > 0) {
        const int chunk = std::min(remaining, Server::kMixStep);
        const std::span<Frame> mix_out(self->pull_chunk_.data(),
                                       static_cast<std::size_t>(chunk) * pairs);
        self->server_->mix_realtime(mix_out);
        if (speakers == SpeakerMode::Surround31) {
            constexpr std::size_t k51 = 3;
            for (std::size_t i = 0; i < static_cast<std::size_t>(chunk); ++i) {
                self->expanded_[i * k51] = mix_out[i * pairs];
                self->expanded_[(i * k51) + 1] = mix_out[(i * pairs) + 1];
                self->expanded_[(i * k51) + 2] = Frame{};
            }
            SDL_PutAudioStreamData(stream, self->expanded_.data(), chunk * frame_bytes);
        } else {
            SDL_PutAudioStreamData(stream, mix_out.data(), chunk * frame_bytes);
        }
        remaining -= chunk;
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
        srv->set_real_time(false);
    }
}

SdlOutput::~SdlOutput() {
    close();
}

void SdlOutput::push(std::span<const Frame> frames, SpeakerMode speakers) {
    if (frames.empty()) {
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
        expanded_.assign(static_cast<std::size_t>(count) * k51, Frame{});
        for (std::size_t i = 0; i < static_cast<std::size_t>(count); ++i) {
            expanded_[i * k51] = frames[i * pairs];
            expanded_[(i * k51) + 1] = frames[(i * pairs) + 1];
        }
        frames = expanded_;
    }
    const int frame_bytes = sdl_channels(speakers) / 2 * kBytesPerFrame;
    const int queued = SDL_GetAudioStreamQueued(stream) / frame_bytes;
    if (queued == 0) {
        const std::vector<char> silence(static_cast<std::size_t>(latency_frames_ * frame_bytes));
        SDL_PutAudioStreamData(stream, silence.data(), latency_frames_ * frame_bytes);
    } else if (queued > latency_frames_ + 4 * count) {
        return;
    }
    SDL_PutAudioStreamData(stream, frames.data(), count * frame_bytes);
}

Sink SdlOutput::sink() {
    return [this](std::span<const Frame> frames, SpeakerMode speakers) { push(frames, speakers); };
}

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
