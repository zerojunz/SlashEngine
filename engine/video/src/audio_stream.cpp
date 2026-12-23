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

constexpr double kOpusSeekPreRollSeconds = 0.080;
constexpr std::uint64_t kExactDurationScanLimitBytes = 8ULL * 1024ULL * 1024ULL;
constexpr double kNanoseconds = 1e9;

double estimate_track_length(const VideoFile& video, std::size_t track_index) {
    const AudioTrack& track = video.audio[track_index];
    if (!track.packets.empty() && !video.data.empty()) {
        if (track.codec == AudioTrack::Codec::Pcm || track.codec == AudioTrack::Codec::Float) {
            const auto bps = static_cast<std::size_t>(track.bits / 8);
            const auto frame_bytes = bps * static_cast<std::size_t>(track.channels);
            if (frame_bytes == 0 || track.sample_rate <= 0) {
                return 0.0;
            }
            std::uint64_t total_frames = 0;
            for (const AudioTrack::Packet& pkt : track.packets) {
                total_frames += pkt.size / frame_bytes;
            }
            return static_cast<double>(total_frames) / static_cast<double>(track.sample_rate);
        }
        if (track.codec == AudioTrack::Codec::Opus) {
            std::int64_t total_samples = 0;
            for (const AudioTrack::Packet& pkt : track.packets) {
                const int pkt_samples = detail::opus_packet_samples(
                    std::span<const std::uint8_t>(video.data.data() + pkt.offset, pkt.size));
                const auto padding = static_cast<std::int64_t>(
                    ((pkt.discard_padding * 48000) + 500000000) / 1000000000);
                const std::int64_t kept = std::max<std::int64_t>(
                    0, pkt_samples - std::min<std::int64_t>(padding, pkt_samples));
                total_samples += kept;
            }
            const std::int64_t after_skip =
                std::max<std::int64_t>(0, total_samples - track.pre_skip);
            return static_cast<double>(after_skip) / 48000.0;
        }
    }
    if (video.file_bytes <= kExactDurationScanLimitBytes || video.duration <= 0.0) {
        if (auto scanned = detail::scan_matroska_audio_duration(video, track_index);
            scanned && scanned.value() > 0.0) {
            return scanned.value();
        }
    }
    return video.length();
}

}

struct AudioStream::Impl {
    std::shared_ptr<const VideoFile> video;
    std::size_t track_index = 0;
    AudioTrack track{};
    std::unique_ptr<DemuxStream> demux;
    std::unique_ptr<detail::OpusDecoderState> opus;
    DemuxPacket packet;
    int sample_rate = 0;
    int source_channels = 0;
    int output_channels = 0;
    double length = 0.0;
    double tick_seconds = 0.0;
    bool eof = false;

    std::size_t skip_samples = 0;
    std::int64_t discard_output_frames = 0;
    std::int64_t seek_target_frame = 0;
    bool need_seek_align = false;
    std::size_t packet_index = 0;

    std::vector<float> raw_floats;
    std::vector<float> leftover;
    std::size_t leftover_pos = 0;

    [[nodiscard]] std::size_t buffer_bytes() const noexcept {
        return packet.data.capacity() + raw_floats.capacity() * sizeof(float) +
               leftover.capacity() * sizeof(float) + (opus ? opus->buffer_bytes() : 0) +
               (demux ? demux->packet_buffer_bytes() + demux->index_bytes() : 0);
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
        if (need_seek_align) {
            need_seek_align = false;
            const auto pkt_raw_frame = static_cast<std::int64_t>(
                std::llround(static_cast<double>(packet.pts_ticks) * tick_seconds * sample_rate));
            if (track.codec == AudioTrack::Codec::Opus && opus != nullptr) {
                if (pkt_raw_frame <= 0) {
                    skip_samples = static_cast<std::size_t>(opus->pre_skip()) *
                                   static_cast<std::size_t>(source_channels);
                    discard_output_frames = std::max<std::int64_t>(0, seek_target_frame);
                } else {
                    skip_samples = 0;
                    const std::int64_t pkt_out_frame = pkt_raw_frame - opus->pre_skip();
                    discard_output_frames =
                        std::max<std::int64_t>(0, seek_target_frame - pkt_out_frame);
                }
            } else {
                const std::int64_t base_frame =
                    video->has_first_pts ? static_cast<std::int64_t>(std::llround(
                                               static_cast<double>(video->first_pts_ticks) *
                                               tick_seconds * sample_rate))
                                         : 0;
                const std::int64_t pkt_out_frame = pkt_raw_frame - base_frame;
                discard_output_frames =
                    std::max<std::int64_t>(0, seek_target_frame - pkt_out_frame);
            }
        }

        raw_floats.clear();
        if (track.codec == AudioTrack::Codec::Opus) {
            auto decoded = opus->decode_packet(packet.data, packet.discard_padding, skip_samples,
                                               raw_floats, packet_index++);
            if (!decoded) {
                return decoded.error();
            }
        } else {
            detail::decode_pcm_bytes(track, packet.data, raw_floats);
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
            const auto drop = static_cast<std::size_t>(std::min<std::int64_t>(
                discard_output_frames, static_cast<std::int64_t>(decoded_frames)));
            discard_output_frames -= static_cast<std::int64_t>(drop);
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
    impl->track = source;
    impl->track.packets.clear();
    impl->sample_rate = source.sample_rate;
    impl->source_channels = source.channels;
    impl->output_channels = source.channels <= 2 ? source.channels : 2;
    impl->tick_seconds = impl->video->rate > 0 ? static_cast<double>(impl->video->scale) /
                                                     static_cast<double>(impl->video->rate)
                                               : 1.0 / kNanoseconds;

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
        impl->sample_rate = 48000;
        impl->source_channels = impl->opus->channels();
        impl->output_channels = impl->source_channels <= 2 ? impl->source_channels : 2;
        impl->skip_samples = static_cast<std::size_t>(impl->opus->pre_skip()) *
                             static_cast<std::size_t>(impl->source_channels);
    }

    auto demux = DemuxStream::open(*impl->video);
    if (!demux) {
        return demux.error();
    }
    impl->demux = std::move(demux).value();
    impl->length = estimate_track_length(*impl->video, track);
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
    const auto target_frame =
        static_cast<std::int64_t>(clamped * static_cast<double>(impl_->sample_rate));
    impl_->leftover.clear();
    impl_->leftover_pos = 0;
    impl_->raw_floats.clear();
    impl_->eof = false;
    impl_->packet_index = 0;
    impl_->discard_output_frames = 0;
    impl_->need_seek_align = false;

    if (impl_->track.codec == AudioTrack::Codec::Opus && impl_->opus != nullptr) {
        impl_->opus->reset();
        if (target_frame <= 0) {
            impl_->skip_samples = static_cast<std::size_t>(impl_->opus->pre_skip()) *
                                  static_cast<std::size_t>(impl_->source_channels);
            return impl_->demux->seek_audio_time(impl_->track_index, 0.0);
        }
        const double preroll_sec = std::max(0.0, clamped - kOpusSeekPreRollSeconds);
        impl_->skip_samples = 0;
        impl_->seek_target_frame = target_frame;
        impl_->need_seek_align = true;
        return impl_->demux->seek_audio_time(impl_->track_index, preroll_sec);
    }

    if (target_frame <= 0) {
        return impl_->demux->seek_audio_time(impl_->track_index, 0.0);
    }
    impl_->seek_target_frame = target_frame;
    impl_->need_seek_align = true;
    return impl_->demux->seek_audio_time(impl_->track_index, clamped);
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
