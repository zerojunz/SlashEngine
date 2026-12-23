#include "demux_internal.hpp"
#include "opus.hpp"

#include "slash/core/bits.hpp"
#include "slash/video/video.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <optional>
#include <ranges>
#include <string>
#include <vector>

namespace slash::video {

struct VideoFile::StreamIndex {
    std::mutex mutex;
    bool loaded = false;
    std::vector<detail::StreamFrameEntry> frames;
    std::vector<VideoFile::CuePoint> clusters;
};

namespace {

constexpr std::size_t kIvfHeaderSize = 32;
constexpr std::size_t kIvfFrameHeaderSize = 12;
constexpr std::size_t kIvfKeyProbeBytes = 256;
constexpr std::size_t kReadBufferSize = 8192;

std::uint32_t read_u16_le(std::span<const std::uint8_t> bytes, std::size_t at) {
    return static_cast<std::uint32_t>(bytes[at] | (bytes[at + 1] << 8U));
}

std::uint32_t read_u32_le(std::span<const std::uint8_t> bytes, std::size_t at) {
    return static_cast<std::uint32_t>(bytes[at]) |
           (static_cast<std::uint32_t>(bytes[at + 1]) << 8U) |
           (static_cast<std::uint32_t>(bytes[at + 2]) << 16U) |
           (static_cast<std::uint32_t>(bytes[at + 3]) << 24U);
}

std::uint64_t read_u64_le(std::span<const std::uint8_t> bytes, std::size_t at) {
    return static_cast<std::uint64_t>(read_u32_le(bytes, at)) |
           (static_cast<std::uint64_t>(read_u32_le(bytes, at + 4)) << 32U);
}

Error truncated(std::uint64_t at) {
    return make_error(ErrorCode::InvalidArgument,
                      "the file is cut short at byte " + std::to_string(at));
}

class BufferedSource {
public:
    explicit BufferedSource(std::unique_ptr<platform::ReadStream> stream)
        : stream_(std::move(stream)),
          total_size_(stream_ && stream_->size() >= 0 ? static_cast<std::uint64_t>(stream_->size())
                                                      : 0) {}

    explicit BufferedSource(std::span<const std::uint8_t> memory)
        : memory_(memory), is_memory_(true), total_size_(memory.size()) {}

    [[nodiscard]] std::uint64_t size() const noexcept { return total_size_; }
    [[nodiscard]] std::uint64_t tell() const noexcept { return pos_; }
    [[nodiscard]] bool is_memory() const noexcept { return is_memory_; }

    bool seek(std::uint64_t target) noexcept {
        if (target > total_size_) {
            return false;
        }
        if (is_memory_) {
            pos_ = target;
            return true;
        }
        if (target >= buf_start_ && target <= buf_end_) {
            pos_ = target;
            return true;
        }
        if (stream_ == nullptr ||
            target > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            return false;
        }
        if (!stream_->seek(static_cast<std::int64_t>(target),
                           platform::ReadStream::SeekOrigin::Start)) {
            return false;
        }
        buf_start_ = target;
        buf_end_ = target;
        pos_ = target;
        return true;
    }

    bool skip(std::uint64_t count) noexcept {
        if (count > total_size_ - pos_) {
            return false;
        }
        return seek(pos_ + count);
    }

    bool read_byte(std::uint8_t& out) noexcept {
        if (pos_ >= total_size_) {
            return false;
        }
        if (is_memory_) {
            out = memory_[static_cast<std::size_t>(pos_++)];
            return true;
        }
        if (pos_ < buf_start_ || pos_ >= buf_end_) {
            if (!refill()) {
                return false;
            }
        }
        out = buffer_[static_cast<std::size_t>(pos_ - buf_start_)];
        ++pos_;
        return true;
    }

    bool read_bytes(std::span<std::uint8_t> out) noexcept {
        if (out.empty()) {
            return true;
        }
        if (out.size() > total_size_ - pos_) {
            return false;
        }
        if (is_memory_) {
            std::memcpy(out.data(), memory_.data() + static_cast<std::size_t>(pos_), out.size());
            pos_ += out.size();
            return true;
        }
        std::size_t done = 0;
        if (pos_ >= buf_start_ && pos_ < buf_end_) {
            const auto avail = static_cast<std::size_t>(buf_end_ - pos_);
            const std::size_t take = std::min(avail, out.size());
            std::memcpy(out.data(), buffer_.data() + static_cast<std::size_t>(pos_ - buf_start_),
                        take);
            pos_ += take;
            done += take;
        }
        while (done < out.size()) {
            const std::size_t rem = out.size() - done;
            if (rem >= buffer_.size()) {
                if (!seek_raw(pos_)) {
                    return false;
                }
                const std::size_t got = stream_->read(
                    std::span<std::byte>(reinterpret_cast<std::byte*>(out.data() + done), rem));
                if (got == 0) {
                    return false;
                }
                pos_ += got;
                buf_start_ = pos_;
                buf_end_ = pos_;
                done += got;
            } else {
                if (!refill()) {
                    return false;
                }
                const auto avail = static_cast<std::size_t>(buf_end_ - pos_);
                const std::size_t take = std::min(avail, rem);
                std::memcpy(out.data() + done,
                            buffer_.data() + static_cast<std::size_t>(pos_ - buf_start_), take);
                pos_ += take;
                done += take;
            }
        }
        return true;
    }

    bool read_into(std::vector<std::uint8_t>& out, std::size_t size) {
        out.resize(size);
        return read_bytes(out);
    }

private:
    bool seek_raw(std::uint64_t target) noexcept {
        if (stream_ == nullptr ||
            target > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            return false;
        }
        if (static_cast<std::uint64_t>(stream_->tell()) == target) {
            return true;
        }
        return stream_->seek(static_cast<std::int64_t>(target),
                             platform::ReadStream::SeekOrigin::Start);
    }

    bool refill() noexcept {
        if (!seek_raw(pos_)) {
            return false;
        }
        const std::size_t got = stream_->read(
            std::span<std::byte>(reinterpret_cast<std::byte*>(buffer_.data()), buffer_.size()));
        if (got == 0) {
            return false;
        }
        buf_start_ = pos_;
        buf_end_ = pos_ + got;
        return true;
    }

