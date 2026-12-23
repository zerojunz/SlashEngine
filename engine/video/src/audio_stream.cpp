#include "demux_internal.hpp"
#include "opus.hpp"

#include "slash/video/video.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace slash::video {
namespace {

constexpr std::uint64_t kOpusSeekPreRollFrames = 3840;

}

struct AudioStream::Impl {
    std::shared_ptr<const VideoFile> video;
    std::size_t track_index = 0;
    AudioTrack::Codec codec = AudioTrack::Codec::Other;
    int track_bits = 0;
    int track_channels = 0;
    std::int64_t pre_skip = 0;
    std::unique_ptr<DemuxStream> demux;
    std::unique_ptr<detail::OpusDecoderState> opus;
    detail::StreamAudioIndex audio_index;
    bool have_audio_index = false;
    DemuxPacket packet;
    int sample_rate = 0;
    int source_channels = 0;
    int output_channels = 0;
    double length = 0.0;
    bool eof = false;

    std::size_t skip_samples = 0;
    std::uint64_t discard_output_frames = 0;
    std::size_t packet_index = 0;

    std::vector<float> raw_floats;
    std::vector<float> leftover;
    std::size_t leftover_pos = 0;

    [[nodiscard]] std::size_t buffer_bytes() const noexcept {
        return packet.data.capacity() + (raw_floats.capacity() * sizeof(float)) +
               (leftover.capacity() * sizeof(float)) + (opus ? opus->buffer_bytes() : 0) +
               (demux ? demux->index_bytes() : 0) +
               (audio_index.anchors.capacity() * sizeof(detail::StreamAudioAnchor));
    }

    Result<void> ensure_index() {
        if (have_audio_index) {
            return {};
        }
        auto res = detail::ensure_audio_index(*video, track_index);
        if (!res) {
            return res.error();
        }
        audio_index = std::move(res).value();
        have_audio_index = true;
        length = audio_index.duration;
        return {};
    }

    Result<bool> decode_next_packet() {
        auto has_pkt = demux->read_next_packet(packet, PacketFilter::AudioOnly, track_index);
        if (!has_pkt) {
            return has_pkt.error();
        }
        if (!has_pkt.value()) {
            eof = true;
            return false;
        }

        raw_floats.clear();
        if (codec == AudioTrack::Codec::Opus) {
            auto decoded = opus->decode_packet(packet.data, packet.discard_padding, skip_samples,
                                               raw_floats, packet_index++);
            if (!decoded) {
                return decoded.error();
            }
        } else {
            AudioTrack scalar;
            scalar.codec = codec;
            scalar.bits = track_bits;
            scalar.channels = track_channels;
            scalar.sample_rate = sample_rate;
            detail::decode_pcm_bytes(scalar, packet.data, raw_floats);
            ++packet_index;
        }

        leftover.clear();
        leftover_pos = 0;
        const auto src_ch = static_cast<std::size_t>(source_channels);
        if (src_ch == 0) {
            return true;
        }
        const std::size_t decoded_frames = raw_floats.size() / src_ch;
        if (decoded_frames == 0) {
            return true;
        }
        if (discard_output_frames > 0) {
            const auto drop = static_cast<std::size_t>(
                std::min<std::uint64_t>(discard_output_frames, decoded_frames));
            discard_output_frames -= drop;
            if (drop >= decoded_frames) {
                return true;
            }
            const std::span<const float> remaining(raw_floats.data() + (drop * src_ch),
                                                   (decoded_frames - drop) * src_ch);
            detail::downmix_interleaved_to_stereo(remaining, src_ch, leftover);
        } else {
            detail::downmix_interleaved_to_stereo(
                std::span<const float>(raw_floats.data(), decoded_frames * src_ch), src_ch,
                leftover);
        }
        return true;
    }
};

AudioStream::AudioStream(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}
AudioStream::~AudioStream() = default;
AudioStream::AudioStream(AudioStream&&) noexcept = default;
AudioStream& AudioStream::operator=(AudioStream&&) noexcept = default;

Result<std::unique_ptr<AudioStream>> AudioStream::open(std::shared_ptr<const VideoFile> video,
                                                       std::size_t track) {
    if (!video) {
        return make_error(ErrorCode::InvalidArgument, "cannot open audio from a null video");
    }
    if (auto valid = detail::validate_audio_track(*video, track); !valid) {
        return valid.error();
    }
    const AudioTrack& source = video->audio[track];
    auto impl = std::make_unique<Impl>();
    impl->video = std::move(video);
    impl->track_index = track;
    impl->codec = source.codec;
    impl->track_bits = source.bits;
    impl->track_channels = source.channels;
    impl->pre_skip = source.pre_skip;
    impl->sample_rate = source.sample_rate;
    impl->source_channels = source.channels;
    impl->output_channels = source.channels <= 2 ? source.channels : 2;

    if (source.codec == AudioTrack::Codec::Opus) {
        std::span<const std::uint8_t> head;
        if (!source.codec_private.empty()) {
            head = source.codec_private;
        } else if (source.private_size >= detail::kOpusHeadSize &&
                   source.private_offset + source.private_size <= impl->video->data.size()) {
            head = std::span<const std::uint8_t>(impl->video->data.data() + source.private_offset,
                                                 source.private_size);
        } else {
            return make_error(ErrorCode::InvalidArgument,
                              "the video's Opus track has no OpusHead (CodecPrivate)");
        }
        auto opus = detail::OpusDecoderState::open(head);
        if (!opus) {
            return opus.error();
        }
        impl->opus = std::move(opus).value();
        impl->pre_skip = impl->opus->pre_skip();
        impl->sample_rate = 48000;
        impl->source_channels = impl->opus->channels();
        impl->output_channels = impl->source_channels <= 2 ? impl->source_channels : 2;
        impl->skip_samples = static_cast<std::size_t>(impl->opus->pre_skip()) *
                             static_cast<std::size_t>(impl->source_channels);
    }

    auto demux = DemuxStream::open(impl->video);
    if (!demux) {
        return demux.error();
    }
    impl->demux = std::move(demux).value();

    if (auto cached = detail::cached_audio_duration(*impl->video, track); cached.has_value()) {
        impl->length = *cached;
    } else if (auto idx = detail::ensure_audio_index(*impl->video, track); idx) {
        impl->audio_index = std::move(idx).value();
        impl->have_audio_index = true;
        impl->length = impl->audio_index.duration;
    } else {
        return idx.error();
    }
    return std::unique_ptr<AudioStream>(new AudioStream(std::move(impl)));
}

