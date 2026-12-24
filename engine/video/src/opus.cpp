#include "opus.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <opus.h>
#include <opus_multistream.h>
#include <string>

namespace slash::video {
namespace detail {
namespace {

constexpr int kOpusRate = 48000;
constexpr int kMaxPacketFrames = 5760;
constexpr int kPacketFrames = 960;
constexpr std::size_t kHeadSize = 19;
constexpr std::size_t kMaxPacketBytes = 4000;

constexpr std::array<int, 1> kOne{0};
constexpr std::array<int, 2> kTwo{0, 1};
constexpr std::array<int, 3> kThree{0, 2, 1};
constexpr std::array<int, 4> kFour{0, 1, 2, 3};
constexpr std::array<int, 5> kFive{0, 2, 1, 3, 4};
constexpr std::array<int, 6> kSix{0, 2, 1, 5, 3, 4};
constexpr std::array<int, 7> kSeven{0, 2, 1, 6, 5, 3, 4};
constexpr std::array<int, 8> kEight{0, 2, 1, 7, 5, 6, 3, 4};

struct DecoderDeleter {
    void operator()(OpusMSDecoder* decoder) const { opus_multistream_decoder_destroy(decoder); }
};
struct EncoderDeleter {
    void operator()(OpusMSEncoder* encoder) const { opus_multistream_encoder_destroy(encoder); }
};

Error opus_failed(const std::string& what, int code) {
    return Error{ErrorCode::InvalidArgument, what + ": " + opus_strerror(code)};
}

}

std::span<const int> wav_from_vorbis(int channels) {
    switch (channels) {
    case 1:
        return kOne;
    case 2:
        return kTwo;
    case 3:
        return kThree;
    case 4:
        return kFour;
    case 5:
        return kFive;
    case 6:
        return kSix;
    case 7:
        return kSeven;
    case 8:
        return kEight;
    default:
        return {};
    }
}

struct OpusDecoderState::Impl {
    std::unique_ptr<OpusMSDecoder, DecoderDeleter> decoder;
    int channels = 0;
    int pre_skip = 0;
    bool reorder = false;
    std::vector<std::int16_t> pcm;
};

OpusDecoderState::OpusDecoderState(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}

OpusDecoderState::~OpusDecoderState() = default;

Result<std::unique_ptr<OpusDecoderState>>
OpusDecoderState::open(std::span<const std::uint8_t> head) {
    if (head.size() < kHeadSize) {
        return make_error(ErrorCode::InvalidArgument,
                          "the video's Opus track has no OpusHead (CodecPrivate)");
    }
    if (!std::equal(head.begin(), head.begin() + 8, "OpusHead") || (head[8] & 0xF0U) != 0) {
        return make_error(ErrorCode::InvalidArgument,
                          "the video's Opus track's CodecPrivate isn't an OpusHead of version 0");
    }
    const int channels = head[9];
    const int pre_skip = head[10] | (head[11] << 8U);
    const auto gain = static_cast<std::int16_t>(head[16] | (head[17] << 8U));
    const int family = head[18];
    int streams = 1;
    int coupled = channels == 2 ? 1 : 0;
    std::array<unsigned char, 255> mapping{0, 1};
    if (family == 0) {
        if (channels < 1 || channels > 2) {
            return make_error(ErrorCode::InvalidArgument,
                              "the video's Opus track has " + std::to_string(channels) +
                                  " channels with channel mapping family 0, which allows 1 or 2");
        }
    } else {
        if (channels < 1 || head.size() < kHeadSize + 2 + static_cast<std::size_t>(channels)) {
            return make_error(ErrorCode::InvalidArgument,
                              "the video's Opus track's OpusHead has no channel mapping table");
        }
        streams = head[19];
        coupled = head[20];
        std::copy_n(head.begin() + kHeadSize + 2, channels, mapping.begin());
    }
    const bool reorder = family == 1 && !wav_from_vorbis(channels).empty();
    int code = OPUS_OK;
    std::unique_ptr<OpusMSDecoder, DecoderDeleter> decoder(opus_multistream_decoder_create(
        kOpusRate, channels, streams, coupled, mapping.data(), &code));
    if (decoder == nullptr || code != OPUS_OK) {
        return opus_failed("the video's Opus track can't be decoded", code);
    }
    if (gain != 0) {
        code = opus_multistream_decoder_ctl(decoder.get(), OPUS_SET_GAIN(gain));
        if (code != OPUS_OK) {
            return opus_failed("the video's Opus track's output gain can't be applied", code);
        }
    }
    auto impl = std::make_unique<Impl>();
    impl->decoder = std::move(decoder);
    impl->channels = channels;
    impl->pre_skip = pre_skip;
    impl->reorder = reorder;
    impl->pcm.resize(static_cast<std::size_t>(kMaxPacketFrames) *
                     static_cast<std::size_t>(channels));
    return std::unique_ptr<OpusDecoderState>(new OpusDecoderState(std::move(impl)));
}

int OpusDecoderState::channels() const noexcept {
    return impl_->channels;
}

int OpusDecoderState::pre_skip() const noexcept {
    return impl_->pre_skip;
}

bool OpusDecoderState::reorder() const noexcept {
    return impl_->reorder;
}

std::size_t OpusDecoderState::buffer_bytes() const noexcept {
    return impl_->pcm.capacity() * sizeof(std::int16_t);
}

void OpusDecoderState::reset() noexcept {
    if (impl_->decoder != nullptr) {
        opus_multistream_decoder_ctl(impl_->decoder.get(), OPUS_RESET_STATE);
    }
}

Result<std::size_t> OpusDecoderState::decode_packet(std::span<const std::uint8_t> packet,
                                                    std::int64_t discard_padding,
                                                    std::size_t& skip_samples,
                                                    std::vector<float>& out,
                                                    std::size_t packet_index) {
    const int frames = opus_multistream_decode(impl_->decoder.get(), packet.data(),
                                               static_cast<opus_int32>(packet.size()),
                                               impl_->pcm.data(), kMaxPacketFrames, 0);
    if (frames < 0) {
        return opus_failed("the video's Opus packet " + std::to_string(packet_index) +
                               " can't be decoded",
                           frames);
    }
    const auto padding =
        static_cast<std::int64_t>(((discard_padding * kOpusRate) + 500000000) / 1000000000);
    const auto kept = static_cast<std::size_t>(
        std::max<std::int64_t>(0, frames - std::min<std::int64_t>(padding, frames)));
    const auto width = static_cast<std::size_t>(impl_->channels);
    const std::span<const int> order = wav_from_vorbis(impl_->channels);
    const std::size_t before = out.size();
    for (std::size_t frame = 0; frame < kept; ++frame) {
        for (std::size_t channel = 0; channel < width; ++channel) {
            if (skip_samples > 0) {
                --skip_samples;
                continue;
            }
            const std::size_t from =
                impl_->reorder ? static_cast<std::size_t>(order[channel]) : channel;
            out.push_back(static_cast<float>(impl_->pcm[(frame * width) + from]) / 32768.0F);
        }
    }
    return (out.size() - before) / width;
}

int opus_packet_samples(std::span<const std::uint8_t> packet) noexcept {
    if (packet.empty()) {
        return 0;
    }
    const int count = opus_packet_get_nb_samples(packet.data(),
                                                 static_cast<opus_int32>(packet.size()), kOpusRate);
    return count > 0 ? count : 0;
}

int opus_header_samples(std::span<const std::uint8_t> header) noexcept {
    if (header.empty()) {
        return 0;
    }
    const std::uint8_t toc = header[0];
    const unsigned config = (toc >> 3U) & 0x1FU;
    int frame_samples = 0;
    if (config < 12U) {
        static constexpr std::array<int, 4> kSilk{480, 960, 1920, 2880};
        frame_samples = kSilk[config & 0x03U];
    } else if (config < 16U) {
        static constexpr std::array<int, 2> kHybrid{480, 960};
        frame_samples = kHybrid[config & 0x01U];
    } else {
        static constexpr std::array<int, 4> kCelt{120, 240, 480, 960};
        frame_samples = kCelt[config & 0x03U];
    }
    const unsigned code = toc & 0x03U;
    int frame_count = 0;
    if (code == 0U) {
        frame_count = 1;
    } else if (code == 1U || code == 2U) {
        frame_count = 2;
    } else {
        if (header.size() < 2U) {
            return 0;
        }
        frame_count = static_cast<int>(header[1] & 0x3FU);
        if (frame_count == 0 || frame_count > 48) {
            return 0;
        }
    }
    return frame_samples * frame_count;
}

Result<std::vector<float>> decode_opus(const VideoFile& video, const AudioTrack& track) {
    std::span<const std::uint8_t> head;
    if (!track.codec_private.empty()) {
        head = track.codec_private;
    } else if (track.private_size >= kHeadSize &&
               track.private_offset + track.private_size <= video.data.size()) {
        head = std::span<const std::uint8_t>(video.data.data() + track.private_offset,
                                             track.private_size);
    } else {
        return make_error(ErrorCode::InvalidArgument,
                          "the video's Opus track has no OpusHead (CodecPrivate)");
    }
    auto state = OpusDecoderState::open(head);
    if (!state) {
        return state.error();
    }
    const auto width = static_cast<std::size_t>(state.value()->channels());
    std::size_t skip = static_cast<std::size_t>(state.value()->pre_skip()) * width;
    std::vector<float> out;
    for (std::size_t i = 0; i < track.packets.size(); ++i) {
        const AudioTrack::Packet& packet = track.packets[i];
        auto decoded = state.value()->decode_packet(
            std::span<const std::uint8_t>(video.data.data() + packet.offset, packet.size),
            packet.discard_padding, skip, out, i);
        if (!decoded) {
            return decoded.error();
        }
    }
    return out;
}

}

Result<OpusAudio> encode_opus(const PcmAudio& audio, int bitrate) {
    if (audio.sample_rate != detail::kOpusRate) {
        return make_error(ErrorCode::InvalidArgument, "Opus encodes 48000 Hz audio, not " +
                                                          std::to_string(audio.sample_rate) +
                                                          " Hz");
    }
    if (audio.channels < 1 || audio.channels > 8) {
        return make_error(ErrorCode::InvalidArgument, "Opus encodes 1 to 8 channels here, not " +
                                                          std::to_string(audio.channels));
    }
    const int family = audio.channels <= 2 ? 0 : 1;
    int streams = 0;
    int coupled = 0;
    std::array<unsigned char, 255> mapping{};
    int code = OPUS_OK;
    const std::unique_ptr<OpusMSEncoder, detail::EncoderDeleter> encoder(
        opus_multistream_surround_encoder_create(detail::kOpusRate, audio.channels, family,
                                                 &streams, &coupled, mapping.data(),
                                                 OPUS_APPLICATION_AUDIO, &code));
    if (encoder == nullptr || code != OPUS_OK) {
        return detail::opus_failed("Opus can't encode this audio", code);
    }
    code = opus_multistream_encoder_ctl(encoder.get(), OPUS_SET_BITRATE(bitrate));
    if (code != OPUS_OK) {
        return detail::opus_failed(
            "Opus can't encode at " + std::to_string(bitrate) + " bits a second", code);
    }
    opus_int32 lookahead = 0;
    code = opus_multistream_encoder_ctl(encoder.get(), OPUS_GET_LOOKAHEAD(&lookahead));
    if (code != OPUS_OK) {
        return detail::opus_failed("Opus's lookahead can't be read", code);
    }

    OpusAudio out;
    out.channels = audio.channels;
    out.pre_skip = static_cast<int>(lookahead);
    out.head = {'O',
                'p',
                'u',
                's',
                'H',
                'e',
                'a',
                'd',
                1,
                static_cast<std::uint8_t>(audio.channels),
                static_cast<std::uint8_t>(out.pre_skip & 0xFF),
                static_cast<std::uint8_t>((out.pre_skip >> 8) & 0xFF)};
    const auto rate = static_cast<std::uint32_t>(audio.sample_rate);
    for (unsigned shift = 0; shift < 32; shift += 8) {
        out.head.push_back(static_cast<std::uint8_t>((rate >> shift) & 0xFFU));
    }
    out.head.insert(out.head.end(), {0, 0, static_cast<std::uint8_t>(family)});
    if (family != 0) {
        out.head.push_back(static_cast<std::uint8_t>(streams));
        out.head.push_back(static_cast<std::uint8_t>(coupled));
        out.head.insert(out.head.end(), mapping.begin(), mapping.begin() + audio.channels);
    }

    const auto width = static_cast<std::size_t>(audio.channels);
    const std::size_t frames = (audio.samples.size() / width) + static_cast<std::size_t>(lookahead);
    const std::size_t packets = (frames + detail::kPacketFrames - 1) / detail::kPacketFrames;
    std::vector<std::int16_t> input(packets * detail::kPacketFrames * width, 0);
    const std::span<const int> order = detail::wav_from_vorbis(audio.channels);
    for (std::size_t frame = 0; frame < audio.samples.size() / width; ++frame) {
        for (std::size_t channel = 0; channel < width; ++channel) {
            const std::size_t to = family == 1 ? static_cast<std::size_t>(order[channel]) : channel;
            input[(frame * width) + to] = audio.samples[(frame * width) + channel];
        }
    }
    std::vector<std::uint8_t> packet(detail::kMaxPacketBytes);
    for (std::size_t i = 0; i < packets; ++i) {
        const int size = opus_multistream_encode(
            encoder.get(), input.data() + (i * detail::kPacketFrames * width),
            detail::kPacketFrames, packet.data(), static_cast<opus_int32>(packet.size()));
        if (size < 0) {
            return detail::opus_failed("Opus couldn't encode packet " + std::to_string(i), size);
        }
        out.packets.emplace_back(packet.begin(), packet.begin() + size);
    }
    out.end_padding = static_cast<int>((packets * detail::kPacketFrames) - frames);
    return out;
}

}