    std::unique_ptr<platform::ReadStream> stream_;
    std::span<const std::uint8_t> memory_;
    bool is_memory_ = false;
    std::uint64_t total_size_ = 0;
    std::uint64_t pos_ = 0;
    std::uint64_t buf_start_ = 0;
    std::uint64_t buf_end_ = 0;
    std::array<std::uint8_t, kReadBufferSize> buffer_{};
};

struct StreamElement {
    std::uint32_t id = 0;
    std::uint64_t header_offset = 0;
    std::uint64_t start = 0;
    std::uint64_t end = 0;
    bool unknown_size = false;
};

bool read_vint(BufferedSource& src, std::uint64_t end, std::uint64_t& value, bool& is_unknown,
               std::size_t& length) {
    if (src.tell() >= end) {
        return false;
    }
    std::uint8_t first = 0;
    if (!src.read_byte(first) || first == 0) {
        return false;
    }
    const int len = std::countl_zero(first) + 1;
    if (len > 8 || static_cast<std::uint64_t>(len - 1) > end - src.tell()) {
        return false;
    }
    value = first & (0xFFU >> static_cast<unsigned>(len));
    is_unknown = value == (0xFFU >> static_cast<unsigned>(len));
    for (int i = 1; i < len; ++i) {
        std::uint8_t byte = 0;
        if (!src.read_byte(byte)) {
            return false;
        }
        value = (value << 8U) | byte;
        is_unknown = is_unknown && byte == 0xFF;
    }
    length = static_cast<std::size_t>(len);
    return true;
}

Result<StreamElement> read_element(BufferedSource& src, std::uint64_t end) {
    const std::uint64_t at = src.tell();
    if (at >= end || end > src.size()) {
        return truncated(at);
    }
    std::uint8_t first = 0;
    if (!src.read_byte(first)) {
        return truncated(at);
    }
    const int id_length = std::countl_zero(first) + 1;
    if (first == 0 || id_length > 4 ||
        static_cast<std::uint64_t>(id_length - 1) > end - src.tell()) {
        return make_error(ErrorCode::InvalidArgument,
                          "the file has no valid element at byte " + std::to_string(at));
    }
    StreamElement out;
    out.header_offset = at;
    out.id = first;
    for (int i = 1; i < id_length; ++i) {
        std::uint8_t byte = 0;
        if (!src.read_byte(byte)) {
            return truncated(at);
        }
        out.id = (out.id << 8U) | byte;
    }
    std::uint64_t size = 0;
    bool unknown = false;
    std::size_t size_len = 0;
    if (!read_vint(src, end, size, unknown, size_len)) {
        return truncated(at);
    }
    out.start = src.tell();
    if (unknown) {
        out.unknown_size = true;
        out.end = end;
    } else if (size > end - out.start) {
        return truncated(at);
    } else {
        out.end = out.start + size;
    }
    return out;
}

Result<std::uint64_t> read_unsigned(BufferedSource& src, const StreamElement& elem) {
    if (!src.seek(elem.start)) {
        return truncated(elem.start);
    }
    const std::uint64_t count = std::min<std::uint64_t>(elem.end - elem.start, 8);
    std::uint64_t value = 0;
    for (std::uint64_t i = 0; i < count; ++i) {
        std::uint8_t byte = 0;
        if (!src.read_byte(byte)) {
            return truncated(elem.start + i);
        }
        value = (value << 8U) | byte;
    }
    return value;
}

Result<std::int64_t> read_signed(BufferedSource& src, const StreamElement& elem) {
    const std::uint64_t size = std::min<std::uint64_t>(elem.end - elem.start, 8);
    auto u = read_unsigned(src, elem);
    if (!u) {
        return u.error();
    }
    if (size == 0 || size == 8) {
        return static_cast<std::int64_t>(u.value());
    }
    const unsigned shift = 64U - (8U * static_cast<unsigned>(size));
    return static_cast<std::int64_t>(u.value() << shift) >> shift;
}

Result<double> read_float(BufferedSource& src, const StreamElement& elem) {
    const std::uint64_t size = elem.end - elem.start;
    auto u = read_unsigned(src, elem);
    if (!u) {
        return u.error();
    }
    if (size == 4) {
        return static_cast<double>(slash::bit_cast<float>(static_cast<std::uint32_t>(u.value())));
    }
    return size == 8 ? slash::bit_cast<double>(u.value()) : 0.0;
}

Result<std::string> read_string(BufferedSource& src, const StreamElement& elem) {
    if (!src.seek(elem.start)) {
        return truncated(elem.start);
    }
    const auto len = static_cast<std::size_t>(elem.end - elem.start);
    std::string out(len, '\0');
    if (len > 0 && !src.read_bytes(
                       std::span<std::uint8_t>(reinterpret_cast<std::uint8_t*>(out.data()), len))) {
        return truncated(elem.start);
    }
    out.erase(std::find(out.begin(), out.end(), '\0'), out.end());
    return out;
}

template <typename Visit>
Result<void> visit_children(BufferedSource& src, const StreamElement& parent, Visit&& visit) {
    std::uint64_t at = parent.start;
    while (at < parent.end) {
        if (!src.seek(at)) {
            return truncated(at);
        }
        auto child = read_element(src, parent.end);
        if (!child) {
            return child.error();
        }
        if (child.value().unknown_size) {
            return make_error(ErrorCode::InvalidArgument,
                              "an element at byte " + std::to_string(at) +
                                  " has an unknown size where one is needed");
        }
        if (auto res = visit(child.value()); !res) {
            return res;
        }
        at = child.value().end;
    }
    return {};
}

struct ParsedTrack {
    std::uint64_t number = 0;
    std::uint64_t type = 0;
    std::string codec;
    std::size_t private_offset = 0;
    std::size_t private_size = 0;
    std::vector<std::uint8_t> codec_private;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    double sample_rate = 0.0;
    std::uint64_t channels = 1;
    std::uint64_t bits = 0;
    std::string name;
    std::string language = "eng";
    bool encoded = false;
};

AudioTrack::Codec codec_of_track(const ParsedTrack& track) {
    if (track.encoded) {
        return AudioTrack::Codec::Other;
    }
    if (track.codec == "A_PCM/INT/LIT") {
        return AudioTrack::Codec::Pcm;
    }
    if (track.codec == "A_PCM/FLOAT/IEEE") {
        return AudioTrack::Codec::Float;
    }
    return track.codec == "A_OPUS" ? AudioTrack::Codec::Opus : AudioTrack::Codec::Other;
}

Result<ParsedTrack> parse_track_entry(BufferedSource& src, const StreamElement& entry) {
    ParsedTrack track;
    auto res = visit_children(src, entry, [&](const StreamElement& child) -> Result<void> {
        switch (child.id) {
        case detail::kTrackNumber: {
            auto v = read_unsigned(src, child);
            if (!v) {
                return v.error();
            }
            track.number = v.value();
            break;
        }
        case detail::kTrackType: {
            auto v = read_unsigned(src, child);
            if (!v) {
                return v.error();
            }
            track.type = v.value();
            break;
        }
        case detail::kCodecId: {
            auto v = read_string(src, child);
            if (!v) {
                return v.error();
            }
            track.codec = std::move(v).value();
            break;
        }
        case detail::kCodecPrivate: {
            track.private_offset = static_cast<std::size_t>(child.start);
            track.private_size = static_cast<std::size_t>(child.end - child.start);
            if (!src.seek(child.start) || !src.read_into(track.codec_private, track.private_size)) {
                return truncated(child.start);
            }
            break;
        }
        case detail::kName: {
            auto v = read_string(src, child);
            if (!v) {
                return v.error();
            }
            track.name = std::move(v).value();
            break;
        }
        case detail::kLanguage: {
            auto v = read_string(src, child);
            if (!v) {
                return v.error();
            }
            track.language = std::move(v).value();
            break;
        }
        case detail::kContentEncodings:
            track.encoded = true;
            break;
        case detail::kVideo:
            return visit_children(src, child, [&](const StreamElement& field) -> Result<void> {
                if (field.id == detail::kPixelWidth) {
                    auto v = read_unsigned(src, field);
                    if (!v) {
                        return v.error();
                    }
                    track.width = static_cast<std::uint32_t>(v.value());
                } else if (field.id == detail::kPixelHeight) {
                    auto v = read_unsigned(src, field);
                    if (!v) {
                        return v.error();
                    }
                    track.height = static_cast<std::uint32_t>(v.value());
                }
                return {};
            });
        case detail::kAudio:
            return visit_children(src, child, [&](const StreamElement& field) -> Result<void> {
                if (field.id == detail::kSamplingFrequency) {
                    auto v = read_float(src, field);
                    if (!v) {
                        return v.error();
                    }
                    track.sample_rate = v.value();
                } else if (field.id == detail::kChannels) {
                    auto v = read_unsigned(src, field);
                    if (!v) {
                        return v.error();
                    }
                    track.channels = v.value();
                } else if (field.id == detail::kBitDepth) {
                    auto v = read_unsigned(src, field);
                    if (!v) {
                        return v.error();
                    }
                    track.bits = v.value();
                }
                return {};
            });
        default:
            break;
        }
        return {};
    });
    if (!res) {
        return res.error();
    }
    return track;
}

Result<void> parse_tracks_element(BufferedSource& src, const StreamElement& tracks_elem,
                                  VideoFile& file, std::optional<std::uint64_t>& video_track_num,
                                  std::vector<std::pair<std::uint64_t, std::size_t>>& audio_map) {
    if (video_track_num.has_value() || !file.audio.empty()) {
        return {};
    }
    std::vector<ParsedTrack> parsed;
    auto res = visit_children(src, tracks_elem, [&](const StreamElement& entry) -> Result<void> {
        if (entry.id != detail::kTrackEntry) {
            return {};
        }
        auto track = parse_track_entry(src, entry);
        if (!track) {
            return track.error();
        }
        parsed.push_back(std::move(track).value());
        return {};
    });
    if (!res) {
        return res;
    }
    for (ParsedTrack& track : parsed) {
        if (track.type == detail::kTrackTypeVideo && !video_track_num.has_value()) {
            if (track.codec != "V_AV1") {
                return make_error(ErrorCode::InvalidArgument,
                                  "the file's video is " + track.codec + ", not AV1 (V_AV1)");
            }
            if (track.encoded) {
                return make_error(ErrorCode::InvalidArgument,
                                  "the file's video track is compressed or encrypted");
            }
            video_track_num = track.number;
            file.width = track.width;
            file.height = track.height;
            if (track.codec_private.size() > detail::kAv1cHeader) {
                file.config.assign(track.codec_private.begin() +
                                       static_cast<std::ptrdiff_t>(detail::kAv1cHeader),
                                   track.codec_private.end());
            }
        } else if (track.type == detail::kTrackTypeAudio) {
            AudioTrack audio;
            audio.codec = codec_of_track(track);
            audio.codec_id = std::move(track.codec);
            audio.name = std::move(track.name);
            audio.language = std::move(track.language);
            audio.sample_rate = static_cast<int>(std::lround(track.sample_rate));
            audio.channels = static_cast<int>(track.channels);
            audio.bits = static_cast<int>(track.bits);
            audio.track_number = track.number;
            audio.private_offset = track.private_offset;
            audio.private_size = track.private_size;
            audio.codec_private = std::move(track.codec_private);
            if (audio.codec == AudioTrack::Codec::Opus &&
                audio.codec_private.size() >= detail::kOpusHeadSize) {
                audio.channels = audio.codec_private[9];
                audio.pre_skip = audio.codec_private[10] | (audio.codec_private[11] << 8U);
                audio.sample_rate = 48000;
            }
            audio_map.emplace_back(track.number, file.audio.size());
            file.audio.push_back(std::move(audio));
        }
    }
    return {};
}

struct SeekTargets {
    std::optional<std::uint64_t> info;
    std::optional<std::uint64_t> tracks;
    std::optional<std::uint64_t> cues;
};

void parse_seek_head(BufferedSource& src, const StreamElement& elem,
                     std::uint64_t segment_data_offset, SeekTargets& targets) {
    static_cast<void>(visit_children(src, elem, [&](const StreamElement& child) -> Result<void> {
        if (child.id != detail::kSeek) {
            return {};
        }
        std::uint32_t seek_id = 0;
        std::optional<std::uint64_t> seek_pos;
        static_cast<void>(
            visit_children(src, child, [&](const StreamElement& field) -> Result<void> {
                if (field.id == detail::kSeekId) {
                    auto v = read_unsigned(src, field);
                    if (v) {
                        seek_id = static_cast<std::uint32_t>(v.value());
                    }
                } else if (field.id == detail::kSeekPosition) {
                    auto v = read_unsigned(src, field);
                    if (v) {
                        seek_pos = v.value();
                    }
                }
                return {};
            }));
        if (seek_pos && *seek_pos <= src.size() - segment_data_offset) {
            const std::uint64_t abs = segment_data_offset + *seek_pos;
            if (seek_id == detail::kInfo && !targets.info) {
                targets.info = abs;
            } else if (seek_id == detail::kTracks && !targets.tracks) {
                targets.tracks = abs;
            } else if (seek_id == detail::kCues && !targets.cues) {
                targets.cues = abs;
            }
        }
        return {};
    }));
}

void parse_cues(BufferedSource& src, const StreamElement& elem, std::uint64_t segment_data_offset,
                std::optional<std::uint64_t> video_track_num,
                std::vector<VideoFile::CuePoint>& cues) {
    static_cast<void>(visit_children(src, elem, [&](const StreamElement& point) -> Result<void> {
        if (point.id != detail::kCuePoint) {
            return {};
        }
        std::optional<std::uint64_t> cue_time;
        std::optional<std::uint64_t> fallback_pos;
        std::optional<std::uint64_t> video_pos;
        static_cast<void>(
            visit_children(src, point, [&](const StreamElement& field) -> Result<void> {
                if (field.id == detail::kCueTime) {
                    auto v = read_unsigned(src, field);
                    if (v) {
                        cue_time = v.value();
                    }
                } else if (field.id == detail::kCueTrackPositions) {
                    std::uint64_t track = 0;
                    std::optional<std::uint64_t> pos;
                    static_cast<void>(
                        visit_children(src, field, [&](const StreamElement& tp) -> Result<void> {
                            if (tp.id == detail::kCueTrack) {
                                auto v = read_unsigned(src, tp);
                                if (v) {
                                    track = v.value();
                                }
                            } else if (tp.id == detail::kCueClusterPosition) {
                                auto v = read_unsigned(src, tp);
                                if (v) {
                                    pos = v.value();
                                }
                            }
                            return {};
                        }));
                    if (pos) {
                        if (!fallback_pos) {
                            fallback_pos = pos;
                        }
                        if (video_track_num && track == *video_track_num && !video_pos) {
                            video_pos = pos;
                        }
                    }
                }
                return {};
            }));
        const auto chosen = video_pos ? video_pos : fallback_pos;
        if (cue_time && chosen && *chosen <= src.size() - segment_data_offset) {
            cues.push_back(VideoFile::CuePoint{.pts = *cue_time,
                                               .cluster_offset = segment_data_offset + *chosen});
        }
        return {};
    }));
    std::ranges::sort(cues, {}, &VideoFile::CuePoint::pts);
}

struct SubPacket {
    bool is_video = false;
    std::size_t track_index = 0;
    std::uint64_t offset = 0;
    std::size_t size = 0;
    std::int64_t pts_ticks = 0;
    std::int64_t discard_padding = 0;
    bool simple_key = false;
};

Result<void>
parse_block_headers(BufferedSource& src, std::uint64_t start, std::uint64_t end,
                    std::int64_t cluster_ticks, std::optional<std::uint64_t> video_track_num,
                    const std::vector<std::pair<std::uint64_t, std::size_t>>& audio_map,
                    std::vector<SubPacket>& out) {
    if (!src.seek(start)) {
        return truncated(start);
    }
    std::uint64_t number = 0;
    bool unknown_num = false;
    std::size_t num_len = 0;
    if (!read_vint(src, end, number, unknown_num, num_len) || end - src.tell() < 3) {
        return make_error(ErrorCode::InvalidArgument,
                          "the block at byte " + std::to_string(start) + " is cut short");
    }
    std::array<std::uint8_t, 3> hdr{};
    if (!src.read_bytes(hdr)) {
        return make_error(ErrorCode::InvalidArgument,
                          "the block at byte " + std::to_string(start) + " is cut short");
    }
    const auto relative =
        static_cast<std::int16_t>(static_cast<std::uint16_t>((hdr[0] << 8U) | hdr[1]));
    const std::uint8_t flags = hdr[2];
    const bool simple_key = (flags & 0x80U) != 0U;
    const unsigned lacing = (flags >> 1U) & 0x3U;

    std::vector<std::size_t> sizes;
    if (lacing == 0) {
        sizes.push_back(static_cast<std::size_t>(end - src.tell()));
    } else {
        std::uint8_t count_byte = 0;
        if (src.tell() >= end || !src.read_byte(count_byte)) {
            return make_error(ErrorCode::InvalidArgument,
                              "the laced block at byte " + std::to_string(start) + " is cut short");
        }
        const std::size_t count = static_cast<std::size_t>(count_byte) + 1;
        std::size_t known = 0;
        if (lacing == 1) {
            for (std::size_t i = 0; i + 1 < count; ++i) {
                std::size_t size = 0;
                std::uint8_t byte = 0xFF;
                while (byte == 0xFF) {
                    if (src.tell() >= end || !src.read_byte(byte)) {
                        return make_error(ErrorCode::InvalidArgument,
                                          "the block at byte " + std::to_string(start) +
                                              " has lace sizes past its end");
                    }
                    if (byte > std::numeric_limits<std::size_t>::max() - size) {
                        return make_error(ErrorCode::InvalidArgument,
                                          "the block at byte " + std::to_string(start) +
                                              " has lace sizes past its end");
                    }
                    size += byte;
                }
                if (size > std::numeric_limits<std::size_t>::max() - known) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "the block at byte " + std::to_string(start) +
                                          " has lace sizes past its end");
                }
                sizes.push_back(size);
                known += size;
            }
        } else if (lacing == 3) {
            std::int64_t size = 0;
            for (std::size_t i = 0; i + 1 < count; ++i) {
                std::uint64_t value = 0;
                bool unknown_val = false;
                std::size_t len = 0;
                if (!read_vint(src, end, value, unknown_val, len) || unknown_val) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "the block at byte " + std::to_string(start) +
                                          " has lace sizes past its end");
                }
                if (i == 0) {
                    size = static_cast<std::int64_t>(value);
                } else {
                    const std::int64_t bias =
                        (std::int64_t{1} << (7U * static_cast<unsigned>(len) - 1U)) - 1;
                    size += static_cast<std::int64_t>(value) - bias;
                }
                if (size < 0) {
                    return make_error(ErrorCode::InvalidArgument, "the block at byte " +
                                                                      std::to_string(start) +
                                                                      " has a negative lace size");
                }
                if (static_cast<std::uint64_t>(size) > end - src.tell()) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "the block at byte " + std::to_string(start) +
                                          " has lace sizes past its end");
                }
                if (static_cast<std::size_t>(size) >
                    std::numeric_limits<std::size_t>::max() - known) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "the block at byte " + std::to_string(start) +
                                          " has lace sizes past its end");
                }
                sizes.push_back(static_cast<std::size_t>(size));
                known += static_cast<std::size_t>(size);
            }
        } else {
            const auto payload_len = static_cast<std::size_t>(end - src.tell());
            if (payload_len % count != 0) {
                return make_error(ErrorCode::InvalidArgument,
                                  "the block at byte " + std::to_string(start) +
                                      " doesn't split into equal frames");
            }
            sizes.assign(count - 1, payload_len / count);
            known = (payload_len / count) * (count - 1);
        }
        if (known > end - src.tell()) {
            return make_error(ErrorCode::InvalidArgument, "the block at byte " +
                                                              std::to_string(start) +
                                                              " has lace sizes past its end");
        }
        sizes.push_back(static_cast<std::size_t>(end - src.tell()) - known);
    }

    const std::int64_t ticks = cluster_ticks + relative;
    std::uint64_t at = src.tell();
    if (video_track_num && number == *video_track_num) {
        for (const std::size_t sz : sizes) {
            out.push_back(SubPacket{.is_video = true,
                                    .track_index = 0,
                                    .offset = at,
                                    .size = sz,
                                    .pts_ticks = ticks,
                                    .discard_padding = 0,
                                    .simple_key = simple_key});
            at += sz;
        }
        return {};
    }
    const auto found =
        std::ranges::find(audio_map, number, &std::pair<std::uint64_t, std::size_t>::first);
    if (found != audio_map.end()) {
        for (const std::size_t sz : sizes) {
            out.push_back(SubPacket{.is_video = false,
                                    .track_index = found->second,
                                    .offset = at,
                                    .size = sz,
                                    .pts_ticks = ticks,
                                    .discard_padding = 0,
                                    .simple_key = false});
            at += sz;
        }
    }
    return {};
}