int AudioStream::sample_rate() const noexcept {
    return impl_->sample_rate;
}

int AudioStream::channels() const noexcept {
    return impl_->output_channels;
}

double AudioStream::length() const noexcept {
    return impl_->length;
}

bool AudioStream::eof() const noexcept {
    return impl_->eof && impl_->leftover_pos >= impl_->leftover.size();
}

std::size_t AudioStream::buffer_bytes() const noexcept {
    return impl_->buffer_bytes();
}

Result<void> AudioStream::seek(double seconds) {
    const double clamped = std::max(0.0, seconds);
    const auto target_frame = static_cast<std::uint64_t>(
        std::max<std::int64_t>(0, std::llround(clamped * static_cast<double>(impl_->sample_rate))));
    return seek_frame(target_frame);
}

Result<void> AudioStream::seek_frame(std::uint64_t target_frame) {
    impl_->leftover.clear();
    impl_->leftover_pos = 0;
    impl_->raw_floats.clear();
    impl_->eof = false;
    impl_->packet_index = 0;
    impl_->discard_output_frames = 0;

    if (auto idx = impl_->ensure_index(); !idx) {
        return idx.error();
    }

    const auto& anchors = impl_->audio_index.anchors;
    if (anchors.empty() || target_frame >= impl_->audio_index.total_frames) {
        impl_->eof = true;
        impl_->skip_samples = 0;
        impl_->discard_output_frames = 0;
        return {};
    }

    if (impl_->codec == AudioTrack::Codec::Opus && impl_->opus != nullptr) {
        impl_->opus->reset();
        const auto pre_skip =
            static_cast<std::uint64_t>(std::max<std::int64_t>(0, impl_->pre_skip));
        if (target_frame == 0) {
            impl_->skip_samples = static_cast<std::size_t>(pre_skip) *
                                  static_cast<std::size_t>(impl_->source_channels);
            impl_->discard_output_frames = 0;
            impl_->packet_index = static_cast<std::size_t>(anchors.front().packet_index);
            return detail::demux_restore_cursor(*impl_->demux, anchors.front().cursor);
        }
        const std::uint64_t preroll_target =
            target_frame > kOpusSeekPreRollFrames ? (target_frame - kOpusSeekPreRollFrames) : 0;
        std::size_t chosen = 0;
        for (std::size_t i = 1; i < anchors.size(); ++i) {
            if (anchors[i].out_sample_ordinal <= preroll_target) {
                chosen = i;
            } else {
                break;
            }
        }
        const detail::StreamAudioAnchor& anchor = anchors[chosen];
        const std::uint64_t rem_skip_frames =
            pre_skip > anchor.raw_sample_ordinal ? (pre_skip - anchor.raw_sample_ordinal) : 0;
        impl_->skip_samples = static_cast<std::size_t>(rem_skip_frames) *
                              static_cast<std::size_t>(impl_->source_channels);
        impl_->discard_output_frames = target_frame - anchor.out_sample_ordinal;
        impl_->packet_index = static_cast<std::size_t>(anchor.packet_index);
        return detail::demux_restore_cursor(*impl_->demux, anchor.cursor);
    }

    std::size_t chosen = 0;
    for (std::size_t i = 1; i < anchors.size(); ++i) {
        if (anchors[i].out_sample_ordinal <= target_frame) {
            chosen = i;
        } else {
            break;
        }
    }
    const detail::StreamAudioAnchor& anchor = anchors[chosen];
    impl_->skip_samples = 0;
    impl_->discard_output_frames = target_frame - anchor.out_sample_ordinal;
    impl_->packet_index = static_cast<std::size_t>(anchor.packet_index);
    return detail::demux_restore_cursor(*impl_->demux, anchor.cursor);
}

Result<std::size_t> AudioStream::read(std::span<float> out_interleaved) {
    const auto out_ch = static_cast<std::size_t>(impl_->output_channels);
    if (out_ch == 0 || out_interleaved.empty()) {
        return std::size_t{0};
    }
    const std::size_t want_frames = out_interleaved.size() / out_ch;
    std::size_t done_frames = 0;
    while (done_frames < want_frames) {
        if (impl_->leftover_pos < impl_->leftover.size()) {
            const std::size_t avail_frames =
                (impl_->leftover.size() - impl_->leftover_pos) / out_ch;
            const std::size_t take_frames = std::min(avail_frames, want_frames - done_frames);
            std::copy_n(impl_->leftover.data() + impl_->leftover_pos, take_frames * out_ch,
                        out_interleaved.data() + (done_frames * out_ch));
            impl_->leftover_pos += take_frames * out_ch;
            done_frames += take_frames;
            continue;
        }
        if (impl_->eof) {
            break;
        }
        auto got = impl_->decode_next_packet();
        if (!got) {
            return got.error();
        }
        if (!got.value()) {
            break;
        }
    }
    return done_frames;
}

}