bool matches_filter(const SubPacket& pkt, PacketFilter filter,
                    std::optional<std::size_t> audio_track) noexcept {
    if (filter == PacketFilter::VideoOnly) {
        return pkt.is_video;
    }
    if (filter == PacketFilter::AudioOnly) {
        if (pkt.is_video) {
            return false;
        }
        return !audio_track || pkt.track_index == *audio_track;
    }
    if (!pkt.is_video && audio_track && pkt.track_index != *audio_track) {
        return false;
    }
    return true;
}

bool is_key_frame_prefix(std::span<const std::uint8_t> prefix, std::size_t full_size) {
    constexpr int kObuSequenceHeader = 1;
    constexpr int kObuFrameHeader = 3;
    constexpr int kObuFrame = 6;
    constexpr int kKeyFrame = 0;
    bool reduced_still_picture_header = false;
    std::size_t at = 0;
    while (at < prefix.size() && at < full_size) {
        const std::uint8_t header = prefix[at++];
        const auto type = static_cast<int>((header >> 3U) & 0xFU);
        const bool extension = (header & 0x4U) != 0;
        const bool has_size = (header & 0x2U) != 0;
        if (extension) {
            if (at >= prefix.size()) {
                return false;
            }
            ++at;
        }
        std::uint64_t size = full_size - std::min(at, full_size);
        if (has_size) {
            std::uint64_t value = 0;
            bool ok = false;
            for (int i = 0; i < 8; ++i) {
                if (at >= prefix.size()) {
                    return false;
                }
                const std::uint8_t byte = prefix[at++];
                value |= static_cast<std::uint64_t>(byte & 0x7FU)
                         << (7U * static_cast<unsigned>(i));
                if ((byte & 0x80U) == 0) {
                    ok = true;
                    break;
                }
            }
            if (!ok) {
                return false;
            }
            size = value;
        }
        if (at > full_size || size > full_size - at) {
            return false;
        }
        if (type == kObuSequenceHeader && size > 0) {
            if (at >= prefix.size()) {
                return false;
            }
            reduced_still_picture_header = (prefix[at] & 0x08U) != 0;
        } else if ((type == kObuFrameHeader || type == kObuFrame) && size > 0) {
            if (at >= prefix.size()) {
                return false;
            }
            if (reduced_still_picture_header) {
                return true;
            }
            const std::uint8_t first = prefix[at];
            const bool show_existing = (first & 0x80U) != 0;
            return !show_existing && ((first >> 5U) & 0x3U) == kKeyFrame;
        }
        if (size > prefix.size() - at) {
            return false;
        }
        at += static_cast<std::size_t>(size);
    }
    return false;
}

bool probe_is_key_frame(BufferedSource& src, std::uint64_t offset, std::size_t size) {
    const std::uint64_t saved = src.tell();
    const std::size_t take = std::min<std::size_t>(size, kIvfKeyProbeBytes);
    std::array<std::uint8_t, kIvfKeyProbeBytes> probe{};
    bool key = false;
    if (src.seek(offset) && src.read_bytes(std::span<std::uint8_t>(probe.data(), take))) {
        key = is_key_frame_prefix(std::span<const std::uint8_t>(probe.data(), take), size);
    }
    static_cast<void>(src.seek(saved));
    return key;
}

}

struct DemuxStream::Impl {
    struct ClusterIndexEntry {
        std::uint64_t offset = 0;
        std::int64_t ticks = 0;
        bool has_video_frame = false;
        std::size_t first_video_frame = 0;
    };

    struct IvfFrameEntry {
        std::uint64_t offset = 0;
        std::size_t size = 0;
        std::uint64_t pts = 0;
        bool key = false;
    };

    BufferedSource src;
    VideoFile file;
    std::optional<std::uint64_t> video_track_num;
    std::vector<std::pair<std::uint64_t, std::size_t>> audio_map;
    std::uint64_t timestamp_scale = detail::kDefaultTimestampScale;
    bool eof = false;

    bool in_cluster = false;
    std::uint64_t cluster_offset = 0;
    std::uint64_t cluster_end = 0;
    std::uint64_t cluster_cursor = 0;
    bool cluster_unknown_size = false;
    std::int64_t cluster_ticks = 0;
    std::uint64_t next_segment_offset = 0;
    std::size_t video_frame_cursor = 0;
    bool video_frame_cursor_valid = true;
    std::vector<SubPacket> pending;
    std::size_t pending_cursor = 0;
    std::vector<ClusterIndexEntry> clusters;

    std::uint64_t ivf_data_start = 0;
    std::uint64_t ivf_next_offset = 0;
    std::size_t ivf_next_index = 0;
    std::vector<IvfFrameEntry> ivf_frames;
    std::size_t packet_buf_bytes = 0;

    std::size_t mem_video_cursor = 0;
    std::size_t mem_audio_cursor = 0;
    bool direct_memory = false;

    explicit Impl(std::unique_ptr<platform::ReadStream> stream) : src(std::move(stream)) {}
    explicit Impl(std::span<const std::uint8_t> memory) : src(memory) {}

    void record_cluster(std::uint64_t offset, std::int64_t ticks, bool has_vf, std::size_t vf) {
        const auto it = std::ranges::lower_bound(clusters, offset, {}, &ClusterIndexEntry::offset);
        if (it != clusters.end() && it->offset == offset) {
            it->ticks = ticks;
            if (has_vf && !it->has_video_frame) {
                it->has_video_frame = true;
                it->first_video_frame = vf;
            }
            return;
        }
        clusters.insert(it, ClusterIndexEntry{offset, ticks, has_vf, vf});
    }

    Result<void> open_ivf() {
        if (src.size() < kIvfHeaderSize) {
            return make_error(ErrorCode::InvalidArgument,
                              "not an IVF file: it doesn't start with DKIF");
        }
        std::array<std::uint8_t, kIvfHeaderSize> hdr{};
        if (!src.seek(0) || !src.read_bytes(hdr) || std::memcmp(hdr.data(), "DKIF", 4) != 0) {
            return make_error(ErrorCode::InvalidArgument,
                              "not an IVF file: it doesn't start with DKIF");
        }
        if (std::memcmp(hdr.data() + 8, "AV01", 4) != 0) {
            return make_error(ErrorCode::InvalidArgument,
                              "the IVF file holds \"" +
                                  std::string(reinterpret_cast<const char*>(hdr.data() + 8), 4) +
                                  "\" video, not AV1 (AV01)");
        }
        const std::uint32_t header_size = read_u16_le(hdr, 6);
        file.container = VideoFile::Container::Ivf;
        file.file_bytes = src.size();
        file.width = read_u16_le(hdr, 12);
        file.height = read_u16_le(hdr, 14);
        file.rate = read_u32_le(hdr, 16);
        file.scale = read_u32_le(hdr, 20);
        file.frame_count = read_u32_le(hdr, 24);
        if (file.rate == 0 || file.scale == 0) {
            return make_error(ErrorCode::InvalidArgument, "the IVF file's time base is 0");
        }
        ivf_data_start = std::max<std::uint64_t>(header_size, kIvfHeaderSize);
        ivf_next_offset = ivf_data_start;
        ivf_next_index = 0;
        eof = ivf_next_offset + kIvfFrameHeaderSize > src.size();
        return {};
    }

    Result<void> open_matroska() {
        if (!src.seek(0)) {
            return truncated(0);
        }
        auto header = read_element(src, src.size());
        if (!header || header.value().id != detail::kEbml) {
            return make_error(ErrorCode::InvalidArgument,
                              "not a WebM or Matroska file: it doesn't start with an EBML header");
        }
        std::string doc_type;
        auto read =
            visit_children(src, header.value(), [&](const StreamElement& child) -> Result<void> {
                if (child.id == detail::kDocType) {
                    auto v = read_string(src, child);
                    if (!v) {
                        return v.error();
                    }
                    doc_type = std::move(v).value();
                }
                return {};
            });
        if (!read) {
            return read.error();
        }
        if (doc_type != "webm" && doc_type != "matroska") {
            return make_error(ErrorCode::InvalidArgument,
                              "the EBML file is \"" + doc_type + "\", not WebM or Matroska");
        }

        std::uint64_t at = header.value().end;
        StreamElement segment;
        while (true) {
            if (!src.seek(at)) {
                return make_error(ErrorCode::InvalidArgument, "the file has no segment");
            }
            auto next = read_element(src, src.size());
            if (!next) {
                if (at < src.size()) {
                    return next.error();
                }
                return make_error(ErrorCode::InvalidArgument, "the file has no segment");
            }
            if (next.value().id == detail::kSegment) {
                segment = next.value();
                break;
            }
            at = next.value().end;
        }

        file.container = VideoFile::Container::Matroska;
        file.file_bytes = src.size();
        file.segment_data_offset = segment.start;
        file.segment_data_end = segment.end;

        bool have_info = false;
        bool have_tracks = false;
        double duration_ticks = 0.0;
        SeekTargets targets;

        at = segment.start;
        while (at < segment.end) {
            if (!src.seek(at)) {
                break;
            }
            auto child = read_element(src, segment.end);
            if (!child) {
                return child.error();
            }
            const StreamElement& elem = child.value();
            if (elem.id == detail::kCluster) {
                if (!have_tracks && !targets.tracks) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "the file's clusters come before its tracks");
                }
                if (file.first_cluster_offset == 0) {
                    file.first_cluster_offset = elem.header_offset;
                }
                if (elem.unknown_size) {
                    break;
                }
                at = elem.end;
                continue;
            }
            if (elem.unknown_size) {
                return make_error(ErrorCode::InvalidArgument,
                                  "an element at byte " + std::to_string(at) +
                                      " has an unknown size where one is needed");
            }
            if (elem.id == detail::kSeekHead) {
                parse_seek_head(src, elem, segment.start, targets);
            } else if (elem.id == detail::kInfo) {
                have_info = true;
                read = visit_children(src, elem, [&](const StreamElement& field) -> Result<void> {
                    if (field.id == detail::kTimestampScale) {
                        auto v = read_unsigned(src, field);
                        if (!v) {
                            return v.error();
                        }
                        timestamp_scale = v.value();
                    } else if (field.id == detail::kDuration) {
                        auto v = read_float(src, field);
                        if (!v) {
                            return v.error();
                        }
                        duration_ticks = v.value();
                    }
                    return {};
                });
                if (!read) {
                    return read.error();
                }
            } else if (elem.id == detail::kTracks) {
                have_tracks = true;
                read = parse_tracks_element(src, elem, file, video_track_num, audio_map);
                if (!read) {
                    return read.error();
                }
            } else if (elem.id == detail::kCues) {
                parse_cues(src, elem, segment.start, video_track_num, file.cues);
            }
            at = elem.end;
        }

        if (!have_info && targets.info && src.seek(*targets.info)) {
            if (auto info_elem = read_element(src, segment.end);
                info_elem && info_elem.value().id == detail::kInfo &&
                !info_elem.value().unknown_size) {
                read = visit_children(src, info_elem.value(),
                                      [&](const StreamElement& field) -> Result<void> {
                                          if (field.id == detail::kTimestampScale) {
                                              auto v = read_unsigned(src, field);
                                              if (!v) {
                                                  return v.error();
                                              }
                                              timestamp_scale = v.value();
                                          } else if (field.id == detail::kDuration) {
                                              auto v = read_float(src, field);
                                              if (!v) {
                                                  return v.error();
                                              }
                                              duration_ticks = v.value();
                                          }
                                          return {};
                                      });
                if (!read) {
                    return read.error();
                }
            }
        }

        if (!have_tracks && targets.tracks && src.seek(*targets.tracks)) {
            if (auto tracks_elem = read_element(src, segment.end);
                tracks_elem && tracks_elem.value().id == detail::kTracks &&
                !tracks_elem.value().unknown_size) {
                read = parse_tracks_element(src, tracks_elem.value(), file, video_track_num,
                                            audio_map);
                if (!read) {
                    return read.error();
                }
            }
        }

        if (file.cues.empty() && targets.cues && src.seek(*targets.cues)) {
            if (auto cues_elem = read_element(src, segment.end);
                cues_elem && cues_elem.value().id == detail::kCues &&
                !cues_elem.value().unknown_size) {
                parse_cues(src, cues_elem.value(), segment.start, video_track_num, file.cues);
            }
        }

        if (!video_track_num.has_value()) {
            return make_error(ErrorCode::InvalidArgument, "the file has no video track");
        }
        if (timestamp_scale == 0 || timestamp_scale > std::numeric_limits<std::uint32_t>::max()) {
            return make_error(ErrorCode::InvalidArgument, "the file's timestamp scale isn't valid");
        }
        file.rate = static_cast<std::uint32_t>(detail::kNanoseconds);
        file.scale = static_cast<std::uint32_t>(timestamp_scale);

        if (file.first_cluster_offset == 0) {
            return make_error(ErrorCode::InvalidArgument, "the file's video track has no frames");
        }

        if (src.seek(file.first_cluster_offset)) {
            auto first_cluster = read_element(src, segment.end);
            if (first_cluster && first_cluster.value().id == detail::kCluster) {
                std::int64_t ticks = 0;
                std::uint64_t c_at = first_cluster.value().start;
                std::vector<SubPacket> local;
                while (c_at < first_cluster.value().end) {
                    if (!src.seek(c_at)) {
                        break;
                    }
                    auto child = read_element(src, first_cluster.value().end);
                    if (!child) {
                        break;
                    }
                    if (first_cluster.value().unknown_size &&
                        detail::is_segment_level_id(child.value().id)) {
                        break;
                    }
                    if (child.value().id == detail::kTimestamp) {
                        auto v = read_unsigned(src, child.value());
                        if (v) {
                            ticks = static_cast<std::int64_t>(v.value());
                        }
                    } else if (child.value().id == detail::kSimpleBlock) {
                        local.clear();
                        if (parse_block_headers(src, child.value().start, child.value().end, ticks,
                                                video_track_num, audio_map, local)) {
                            for (const SubPacket& pkt : local) {
                                if (pkt.is_video) {
                                    file.first_pts_ticks = pkt.pts_ticks;
                                    file.has_first_pts = true;
                                    break;
                                }
                            }
                            if (file.has_first_pts) {
                                break;
                            }
                        }
                    } else if (child.value().id == detail::kBlockGroup) {
                        static_cast<void>(visit_children(
                            src, child.value(), [&](const StreamElement& field) -> Result<void> {
                                if (field.id == detail::kBlock && !file.has_first_pts) {
                                    local.clear();
                                    if (parse_block_headers(src, field.start, field.end, ticks,
                                                            video_track_num, audio_map, local)) {
                                        for (const SubPacket& pkt : local) {
                                            if (pkt.is_video) {
                                                file.first_pts_ticks = pkt.pts_ticks;
                                                file.has_first_pts = true;
                                                break;
                                            }
                                        }
                                    }
                                }
                                return {};
                            }));
                        if (file.has_first_pts) {
                            break;
                        }
                    }
                    c_at = child.value().end;
                }
                record_cluster(file.first_cluster_offset, ticks, true, 0);
            }
        }

        if (duration_ticks > 0.0) {
            const double first =
                file.has_first_pts ? static_cast<double>(file.first_pts_ticks) : 0.0;
            file.duration = (duration_ticks - first) * static_cast<double>(timestamp_scale) /
                            detail::kNanoseconds;
        }

        next_segment_offset = file.first_cluster_offset;
        in_cluster = false;
        pending.clear();
        pending_cursor = 0;
        video_frame_cursor = 0;
        video_frame_cursor_valid = true;
        eof = false;
        return {};
    }

    Result<void> open_from_existing(const VideoFile& existing) {
        if (existing.container == VideoFile::Container::Ivf) {
            return open_ivf();
        }
        file = VideoFile{};
        file.stream_index = existing.stream_index;
        return open_matroska();
    }

    Result<void> open_auto(VideoFile::Container hint) {
        if (hint == VideoFile::Container::Ivf) {
            return open_ivf();
        }
        if (hint == VideoFile::Container::Matroska) {
            return open_matroska();
        }
        std::array<std::uint8_t, 4> magic{};
        if (!src.seek(0) || !src.read_bytes(magic)) {
            return make_error(ErrorCode::InvalidArgument, "the file is empty or unreadable");
        }
        if (std::memcmp(magic.data(), "DKIF", 4) == 0) {
            return open_ivf();
        }
        return open_matroska();
    }

    Result<bool> read_next_ivf(DemuxPacket& out, PacketFilter filter) {
        if (filter == PacketFilter::AudioOnly) {
            eof = true;
            return false;
        }
        if (eof || ivf_next_offset + kIvfFrameHeaderSize > src.size()) {
            eof = true;
            return false;
        }
        if (!src.seek(ivf_next_offset)) {
            eof = true;
            return false;
        }
        std::array<std::uint8_t, kIvfFrameHeaderSize> fhdr{};
        if (!src.read_bytes(fhdr)) {
            eof = true;
            return false;
        }
        const std::uint32_t frame_size = read_u32_le(fhdr, 0);
        const std::uint64_t pts = read_u64_le(fhdr, 4);
        const std::uint64_t payload_offset = ivf_next_offset + kIvfFrameHeaderSize;
        if (frame_size > src.size() - payload_offset) {
            return make_error(ErrorCode::InvalidArgument, "frame " +
                                                              std::to_string(ivf_next_index) +
                                                              " of the IVF file runs past its end");
        }
        if (ivf_next_index > 0 && ivf_next_index <= ivf_frames.size() &&
            pts <= ivf_frames[ivf_next_index - 1].pts) {
            return make_error(ErrorCode::InvalidArgument,
                              "frame " + std::to_string(ivf_next_index) +
                                  " of the IVF file doesn't come after the one before it");
        }
        if (!src.read_into(out.data, frame_size)) {
            return truncated(payload_offset);
        }
        packet_buf_bytes = std::max(packet_buf_bytes, out.data.capacity());
        const bool key = is_key_frame(out.data);
        if (ivf_next_index == 0 && !key) {
            return make_error(
                ErrorCode::InvalidArgument,
                "the IVF file's first frame isn't a key frame, so it can't be decoded");
        }
        if (ivf_next_index == ivf_frames.size()) {
            ivf_frames.push_back(IvfFrameEntry{payload_offset, frame_size, pts, key});
        }
        out.kind = DemuxPacket::Kind::Video;
        out.track_index = 0;
        out.video_frame_index = ivf_next_index;
        out.pts = pts;
        out.pts_ticks = static_cast<std::int64_t>(pts);
        out.discard_padding = 0;
        out.key = key;
        ++ivf_next_index;
        ivf_next_offset = payload_offset + frame_size;
        if (ivf_next_offset + kIvfFrameHeaderSize > src.size()) {
            eof = true;
        }
        return true;
    }

    Result<bool> read_next_matroska(DemuxPacket& out, PacketFilter filter,
                                    std::optional<std::size_t> audio_track) {
        for (;;) {
            while (pending_cursor < pending.size()) {
                const SubPacket sub = pending[pending_cursor++];
                std::size_t vf_index = 0;
                if (sub.is_video) {
                    vf_index = video_frame_cursor;
                    if (video_frame_cursor_valid) {
                        ++video_frame_cursor;
                    }
                }
                if (!matches_filter(sub, filter, audio_track)) {
                    continue;
                }
                if (!src.seek(sub.offset) || !src.read_into(out.data, sub.size)) {
                    return truncated(sub.offset);
                }
                packet_buf_bytes = std::max(packet_buf_bytes, out.data.capacity());
                out.kind = sub.is_video ? DemuxPacket::Kind::Video : DemuxPacket::Kind::Audio;
                out.track_index = sub.track_index;
                out.video_frame_index = vf_index;
                out.pts_ticks = sub.pts_ticks;
                if (sub.is_video && file.has_first_pts && sub.pts_ticks >= file.first_pts_ticks) {
                    out.pts = static_cast<std::uint64_t>(sub.pts_ticks - file.first_pts_ticks);
                } else {
                    out.pts = sub.pts_ticks >= 0 ? static_cast<std::uint64_t>(sub.pts_ticks) : 0;
                }
                out.discard_padding = sub.discard_padding;
                out.key = sub.is_video ? is_key_frame(out.data) : true;
                return true;
            }
            pending.clear();
            pending_cursor = 0;

            if (!in_cluster) {
                while (next_segment_offset < file.segment_data_end) {
                    if (!src.seek(next_segment_offset)) {
                        eof = true;
                        return false;
                    }
                    auto child = read_element(src, file.segment_data_end);
                    if (!child) {
                        return child.error();
                    }
                    const StreamElement& elem = child.value();
                    if (elem.id == detail::kCluster) {
                        in_cluster = true;
                        cluster_offset = elem.header_offset;
                        cluster_end = elem.end;
                        cluster_cursor = elem.start;
                        cluster_unknown_size = elem.unknown_size;
                        cluster_ticks = 0;
                        record_cluster(cluster_offset, cluster_ticks, video_frame_cursor_valid,
                                       video_frame_cursor);
                        break;
                    }
                    if (elem.unknown_size) {
                        return make_error(ErrorCode::InvalidArgument,
                                          "an element at byte " +
                                              std::to_string(elem.header_offset) +
                                              " has an unknown size where one is needed");
                    }
                    next_segment_offset = elem.end;
                }
                if (!in_cluster) {
                    eof = true;
                    return false;
                }
            }

            if (cluster_cursor >= cluster_end) {
                in_cluster = false;
                next_segment_offset = cluster_end;
                continue;
            }
            if (!src.seek(cluster_cursor)) {
                eof = true;
                return false;
            }
            auto child = read_element(src, cluster_end);
            if (!child) {
                return child.error();
            }
            const StreamElement& elem = child.value();
            if (cluster_unknown_size && detail::is_segment_level_id(elem.id)) {
                in_cluster = false;
                next_segment_offset = elem.header_offset;
                continue;
            }
            if (elem.unknown_size) {
                return make_error(ErrorCode::InvalidArgument,
                                  "an element in the cluster at byte " +
                                      std::to_string(elem.header_offset) + " has an unknown size");
            }
            cluster_cursor = elem.end;
            if (elem.id == detail::kTimestamp) {
                auto v = read_unsigned(src, elem);
                if (!v) {
                    return v.error();
                }
                cluster_ticks = static_cast<std::int64_t>(v.value());
                record_cluster(cluster_offset, cluster_ticks, video_frame_cursor_valid,
                               video_frame_cursor);
            } else if (elem.id == detail::kSimpleBlock) {
                auto res = parse_block_headers(src, elem.start, elem.end, cluster_ticks,
                                               video_track_num, audio_map, pending);
                if (!res) {
                    return res.error();
                }
            } else if (elem.id == detail::kBlockGroup) {
                std::int64_t padding = 0;
                std::vector<SubPacket> local;
                auto res =
                    visit_children(src, elem, [&](const StreamElement& field) -> Result<void> {
                        if (field.id == detail::kDiscardPadding) {
                            auto v = read_signed(src, field);
                            if (!v) {
                                return v.error();
                            }
                            padding = v.value();
                        } else if (field.id == detail::kBlock) {
                            return parse_block_headers(src, field.start, field.end, cluster_ticks,
                                                       video_track_num, audio_map, local);
                        }
                        return {};
                    });
                if (!res) {
                    return res.error();
                }
                if (padding > 0) {
                    for (auto& sub : std::ranges::reverse_view(local)) {
                        if (!sub.is_video) {
                            sub.discard_padding = padding;
                            break;
                        }
                    }
                }
                pending = std::move(local);
            }
        }
    }

    Result<void> ensure_ivf_index_through(std::size_t target_index) {
        std::uint64_t offset =
            ivf_frames.empty() ? ivf_data_start : ivf_frames.back().offset + ivf_frames.back().size;
        std::size_t idx = ivf_frames.size();
        while (idx <= target_index) {
            if (offset + kIvfFrameHeaderSize > src.size()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "the video has " + std::to_string(idx) + " frames, not " +
                                      std::to_string(target_index + 1));
            }
            if (!src.seek(offset)) {
                return truncated(offset);
            }
            std::array<std::uint8_t, kIvfFrameHeaderSize> fhdr{};
            if (!src.read_bytes(fhdr)) {
                return truncated(offset);
            }
            const std::uint32_t frame_size = read_u32_le(fhdr, 0);
            const std::uint64_t pts = read_u64_le(fhdr, 4);
            const std::uint64_t payload_offset = offset + kIvfFrameHeaderSize;
            if (frame_size > src.size() - payload_offset) {
                return make_error(ErrorCode::InvalidArgument,
                                  "frame " + std::to_string(idx) +
                                      " of the IVF file runs past its end");
            }
            if (idx > 0 && pts <= ivf_frames.back().pts) {
                return make_error(ErrorCode::InvalidArgument,
                                  "frame " + std::to_string(idx) +
                                      " of the IVF file doesn't come after the one before it");
            }
            const bool key = probe_is_key_frame(src, payload_offset, frame_size);
            ivf_frames.push_back(IvfFrameEntry{payload_offset, frame_size, pts, key});
            offset = payload_offset + frame_size;
            ++idx;
        }
        return {};
    }

    Result<void> seek_video_frame_ivf(std::size_t index) {
        if (auto ok = ensure_ivf_index_through(index); !ok) {
            return ok;
        }
        std::size_t key = index;
        while (key > 0 && !ivf_frames[key].key) {
            --key;
        }
        ivf_next_index = key;
        ivf_next_offset = ivf_frames[key].offset - kIvfFrameHeaderSize;
        eof = false;
        return {};
    }

    Result<void> seek_video_frame_matroska(std::size_t index) {
        pending.clear();
        pending_cursor = 0;
        eof = false;
        if (index == 0) {
            in_cluster = false;
            next_segment_offset = file.first_cluster_offset;
            video_frame_cursor = 0;
            video_frame_cursor_valid = true;
            return {};
        }

        std::size_t key_index = index;
        if (file.stream_index) {
            const std::lock_guard<std::mutex> lock(file.stream_index->mutex);
            if (file.stream_index->loaded && index < file.stream_index->frames.size()) {
                while (key_index > 0 && !file.stream_index->frames[key_index].key) {
                    --key_index;
                }
                const auto& cluster_list = file.stream_index->clusters;
                std::uint64_t jump_offset = file.first_cluster_offset;
                std::size_t jump_frame = 0;
                for (const auto& entry : cluster_list) {
                    if (entry.pts <= key_index) {
                        jump_offset = entry.cluster_offset;
                        jump_frame = static_cast<std::size_t>(entry.pts);
                    } else {
                        break;
                    }
                }
                in_cluster = false;
                next_segment_offset = jump_offset;
                video_frame_cursor = jump_frame;
                video_frame_cursor_valid = true;
                while (video_frame_cursor < key_index) {
                    if (!advance_one_video_header()) {
                        return make_error(ErrorCode::InvalidArgument,
                                          "could not seek to video frame " + std::to_string(index));
                    }
                }
                return {};
            }
        }

        std::uint64_t start_cluster = file.first_cluster_offset;
        std::size_t start_vf = 0;
        for (const ClusterIndexEntry& c : clusters) {
            if (c.has_video_frame && c.first_video_frame <= index) {
                start_cluster = c.offset;
                start_vf = c.first_video_frame;
            }
        }
        in_cluster = false;
        next_segment_offset = start_cluster;
        video_frame_cursor = start_vf;
        video_frame_cursor_valid = true;

        std::uint64_t last_key_cluster = start_cluster;
        std::size_t last_key_cluster_vf = start_vf;
        std::uint64_t last_key_block_offset = start_cluster;
        std::uint64_t last_key_cluster_end = 0;
        bool last_key_cluster_unknown = false;
        std::int64_t last_key_cluster_ticks = 0;
        std::size_t last_key_vf = start_vf;
        bool have_key = false;

        while (video_frame_cursor <= index) {
            if (pending_cursor < pending.size()) {
                const SubPacket& sub = pending[pending_cursor];
                if (sub.is_video) {
                    const bool is_k = probe_is_key_frame(src, sub.offset, sub.size);
                    if (is_k) {
                        have_key = true;
                        last_key_cluster = cluster_offset;
                        last_key_cluster_end = cluster_end;
                        last_key_cluster_unknown = cluster_unknown_size;
                        last_key_cluster_ticks = cluster_ticks;
                        last_key_cluster_vf = video_frame_cursor;
                        last_key_block_offset = sub.offset;
                        last_key_vf = video_frame_cursor;
                    }
                    if (video_frame_cursor == index) {
                        break;
                    }
                    ++video_frame_cursor;
                }
                ++pending_cursor;
                continue;
            }
            if (!fill_next_block_headers()) {
                break;
            }
        }

        if (have_key) {
            if (pending_cursor < pending.size() && pending[pending_cursor].is_video &&
                last_key_vf == video_frame_cursor &&
                pending[pending_cursor].offset == last_key_block_offset) {
                return {};
            }
            pending.clear();
            pending_cursor = 0;
            in_cluster = true;
            cluster_offset = last_key_cluster;
            cluster_end = last_key_cluster_end;
            cluster_unknown_size = last_key_cluster_unknown;
            cluster_ticks = last_key_cluster_ticks;
            cluster_cursor = cluster_offset;
            if (src.seek(cluster_offset)) {
                auto ce = read_element(src, file.segment_data_end);
                if (ce && ce.value().id == detail::kCluster) {
                    cluster_cursor = ce.value().start;
                    cluster_end = ce.value().end;
                    cluster_unknown_size = ce.value().unknown_size;
                }
            }
            video_frame_cursor = last_key_cluster_vf;
            video_frame_cursor_valid = true;
            while (video_frame_cursor < last_key_vf) {
                if (!advance_one_video_header()) {
                    break;
                }
            }
            return {};
        }

        in_cluster = false;
        next_segment_offset = file.first_cluster_offset;
        video_frame_cursor = 0;
        video_frame_cursor_valid = true;
        return {};
    }

    bool fill_next_block_headers() {
        pending.clear();
        pending_cursor = 0;
        for (;;) {
            if (!in_cluster) {
                while (next_segment_offset < file.segment_data_end) {
                    if (!src.seek(next_segment_offset)) {
                        eof = true;
                        return false;
                    }
                    auto child = read_element(src, file.segment_data_end);
                    if (!child) {
                        eof = true;
                        return false;
                    }
                    const StreamElement& elem = child.value();
                    if (elem.id == detail::kCluster) {
                        in_cluster = true;
                        cluster_offset = elem.header_offset;
                        cluster_end = elem.end;
                        cluster_cursor = elem.start;
                        cluster_unknown_size = elem.unknown_size;
                        cluster_ticks = 0;
                        record_cluster(cluster_offset, cluster_ticks, video_frame_cursor_valid,
                                       video_frame_cursor);
                        break;
                    }
                    if (elem.unknown_size) {
                        eof = true;
                        return false;
                    }
                    next_segment_offset = elem.end;
                }
                if (!in_cluster) {
                    eof = true;
                    return false;
                }
            }
            if (cluster_cursor >= cluster_end) {
                in_cluster = false;
                next_segment_offset = cluster_end;
                continue;
            }
            if (!src.seek(cluster_cursor)) {
                eof = true;
                return false;
            }
            auto child = read_element(src, cluster_end);
            if (!child) {
                eof = true;
                return false;
            }
            const StreamElement& elem = child.value();
            if (cluster_unknown_size && detail::is_segment_level_id(elem.id)) {
                in_cluster = false;
                next_segment_offset = elem.header_offset;
                continue;
            }
            if (elem.unknown_size) {
                eof = true;
                return false;
            }
            cluster_cursor = elem.end;
            if (elem.id == detail::kTimestamp) {
                auto v = read_unsigned(src, elem);
                if (!v) {
                    eof = true;
                    return false;
                }
                cluster_ticks = static_cast<std::int64_t>(v.value());
                record_cluster(cluster_offset, cluster_ticks, video_frame_cursor_valid,
                               video_frame_cursor);
            } else if (elem.id == detail::kSimpleBlock) {
                if (!parse_block_headers(src, elem.start, elem.end, cluster_ticks, video_track_num,
                                         audio_map, pending)) {
                    eof = true;
                    return false;
                }
                if (!pending.empty()) {
                    return true;
                }
            } else if (elem.id == detail::kBlockGroup) {
                std::int64_t padding = 0;
                std::vector<SubPacket> local;
                auto res =
                    visit_children(src, elem, [&](const StreamElement& field) -> Result<void> {
                        if (field.id == detail::kDiscardPadding) {
                            auto v = read_signed(src, field);
                            if (!v) {
                                return v.error();
                            }
                            padding = v.value();
                        } else if (field.id == detail::kBlock) {
                            return parse_block_headers(src, field.start, field.end, cluster_ticks,
                                                       video_track_num, audio_map, local);
                        }
                        return {};
                    });
                if (!res) {
                    eof = true;
                    return false;
                }
                if (padding > 0) {
                    for (auto& sub : std::ranges::reverse_view(local)) {
                        if (!sub.is_video) {
                            sub.discard_padding = padding;
                            break;
                        }
                    }
                }
                if (!local.empty()) {
                    pending = std::move(local);
                    return true;
                }
            }
        }
    }

    bool advance_one_video_header() {
        for (;;) {
            while (pending_cursor < pending.size()) {
                const SubPacket& sub = pending[pending_cursor++];
                if (sub.is_video) {
                    ++video_frame_cursor;
                    return true;
                }
            }
            if (!fill_next_block_headers()) {
                return false;
            }
        }
    }

    Result<void> seek_audio_time_matroska(std::size_t track_index, double seconds) {
        pending.clear();
        pending_cursor = 0;
        eof = false;
        if (seconds <= 0.0) {
            in_cluster = false;
            next_segment_offset = file.first_cluster_offset;
            video_frame_cursor = 0;
            video_frame_cursor_valid = true;
            return {};
        }
        const auto target_ticks = static_cast<std::int64_t>(
            std::floor(seconds * (detail::kNanoseconds / static_cast<double>(timestamp_scale))));

        std::uint64_t start_cluster = file.first_cluster_offset;
        for (const auto& cue : file.cues) {
            if (static_cast<std::int64_t>(cue.pts) <= target_ticks) {
                start_cluster = cue.cluster_offset;
            } else {
                break;
            }
        }
        for (const auto& c : clusters) {
            if (c.ticks <= target_ticks && c.offset > start_cluster) {
                start_cluster = c.offset;
            }
        }

        in_cluster = false;
        next_segment_offset = start_cluster;
        video_frame_cursor_valid = false;

        std::optional<SubPacket> best_pkt;
        std::vector<SubPacket> saved_pending;
        std::size_t saved_pending_cursor = 0;
        std::uint64_t saved_cluster_offset = start_cluster;
        std::uint64_t saved_cluster_end = 0;
        std::uint64_t saved_cluster_cursor = 0;
        bool saved_cluster_unknown = false;
        std::int64_t saved_cluster_ticks = 0;
        bool found_past = false;

        while (!found_past && fill_next_block_headers()) {
            for (std::size_t i = 0; i < pending.size(); ++i) {
                const SubPacket& sub = pending[i];
                if (!sub.is_video && sub.track_index == track_index) {
                    if (sub.pts_ticks <= target_ticks) {
                        if (!best_pkt.has_value() || sub.pts_ticks > best_pkt->pts_ticks) {
                            best_pkt = sub;
                            saved_pending = pending;
                            saved_pending_cursor = i;
                            saved_cluster_offset = cluster_offset;
                            saved_cluster_end = cluster_end;
                            saved_cluster_cursor = cluster_cursor;
                            saved_cluster_unknown = cluster_unknown_size;
                            saved_cluster_ticks = cluster_ticks;
                        }
                    } else {
                        found_past = true;
                        break;
                    }
                }
            }
        }

        if (best_pkt.has_value()) {
            pending = std::move(saved_pending);
            pending_cursor = saved_pending_cursor;
            in_cluster = true;
            cluster_offset = saved_cluster_offset;
            cluster_end = saved_cluster_end;
            cluster_cursor = saved_cluster_cursor;
            cluster_unknown_size = saved_cluster_unknown;
            cluster_ticks = saved_cluster_ticks;
            eof = false;
            return {};
        }

        pending.clear();
        pending_cursor = 0;
        in_cluster = false;
        next_segment_offset = file.first_cluster_offset;
        video_frame_cursor = 0;
        video_frame_cursor_valid = true;
        eof = false;
        return {};
    }
};

DemuxStream::DemuxStream(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}
DemuxStream::~DemuxStream() = default;
DemuxStream::DemuxStream(DemuxStream&&) noexcept = default;
DemuxStream& DemuxStream::operator=(DemuxStream&&) noexcept = default;

Result<std::unique_ptr<DemuxStream>> DemuxStream::open(std::unique_ptr<platform::ReadStream> stream,
                                                       VideoFile::Container hint) {
    if (stream == nullptr || !stream->is_open()) {
        return make_error(ErrorCode::InvalidArgument, "cannot open a closed video stream");
    }
    auto impl = std::make_unique<Impl>(std::move(stream));
    if (auto ok = impl->open_auto(hint); !ok) {
        return ok.error();
    }
    return std::unique_ptr<DemuxStream>(new DemuxStream(std::move(impl)));
}

Result<std::unique_ptr<DemuxStream>> DemuxStream::open(const VideoFile& video) {
    if (video.is_streamed()) {
        auto stream = video.open_stream();
        if (!stream) {
            return stream.error();
        }
        auto impl = std::make_unique<Impl>(std::move(stream).value());
        if (auto ok = impl->open_auto(video.container); !ok) {
            return ok.error();
        }
        impl->file.stream_index = video.stream_index;
        return std::unique_ptr<DemuxStream>(new DemuxStream(std::move(impl)));
    }
    if (!video.data.empty()) {
        auto impl = std::make_unique<Impl>(std::span<const std::uint8_t>(video.data));
        if (auto ok = impl->open_from_existing(video); !ok) {
            return ok.error();
        }
        return std::unique_ptr<DemuxStream>(new DemuxStream(std::move(impl)));
    }
    return make_error(ErrorCode::InvalidArgument, "the video has neither data nor a stream");
}

const VideoFile& DemuxStream::header() const noexcept {
    return impl_->file;
}

bool DemuxStream::eof() const noexcept {
    return impl_->eof;
}

std::size_t DemuxStream::packet_buffer_bytes() const noexcept {
    return impl_->packet_buf_bytes;
}

std::size_t DemuxStream::index_bytes() const noexcept {
    return (impl_->clusters.capacity() * sizeof(Impl::ClusterIndexEntry)) +
           (impl_->ivf_frames.capacity() * sizeof(Impl::IvfFrameEntry)) +
           (impl_->pending.capacity() * sizeof(SubPacket));
}

Result<bool> DemuxStream::read_next_packet(DemuxPacket& out, PacketFilter filter,
                                           std::optional<std::size_t> audio_track) {
    if (impl_->direct_memory) {
        if (filter == PacketFilter::AudioOnly) {
            const std::size_t track = audio_track.value_or(0);
            if (track >= impl_->file.audio.size()) {
                impl_->eof = true;
                return false;
            }
            const AudioTrack& at = impl_->file.audio[track];
            if (impl_->mem_audio_cursor >= at.packets.size()) {
                impl_->eof = true;
                return false;
            }
            const AudioTrack::Packet& pkt = at.packets[impl_->mem_audio_cursor++];
            out.kind = DemuxPacket::Kind::Audio;
            out.track_index = track;
            out.discard_padding = pkt.discard_padding;
            out.key = true;
            out.data.assign(impl_->file.data.begin() + static_cast<std::ptrdiff_t>(pkt.offset),
                            impl_->file.data.begin() +
                                static_cast<std::ptrdiff_t>(pkt.offset + pkt.size));
            impl_->packet_buf_bytes = std::max(impl_->packet_buf_bytes, out.data.capacity());
            return true;
        }
        if (impl_->mem_video_cursor >= impl_->file.frames.size()) {
            impl_->eof = true;
            return false;
        }
        const std::size_t idx = impl_->mem_video_cursor++;
        const VideoFile::Frame& f = impl_->file.frames[idx];
        out.kind = DemuxPacket::Kind::Video;
        out.track_index = 0;
        out.video_frame_index = idx;
        out.pts = f.pts;
        out.pts_ticks = static_cast<std::int64_t>(f.pts);
        out.discard_padding = 0;
        out.key = f.key;
        out.data.assign(impl_->file.data.begin() + static_cast<std::ptrdiff_t>(f.offset),
                        impl_->file.data.begin() + static_cast<std::ptrdiff_t>(f.offset + f.size));
        impl_->packet_buf_bytes = std::max(impl_->packet_buf_bytes, out.data.capacity());
        return true;
    }
    if (impl_->file.container == VideoFile::Container::Ivf) {
        return impl_->read_next_ivf(out, filter);
    }
    return impl_->read_next_matroska(out, filter, audio_track);
}

Result<void> DemuxStream::seek_time(double seconds) {
    const double clamped = std::max(0.0, seconds);
    if (impl_->file.container == VideoFile::Container::Ivf) {
        if (impl_->file.scale == 0 || impl_->file.rate == 0) {
            return {};
        }
        const auto target =
            static_cast<std::size_t>(std::floor(clamped * static_cast<double>(impl_->file.rate) /
                                                static_cast<double>(impl_->file.scale)));
        const std::size_t max_idx =
            impl_->file.frame_count > 0 ? impl_->file.frame_count - 1 : target;
        return seek_video_frame(std::min(target, max_idx));
    }
    const auto target_ticks = static_cast<std::int64_t>(
        std::floor(clamped * (detail::kNanoseconds / static_cast<double>(impl_->timestamp_scale))));
    std::uint64_t jump = impl_->file.first_cluster_offset;
    for (const auto& cue : impl_->file.cues) {
        if (static_cast<std::int64_t>(cue.pts) <= target_ticks) {
            jump = cue.cluster_offset;
        } else {
            break;
        }
    }
    for (const auto& c : impl_->clusters) {
        if (c.ticks <= target_ticks && c.offset > jump) {
            jump = c.offset;
        }
    }
    impl_->pending.clear();
    impl_->pending_cursor = 0;
    impl_->in_cluster = false;
    impl_->next_segment_offset = jump;
    impl_->video_frame_cursor_valid = (jump == impl_->file.first_cluster_offset);
    if (impl_->video_frame_cursor_valid) {
        impl_->video_frame_cursor = 0;
    }
    impl_->eof = false;
    return {};
}

Result<void> DemuxStream::seek_video_frame(std::size_t index) {
    if (impl_->direct_memory) {
        if (index >= impl_->file.frames.size()) {
            return make_error(ErrorCode::InvalidArgument,
                              "the video has " + std::to_string(impl_->file.frames.size()) +
                                  " frames, not " + std::to_string(index + 1));
        }
        std::size_t key = index;
        while (key > 0 && !impl_->file.frames[key].key) {
            --key;
        }
        impl_->mem_video_cursor = key;
        impl_->eof = false;
        return {};
    }
    if (impl_->file.container == VideoFile::Container::Ivf) {
        return impl_->seek_video_frame_ivf(index);
    }
    return impl_->seek_video_frame_matroska(index);
}

Result<void> DemuxStream::seek_audio_time(std::size_t track_index, double seconds) {
    if (impl_->file.container == VideoFile::Container::Ivf) {
        impl_->eof = true;
        return {};
    }
    return impl_->seek_audio_time_matroska(track_index, std::max(0.0, seconds));
}

Result<VideoFile> probe_stream(std::unique_ptr<platform::ReadStream> stream,
                               std::string_view path) {
    const VideoFile::Container hint =
        path.ends_with(".ivf") ? VideoFile::Container::Ivf : VideoFile::Container::Matroska;
    auto demux = DemuxStream::open(std::move(stream), hint);
    if (!demux) {
        return demux.error();
    }
    VideoFile file = demux.value()->header();
    file.stream_index = std::make_shared<VideoFile::StreamIndex>();
    return file;
}

namespace detail {

Result<std::vector<StreamFrameEntry>> scan_matroska_video_index(const VideoFile& video) {
    auto demux = DemuxStream::open(video);
    if (!demux) {
        return demux.error();
    }
    DemuxPacket packet;
    std::vector<StreamFrameEntry> entries;
    while (true) {
        auto next = demux.value()->read_next_packet(packet, PacketFilter::VideoOnly);
        if (!next) {
            return next.error();
        }
        if (!next.value()) {
            break;
        }
        entries.push_back(StreamFrameEntry{.pts = packet.pts, .key = packet.key});
    }
    if (entries.empty()) {
        return make_error(ErrorCode::InvalidArgument, "the file's video track has no frames");
    }
    return entries;
}

Result<double> scan_matroska_audio_duration(const VideoFile& video, std::size_t track_index) {
    if (track_index >= video.audio.size()) {
        return 0.0;
    }
    const AudioTrack& track = video.audio[track_index];
    auto demux = DemuxStream::open(video);
    if (!demux) {
        return demux.error();
    }
    DemuxPacket packet;
    if (track.codec == AudioTrack::Codec::Pcm || track.codec == AudioTrack::Codec::Float) {
        const auto bps = static_cast<std::size_t>(track.bits / 8);
        const auto frame_bytes = bps * static_cast<std::size_t>(track.channels);
        if (frame_bytes == 0 || track.sample_rate <= 0) {
            return 0.0;
        }
        std::uint64_t total_frames = 0;
        while (true) {
            auto next =
                demux.value()->read_next_packet(packet, PacketFilter::AudioOnly, track_index);
            if (!next) {
                return next.error();
            }
            if (!next.value()) {
                break;
            }
            total_frames += packet.data.size() / frame_bytes;
        }
        return static_cast<double>(total_frames) / static_cast<double>(track.sample_rate);
    }
    if (track.codec == AudioTrack::Codec::Opus) {
        std::int64_t total_samples = 0;
        while (true) {
            auto next =
                demux.value()->read_next_packet(packet, PacketFilter::AudioOnly, track_index);
            if (!next) {
                return next.error();
            }
            if (!next.value()) {
                break;
            }
            const int pkt_samples = opus_packet_samples(packet.data);
            const auto padding = static_cast<std::int64_t>(
                ((packet.discard_padding * 48000) + 500000000) / 1000000000);
            const std::int64_t kept = std::max<std::int64_t>(
                0, pkt_samples - std::min<std::int64_t>(padding, pkt_samples));
            total_samples += kept;
        }
        const std::int64_t after_skip = std::max<std::int64_t>(0, total_samples - track.pre_skip);
        return static_cast<double>(after_skip) / 48000.0;
    }
    return 0.0;
}

}

namespace {

Result<std::vector<detail::StreamFrameEntry>> scan_ivf_video_index(const VideoFile& video) {
    auto stream = video.open_stream ? video.open_stream()
                                    : Result<std::unique_ptr<platform::ReadStream>>(make_error(
                                          ErrorCode::InvalidArgument, "the video has no stream"));
    if (!stream) {
        return stream.error();
    }
    BufferedSource src(std::move(stream).value());
    if (src.size() < kIvfHeaderSize) {
        return make_error(ErrorCode::InvalidArgument,
                          "not an IVF file: it doesn't start with DKIF");
    }
    std::array<std::uint8_t, kIvfHeaderSize> hdr{};
    if (!src.seek(0) || !src.read_bytes(hdr) || std::memcmp(hdr.data(), "DKIF", 4) != 0) {
        return make_error(ErrorCode::InvalidArgument,
                          "not an IVF file: it doesn't start with DKIF");
    }
    const std::uint32_t header_size = read_u16_le(hdr, 6);
    std::uint64_t offset = std::max<std::uint64_t>(header_size, kIvfHeaderSize);
    std::vector<detail::StreamFrameEntry> entries;
    while (offset + kIvfFrameHeaderSize <= src.size()) {
        if (!src.seek(offset)) {
            break;
        }
        std::array<std::uint8_t, kIvfFrameHeaderSize> fhdr{};
        if (!src.read_bytes(fhdr)) {
            break;
        }
        const std::uint32_t frame_size = read_u32_le(fhdr, 0);
        const std::uint64_t pts = read_u64_le(fhdr, 4);
        const std::uint64_t payload_offset = offset + kIvfFrameHeaderSize;
        if (frame_size > src.size() - payload_offset) {
            return make_error(ErrorCode::InvalidArgument, "frame " +
                                                              std::to_string(entries.size()) +
                                                              " of the IVF file runs past its end");
        }
        const bool key = probe_is_key_frame(src, payload_offset, frame_size);
        entries.push_back(detail::StreamFrameEntry{.pts = pts, .key = key});
        offset = payload_offset + frame_size;
    }
    if (entries.empty()) {
        return make_error(ErrorCode::InvalidArgument, "the IVF file has no frames");
    }
    return entries;
}

void ensure_stream_index(const VideoFile& video) {
    if (!video.stream_index || !video.is_streamed() ||
        (video.container != VideoFile::Container::Matroska &&
         video.container != VideoFile::Container::Ivf)) {
        return;
    }
    const std::lock_guard<std::mutex> lock(video.stream_index->mutex);
    if (video.stream_index->loaded) {
        return;
    }
    auto scanned = video.container == VideoFile::Container::Ivf
                       ? scan_ivf_video_index(video)
                       : detail::scan_matroska_video_index(video);
    if (scanned) {
        video.stream_index->frames = std::move(scanned).value();
    }
    video.stream_index->loaded = true;
}

}

std::size_t VideoFile::total_frames() const {
    if (!frames.empty()) {
        return frames.size();
    }
    if (container == Container::Ivf) {
        return frame_count;
    }
    if (stream_index && is_streamed()) {
        ensure_stream_index(*this);
        const std::lock_guard<std::mutex> lock(stream_index->mutex);
        return stream_index->frames.size();
    }
    return 0;
}

bool VideoFile::is_key_frame_at(std::size_t index) const {
    if (!frames.empty()) {
        return index < frames.size() && frames[index].key;
    }
    if (stream_index && is_streamed()) {
        ensure_stream_index(*this);
        const std::lock_guard<std::mutex> lock(stream_index->mutex);
        return index < stream_index->frames.size() && stream_index->frames[index].key;
    }
    return index == 0;
}

double VideoFile::frame_time(std::size_t index) const {
    if (!frames.empty()) {
        if (rate == 0) {
            return 0.0;
        }
        const std::uint64_t start = frames.front().pts;
        const std::uint64_t pts = frames[std::min(index, frames.size() - 1)].pts;
        return static_cast<double>(pts - start) * scale / rate;
    }
    if (container == Container::Ivf) {
        if (rate == 0 || frame_count == 0) {
            return 0.0;
        }
        const std::size_t clamped = std::min(index, frame_count - 1);
        return static_cast<double>(clamped) * scale / rate;
    }
    if (stream_index && is_streamed() && rate > 0) {
        ensure_stream_index(*this);
        const std::lock_guard<std::mutex> lock(stream_index->mutex);
        if (stream_index->frames.empty()) {
            return 0.0;
        }
        const std::uint64_t start = stream_index->frames.front().pts;
        const std::uint64_t pts =
            stream_index->frames[std::min(index, stream_index->frames.size() - 1)].pts;
        return static_cast<double>(pts - start) * scale / rate;
    }
    return 0.0;
}

double VideoFile::length() const {
    if (duration > 0.0) {
        return duration;
    }
    if (!frames.empty()) {
        if (rate == 0) {
            return 0.0;
        }
        const std::uint64_t last = frames.back().pts;
        const std::uint64_t before = frames.size() > 1 ? frames[frames.size() - 2].pts : last - 1;
        const std::uint64_t end = last + std::max<std::uint64_t>(last - before, 1);
        return static_cast<double>(end - frames.front().pts) * scale / rate;
    }
    if (container == Container::Ivf) {
        if (rate == 0 || frame_count == 0) {
            return 0.0;
        }
        return static_cast<double>(frame_count) * scale / rate;
    }
    if (stream_index && is_streamed() && rate > 0) {
        ensure_stream_index(*this);
        const std::lock_guard<std::mutex> lock(stream_index->mutex);
        if (stream_index->frames.empty()) {
            return 0.0;
        }
        const auto& entries = stream_index->frames;
        const std::uint64_t last = entries.back().pts;
        const std::uint64_t before =
            entries.size() > 1 ? entries[entries.size() - 2].pts : last - 1;
        const std::uint64_t end = last + std::max<std::uint64_t>(last - before, 1);
        return static_cast<double>(end - entries.front().pts) * scale / rate;
    }
    return 0.0;
}

std::size_t VideoFile::frame_at(double seconds) const {
    if (!frames.empty()) {
        std::size_t found = 0;
        for (std::size_t i = 1; i < frames.size(); ++i) {
            if (frame_time(i) > seconds) {
                break;
            }
            found = i;
        }
        return found;
    }
    if (container == Container::Ivf) {
        if (rate == 0 || scale == 0 || frame_count == 0 || seconds <= 0.0) {
            return 0;
        }
        const auto idx = static_cast<std::size_t>(
            std::floor(seconds * static_cast<double>(rate) / static_cast<double>(scale)));
        return std::min(idx, frame_count - 1);
    }
    if (stream_index && is_streamed() && rate > 0) {
        ensure_stream_index(*this);
        const std::lock_guard<std::mutex> lock(stream_index->mutex);
        const auto& entries = stream_index->frames;
        if (entries.empty()) {
            return 0;
        }
        const std::uint64_t start = entries.front().pts;
        std::size_t found = 0;
        for (std::size_t i = 1; i < entries.size(); ++i) {
            const double t = static_cast<double>(entries[i].pts - start) * scale / rate;
            if (t > seconds) {
                break;
            }
            found = i;
        }
        return found;
    }
    return 0;
}

}
