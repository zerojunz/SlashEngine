#include "demux_internal.hpp"
#include "opus.hpp"

#include "slash/core/bits.hpp"
#include "slash/video/video.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <limits>
#include <mutex>
#include <optional>
#include <ranges>
#include <string>
#include <vector>

namespace slash::video {

namespace {
class BufferedSource;
}

struct VideoFile::StreamIndex {
    std::mutex mutex;
    std::condition_variable scan_cv;
    bool scan_active = false;
    std::uint32_t rate = 0;
    std::uint32_t scale = 0;
    bool complete = false;
    bool has_first_video = false;
    std::int64_t first_video_pts_ticks = 0;
    std::uint64_t first_video_pts_raw = 0;
    std::size_t scanned_frames = 0;
    std::uint64_t scanned_next_offset = 0;
    bool has_last_pts = false;
    std::int64_t last_pts_ticks = 0;
    std::uint64_t last_pts_raw = 0;
    std::optional<Error> error;

    std::vector<detail::StreamFrameEntry> frames;
    std::vector<detail::StreamKeyframeEntry> keyframes;
    std::vector<detail::StreamClusterAnchor> clusters;
    std::vector<detail::StreamClusterAnchor> video_clusters;
    std::vector<detail::StreamTimedCluster> timed_clusters;
    std::vector<detail::StreamTimedCluster> timed_video_clusters;
    std::vector<std::uint64_t> ivf_record_offsets;
    std::vector<detail::StreamAudioIndex> audio;

    std::unique_ptr<DemuxStream> scan_demux;
    std::unique_ptr<BufferedSource> scan_ivf_src;
    std::uint64_t scan_ivf_offset = 0;

    std::atomic<bool> cached_complete{false};
    std::atomic<std::size_t> cached_frame_count{0};
    std::atomic<double> cached_length{0.0};
    std::atomic<std::size_t> cached_scanner_bytes{0};
    std::atomic<std::size_t> cached_bytes{0};

    ~StreamIndex();

    void update_cached_locked() noexcept {
        double length_val = 0.0;
        if (complete && !frames.empty() && rate > 0) {
            const std::uint64_t last = frames.back().pts;
            const std::uint64_t before =
                frames.size() > 1 ? frames[frames.size() - 2].pts : last - 1;
            const std::uint64_t end = last + std::max<std::uint64_t>(last - before, 1);
            length_val = static_cast<double>(end - frames.front().pts) *
                         static_cast<double>(scale) / static_cast<double>(rate);
        }
        cached_length.store(length_val, std::memory_order_release);
        cached_frame_count.store(frames.size(), std::memory_order_release);
        cached_complete.store(complete, std::memory_order_release);
        std::size_t bytes = (frames.capacity() * sizeof(detail::StreamFrameEntry)) +
                            (keyframes.capacity() * sizeof(detail::StreamKeyframeEntry)) +
                            (clusters.capacity() * sizeof(detail::StreamClusterAnchor)) +
                            (video_clusters.capacity() * sizeof(detail::StreamClusterAnchor)) +
                            (timed_clusters.capacity() * sizeof(detail::StreamTimedCluster)) +
                            (timed_video_clusters.capacity() * sizeof(detail::StreamTimedCluster)) +
                            (ivf_record_offsets.capacity() * sizeof(std::uint64_t)) +
                            (audio.capacity() * sizeof(detail::StreamAudioIndex)) +
                            cached_scanner_bytes.load(std::memory_order_relaxed);
        for (const auto& entry : audio) {
            bytes += entry.anchors.capacity() * sizeof(detail::StreamAudioAnchor);
        }
        cached_bytes.store(bytes, std::memory_order_relaxed);
    }
};

namespace detail {
struct DemuxInternals {
    static std::unique_ptr<DemuxStream::Impl> make_impl(std::unique_ptr<platform::ReadStream> s);
    static std::unique_ptr<DemuxStream> wrap(std::unique_ptr<DemuxStream::Impl> impl);
    static DemuxStream::Impl& impl(DemuxStream& d) noexcept { return *d.impl_; }
    static const DemuxStream::Impl& impl(const DemuxStream& d) noexcept { return *d.impl_; }
    static std::size_t index_bytes(const DemuxStream& d) noexcept { return d.index_bytes(); }
};
}

namespace {

constexpr std::size_t kIvfHeaderSize = 32;
constexpr std::size_t kIvfFrameHeaderSize = 12;
constexpr std::size_t kReadBufferSize = 8192;
constexpr std::size_t kHeaderOnlyBufferSize = 64;
constexpr std::uint64_t kOpusAnchorStrideSamples = 1920;
constexpr std::uint64_t kPcmAnchorStrideFrames = 1024;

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

Error io_failure(std::uint64_t at) {
    return make_error(ErrorCode::PlatformFailure,
                      "could not read the file at byte " + std::to_string(at));
}

std::size_t video_file_retained_bytes(const VideoFile& file) noexcept {
    std::size_t bytes = file.config.capacity() +
                        (file.cues.capacity() * sizeof(VideoFile::CuePoint)) +
                        (file.audio.capacity() * sizeof(AudioTrack));
    for (const AudioTrack& track : file.audio) {
        bytes += track.codec_id.capacity() + track.name.capacity() + track.language.capacity() +
                 track.codec_private.capacity() +
                 (track.packets.capacity() * sizeof(AudioTrack::Packet));
    }
    return bytes;
}

class BufferedSource {
public:
    struct CancelGuard {
        BufferedSource& src;
        const DecodeCancel* prev = nullptr;
        CancelGuard(BufferedSource& s, const DecodeCancel& c) noexcept : src(s), prev(s.cancel_) {
            if (c.generation != nullptr) {
                src.cancel_ = &c;
            }
        }
        CancelGuard(const CancelGuard&) = delete;
        CancelGuard& operator=(const CancelGuard&) = delete;
        ~CancelGuard() noexcept { src.cancel_ = prev; }
    };

    explicit BufferedSource(std::unique_ptr<platform::ReadStream> stream,
                            std::size_t refill_limit = kReadBufferSize)
        : stream_(std::move(stream)),
          total_size_(stream_ && stream_->size() >= 0 ? static_cast<std::uint64_t>(stream_->size())
                                                      : 0),
          refill_limit_(std::clamp<std::size_t>(refill_limit, 1, kReadBufferSize)),
          buffer_(stream_ ? std::make_unique<std::uint8_t[]>(kReadBufferSize) : nullptr),
          buffer_capacity_(stream_ ? kReadBufferSize : 0) {}

    explicit BufferedSource(std::span<const std::uint8_t> memory)
        : memory_(memory), is_memory_(true), total_size_(memory.size()) {}

    [[nodiscard]] std::uint64_t size() const noexcept { return total_size_; }
    [[nodiscard]] std::uint64_t tell() const noexcept { return pos_; }
    [[nodiscard]] bool is_memory() const noexcept { return is_memory_; }
    [[nodiscard]] bool has_io_error() const noexcept { return io_error_; }
    [[nodiscard]] bool is_cancelled() const noexcept {
        return cancel_ != nullptr && cancel_->cancelled();
    }
    [[nodiscard]] std::size_t buffer_bytes() const noexcept { return buffer_capacity_; }

    void set_refill_limit(std::size_t limit) noexcept {
        refill_limit_ = std::clamp<std::size_t>(limit, 1, kReadBufferSize);
    }

    [[nodiscard]] std::size_t refill_limit() const noexcept { return refill_limit_; }

    [[nodiscard]] Error read_error(std::uint64_t at) const {
        if (is_cancelled()) {
            return make_error(ErrorCode::Conflict, "decode cancelled");
        }
        return io_error_ ? io_failure(at) : truncated(at);
    }

    void clear_io_error() noexcept { io_error_ = false; }

    bool seek(std::uint64_t target) noexcept {
        if (is_cancelled()) {
            return false;
        }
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
            io_error_ = true;
            return false;
        }
        if (!stream_->seek(static_cast<std::int64_t>(target),
                           platform::ReadStream::SeekOrigin::Start)) {
            io_error_ = true;
            return false;
        }
        buf_start_ = target;
        buf_end_ = target;
        pos_ = target;
        return true;
    }

    bool read_byte(std::uint8_t& out) noexcept {
        if (is_cancelled()) {
            return false;
        }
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
        if (is_cancelled()) {
            return false;
        }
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
            std::memcpy(out.data(), buffer_.get() + static_cast<std::size_t>(pos_ - buf_start_),
                        take);
            pos_ += take;
            done += take;
        }
        while (done < out.size()) {
            if (is_cancelled()) {
                return false;
            }
            const std::size_t rem = out.size() - done;
            if (rem >= refill_limit_) {
                if (!seek_raw(pos_)) {
                    return false;
                }
                const std::size_t got = stream_->read(
                    std::span<std::byte>(reinterpret_cast<std::byte*>(out.data() + done), rem));
                if (got == 0) {
                    if (stream_ != nullptr && !stream_->ok()) {
                        io_error_ = true;
                    }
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
                            buffer_.get() + static_cast<std::size_t>(pos_ - buf_start_), take);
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
        if (is_cancelled()) {
            return false;
        }
        if (stream_ == nullptr ||
            target > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            io_error_ = true;
            return false;
        }
        const std::int64_t cur = stream_->tell();
        if (cur >= 0 && static_cast<std::uint64_t>(cur) == target) {
            return true;
        }
        if (!stream_->seek(static_cast<std::int64_t>(target),
                           platform::ReadStream::SeekOrigin::Start)) {
            io_error_ = true;
            return false;
        }
        return true;
    }

    bool refill() noexcept {
        if (is_cancelled() || buffer_ == nullptr) {
            return false;
        }
        if (!seek_raw(pos_)) {
            return false;
        }
        const std::size_t want = std::min<std::size_t>(
            refill_limit_, static_cast<std::size_t>(std::min<std::uint64_t>(
                               total_size_ - pos_, static_cast<std::uint64_t>(buffer_capacity_))));
        if (want == 0) {
            return false;
        }
        const std::size_t got =
            stream_->read(std::span<std::byte>(reinterpret_cast<std::byte*>(buffer_.get()), want));
        if (got == 0) {
            if (stream_ != nullptr && !stream_->ok()) {
                io_error_ = true;
            }
            return false;
        }
        buf_start_ = pos_;
        buf_end_ = pos_ + got;
        return true;
    }

    std::unique_ptr<platform::ReadStream> stream_;
    std::span<const std::uint8_t> memory_;
    const DecodeCancel* cancel_ = nullptr;
    bool is_memory_ = false;
    bool io_error_ = false;
    std::uint64_t total_size_ = 0;
    std::uint64_t pos_ = 0;
    std::uint64_t buf_start_ = 0;
    std::uint64_t buf_end_ = 0;
    std::size_t refill_limit_ = kReadBufferSize;
    std::unique_ptr<std::uint8_t[]> buffer_;
    std::size_t buffer_capacity_ = 0;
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
    if (src.is_cancelled()) {
        return make_error(ErrorCode::Conflict, "decode cancelled");
    }
    const std::uint64_t at = src.tell();
    if (at >= end || end > src.size()) {
        return truncated(at);
    }
    std::uint8_t first = 0;
    if (!src.read_byte(first)) {
        return src.read_error(at);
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
            return src.read_error(at);
        }
        out.id = (out.id << 8U) | byte;
    }
    std::uint64_t size = 0;
    bool unknown = false;
    std::size_t size_len = 0;
    if (!read_vint(src, end, size, unknown, size_len)) {
        return src.read_error(at);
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
        return src.read_error(elem.start);
    }
    const std::uint64_t count = std::min<std::uint64_t>(elem.end - elem.start, 8);
    std::uint64_t value = 0;
    for (std::uint64_t i = 0; i < count; ++i) {
        std::uint8_t byte = 0;
        if (!src.read_byte(byte)) {
            return src.read_error(elem.start + i);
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
        return src.read_error(elem.start);
    }
    const auto len = static_cast<std::size_t>(elem.end - elem.start);
    std::string out(len, '\0');
    if (len > 0 && !src.read_bytes(
                       std::span<std::uint8_t>(reinterpret_cast<std::uint8_t*>(out.data()), len))) {
        return src.read_error(elem.start);
    }
    out.erase(std::find(out.begin(), out.end(), '\0'), out.end());
    return out;
}

template <typename Visit>
Result<void> visit_children(BufferedSource& src, const StreamElement& parent, Visit&& visit) {
    std::uint64_t at = parent.start;
    while (at < parent.end) {
        if (src.is_cancelled()) {
            return make_error(ErrorCode::Conflict, "decode cancelled");
        }
        if (!src.seek(at)) {
            return src.read_error(at);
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
                return src.read_error(child.start);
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

bool is_fatal_metadata_error(const Error& err, const BufferedSource& src) noexcept {
    return src.is_cancelled() || src.has_io_error() || err.code == ErrorCode::Conflict ||
           err.code == ErrorCode::PlatformFailure;
}

Result<void> parse_seek_head(BufferedSource& src, const StreamElement& elem,
                             std::uint64_t segment_data_offset, SeekTargets& targets) {
    auto res = visit_children(src, elem, [&](const StreamElement& child) -> Result<void> {
        if (child.id != detail::kSeek) {
            return {};
        }
        std::uint32_t seek_id = 0;
        std::optional<std::uint64_t> seek_pos;
        auto inner = visit_children(src, child, [&](const StreamElement& field) -> Result<void> {
            if (field.id == detail::kSeekId) {
                auto v = read_unsigned(src, field);
                if (!v) {
                    if (is_fatal_metadata_error(v.error(), src)) {
                        return v.error();
                    }
                    return {};
                }
                seek_id = static_cast<std::uint32_t>(v.value());
            } else if (field.id == detail::kSeekPosition) {
                auto v = read_unsigned(src, field);
                if (!v) {
                    if (is_fatal_metadata_error(v.error(), src)) {
                        return v.error();
                    }
                    return {};
                }
                seek_pos = v.value();
            }
            return {};
        });
        if (!inner && is_fatal_metadata_error(inner.error(), src)) {
            return inner.error();
        }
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
    });
    if (!res && is_fatal_metadata_error(res.error(), src)) {
        return res.error();
    }
    return {};
}

Result<void> parse_cues(BufferedSource& src, const StreamElement& elem,
                        std::uint64_t segment_data_offset,
                        std::optional<std::uint64_t> video_track_num,
                        std::vector<VideoFile::CuePoint>& cues) {
    auto res = visit_children(src, elem, [&](const StreamElement& point) -> Result<void> {
        if (point.id != detail::kCuePoint) {
            return {};
        }
        std::optional<std::uint64_t> cue_time;
        std::optional<std::uint64_t> fallback_pos;
        std::optional<std::uint64_t> video_pos;
        auto inner = visit_children(src, point, [&](const StreamElement& field) -> Result<void> {
            if (field.id == detail::kCueTime) {
                auto v = read_unsigned(src, field);
                if (!v) {
                    if (is_fatal_metadata_error(v.error(), src)) {
                        return v.error();
                    }
                    return {};
                }
                cue_time = v.value();
            } else if (field.id == detail::kCueTrackPositions) {
                std::uint64_t track = 0;
                std::optional<std::uint64_t> pos;
                auto tp_res =
                    visit_children(src, field, [&](const StreamElement& tp) -> Result<void> {
                        if (tp.id == detail::kCueTrack) {
                            auto v = read_unsigned(src, tp);
                            if (!v) {
                                if (is_fatal_metadata_error(v.error(), src)) {
                                    return v.error();
                                }
                                return {};
                            }
                            track = v.value();
                        } else if (tp.id == detail::kCueClusterPosition) {
                            auto v = read_unsigned(src, tp);
                            if (!v) {
                                if (is_fatal_metadata_error(v.error(), src)) {
                                    return v.error();
                                }
                                return {};
                            }
                            pos = v.value();
                        }
                        return {};
                    });
                if (!tp_res && is_fatal_metadata_error(tp_res.error(), src)) {
                    return tp_res.error();
                }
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
        });
        if (!inner && is_fatal_metadata_error(inner.error(), src)) {
            return inner.error();
        }
        const auto chosen = video_pos ? video_pos : fallback_pos;
        if (cue_time && chosen && *chosen <= src.size() - segment_data_offset) {
            cues.push_back(VideoFile::CuePoint{.pts = *cue_time,
                                               .cluster_offset = segment_data_offset + *chosen});
        }
        return {};
    });
    if (!res && is_fatal_metadata_error(res.error(), src)) {
        return res.error();
    }
    std::ranges::sort(cues, {}, &VideoFile::CuePoint::pts);
    return {};
}

struct SubPacket {
    bool is_video = false;
    std::size_t track_index = 0;
    std::uint64_t offset = 0;
    std::size_t size = 0;
    std::int64_t pts_ticks = 0;
    std::int64_t discard_padding = 0;
    std::int64_t block_discard_padding = 0;
    std::uint64_t block_offset = 0;
    std::uint64_t block_end = 0;
    std::uint64_t next_elem_offset = 0;
    std::size_t lace_index = 0;
    bool simple_key = false;
};

Result<void>
parse_block_headers(BufferedSource& src, std::uint64_t start, std::uint64_t end,
                    std::uint64_t next_elem_offset, std::int64_t cluster_ticks,
                    std::optional<std::uint64_t> video_track_num,
                    const std::vector<std::pair<std::uint64_t, std::size_t>>& audio_map,
                    std::vector<SubPacket>& out) {
    if (!src.seek(start)) {
        return src.read_error(start);
    }
    std::uint64_t number = 0;
    bool unknown_num = false;
    std::size_t num_len = 0;
    if (!read_vint(src, end, number, unknown_num, num_len) || end - src.tell() < 3) {
        if (src.is_cancelled() || src.has_io_error()) {
            return src.read_error(start);
        }
        return make_error(ErrorCode::InvalidArgument,
                          "the block at byte " + std::to_string(start) + " is cut short");
    }
    std::array<std::uint8_t, 3> hdr{};
    if (!src.read_bytes(hdr)) {
        if (src.is_cancelled() || src.has_io_error()) {
            return src.read_error(start);
        }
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
            if (src.is_cancelled() || src.has_io_error()) {
                return src.read_error(start);
            }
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
                        if (src.is_cancelled() || src.has_io_error()) {
                            return src.read_error(start);
                        }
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
                    if (src.is_cancelled() || src.has_io_error()) {
                        return src.read_error(start);
                    }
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
        for (std::size_t lace = 0; lace < sizes.size(); ++lace) {
            out.push_back(SubPacket{.is_video = true,
                                    .track_index = 0,
                                    .offset = at,
                                    .size = sizes[lace],
                                    .pts_ticks = ticks,
                                    .discard_padding = 0,
                                    .block_offset = start,
                                    .block_end = end,
                                    .next_elem_offset = next_elem_offset,
                                    .lace_index = lace,
                                    .simple_key = simple_key});
            at += sizes[lace];
        }
        return {};
    }
    const auto found =
        std::ranges::find(audio_map, number, &std::pair<std::uint64_t, std::size_t>::first);
    if (found != audio_map.end()) {
        for (std::size_t lace = 0; lace < sizes.size(); ++lace) {
            out.push_back(SubPacket{.is_video = false,
                                    .track_index = found->second,
                                    .offset = at,
                                    .size = sizes[lace],
                                    .pts_ticks = ticks,
                                    .discard_padding = 0,
                                    .block_offset = start,
                                    .block_end = end,
                                    .next_elem_offset = next_elem_offset,
                                    .lace_index = lace,
                                    .simple_key = false});
            at += sizes[lace];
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

Result<bool> probe_is_key_frame(BufferedSource& src, std::uint64_t offset, std::size_t size) {
    constexpr int kObuSequenceHeader = 1;
    constexpr int kObuFrameHeader = 3;
    constexpr int kObuFrame = 6;
    constexpr int kKeyFrame = 0;

    if (size == 0) {
        return false;
    }
    if (offset > src.size() || size > src.size() - offset) {
        return truncated(offset);
    }
    const std::uint64_t saved = src.tell();
    const std::uint64_t packet_end = offset + size;
    bool reduced_still_picture_header = false;
    std::uint64_t at = offset;
    bool result = false;
    while (at < packet_end) {
        if (!src.seek(at)) {
            return src.read_error(at);
        }
        std::uint8_t header = 0;
        if (!src.read_byte(header)) {
            return src.read_error(at);
        }
        ++at;
        const auto type = static_cast<int>((header >> 3U) & 0xFU);
        const bool extension = (header & 0x4U) != 0;
        const bool has_size = (header & 0x2U) != 0;
        if (extension) {
            if (at >= packet_end) {
                break;
            }
            std::uint8_t ext = 0;
            if (!src.read_byte(ext)) {
                return src.read_error(at);
            }
            ++at;
        }
        std::uint64_t obu_size = packet_end - at;
        if (has_size) {
            std::uint64_t value = 0;
            bool ok = false;
            for (int i = 0; i < 8; ++i) {
                if (at >= packet_end) {
                    break;
                }
                std::uint8_t byte = 0;
                if (!src.read_byte(byte)) {
                    return src.read_error(at);
                }
                ++at;
                value |= static_cast<std::uint64_t>(byte & 0x7FU)
                         << (7U * static_cast<unsigned>(i));
                if ((byte & 0x80U) == 0) {
                    ok = true;
                    break;
                }
            }
            if (!ok) {
                result = false;
                break;
            }
            obu_size = value;
        }
        if (obu_size > packet_end - at) {
            result = false;
            break;
        }
        if (type == kObuSequenceHeader && obu_size > 0) {
            std::uint8_t first = 0;
            if (!src.read_byte(first)) {
                return src.read_error(at);
            }
            reduced_still_picture_header = (first & 0x08U) != 0;
        } else if ((type == kObuFrameHeader || type == kObuFrame) && obu_size > 0) {
            if (reduced_still_picture_header) {
                result = true;
                break;
            }
            std::uint8_t first = 0;
            if (!src.read_byte(first)) {
                return src.read_error(at);
            }
            const bool show_existing = (first & 0x80U) != 0;
            result = !show_existing && ((first >> 5U) & 0x3U) == kKeyFrame;
            break;
        }
        at += obu_size;
    }
    if (!src.seek(saved)) {
        return src.read_error(saved);
    }
    return result;
}

Result<int> probe_opus_packet_samples(BufferedSource& src, std::uint64_t offset, std::size_t size) {
    if (size == 0) {
        return 0;
    }
    if (offset > src.size() || size > src.size() - offset) {
        return truncated(offset);
    }
    const std::uint64_t saved = src.tell();
    const std::size_t take = std::min<std::size_t>(size, 2);
    std::array<std::uint8_t, 2> head{};
    if (!src.seek(offset) || !src.read_bytes(std::span<std::uint8_t>(head.data(), take))) {
        return src.read_error(offset);
    }
    if (!src.seek(saved)) {
        return src.read_error(saved);
    }
    return detail::opus_header_samples(std::span<const std::uint8_t>(head.data(), take));
}

void upsert_cluster_anchor(std::vector<detail::StreamClusterAnchor>& anchors, std::uint64_t offset,
                           std::optional<std::int64_t> ticks,
                           std::optional<std::size_t> first_video_frame) {
    const auto it =
        std::ranges::lower_bound(anchors, offset, {}, &detail::StreamClusterAnchor::offset);
    if (it != anchors.end() && it->offset == offset) {
        if (ticks.has_value()) {
            it->has_ticks = true;
            it->ticks = *ticks;
        }
        if (first_video_frame.has_value() && !it->has_first_video) {
            it->has_first_video = true;
            it->first_video_frame = *first_video_frame;
        }
        return;
    }
    detail::StreamClusterAnchor entry;
    entry.offset = offset;
    if (ticks.has_value()) {
        entry.has_ticks = true;
        entry.ticks = *ticks;
    }
    if (first_video_frame.has_value()) {
        entry.has_first_video = true;
        entry.first_video_frame = *first_video_frame;
    }
    anchors.insert(it, entry);
}

void upsert_video_cluster_anchor(std::vector<detail::StreamClusterAnchor>& anchors,
                                 const detail::StreamClusterAnchor& entry) {
    if (!entry.has_first_video) {
        return;
    }
    const auto it = std::ranges::lower_bound(anchors, entry.first_video_frame, {},
                                             &detail::StreamClusterAnchor::first_video_frame);
    for (auto scan = it;
         scan != anchors.end() && scan->first_video_frame == entry.first_video_frame; ++scan) {
        if (scan->offset == entry.offset) {
            *scan = entry;
            return;
        }
    }
    anchors.insert(it, entry);
}

void upsert_timed_cluster_anchor(std::vector<detail::StreamTimedCluster>& timed, std::int64_t ticks,
                                 std::uint64_t offset) {
    const auto cmp = [](const detail::StreamTimedCluster& a,
                        const detail::StreamTimedCluster& b) noexcept {
        return a.ticks < b.ticks || (a.ticks == b.ticks && a.offset < b.offset);
    };
    const detail::StreamTimedCluster entry{.ticks = ticks, .offset = offset};
    const auto it = std::lower_bound(timed.begin(), timed.end(), entry, cmp);
    if (it != timed.end() && it->ticks == ticks && it->offset == offset) {
        return;
    }
    timed.insert(it, entry);
}

void upsert_keyframe(std::vector<detail::StreamKeyframeEntry>& keys,
                     const detail::StreamKeyframeEntry& entry) {
    const auto it = std::ranges::lower_bound(keys, entry.frame_index, {},
                                             &detail::StreamKeyframeEntry::frame_index);
    if (it != keys.end() && it->frame_index == entry.frame_index) {
        *it = entry;
        return;
    }
    keys.insert(it, entry);
}

}

struct DemuxStream::Impl {
    BufferedSource src;
    std::shared_ptr<const VideoFile> owner_video;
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
    bool cluster_recorded_first_video = false;
    std::uint64_t next_segment_offset = 0;
    std::size_t video_frame_cursor = 0;
    bool video_frame_cursor_valid = true;
    std::optional<std::int64_t> last_video_pts_ticks;
    std::optional<std::uint64_t> last_ivf_pts;
    std::vector<SubPacket> pending;
    std::size_t pending_cursor = 0;
    std::vector<detail::StreamClusterAnchor> clusters;

    std::uint64_t ivf_data_start = 0;
    std::uint64_t ivf_next_offset = 0;
    std::size_t ivf_next_index = 0;
    std::vector<std::uint64_t> ivf_record_offsets;
    std::vector<detail::StreamFrameEntry> ivf_frames;

    explicit Impl(std::unique_ptr<platform::ReadStream> stream) : src(std::move(stream)) {}
    explicit Impl(std::span<const std::uint8_t> memory) : src(memory) {}

    [[nodiscard]] detail::StreamPacketCursor
    cursor_for_sub(const SubPacket& sub, std::size_t vf_index, bool vf_valid) const noexcept {
        return detail::StreamPacketCursor{
            .cluster_offset = cluster_offset,
            .cluster_end = cluster_end,
            .cluster_unknown_size = cluster_unknown_size,
            .cluster_ticks = cluster_ticks,
            .block_offset = sub.block_offset,
            .block_end = sub.block_end,
            .next_elem_offset = sub.next_elem_offset,
            .lace_index = sub.lace_index,
            .discard_padding = sub.discard_padding,
            .block_discard_padding = sub.block_discard_padding,
            .video_frame_index = vf_index,
            .video_frame_index_valid = vf_valid,
        };
    }

    void record_cluster_local_and_shared(std::uint64_t offset, std::optional<std::int64_t> ticks,
                                         std::optional<std::size_t> first_vf) {
        upsert_cluster_anchor(clusters, offset, ticks, first_vf);
        if (file.stream_index) {
            if (auto lock =
                    std::unique_lock<std::mutex>(file.stream_index->mutex, std::try_to_lock);
                lock.owns_lock()) {
                upsert_cluster_anchor(file.stream_index->clusters, offset, ticks, first_vf);
                if (ticks.has_value()) {
                    upsert_timed_cluster_anchor(file.stream_index->timed_clusters, *ticks, offset);
                }
                if (first_vf.has_value()) {
                    detail::StreamClusterAnchor entry;
                    entry.offset = offset;
                    if (ticks.has_value()) {
                        entry.has_ticks = true;
                        entry.ticks = *ticks;
                        upsert_timed_cluster_anchor(file.stream_index->timed_video_clusters, *ticks,
                                                    offset);
                    }
                    entry.has_first_video = true;
                    entry.first_video_frame = *first_vf;
                    upsert_video_cluster_anchor(file.stream_index->video_clusters, entry);
                }
                file.stream_index->update_cached_locked();
            }
        }
    }

    void publish_keyframe_if_unlocked(std::size_t vf_index, std::uint64_t pts,
                                      std::int64_t pts_ticks,
                                      const detail::StreamPacketCursor& cur) const {
        if (!file.stream_index) {
            return;
        }
        if (auto lock = std::unique_lock<std::mutex>(file.stream_index->mutex, std::try_to_lock);
            lock.owns_lock()) {
            upsert_keyframe(file.stream_index->keyframes, detail::StreamKeyframeEntry{
                                                              .frame_index = vf_index,
                                                              .pts = pts,
                                                              .pts_ticks = pts_ticks,
                                                              .cursor = cur,
                                                          });
            file.stream_index->update_cached_locked();
        }
    }

    Result<void> open_ivf(DecodeCancel cancel = {}) {
        BufferedSource::CancelGuard const cancel_guard(src, cancel);
        if (src.is_cancelled()) {
            return make_error(ErrorCode::Conflict, "decode cancelled");
        }
        if (src.size() < kIvfHeaderSize) {
            return make_error(ErrorCode::InvalidArgument,
                              "not an IVF file: it doesn't start with DKIF");
        }
        std::array<std::uint8_t, kIvfHeaderSize> hdr{};
        if (!src.seek(0) || !src.read_bytes(hdr)) {
            if (src.is_cancelled() || src.has_io_error()) {
                return src.read_error(0);
            }
            return make_error(ErrorCode::InvalidArgument,
                              "not an IVF file: it doesn't start with DKIF");
        }
        if (std::memcmp(hdr.data(), "DKIF", 4) != 0) {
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
        file.frame_count = 0;
        if (file.rate == 0 || file.scale == 0) {
            return make_error(ErrorCode::InvalidArgument, "the IVF file's time base is 0");
        }
        ivf_data_start = std::max<std::uint64_t>(header_size, kIvfHeaderSize);
        ivf_next_offset = ivf_data_start;
        ivf_next_index = 0;
        last_ivf_pts.reset();
        eof = ivf_next_offset + kIvfFrameHeaderSize > src.size();
        if (eof) {
            return make_error(ErrorCode::InvalidArgument, "the IVF file has no frames");
        }
        auto first = ensure_ivf_local_through(0, cancel);
        if (!first) {
            return first.error();
        }
        if (!first.value() || ivf_frames.empty()) {
            return make_error(ErrorCode::InvalidArgument, "the IVF file has no frames");
        }
        if (!ivf_frames.front().key) {
            return make_error(
                ErrorCode::InvalidArgument,
                "the IVF file's first frame isn't a key frame, so it can't be decoded");
        }
        file.first_pts_ticks = static_cast<std::int64_t>(ivf_frames.front().pts);
        file.has_first_pts = true;
        return {};
    }

    Result<void> open_matroska(DecodeCancel cancel = {}) {
        BufferedSource::CancelGuard const cancel_guard(src, cancel);
        if (src.is_cancelled()) {
            return make_error(ErrorCode::Conflict, "decode cancelled");
        }
        const std::size_t prev_refill = src.refill_limit();
        src.set_refill_limit(kHeaderOnlyBufferSize);
        struct RefillGuard {
            BufferedSource& s;
            std::size_t old_limit;
            ~RefillGuard() noexcept { s.set_refill_limit(old_limit); }
        } const refill_guard{src, prev_refill};

        if (!src.seek(0)) {
            return src.read_error(0);
        }
        auto header = read_element(src, src.size());
        if (!header || header.value().id != detail::kEbml) {
            if (!header && (src.is_cancelled() || src.has_io_error() ||
                            header.error().code == ErrorCode::Conflict)) {
                return header.error();
            }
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
            if (src.is_cancelled()) {
                return make_error(ErrorCode::Conflict, "decode cancelled");
            }
            if (!src.seek(at)) {
                if (src.is_cancelled() || src.has_io_error()) {
                    return src.read_error(at);
                }
                return make_error(ErrorCode::InvalidArgument, "the file has no segment");
            }
            auto next = read_element(src, src.size());
            if (!next) {
                if (at < src.size() || src.is_cancelled() || src.has_io_error()) {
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
            if (src.is_cancelled()) {
                return make_error(ErrorCode::Conflict, "decode cancelled");
            }
            if (!src.seek(at)) {
                if (src.is_cancelled() || src.has_io_error()) {
                    return src.read_error(at);
                }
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
                if (auto sh = parse_seek_head(src, elem, segment.start, targets); !sh) {
                    return sh.error();
                }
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
                if (auto cr = parse_cues(src, elem, segment.start, video_track_num, file.cues);
                    !cr) {
                    return cr.error();
                }
            }
            at = elem.end;
        }

        if (!have_info && targets.info) {
            if (!src.seek(*targets.info)) {
                if (src.is_cancelled() || src.has_io_error()) {
                    return src.read_error(*targets.info);
                }
            } else {
                auto info_elem = read_element(src, segment.end);
                if (!info_elem && is_fatal_metadata_error(info_elem.error(), src)) {
                    return info_elem.error();
                }
                if (info_elem && info_elem.value().id == detail::kInfo &&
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
        }

        if (!have_tracks && targets.tracks) {
            if (!src.seek(*targets.tracks)) {
                if (src.is_cancelled() || src.has_io_error()) {
                    return src.read_error(*targets.tracks);
                }
            } else {
                auto tracks_elem = read_element(src, segment.end);
                if (!tracks_elem && is_fatal_metadata_error(tracks_elem.error(), src)) {
                    return tracks_elem.error();
                }
                if (tracks_elem && tracks_elem.value().id == detail::kTracks &&
                    !tracks_elem.value().unknown_size) {
                    read = parse_tracks_element(src, tracks_elem.value(), file, video_track_num,
                                                audio_map);
                    if (!read) {
                        return read.error();
                    }
                }
            }
        }

        if (file.cues.empty() && targets.cues) {
            if (!src.seek(*targets.cues)) {
                if (src.is_cancelled() || src.has_io_error()) {
                    return src.read_error(*targets.cues);
                }
            } else {
                auto cues_elem = read_element(src, segment.end);
                if (!cues_elem && is_fatal_metadata_error(cues_elem.error(), src)) {
                    return cues_elem.error();
                }
                if (cues_elem && cues_elem.value().id == detail::kCues &&
                    !cues_elem.value().unknown_size) {
                    if (auto cr = parse_cues(src, cues_elem.value(), segment.start, video_track_num,
                                             file.cues);
                        !cr) {
                        return cr.error();
                    }
                }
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

        std::uint64_t scan_at = file.first_cluster_offset;
        std::vector<SubPacket> local;
        bool first_key = false;
        while (!file.has_first_pts && scan_at < segment.end) {
            if (src.is_cancelled()) {
                return make_error(ErrorCode::Conflict, "decode cancelled");
            }
            if (!src.seek(scan_at)) {
                return src.read_error(scan_at);
            }
            auto cluster_elem = read_element(src, segment.end);
            if (!cluster_elem) {
                return cluster_elem.error();
            }
            if (cluster_elem.value().id != detail::kCluster) {
                if (cluster_elem.value().unknown_size) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "an element at byte " + std::to_string(scan_at) +
                                          " has an unknown size where one is needed");
                }
                scan_at = cluster_elem.value().end;
                continue;
            }
            std::int64_t ticks = 0;
            std::uint64_t c_at = cluster_elem.value().start;
            std::uint64_t next_seg = cluster_elem.value().end;
            while (c_at < cluster_elem.value().end) {
                if (src.is_cancelled()) {
                    return make_error(ErrorCode::Conflict, "decode cancelled");
                }
                if (!src.seek(c_at)) {
                    return src.read_error(c_at);
                }
                auto child = read_element(src, cluster_elem.value().end);
                if (!child) {
                    return child.error();
                }
                if (cluster_elem.value().unknown_size &&
                    detail::is_segment_level_id(child.value().id)) {
                    next_seg = child.value().header_offset;
                    break;
                }
                if (child.value().unknown_size) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "an element in the cluster at byte " +
                                          std::to_string(child.value().header_offset) +
                                          " has an unknown size");
                }
                if (child.value().id == detail::kTimestamp) {
                    auto v = read_unsigned(src, child.value());
                    if (!v) {
                        return v.error();
                    }
                    ticks = static_cast<std::int64_t>(v.value());
                } else if (child.value().id == detail::kSimpleBlock) {
                    local.clear();
                    auto br = parse_block_headers(src, child.value().start, child.value().end,
                                                  child.value().end, ticks, video_track_num,
                                                  audio_map, local);
                    if (!br) {
                        return br.error();
                    }
                    for (const SubPacket& pkt : local) {
                        if (pkt.is_video) {
                            auto kp = probe_is_key_frame(src, pkt.offset, pkt.size);
                            if (!kp) {
                                return kp.error();
                            }
                            file.first_pts_ticks = pkt.pts_ticks;
                            file.has_first_pts = true;
                            first_key = kp.value();
                            upsert_cluster_anchor(clusters, cluster_elem.value().header_offset,
                                                  ticks, std::size_t{0});
                            break;
                        }
                    }
                    if (file.has_first_pts) {
                        break;
                    }
                } else if (child.value().id == detail::kBlockGroup) {
                    local.clear();
                    auto br = visit_children(
                        src, child.value(), [&](const StreamElement& field) -> Result<void> {
                            if (field.id == detail::kBlock && !file.has_first_pts) {
                                return parse_block_headers(src, field.start, field.end,
                                                           child.value().end, ticks,
                                                           video_track_num, audio_map, local);
                            }
                            return {};
                        });
                    if (!br) {
                        return br.error();
                    }
                    for (const SubPacket& pkt : local) {
                        if (pkt.is_video) {
                            auto kp = probe_is_key_frame(src, pkt.offset, pkt.size);
                            if (!kp) {
                                return kp.error();
                            }
                            file.first_pts_ticks = pkt.pts_ticks;
                            file.has_first_pts = true;
                            first_key = kp.value();
                            upsert_cluster_anchor(clusters, cluster_elem.value().header_offset,
                                                  ticks, std::size_t{0});
                            break;
                        }
                    }
                    if (file.has_first_pts) {
                        break;
                    }
                }
                c_at = child.value().end;
            }
            if (!file.has_first_pts) {
                upsert_cluster_anchor(clusters, cluster_elem.value().header_offset, ticks,
                                      std::nullopt);
            }
            scan_at = next_seg;
        }

        if (!file.has_first_pts) {
            return make_error(ErrorCode::InvalidArgument, "the file's video track has no frames");
        }
        if (!first_key) {
            return make_error(ErrorCode::InvalidArgument,
                              "the file's first frame isn't a key frame, so it can't be decoded");
        }

        if (duration_ticks > 0.0) {
            file.duration = (duration_ticks - static_cast<double>(file.first_pts_ticks)) *
                            static_cast<double>(timestamp_scale) / detail::kNanoseconds;
        }

        next_segment_offset = file.first_cluster_offset;
        in_cluster = false;
        pending.clear();
        pending_cursor = 0;
        video_frame_cursor = 0;
        video_frame_cursor_valid = true;
        last_video_pts_ticks.reset();
        cluster_recorded_first_video = false;
        eof = false;
        return {};
    }

    Result<void> open_from_existing(const VideoFile& existing, DecodeCancel cancel = {}) {
        if (existing.container == VideoFile::Container::Ivf) {
            return open_ivf(cancel);
        }
        file = VideoFile{};
        file.stream_index = existing.stream_index;
        return open_matroska(cancel);
    }

    Result<void> open_auto(VideoFile::Container hint, DecodeCancel cancel = {}) {
        BufferedSource::CancelGuard const cancel_guard(src, cancel);
        if (src.is_cancelled()) {
            return make_error(ErrorCode::Conflict, "decode cancelled");
        }
        if (hint == VideoFile::Container::Ivf) {
            return open_ivf(cancel);
        }
        if (hint == VideoFile::Container::Matroska) {
            return open_matroska(cancel);
        }
        std::array<std::uint8_t, 4> magic{};
        if (!src.seek(0) || !src.read_bytes(magic)) {
            if (src.is_cancelled() || src.has_io_error()) {
                return src.read_error(0);
            }
            return make_error(ErrorCode::InvalidArgument, "the file is empty or unreadable");
        }
        if (std::memcmp(magic.data(), "DKIF", 4) == 0) {
            return open_ivf(cancel);
        }
        return open_matroska(cancel);
    }

    Result<bool> read_next_ivf(DemuxPacket& out, PacketFilter filter) {
        if (filter == PacketFilter::AudioOnly) {
            eof = true;
            return false;
        }
        if (eof || ivf_next_offset + kIvfFrameHeaderSize > src.size()) {
            if (ivf_next_offset < src.size() && src.has_io_error()) {
                return src.read_error(ivf_next_offset);
            }
            eof = true;
            return false;
        }
        if (!src.seek(ivf_next_offset)) {
            return src.read_error(ivf_next_offset);
        }
        std::array<std::uint8_t, kIvfFrameHeaderSize> fhdr{};
        if (!src.read_bytes(fhdr)) {
            return src.read_error(ivf_next_offset);
        }
        const std::uint32_t frame_size = read_u32_le(fhdr, 0);
        const std::uint64_t pts = read_u64_le(fhdr, 4);
        const std::uint64_t payload_offset = ivf_next_offset + kIvfFrameHeaderSize;
        if (frame_size > src.size() - payload_offset) {
            return make_error(ErrorCode::InvalidArgument, "frame " +
                                                              std::to_string(ivf_next_index) +
                                                              " of the IVF file runs past its end");
        }
        if (ivf_next_index > 0) {
            std::optional<std::uint64_t> prev_pts = last_ivf_pts;
            if (!prev_pts && ivf_next_index <= ivf_frames.size()) {
                prev_pts = ivf_frames[ivf_next_index - 1].pts;
            }
            if (prev_pts && pts <= *prev_pts) {
                return make_error(ErrorCode::InvalidArgument,
                                  "frame " + std::to_string(ivf_next_index) +
                                      " of the IVF file doesn't come after the one before it");
            }
        }
        if (!src.read_into(out.data, frame_size)) {
            return src.read_error(payload_offset);
        }
        const bool key = is_key_frame(out.data);
        if (ivf_next_index == 0 && !key) {
            return make_error(
                ErrorCode::InvalidArgument,
                "the IVF file's first frame isn't a key frame, so it can't be decoded");
        }
        if (ivf_next_index == ivf_frames.size()) {
            ivf_frames.push_back(detail::StreamFrameEntry{
                .pts = pts, .pts_ticks = static_cast<std::int64_t>(pts), .key = key});
            ivf_record_offsets.push_back(ivf_next_offset);
        }
        last_ivf_pts = pts;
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

    Result<bool> fill_next_block_headers(DecodeCancel cancel = {}) {
        BufferedSource::CancelGuard const cancel_guard(src, cancel);
        pending.clear();
        pending_cursor = 0;
        for (;;) {
            if (src.is_cancelled()) {
                return make_error(ErrorCode::Conflict, "decode cancelled");
            }
            if (!in_cluster) {
                while (next_segment_offset < file.segment_data_end) {
                    if (src.is_cancelled()) {
                        return make_error(ErrorCode::Conflict, "decode cancelled");
                    }
                    const std::uint64_t seg_pos = next_segment_offset;
                    if (!src.seek(seg_pos)) {
                        return src.read_error(seg_pos);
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
                        cluster_recorded_first_video = false;
                        record_cluster_local_and_shared(cluster_offset, std::nullopt, std::nullopt);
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
            const std::uint64_t saved_cluster_cursor = cluster_cursor;
            if (!src.seek(saved_cluster_cursor)) {
                return src.read_error(saved_cluster_cursor);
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
            if (elem.id == detail::kTimestamp) {
                auto v = read_unsigned(src, elem);
                if (!v) {
                    return v.error();
                }
                cluster_cursor = elem.end;
                cluster_ticks = static_cast<std::int64_t>(v.value());
                record_cluster_local_and_shared(cluster_offset, cluster_ticks, std::nullopt);
            } else if (elem.id == detail::kSimpleBlock) {
                auto br = parse_block_headers(src, elem.start, elem.end, elem.end, cluster_ticks,
                                              video_track_num, audio_map, pending);
                if (!br) {
                    if (br.error().code == ErrorCode::Conflict) {
                        pending.clear();
                        cluster_cursor = saved_cluster_cursor;
                    }
                    return br.error();
                }
                cluster_cursor = elem.end;
                if (!pending.empty()) {
                    return true;
                }
            } else if (elem.id == detail::kBlockGroup) {
                std::int64_t padding = 0;
                std::vector<SubPacket> local;
                auto br =
                    visit_children(src, elem, [&](const StreamElement& field) -> Result<void> {
                        if (field.id == detail::kDiscardPadding) {
                            auto v = read_signed(src, field);
                            if (!v) {
                                return v.error();
                            }
                            padding = v.value();
                        } else if (field.id == detail::kBlock) {
                            return parse_block_headers(src, field.start, field.end, elem.end,
                                                       cluster_ticks, video_track_num, audio_map,
                                                       local);
                        }
                        return {};
                    });
                if (!br) {
                    if (br.error().code == ErrorCode::Conflict) {
                        cluster_cursor = saved_cluster_cursor;
                    }
                    return br.error();
                }
                cluster_cursor = elem.end;
                if (padding > 0) {
                    for (SubPacket& sub : local) {
                        if (!sub.is_video) {
                            sub.block_discard_padding = padding;
                        }
                    }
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
            } else {
                cluster_cursor = elem.end;
            }
        }
    }

    Result<void> restore_cursor(const detail::StreamPacketCursor& cur) {
        pending.clear();
        pending_cursor = 0;
        eof = false;
        std::vector<SubPacket> local;
        auto br = parse_block_headers(src, cur.block_offset, cur.block_end, cur.next_elem_offset,
                                      cur.cluster_ticks, video_track_num, audio_map, local);
        if (!br) {
            return br.error();
        }
        if (cur.lace_index >= local.size()) {
            return make_error(ErrorCode::InvalidArgument,
                              "seek cursor lace index is past the block end");
        }
        const std::int64_t block_padding =
            cur.block_discard_padding > 0 ? cur.block_discard_padding : cur.discard_padding;
        if (block_padding > 0) {
            for (SubPacket& sub : local) {
                if (!sub.is_video) {
                    sub.block_discard_padding = block_padding;
                }
            }
            for (auto& sub : std::ranges::reverse_view(local)) {
                if (!sub.is_video) {
                    sub.discard_padding = block_padding;
                    break;
                }
            }
        }
        pending = std::move(local);
        pending_cursor = cur.lace_index;
        in_cluster = true;
        cluster_offset = cur.cluster_offset;
        cluster_end = cur.cluster_end;
        cluster_unknown_size = cur.cluster_unknown_size;
        cluster_ticks = cur.cluster_ticks;
        cluster_cursor = cur.next_elem_offset;
        cluster_recorded_first_video = cur.video_frame_index_valid;
        video_frame_cursor = cur.video_frame_index;
        video_frame_cursor_valid = cur.video_frame_index_valid;
        last_video_pts_ticks.reset();
        return {};
    }

    Result<void> seek_cluster(std::uint64_t offset, std::size_t vf_index, bool vf_valid) {
        pending.clear();
        pending_cursor = 0;
        in_cluster = false;
        next_segment_offset = offset;
        cluster_recorded_first_video = false;
        video_frame_cursor = vf_index;
        video_frame_cursor_valid = vf_valid;
        last_video_pts_ticks.reset();
        eof = false;
        return {};
    }

    Result<bool> read_next_matroska(DemuxPacket& out, PacketFilter filter,
                                    std::optional<std::size_t> audio_track) {
        for (;;) {
            while (pending_cursor < pending.size()) {
                const SubPacket sub = pending[pending_cursor++];
                std::size_t vf_index = 0;
                if (sub.is_video) {
                    if (sub.pts_ticks < file.first_pts_ticks) {
                        return make_error(ErrorCode::InvalidArgument,
                                          "frame " + std::to_string(video_frame_cursor) +
                                              " of the file comes before the one before it");
                    }
                    if (last_video_pts_ticks && sub.pts_ticks < *last_video_pts_ticks) {
                        return make_error(ErrorCode::InvalidArgument,
                                          "frame " + std::to_string(video_frame_cursor) +
                                              " of the file comes before the one before it");
                    }
                    last_video_pts_ticks = sub.pts_ticks;
                    vf_index = video_frame_cursor;
                    if (video_frame_cursor_valid && !cluster_recorded_first_video) {
                        cluster_recorded_first_video = true;
                        record_cluster_local_and_shared(cluster_offset, cluster_ticks, vf_index);
                    }
                    if (video_frame_cursor_valid) {
                        ++video_frame_cursor;
                    }
                }
                if (!matches_filter(sub, filter, audio_track)) {
                    continue;
                }
                if (!src.seek(sub.offset) || !src.read_into(out.data, sub.size)) {
                    return src.read_error(sub.offset);
                }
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
                if (sub.is_video && vf_index == 0 && video_frame_cursor_valid && !out.key) {
                    return make_error(
                        ErrorCode::InvalidArgument,
                        "the file's first frame isn't a key frame, so it can't be decoded");
                }
                if (sub.is_video && out.key && video_frame_cursor_valid) {
                    publish_keyframe_if_unlocked(vf_index, out.pts, sub.pts_ticks,
                                                 cursor_for_sub(sub, vf_index, true));
                }
                return true;
            }
            auto filled = fill_next_block_headers();
            if (!filled) {
                return filled.error();
            }
            if (!filled.value()) {
                return false;
            }
        }
    }

    Result<bool> ensure_ivf_local_through(std::size_t target_index, DecodeCancel cancel = {}) {
        BufferedSource::CancelGuard const cancel_guard(src, cancel);
        if (src.is_cancelled()) {
            return make_error(ErrorCode::Conflict, "decode cancelled");
        }
        std::uint64_t offset = ivf_data_start;
        if (!ivf_record_offsets.empty() && !ivf_frames.empty()) {
            offset = ivf_record_offsets.back() + kIvfFrameHeaderSize;
            if (!src.seek(ivf_record_offsets.back())) {
                return src.read_error(ivf_record_offsets.back());
            }
            std::array<std::uint8_t, kIvfFrameHeaderSize> fhdr{};
            if (!src.read_bytes(fhdr)) {
                return src.read_error(ivf_record_offsets.back());
            }
            offset += read_u32_le(fhdr, 0);
        }
        std::size_t idx = ivf_frames.size();
        while (idx <= target_index) {
            if (src.is_cancelled()) {
                return make_error(ErrorCode::Conflict, "decode cancelled");
            }
            if (offset + kIvfFrameHeaderSize > src.size()) {
                return false;
            }
            if (!src.seek(offset)) {
                return src.read_error(offset);
            }
            std::array<std::uint8_t, kIvfFrameHeaderSize> fhdr{};
            if (!src.read_bytes(fhdr)) {
                return src.read_error(offset);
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
            auto kp = probe_is_key_frame(src, payload_offset, frame_size);
            if (!kp) {
                return kp.error();
            }
            if (idx == 0 && !kp.value()) {
                return make_error(
                    ErrorCode::InvalidArgument,
                    "the IVF file's first frame isn't a key frame, so it can't be decoded");
            }
            ivf_record_offsets.push_back(offset);
            ivf_frames.push_back(detail::StreamFrameEntry{
                .pts = pts, .pts_ticks = static_cast<std::int64_t>(pts), .key = kp.value()});
            offset = payload_offset + frame_size;
            ++idx;
        }
        return true;
    }

    Result<void> seek_video_frame_ivf(std::size_t index, DecodeCancel cancel = {}) {
        auto ok = ensure_ivf_local_through(index, cancel);
        if (!ok) {
            return ok.error();
        }
        if (!ok.value()) {
            return make_error(ErrorCode::InvalidArgument,
                              "the video has " + std::to_string(ivf_frames.size()) +
                                  " frames, not " + std::to_string(index + 1));
        }
        std::size_t key = index;
        while (key > 0 && !ivf_frames[key].key) {
            --key;
        }
        ivf_next_index = key;
        ivf_next_offset = ivf_record_offsets[key];
        last_ivf_pts =
            key > 0 ? std::optional<std::uint64_t>(ivf_frames[key - 1].pts) : std::nullopt;
        eof = false;
        return {};
    }

    Result<void> seek_time_ivf(double seconds, DecodeCancel cancel = {}) {
        BufferedSource::CancelGuard const cancel_guard(src, cancel);
        const double clamped = std::max(0.0, seconds);
        if (file.scale == 0 || file.rate == 0) {
            return seek_video_frame_ivf(0, cancel);
        }
        std::size_t found = 0;
        std::size_t idx = 0;
        for (;;) {
            if (src.is_cancelled()) {
                return make_error(ErrorCode::Conflict, "decode cancelled");
            }
            if (idx >= ivf_frames.size()) {
                auto ok = ensure_ivf_local_through(idx, cancel);
                if (!ok) {
                    return ok.error();
                }
                if (!ok.value()) {
                    if (idx == 0) {
                        return make_error(ErrorCode::InvalidArgument, "the IVF file has no frames");
                    }
                    break;
                }
            }
            const std::uint64_t start = ivf_frames.front().pts;
            const double t = static_cast<double>(ivf_frames[idx].pts - start) *
                             static_cast<double>(file.scale) / static_cast<double>(file.rate);
            if (idx > 0 && t > clamped) {
                break;
            }
            found = idx;
            ++idx;
        }
        return seek_video_frame_ivf(found, cancel);
    }

    struct ClusterCountResult {
        std::size_t frame_count = 0;
        std::optional<std::int64_t> last_pts_ticks;
    };

    Result<ClusterCountResult> count_video_frames_to_cluster(std::uint64_t target_cluster_offset,
                                                             bool validate_pts,
                                                             DecodeCancel cancel = {}) {
        BufferedSource::CancelGuard const cancel_guard(src, cancel);
        if (target_cluster_offset == file.first_cluster_offset) {
            return ClusterCountResult{.frame_count = 0, .last_pts_ticks = std::nullopt};
        }
        if (!validate_pts) {
            const auto local_it = std::ranges::lower_bound(clusters, target_cluster_offset, {},
                                                           &detail::StreamClusterAnchor::offset);
            if (local_it != clusters.end() && local_it->offset == target_cluster_offset &&
                local_it->has_first_video) {
                return ClusterCountResult{.frame_count = local_it->first_video_frame,
                                          .last_pts_ticks = std::nullopt};
            }
            if (file.stream_index) {
                const std::lock_guard<std::mutex> lock(file.stream_index->mutex);
                const auto shared_it =
                    std::ranges::lower_bound(file.stream_index->clusters, target_cluster_offset, {},
                                             &detail::StreamClusterAnchor::offset);
                if (shared_it != file.stream_index->clusters.end() &&
                    shared_it->offset == target_cluster_offset && shared_it->has_first_video) {
                    return ClusterCountResult{.frame_count = shared_it->first_video_frame,
                                              .last_pts_ticks = std::nullopt};
                }
            }
        }

        std::uint64_t start_offset = file.first_cluster_offset;
        std::size_t vf_count = 0;
        if (!validate_pts) {
            const auto check_anchors = [&](const std::vector<detail::StreamClusterAnchor>& list) {
                auto it = std::ranges::lower_bound(list, target_cluster_offset, {},
                                                   &detail::StreamClusterAnchor::offset);
                while (it != list.begin()) {
                    --it;
                    if (it->has_first_video && it->offset >= start_offset) {
                        start_offset = it->offset;
                        vf_count = it->first_video_frame;
                        break;
                    }
                }
            };
            check_anchors(clusters);
            if (file.stream_index) {
                const std::lock_guard<std::mutex> lock(file.stream_index->mutex);
                check_anchors(file.stream_index->clusters);
            }
        }

        const std::size_t prev_refill = src.refill_limit();
        src.set_refill_limit(kHeaderOnlyBufferSize);
        struct RefillGuard {
            BufferedSource& s;
            std::size_t old_limit;
            ~RefillGuard() noexcept { s.set_refill_limit(old_limit); }
        } const guard{src, prev_refill};

        const std::int64_t origin = file.has_first_pts ? file.first_pts_ticks : 0;
        std::optional<std::int64_t> prev_pts;
        std::uint64_t seg_at = start_offset;
        std::vector<SubPacket> local;
        while (seg_at < target_cluster_offset && seg_at < file.segment_data_end) {
            if (src.is_cancelled()) {
                return make_error(ErrorCode::Conflict, "decode cancelled");
            }
            if (!src.seek(seg_at)) {
                return src.read_error(seg_at);
            }
            auto elem = read_element(src, file.segment_data_end);
            if (!elem) {
                return elem.error();
            }
            if (elem.value().id != detail::kCluster) {
                if (elem.value().unknown_size) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "an element at byte " + std::to_string(seg_at) +
                                          " has an unknown size where one is needed");
                }
                seg_at = elem.value().end;
                continue;
            }
            const std::uint64_t c_off = elem.value().header_offset;
            const std::uint64_t c_end = elem.value().end;
            const bool c_unk = elem.value().unknown_size;
            std::int64_t c_ticks = 0;
            bool recorded_first = false;
            std::uint64_t c_at = elem.value().start;
            std::uint64_t next_seg = c_end;
            while (c_at < c_end) {
                if (src.is_cancelled()) {
                    return make_error(ErrorCode::Conflict, "decode cancelled");
                }
                if (!src.seek(c_at)) {
                    return src.read_error(c_at);
                }
                auto child = read_element(src, c_end);
                if (!child) {
                    return child.error();
                }
                if (c_unk && detail::is_segment_level_id(child.value().id)) {
                    next_seg = child.value().header_offset;
                    break;
                }
                if (child.value().unknown_size) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "an element in the cluster at byte " +
                                          std::to_string(child.value().header_offset) +
                                          " has an unknown size");
                }
                if (child.value().id == detail::kTimestamp) {
                    auto v = read_unsigned(src, child.value());
                    if (!v) {
                        return v.error();
                    }
                    c_ticks = static_cast<std::int64_t>(v.value());
                } else if (child.value().id == detail::kSimpleBlock) {
                    local.clear();
                    auto br = parse_block_headers(src, child.value().start, child.value().end,
                                                  child.value().end, c_ticks, video_track_num,
                                                  audio_map, local);
                    if (!br) {
                        return br.error();
                    }
                    for (const SubPacket& sub : local) {
                        if (sub.is_video) {
                            if (validate_pts) {
                                if (sub.pts_ticks < origin ||
                                    (prev_pts && sub.pts_ticks < *prev_pts)) {
                                    return make_error(ErrorCode::InvalidArgument,
                                                      "frame " + std::to_string(vf_count) +
                                                          " of the file comes before the one "
                                                          "before it");
                                }
                                if (vf_count == 0) {
                                    auto kp = probe_is_key_frame(src, sub.offset, sub.size);
                                    if (!kp) {
                                        return kp.error();
                                    }
                                    if (!kp.value()) {
                                        return make_error(ErrorCode::InvalidArgument,
                                                          "the file's first frame isn't a key "
                                                          "frame, so it can't be decoded");
                                    }
                                }
                                prev_pts = sub.pts_ticks;
                            }
                            if (!recorded_first) {
                                recorded_first = true;
                                record_cluster_local_and_shared(c_off, c_ticks, vf_count);
                            }
                            ++vf_count;
                        }
                    }
                } else if (child.value().id == detail::kBlockGroup) {
                    local.clear();
                    auto br = visit_children(
                        src, child.value(), [&](const StreamElement& field) -> Result<void> {
                            if (field.id == detail::kBlock) {
                                return parse_block_headers(src, field.start, field.end,
                                                           child.value().end, c_ticks,
                                                           video_track_num, audio_map, local);
                            }
                            return {};
                        });
                    if (!br) {
                        return br.error();
                    }
                    for (const SubPacket& sub : local) {
                        if (sub.is_video) {
                            if (validate_pts) {
                                if (sub.pts_ticks < origin ||
                                    (prev_pts && sub.pts_ticks < *prev_pts)) {
                                    return make_error(ErrorCode::InvalidArgument,
                                                      "frame " + std::to_string(vf_count) +
                                                          " of the file comes before the one "
                                                          "before it");
                                }
                                if (vf_count == 0) {
                                    auto kp = probe_is_key_frame(src, sub.offset, sub.size);
                                    if (!kp) {
                                        return kp.error();
                                    }
                                    if (!kp.value()) {
                                        return make_error(ErrorCode::InvalidArgument,
                                                          "the file's first frame isn't a key "
                                                          "frame, so it can't be decoded");
                                    }
                                }
                                prev_pts = sub.pts_ticks;
                            }
                            if (!recorded_first) {
                                recorded_first = true;
                                record_cluster_local_and_shared(c_off, c_ticks, vf_count);
                            }
                            ++vf_count;
                        }
                    }
                }
                c_at = child.value().end;
            }
            if (!recorded_first) {
                record_cluster_local_and_shared(c_off, c_ticks, std::nullopt);
            }
            seg_at = next_seg;
        }
        record_cluster_local_and_shared(target_cluster_offset, std::nullopt, vf_count);
        return ClusterCountResult{.frame_count = vf_count, .last_pts_ticks = prev_pts};
    }

    Result<void> seek_video_frame_matroska(std::size_t index, DecodeCancel cancel = {}) {
        BufferedSource::CancelGuard const cancel_guard(src, cancel);
        if (src.is_cancelled()) {
            return make_error(ErrorCode::Conflict, "decode cancelled");
        }
        pending.clear();
        pending_cursor = 0;
        eof = false;
        if (index == 0) {
            return seek_cluster(file.first_cluster_offset, 0, true);
        }

        std::optional<detail::StreamKeyframeEntry> cached_key;
        std::optional<detail::StreamClusterAnchor> start_anchor;
        if (file.stream_index) {
            const std::lock_guard<std::mutex> lock(file.stream_index->mutex);
            if (const auto& err = file.stream_index->error; err.has_value()) {
                return err.value();
            }
            if (file.stream_index->complete && index >= file.stream_index->frames.size()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "the video has " +
                                      std::to_string(file.stream_index->frames.size()) +
                                      " frames, not " + std::to_string(index + 1));
            }
            if (index < file.stream_index->frames.size() && !file.stream_index->keyframes.empty()) {
                const auto kit =
                    std::ranges::upper_bound(file.stream_index->keyframes, index, {},
                                             &detail::StreamKeyframeEntry::frame_index);
                if (kit != file.stream_index->keyframes.begin()) {
                    cached_key = *std::prev(kit);
                }
            }
            if (!file.stream_index->video_clusters.empty()) {
                const auto cit =
                    std::ranges::upper_bound(file.stream_index->video_clusters, index, {},
                                             &detail::StreamClusterAnchor::first_video_frame);
                if (cit != file.stream_index->video_clusters.begin()) {
                    start_anchor = *std::prev(cit);
                }
            }
        }
        if (cached_key) {
            return restore_cursor(cached_key->cursor);
        }
        for (const auto& c : clusters) {
            if (c.has_first_video && c.first_video_frame <= index) {
                if (!start_anchor || c.first_video_frame > start_anchor->first_video_frame) {
                    start_anchor = c;
                }
            }
        }

        auto scan_from =
            [&](std::uint64_t from_cluster,
                std::size_t from_vf) -> Result<std::optional<detail::StreamPacketCursor>> {
            if (auto sc = seek_cluster(from_cluster, from_vf, true); !sc) {
                return sc.error();
            }
            std::optional<detail::StreamPacketCursor> last_key;
            std::optional<std::int64_t> prev_pts;
            bool found_target = false;
            while (!found_target) {
                if (src.is_cancelled()) {
                    return make_error(ErrorCode::Conflict, "decode cancelled");
                }
                if (pending_cursor >= pending.size()) {
                    auto filled = fill_next_block_headers(cancel);
                    if (!filled) {
                        return filled.error();
                    }
                    if (!filled.value()) {
                        break;
                    }
                }
                while (pending_cursor < pending.size()) {
                    if (src.is_cancelled()) {
                        return make_error(ErrorCode::Conflict, "decode cancelled");
                    }
                    const SubPacket& sub = pending[pending_cursor];
                    if (sub.is_video) {
                        if (sub.pts_ticks < file.first_pts_ticks ||
                            (prev_pts && sub.pts_ticks < *prev_pts)) {
                            return make_error(ErrorCode::InvalidArgument,
                                              "frame " + std::to_string(video_frame_cursor) +
                                                  " of the file comes before the one before it");
                        }
                        prev_pts = sub.pts_ticks;
                        if (!cluster_recorded_first_video) {
                            cluster_recorded_first_video = true;
                            record_cluster_local_and_shared(cluster_offset, cluster_ticks,
                                                            video_frame_cursor);
                        }
                        auto kp = probe_is_key_frame(src, sub.offset, sub.size);
                        if (!kp) {
                            return kp.error();
                        }
                        if (video_frame_cursor == 0 && !kp.value()) {
                            return make_error(ErrorCode::InvalidArgument,
                                              "the file's first frame isn't a key frame, so it "
                                              "can't be decoded");
                        }
                        if (kp.value()) {
                            const detail::StreamPacketCursor cur =
                                cursor_for_sub(sub, video_frame_cursor, true);
                            last_key = cur;
                            publish_keyframe_if_unlocked(
                                video_frame_cursor,
                                static_cast<std::uint64_t>(sub.pts_ticks - file.first_pts_ticks),
                                sub.pts_ticks, cur);
                        }
                        if (video_frame_cursor == index) {
                            found_target = true;
                            break;
                        }
                        ++video_frame_cursor;
                    }
                    ++pending_cursor;
                }
            }
            if (!found_target) {
                return make_error(ErrorCode::InvalidArgument,
                                  "the video has " + std::to_string(video_frame_cursor) +
                                      " frames, not " + std::to_string(index + 1));
            }
            return last_key;
        };

        const std::uint64_t try_cluster =
            start_anchor ? start_anchor->offset : file.first_cluster_offset;
        const std::size_t try_vf = start_anchor ? start_anchor->first_video_frame : 0;
        auto found = scan_from(try_cluster, try_vf);
        if (!found) {
            return found.error();
        }
        if (!found.value().has_value() && try_cluster != file.first_cluster_offset) {
            found = scan_from(file.first_cluster_offset, 0);
            if (!found) {
                return found.error();
            }
        }
        const auto& found_key = found.value();
        if (!found_key.has_value()) {
            return make_error(ErrorCode::InvalidArgument,
                              "no key frame found before frame " + std::to_string(index));
        }
        return restore_cursor(found_key.value());
    }

    Result<void> seek_time_matroska(double seconds, DecodeCancel cancel = {}) {
        BufferedSource::CancelGuard const cancel_guard(src, cancel);
        if (src.is_cancelled()) {
            return make_error(ErrorCode::Conflict, "decode cancelled");
        }
        const double clamped = std::max(0.0, seconds);
        const std::int64_t origin = file.has_first_pts ? file.first_pts_ticks : 0;
        const auto packet_time_sec = [&](std::int64_t pts_ticks) noexcept -> double {
            if (pts_ticks <= origin || file.rate == 0) {
                return 0.0;
            }
            return static_cast<double>(static_cast<std::uint64_t>(pts_ticks - origin)) *
                   static_cast<double>(file.scale) / static_cast<double>(file.rate);
        };
        const double rel_ticks =
            clamped * (detail::kNanoseconds / static_cast<double>(timestamp_scale));
        const double max_rel = static_cast<double>(std::numeric_limits<std::int64_t>::max() -
                                                   std::max<std::int64_t>(0, origin) - 4);
        const std::int64_t target_ticks_hi =
            rel_ticks >= max_rel ? std::numeric_limits<std::int64_t>::max()
                                 : origin + static_cast<std::int64_t>(std::ceil(rel_ticks)) + 2;

        std::vector<std::uint64_t> candidates;
        candidates.push_back(file.first_cluster_offset);
        for (const auto& cue : file.cues) {
            if (static_cast<std::int64_t>(cue.pts) <= target_ticks_hi) {
                candidates.push_back(cue.cluster_offset);
            }
        }
        for (const auto& c : clusters) {
            if (c.has_ticks && c.ticks <= target_ticks_hi) {
                candidates.push_back(c.offset);
            }
        }
        std::array<std::uint64_t, 4> shared_candidates{};
        std::size_t shared_candidate_count = 0;
        if (file.stream_index) {
            const std::lock_guard<std::mutex> lock(file.stream_index->mutex);
            if (!file.stream_index->keyframes.empty()) {
                const auto kit =
                    std::ranges::upper_bound(file.stream_index->keyframes, target_ticks_hi, {},
                                             &detail::StreamKeyframeEntry::pts_ticks);
                if (kit != file.stream_index->keyframes.begin()) {
                    shared_candidates[shared_candidate_count++] =
                        std::prev(kit)->cursor.cluster_offset;
                    if (std::prev(kit) != file.stream_index->keyframes.begin()) {
                        shared_candidates[shared_candidate_count++] =
                            std::prev(kit, 2)->cursor.cluster_offset;
                    }
                }
            }
            if (!file.stream_index->timed_video_clusters.empty()) {
                const auto cit = std::ranges::upper_bound(file.stream_index->timed_video_clusters,
                                                          target_ticks_hi, {},
                                                          &detail::StreamTimedCluster::ticks);
                if (cit != file.stream_index->timed_video_clusters.begin()) {
                    shared_candidates[shared_candidate_count++] = std::prev(cit)->offset;
                }
            }
            if (!file.stream_index->timed_clusters.empty()) {
                const auto tcit =
                    std::ranges::upper_bound(file.stream_index->timed_clusters, target_ticks_hi, {},
                                             &detail::StreamTimedCluster::ticks);
                if (tcit != file.stream_index->timed_clusters.begin()) {
                    shared_candidates[shared_candidate_count++] = std::prev(tcit)->offset;
                }
            }
        }
        for (std::size_t i = 0; i < shared_candidate_count; ++i) {
            candidates.push_back(shared_candidates[i]);
        }
        std::ranges::sort(candidates);
        const auto unique_ret = std::ranges::unique(candidates);
        candidates.erase(unique_ret.begin(), unique_ret.end());

        for (const std::uint64_t cand : std::ranges::reverse_view(candidates)) {
            if (src.is_cancelled()) {
                return make_error(ErrorCode::Conflict, "decode cancelled");
            }
            if (auto sc = seek_cluster(cand, 0, cand == file.first_cluster_offset); !sc) {
                return sc.error();
            }
            std::optional<detail::StreamPacketCursor> best_key;
            std::optional<std::int64_t> prev_pts;
            std::optional<std::int64_t> first_pts_in_cand;
            std::size_t local_vf = 0;
            bool past_target = false;
            while (!past_target) {
                if (src.is_cancelled()) {
                    return make_error(ErrorCode::Conflict, "decode cancelled");
                }
                if (pending_cursor >= pending.size()) {
                    auto filled = fill_next_block_headers(cancel);
                    if (!filled) {
                        return filled.error();
                    }
                    if (!filled.value()) {
                        break;
                    }
                }
                while (pending_cursor < pending.size()) {
                    if (src.is_cancelled()) {
                        return make_error(ErrorCode::Conflict, "decode cancelled");
                    }
                    const SubPacket& sub = pending[pending_cursor];
                    if (sub.is_video) {
                        if (sub.pts_ticks < origin || (prev_pts && sub.pts_ticks < *prev_pts)) {
                            return make_error(ErrorCode::InvalidArgument,
                                              "frame " + std::to_string(local_vf) +
                                                  " of the file comes before the one before it");
                        }
                        if (!first_pts_in_cand) {
                            first_pts_in_cand = sub.pts_ticks;
                        }
                        prev_pts = sub.pts_ticks;
                        if (cand == file.first_cluster_offset && local_vf == 0) {
                            auto kp0 = probe_is_key_frame(src, sub.offset, sub.size);
                            if (!kp0) {
                                return kp0.error();
                            }
                            if (!kp0.value()) {
                                return make_error(ErrorCode::InvalidArgument,
                                                  "the file's first frame isn't a key frame, so "
                                                  "it can't be decoded");
                            }
                            if (packet_time_sec(sub.pts_ticks) <= clamped) {
                                best_key = cursor_for_sub(sub, local_vf, false);
                            } else {
                                past_target = true;
                                break;
                            }
                        } else if (packet_time_sec(sub.pts_ticks) <= clamped) {
                            auto kp = probe_is_key_frame(src, sub.offset, sub.size);
                            if (!kp) {
                                return kp.error();
                            }
                            if (kp.value()) {
                                best_key = cursor_for_sub(sub, local_vf, false);
                            }
                        } else {
                            past_target = true;
                            break;
                        }
                        ++local_vf;
                    }
                    ++pending_cursor;
                }
            }
            if (best_key.has_value()) {
                auto base_cand = count_video_frames_to_cluster(cand, true, cancel);
                if (!base_cand) {
                    return base_cand.error();
                }
                if (base_cand.value().last_pts_ticks && first_pts_in_cand &&
                    *first_pts_in_cand < *base_cand.value().last_pts_ticks) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "frame " + std::to_string(base_cand.value().frame_count) +
                                          " of the file comes before the one before it");
                }
                detail::StreamPacketCursor resolved = *best_key;
                resolved.video_frame_index =
                    base_cand.value().frame_count + resolved.video_frame_index;
                resolved.video_frame_index_valid = true;
                return restore_cursor(resolved);
            }
        }
        return seek_cluster(file.first_cluster_offset, 0, true);
    }
};

DemuxStream::DemuxStream(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}

namespace detail {
std::unique_ptr<DemuxStream::Impl>
DemuxInternals::make_impl(std::unique_ptr<platform::ReadStream> s) {
    return std::make_unique<DemuxStream::Impl>(std::move(s));
}

std::unique_ptr<DemuxStream> DemuxInternals::wrap(std::unique_ptr<DemuxStream::Impl> impl) {
    return std::unique_ptr<DemuxStream>(new DemuxStream(std::move(impl)));
}
}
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

Result<std::unique_ptr<DemuxStream>> DemuxStream::open(std::shared_ptr<const VideoFile> video) {
    if (!video) {
        return make_error(ErrorCode::InvalidArgument, "cannot open a null video");
    }
    auto opened = DemuxStream::open(*video);
    if (!opened) {
        return opened.error();
    }
    opened.value()->impl_->owner_video = std::move(video);
    return opened;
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
    return 0;
}

std::size_t DemuxStream::index_bytes() const noexcept {
    return impl_->src.buffer_bytes() +
           (impl_->clusters.capacity() * sizeof(detail::StreamClusterAnchor)) +
           (impl_->ivf_record_offsets.capacity() * sizeof(std::uint64_t)) +
           (impl_->ivf_frames.capacity() * sizeof(detail::StreamFrameEntry)) +
           (impl_->pending.capacity() * sizeof(SubPacket)) +
           (impl_->audio_map.capacity() * sizeof(std::pair<std::uint64_t, std::size_t>)) +
           video_file_retained_bytes(impl_->file);
}

Result<bool> DemuxStream::read_next_packet(DemuxPacket& out, PacketFilter filter,
                                           std::optional<std::size_t> audio_track) {
    if (impl_->file.container == VideoFile::Container::Ivf) {
        return impl_->read_next_ivf(out, filter);
    }
    return impl_->read_next_matroska(out, filter, audio_track);
}

Result<void> DemuxStream::seek_time(double seconds) {
    if (impl_->file.container == VideoFile::Container::Ivf) {
        return impl_->seek_time_ivf(seconds);
    }
    return impl_->seek_time_matroska(seconds);
}

Result<void> DemuxStream::seek_video_frame(std::size_t index) {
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
    const double clamped = std::max(0.0, seconds);
    if (clamped <= 0.0) {
        return impl_->seek_cluster(impl_->file.first_cluster_offset, 0, true);
    }
    const auto target_ticks = static_cast<std::int64_t>(std::floor(
        clamped * (detail::kNanoseconds / static_cast<double>(impl_->timestamp_scale)) + 1e-9));
    std::uint64_t start_cluster = impl_->file.first_cluster_offset;
    for (const auto& c : impl_->clusters) {
        if (c.has_ticks && c.ticks <= target_ticks && c.offset > start_cluster) {
            start_cluster = c.offset;
        }
    }
    if (auto sc = impl_->seek_cluster(start_cluster, 0, false); !sc) {
        return sc.error();
    }
    bool have_best = false;
    detail::StreamPacketCursor best{};
    std::int64_t best_ticks = std::numeric_limits<std::int64_t>::min();
    bool past = false;
    while (!past) {
        if (impl_->pending_cursor >= impl_->pending.size()) {
            auto filled = impl_->fill_next_block_headers();
            if (!filled) {
                return filled.error();
            }
            if (!filled.value()) {
                break;
            }
        }
        while (impl_->pending_cursor < impl_->pending.size()) {
            const SubPacket& sub = impl_->pending[impl_->pending_cursor];
            if (!sub.is_video && sub.track_index == track_index) {
                if (sub.pts_ticks <= target_ticks) {
                    if (!have_best || sub.pts_ticks > best_ticks) {
                        have_best = true;
                        best = impl_->cursor_for_sub(sub, 0, false);
                        best_ticks = sub.pts_ticks;
                    }
                } else {
                    past = true;
                    break;
                }
            }
            ++impl_->pending_cursor;
        }
    }
    if (have_best) {
        return impl_->restore_cursor(best);
    }
    return impl_->seek_cluster(impl_->file.first_cluster_offset, 0, true);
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
    file.stream_index->rate = file.rate;
    file.stream_index->scale = file.scale;
    if (file.has_first_pts) {
        file.stream_index->has_first_video = true;
        file.stream_index->first_video_pts_ticks = file.first_pts_ticks;
        file.stream_index->first_video_pts_raw =
            static_cast<std::uint64_t>(file.first_pts_ticks >= 0 ? file.first_pts_ticks : 0);
    }
    file.stream_index->clusters = detail::DemuxInternals::impl(*demux.value()).clusters;
    for (const auto& c : file.stream_index->clusters) {
        if (c.has_ticks) {
            upsert_timed_cluster_anchor(file.stream_index->timed_clusters, c.ticks, c.offset);
        }
        if (c.has_first_video) {
            upsert_video_cluster_anchor(file.stream_index->video_clusters, c);
            if (c.has_ticks) {
                upsert_timed_cluster_anchor(file.stream_index->timed_video_clusters, c.ticks,
                                            c.offset);
            }
        }
    }
    file.stream_index->update_cached_locked();
    return file;
}

namespace {

Result<void> scan_video_index_range(const VideoFile& video, std::optional<std::size_t> target_index,
                                    std::optional<double> target_seconds, bool to_eof,
                                    DecodeCancel cancel) {
    if (!video.stream_index || !video.is_streamed() ||
        (video.container != VideoFile::Container::Matroska &&
         video.container != VideoFile::Container::Ivf)) {
        return {};
    }
    if (cancel.cancelled()) {
        return make_error(ErrorCode::Conflict, "decode cancelled");
    }

    auto satisfied = [&](const VideoFile::StreamIndex& idx) -> bool {
        if (idx.error.has_value() || idx.complete) {
            return true;
        }
        if (to_eof) {
            return false;
        }
        if (target_index.has_value() && idx.frames.size() > *target_index) {
            return true;
        }
        if (target_seconds.has_value() && !idx.frames.empty() && video.rate > 0) {
            const std::uint64_t start = idx.frames.front().pts;
            const double last_t = static_cast<double>(idx.frames.back().pts - start) *
                                  static_cast<double>(video.scale) /
                                  static_cast<double>(video.rate);
            if (last_t > *target_seconds) {
                return true;
            }
        }
        return false;
    };

    struct ScanOwnerGuard {
        VideoFile::StreamIndex* index = nullptr;
        ~ScanOwnerGuard() noexcept {
            if (index != nullptr) {
                {
                    const std::lock_guard<std::mutex> lock(index->mutex);
                    index->scan_active = false;
                }
                index->scan_cv.notify_all();
            }
        }
    };

    struct Snapshot {
        std::size_t scanned_frames = 0;
        std::uint64_t next_offset = 0;
        bool has_last_pts = false;
        std::int64_t last_pts_ticks = 0;
        std::uint64_t last_pts_raw = 0;
        std::uint64_t first_pts_raw = 0;
        std::int64_t first_pts_ticks = 0;
        bool has_first_video = false;
    } snap;

    ScanOwnerGuard scan_guard;
    {
        std::unique_lock<std::mutex> lock(video.stream_index->mutex);
        for (;;) {
            if (cancel.cancelled()) {
                return make_error(ErrorCode::Conflict, "decode cancelled");
            }
            if (satisfied(*video.stream_index)) {
                if (video.stream_index->error) {
                    return *video.stream_index->error;
                }
                return {};
            }
            if (!video.stream_index->scan_active) {
                video.stream_index->scan_active = true;
                scan_guard.index = video.stream_index.get();
                break;
            }
            video.stream_index->scan_cv.wait_for(lock, std::chrono::milliseconds(5));
        }
        snap.scanned_frames = video.stream_index->scanned_frames;
        snap.next_offset = video.stream_index->scanned_next_offset;
        snap.has_last_pts = video.stream_index->has_last_pts;
        snap.last_pts_ticks = video.stream_index->last_pts_ticks;
        snap.last_pts_raw = video.stream_index->last_pts_raw;
        snap.has_first_video = video.stream_index->has_first_video;
        snap.first_pts_ticks = video.stream_index->first_video_pts_ticks;
        snap.first_pts_raw = video.stream_index->first_video_pts_raw;
    }

    if (cancel.cancelled()) {
        return make_error(ErrorCode::Conflict, "decode cancelled");
    }

    std::vector<detail::StreamFrameEntry> new_frames;
    std::vector<detail::StreamKeyframeEntry> new_keys;
    std::vector<detail::StreamClusterAnchor> new_clusters;
    std::vector<std::uint64_t> new_ivf_offsets;
    bool hit_eof = false;
    bool was_cancelled = false;
    std::optional<Error> scan_error;
    bool has_first_video = snap.has_first_video;
    std::int64_t first_pts_ticks = snap.first_pts_ticks;
    std::uint64_t first_pts_raw = snap.first_pts_raw;
    bool has_last_pts = snap.has_last_pts;
    std::int64_t last_pts_ticks = snap.last_pts_ticks;
    std::uint64_t last_pts_raw = snap.last_pts_raw;
    std::uint64_t next_offset_out = snap.next_offset;
    const std::size_t base_frame_count = snap.scanned_frames;
    std::size_t batch_base_frame_count = base_frame_count;
    constexpr std::size_t kPublishBatchSize = 64;

    auto flush_batch = [&](bool final_flush) -> std::optional<Error> {
        if (!final_flush && new_frames.empty() && new_keys.empty() && new_clusters.empty()) {
            return std::nullopt;
        }
        const bool published = !new_frames.empty() || !new_keys.empty() || !new_clusters.empty() ||
                               (final_flush && (hit_eof || scan_error.has_value()));
        std::optional<Error> flush_err;
        {
            const std::lock_guard<std::mutex> lock(video.stream_index->mutex);
            if (final_flush && scan_error) {
                if (!video.stream_index->error) {
                    video.stream_index->error = *scan_error;
                }
                video.stream_index->update_cached_locked();
                flush_err = video.stream_index->error;
            } else if (video.stream_index->error) {
                video.stream_index->update_cached_locked();
                flush_err = video.stream_index->error;
            } else {
                if (!new_frames.empty()) {
                    if (video.stream_index->scanned_frames == batch_base_frame_count) {
                        video.stream_index->frames.insert(video.stream_index->frames.end(),
                                                          new_frames.begin(), new_frames.end());
                        video.stream_index->ivf_record_offsets.insert(
                            video.stream_index->ivf_record_offsets.end(), new_ivf_offsets.begin(),
                            new_ivf_offsets.end());
                    } else if (batch_base_frame_count + new_frames.size() >
                               video.stream_index->scanned_frames) {
                        const std::size_t already =
                            video.stream_index->scanned_frames - batch_base_frame_count;
                        video.stream_index->frames.insert(video.stream_index->frames.end(),
                                                          new_frames.begin() +
                                                              static_cast<std::ptrdiff_t>(already),
                                                          new_frames.end());
                        if (already < new_ivf_offsets.size()) {
                            video.stream_index->ivf_record_offsets.insert(
                                video.stream_index->ivf_record_offsets.end(),
                                new_ivf_offsets.begin() + static_cast<std::ptrdiff_t>(already),
                                new_ivf_offsets.end());
                        }
                    }
                    batch_base_frame_count += new_frames.size();
                    video.stream_index->scanned_frames = video.stream_index->frames.size();
                    video.stream_index->scanned_next_offset = next_offset_out;
                    video.stream_index->has_first_video = has_first_video;
                    video.stream_index->first_video_pts_ticks = first_pts_ticks;
                    video.stream_index->first_video_pts_raw = first_pts_raw;
                    video.stream_index->has_last_pts = has_last_pts;
                    video.stream_index->last_pts_ticks = last_pts_ticks;
                    video.stream_index->last_pts_raw = last_pts_raw;
                }
                for (const auto& c : new_clusters) {
                    upsert_cluster_anchor(
                        video.stream_index->clusters, c.offset,
                        c.has_ticks ? std::optional<std::int64_t>(c.ticks) : std::nullopt,
                        c.has_first_video ? std::optional<std::size_t>(c.first_video_frame)
                                          : std::nullopt);
                    if (c.has_ticks) {
                        upsert_timed_cluster_anchor(video.stream_index->timed_clusters, c.ticks,
                                                    c.offset);
                    }
                    if (c.has_first_video) {
                        upsert_video_cluster_anchor(video.stream_index->video_clusters, c);
                        if (c.has_ticks) {
                            upsert_timed_cluster_anchor(video.stream_index->timed_video_clusters,
                                                        c.ticks, c.offset);
                        }
                    }
                }
                for (const auto& k : new_keys) {
                    upsert_keyframe(video.stream_index->keyframes, k);
                }
                if (final_flush && hit_eof) {
                    video.stream_index->complete = true;
                }
                video.stream_index->update_cached_locked();
                new_frames.clear();
                new_ivf_offsets.clear();
                new_clusters.clear();
                new_keys.clear();
            }
        }
        if (published) {
            video.stream_index->scan_cv.notify_all();
        }
        return flush_err;
    };

    if (video.container == VideoFile::Container::Ivf) {
        if (!video.stream_index->scan_ivf_src) {
            if (!video.open_stream) {
                return make_error(ErrorCode::InvalidArgument, "the video has no stream");
            }
            auto opened = video.open_stream();
            if (!opened) {
                const std::lock_guard<std::mutex> lock(video.stream_index->mutex);
                video.stream_index->error = opened.error();
                video.stream_index->update_cached_locked();
                return opened.error();
            }
            auto src_ptr =
                std::make_unique<BufferedSource>(std::move(opened).value(), kHeaderOnlyBufferSize);
            BufferedSource::CancelGuard const guard(*src_ptr, cancel);
            std::uint64_t offset = 0;
            if (src_ptr->size() < kIvfHeaderSize) {
                scan_error = make_error(ErrorCode::InvalidArgument,
                                        "not an IVF file: it doesn't start with DKIF");
            } else {
                std::array<std::uint8_t, kIvfHeaderSize> hdr{};
                if (!src_ptr->seek(0) || !src_ptr->read_bytes(hdr)) {
                    if (src_ptr->is_cancelled()) {
                        return make_error(ErrorCode::Conflict, "decode cancelled");
                    }
                    scan_error = src_ptr->has_io_error()
                                     ? src_ptr->read_error(0)
                                     : make_error(ErrorCode::InvalidArgument,
                                                  "not an IVF file: it doesn't start with DKIF");
                } else if (std::memcmp(hdr.data(), "DKIF", 4) != 0) {
                    scan_error = make_error(ErrorCode::InvalidArgument,
                                            "not an IVF file: it doesn't start with DKIF");
                } else {
                    const std::uint32_t header_size = read_u16_le(hdr, 6);
                    const std::uint64_t data_start =
                        std::max<std::uint64_t>(header_size, kIvfHeaderSize);
                    if (base_frame_count == 0) {
                        offset = data_start;
                    } else {
                        offset = snap.next_offset;
                    }
                }
            }
            if (scan_error) {
                const std::lock_guard<std::mutex> lock(video.stream_index->mutex);
                video.stream_index->error = *scan_error;
                video.stream_index->update_cached_locked();
                return *scan_error;
            }
            video.stream_index->scan_ivf_offset = offset;
            video.stream_index->scan_ivf_src = std::move(src_ptr);
        }

        std::size_t scanner_bytes = 0;
        {
            BufferedSource& src = *video.stream_index->scan_ivf_src;
            BufferedSource::CancelGuard const guard(src, cancel);
            std::uint64_t offset = video.stream_index->scan_ivf_offset;
            std::size_t idx = base_frame_count;
            while (!scan_error) {
                if (cancel.cancelled()) {
                    was_cancelled = true;
                    break;
                }
                if (offset + kIvfFrameHeaderSize > src.size()) {
                    if (idx == 0) {
                        scan_error =
                            make_error(ErrorCode::InvalidArgument, "the IVF file has no frames");
                    } else {
                        hit_eof = true;
                    }
                    break;
                }
                if (!src.seek(offset)) {
                    if (src.is_cancelled()) {
                        was_cancelled = true;
                        break;
                    }
                    scan_error = src.read_error(offset);
                    break;
                }
                std::array<std::uint8_t, kIvfFrameHeaderSize> fhdr{};
                if (!src.read_bytes(fhdr)) {
                    if (src.is_cancelled()) {
                        was_cancelled = true;
                        break;
                    }
                    scan_error = src.read_error(offset);
                    break;
                }
                const std::uint32_t frame_size = read_u32_le(fhdr, 0);
                const std::uint64_t pts = read_u64_le(fhdr, 4);
                const std::uint64_t payload_offset = offset + kIvfFrameHeaderSize;
                if (frame_size > src.size() - payload_offset) {
                    scan_error = make_error(ErrorCode::InvalidArgument,
                                            "frame " + std::to_string(idx) +
                                                " of the IVF file runs past its end");
                    break;
                }
                if (has_last_pts && pts <= last_pts_raw) {
                    scan_error =
                        make_error(ErrorCode::InvalidArgument,
                                   "frame " + std::to_string(idx) +
                                       " of the IVF file doesn't come after the one before it");
                    break;
                }
                auto kp = probe_is_key_frame(src, payload_offset, frame_size);
                if (!kp) {
                    if (kp.error().code == ErrorCode::Conflict) {
                        was_cancelled = true;
                        break;
                    }
                    scan_error = kp.error();
                    break;
                }
                if (idx == 0 && !kp.value()) {
                    scan_error = make_error(
                        ErrorCode::InvalidArgument,
                        "the IVF file's first frame isn't a key frame, so it can't be decoded");
                    break;
                }
                if (!has_first_video) {
                    has_first_video = true;
                    first_pts_raw = pts;
                    first_pts_ticks = static_cast<std::int64_t>(pts);
                }
                has_last_pts = true;
                last_pts_raw = pts;
                last_pts_ticks = static_cast<std::int64_t>(pts);
                new_ivf_offsets.push_back(offset);
                new_frames.push_back(detail::StreamFrameEntry{
                    .pts = pts, .pts_ticks = static_cast<std::int64_t>(pts), .key = kp.value()});
                if (kp.value()) {
                    new_keys.push_back(detail::StreamKeyframeEntry{
                        .frame_index = idx,
                        .pts = pts - first_pts_raw,
                        .pts_ticks = static_cast<std::int64_t>(pts),
                        .cursor = detail::StreamPacketCursor{.block_offset = offset,
                                                             .next_elem_offset =
                                                                 payload_offset + frame_size,
                                                             .video_frame_index = idx,
                                                             .video_frame_index_valid = true},
                    });
                }
                next_offset_out = payload_offset + frame_size;
                offset = next_offset_out;
                ++idx;

                if (!to_eof) {
                    if (target_index.has_value() && idx > *target_index) {
                        break;
                    }
                    if (target_seconds.has_value() && video.rate > 0) {
                        const double last_t = static_cast<double>(pts - first_pts_raw) *
                                              static_cast<double>(video.scale) /
                                              static_cast<double>(video.rate);
                        if (last_t > *target_seconds) {
                            break;
                        }
                    }
                }
                if (new_frames.size() >= kPublishBatchSize) {
                    if (auto err = flush_batch(false); err) {
                        scan_error = *err;
                        break;
                    }
                }
            }
            video.stream_index->scan_ivf_offset = offset;
            scanner_bytes = src.buffer_bytes();
        }
        if (hit_eof || scan_error.has_value()) {
            video.stream_index->scan_ivf_src.reset();
            video.stream_index->cached_scanner_bytes.store(0, std::memory_order_relaxed);
        } else {
            video.stream_index->cached_scanner_bytes.store(scanner_bytes,
                                                           std::memory_order_relaxed);
        }
    } else {
        if (!video.stream_index->scan_demux) {
            if (!video.open_stream) {
                return make_error(ErrorCode::InvalidArgument, "the video has no stream");
            }
            auto opened = video.open_stream();
            if (!opened) {
                const std::lock_guard<std::mutex> lock(video.stream_index->mutex);
                video.stream_index->error = opened.error();
                video.stream_index->update_cached_locked();
                return opened.error();
            }
            auto impl = detail::DemuxInternals::make_impl(std::move(opened).value());
            impl->src.set_refill_limit(kHeaderOnlyBufferSize);
            if (auto ok = impl->open_matroska(cancel); !ok) {
                if (ok.error().code == ErrorCode::Conflict) {
                    return ok.error();
                }
                const std::lock_guard<std::mutex> lock(video.stream_index->mutex);
                video.stream_index->error = ok.error();
                video.stream_index->update_cached_locked();
                return ok.error();
            }
            if (base_frame_count > 0 && snap.next_offset > 0) {
                std::uint64_t start_cluster = impl->file.first_cluster_offset;
                std::size_t start_vf = 0;
                {
                    const std::lock_guard<std::mutex> lock(video.stream_index->mutex);
                    if (!video.stream_index->video_clusters.empty()) {
                        const auto cit = std::ranges::upper_bound(
                            video.stream_index->video_clusters, base_frame_count, {},
                            &detail::StreamClusterAnchor::first_video_frame);
                        if (cit != video.stream_index->video_clusters.begin()) {
                            const auto& c = *std::prev(cit);
                            start_cluster = c.offset;
                            start_vf = c.first_video_frame;
                        }
                    }
                }
                static_cast<void>(impl->seek_cluster(start_cluster, start_vf, true));
                while (impl->video_frame_cursor < base_frame_count) {
                    if (cancel.cancelled()) {
                        return make_error(ErrorCode::Conflict, "decode cancelled");
                    }
                    if (impl->pending_cursor >= impl->pending.size()) {
                        auto filled = impl->fill_next_block_headers(cancel);
                        if (!filled) {
                            if (filled.error().code == ErrorCode::Conflict) {
                                return filled.error();
                            }
                            scan_error = filled.error();
                            break;
                        }
                        if (!filled.value()) {
                            hit_eof = true;
                            break;
                        }
                    }
                    while (impl->pending_cursor < impl->pending.size() &&
                           impl->video_frame_cursor < base_frame_count) {
                        if (impl->pending[impl->pending_cursor].is_video) {
                            ++impl->video_frame_cursor;
                        }
                        ++impl->pending_cursor;
                    }
                }
            }
            if (!scan_error && !hit_eof) {
                video.stream_index->scan_demux = detail::DemuxInternals::wrap(std::move(impl));
            }
        }

        if (video.stream_index->scan_demux) {
            auto& impl = detail::DemuxInternals::impl(*video.stream_index->scan_demux);
            BufferedSource::CancelGuard const guard(impl.src, cancel);
            std::size_t idx = base_frame_count;
            bool target_met = false;
            while (!scan_error && !hit_eof && !was_cancelled && !target_met) {
                if (cancel.cancelled()) {
                    was_cancelled = true;
                    break;
                }
                if (impl.pending_cursor >= impl.pending.size()) {
                    auto filled = impl.fill_next_block_headers(cancel);
                    if (!filled) {
                        if (filled.error().code == ErrorCode::Conflict) {
                            was_cancelled = true;
                            break;
                        }
                        scan_error = filled.error();
                        break;
                    }
                    if (!filled.value()) {
                        if (idx == 0) {
                            scan_error = make_error(ErrorCode::InvalidArgument,
                                                    "the file's video track has no frames");
                        } else {
                            hit_eof = true;
                        }
                        break;
                    }
                }
                while (impl.pending_cursor < impl.pending.size()) {
                    if (cancel.cancelled()) {
                        was_cancelled = true;
                        break;
                    }
                    const SubPacket& sub = impl.pending[impl.pending_cursor];
                    if (!sub.is_video) {
                        ++impl.pending_cursor;
                        continue;
                    }
                    if (!has_first_video) {
                        has_first_video = true;
                        first_pts_ticks = sub.pts_ticks;
                        first_pts_raw = 0;
                    }
                    if (sub.pts_ticks < first_pts_ticks ||
                        (has_last_pts && sub.pts_ticks < last_pts_ticks)) {
                        scan_error = make_error(ErrorCode::InvalidArgument,
                                                "frame " + std::to_string(idx) +
                                                    " of the file comes before the one before it");
                        break;
                    }
                    auto kp = probe_is_key_frame(impl.src, sub.offset, sub.size);
                    if (!kp) {
                        if (kp.error().code == ErrorCode::Conflict) {
                            was_cancelled = true;
                            break;
                        }
                        scan_error = kp.error();
                        break;
                    }
                    if (idx == 0 && !kp.value()) {
                        scan_error = make_error(
                            ErrorCode::InvalidArgument,
                            "the file's first frame isn't a key frame, so it can't be decoded");
                        break;
                    }
                    const auto rel_pts =
                        static_cast<std::uint64_t>(sub.pts_ticks - first_pts_ticks);
                    if (!impl.cluster_recorded_first_video) {
                        impl.cluster_recorded_first_video = true;
                        upsert_cluster_anchor(new_clusters, impl.cluster_offset, impl.cluster_ticks,
                                              idx);
                    }
                    if (kp.value()) {
                        new_keys.push_back(detail::StreamKeyframeEntry{
                            .frame_index = idx,
                            .pts = rel_pts,
                            .pts_ticks = sub.pts_ticks,
                            .cursor = impl.cursor_for_sub(sub, idx, true),
                        });
                    }
                    has_last_pts = true;
                    last_pts_ticks = sub.pts_ticks;
                    last_pts_raw = rel_pts;
                    new_frames.push_back(detail::StreamFrameEntry{
                        .pts = rel_pts, .pts_ticks = sub.pts_ticks, .key = kp.value()});
                    next_offset_out = sub.next_elem_offset;
                    ++impl.pending_cursor;
                    ++idx;

                    if (!to_eof) {
                        if (target_index.has_value() && idx > *target_index) {
                            target_met = true;
                            break;
                        }
                        if (target_seconds.has_value() && video.rate > 0) {
                            const double last_t = static_cast<double>(rel_pts) *
                                                  static_cast<double>(video.scale) /
                                                  static_cast<double>(video.rate);
                            if (last_t > *target_seconds) {
                                target_met = true;
                                break;
                            }
                        }
                    }
                    if (new_frames.size() >= kPublishBatchSize) {
                        if (auto err = flush_batch(false); err) {
                            scan_error = *err;
                            break;
                        }
                    }
                }
            }
        }
    }

    if (video.container == VideoFile::Container::Matroska) {
        if (hit_eof || scan_error.has_value()) {
            video.stream_index->scan_demux.reset();
            video.stream_index->cached_scanner_bytes.store(0, std::memory_order_relaxed);
        } else if (video.stream_index->scan_demux) {
            video.stream_index->cached_scanner_bytes.store(
                detail::DemuxInternals::index_bytes(*video.stream_index->scan_demux),
                std::memory_order_relaxed);
        }
    }
    if (auto err = flush_batch(true); err) {
        return *err;
    }
    if (was_cancelled) {
        return make_error(ErrorCode::Conflict, "decode cancelled");
    }
    return {};
}

}

namespace detail {

Result<std::size_t> ensure_video_index_through(const VideoFile& video, std::size_t target_index,
                                               DecodeCancel cancel) {
    if (!video.frames.empty()) {
        if (target_index >= video.frames.size()) {
            return make_error(ErrorCode::InvalidArgument,
                              "the video has " + std::to_string(video.frames.size()) +
                                  " frames, not " + std::to_string(target_index + 1));
        }
        return video.frames.size();
    }
    if (!video.stream_index || !video.is_streamed()) {
        return std::size_t{0};
    }
    auto res = scan_video_index_range(video, target_index, std::nullopt, false, cancel);
    if (!res) {
        return res.error();
    }
    const std::lock_guard<std::mutex> lock(video.stream_index->mutex);
    if (const auto& err = video.stream_index->error; err.has_value()) {
        return err.value();
    }
    if (target_index >= video.stream_index->frames.size()) {
        return make_error(ErrorCode::InvalidArgument,
                          "the video has " + std::to_string(video.stream_index->frames.size()) +
                              " frames, not " + std::to_string(target_index + 1));
    }
    return video.stream_index->frames.size();
}

Result<std::size_t> ensure_video_index_to_eof(const VideoFile& video, DecodeCancel cancel) {
    if (!video.frames.empty()) {
        return video.frames.size();
    }
    if (!video.stream_index || !video.is_streamed()) {
        return std::size_t{0};
    }
    auto res = scan_video_index_range(video, std::nullopt, std::nullopt, true, cancel);
    if (!res) {
        return res.error();
    }
    const std::lock_guard<std::mutex> lock(video.stream_index->mutex);
    if (const auto& err = video.stream_index->error; err.has_value()) {
        return err.value();
    }
    return video.stream_index->frames.size();
}

std::optional<std::size_t> known_video_frame_count(const VideoFile& video) noexcept {
    if (!video.frames.empty()) {
        return video.frames.size();
    }
    if (!video.stream_index || !video.is_streamed()) {
        return std::nullopt;
    }
    if (video.stream_index->cached_complete.load(std::memory_order_acquire)) {
        return video.stream_index->cached_frame_count.load(std::memory_order_acquire);
    }
    return std::nullopt;
}

bool has_cached_video_frames(const VideoFile& video) noexcept {
    if (!video.frames.empty()) {
        return true;
    }
    if (!video.stream_index || !video.is_streamed()) {
        return false;
    }
    return video.stream_index->cached_frame_count.load(std::memory_order_acquire) > 0;
}

std::optional<double> known_video_length(const VideoFile& video) noexcept {
    if (video.duration > 0.0) {
        return video.duration;
    }
    if (!video.frames.empty()) {
        if (video.rate == 0) {
            return std::nullopt;
        }
        const std::uint64_t last = video.frames.back().pts;
        const std::uint64_t before =
            video.frames.size() > 1 ? video.frames[video.frames.size() - 2].pts : last - 1;
        const std::uint64_t end = last + std::max<std::uint64_t>(last - before, 1);
        return static_cast<double>(end - video.frames.front().pts) *
               static_cast<double>(video.scale) / static_cast<double>(video.rate);
    }
    if (!video.stream_index || !video.is_streamed()) {
        return std::nullopt;
    }
    if (video.stream_index->cached_complete.load(std::memory_order_acquire)) {
        const double len = video.stream_index->cached_length.load(std::memory_order_acquire);
        if (len > 0.0) {
            return len;
        }
    }
    return std::nullopt;
}

Result<std::size_t> resolve_video_key_start(const VideoFile& video, std::size_t target_index,
                                            DecodeCancel cancel) {
    if (!video.frames.empty()) {
        std::size_t key = std::min(target_index, video.frames.size() - 1);
        while (key > 0 && !video.frames[key].key) {
            --key;
        }
        return key;
    }
    if (!video.stream_index || !video.is_streamed()) {
        return std::size_t{0};
    }
    auto res = ensure_video_index_through(video, target_index, cancel);
    if (!res) {
        return res.error();
    }
    const std::lock_guard<std::mutex> lock(video.stream_index->mutex);
    if (!video.stream_index->keyframes.empty()) {
        const auto kit = std::ranges::upper_bound(video.stream_index->keyframes, target_index, {},
                                                  &detail::StreamKeyframeEntry::frame_index);
        if (kit != video.stream_index->keyframes.begin()) {
            return std::prev(kit)->frame_index;
        }
    }
    return std::size_t{0};
}

Result<std::size_t> resolve_video_frame_at(const VideoFile& video, double seconds,
                                           DecodeCancel cancel) {
    if (cancel.cancelled()) {
        return make_error(ErrorCode::Conflict, "decode cancelled");
    }
    const double clamped = std::max(0.0, seconds);
    if (!video.frames.empty()) {
        if (video.rate == 0) {
            return std::size_t{0};
        }
        const std::uint64_t start = video.frames.front().pts;
        const auto it = std::upper_bound(video.frames.begin() + 1, video.frames.end(), clamped,
                                         [&](double sec, const VideoFile::Frame& f) {
                                             const double t = static_cast<double>(f.pts - start) *
                                                              video.scale / video.rate;
                                             return t > sec;
                                         });
        return static_cast<std::size_t>((it - video.frames.begin()) - 1);
    }
    if (video.stream_index && video.is_streamed() && video.rate > 0) {
        auto res = scan_video_index_range(video, std::nullopt, clamped, false, cancel);
        if (!res) {
            return res.error();
        }
        const std::lock_guard<std::mutex> lock(video.stream_index->mutex);
        if (const auto& err = video.stream_index->error; err.has_value()) {
            return err.value();
        }
        const auto& entries = video.stream_index->frames;
        if (entries.empty()) {
            return std::size_t{0};
        }
        const std::uint64_t start = entries.front().pts;
        const auto it = std::upper_bound(entries.begin() + 1, entries.end(), clamped,
                                         [&](double sec, const detail::StreamFrameEntry& e) {
                                             const double t = static_cast<double>(e.pts - start) *
                                                              video.scale / video.rate;
                                             return t > sec;
                                         });
        return static_cast<std::size_t>((it - entries.begin()) - 1);
    }
    return std::size_t{0};
}

std::optional<Error> video_index_error(const VideoFile& video) {
    if (!video.stream_index) {
        return std::nullopt;
    }
    const std::lock_guard<std::mutex> lock(video.stream_index->mutex);
    return video.stream_index->error;
}

std::optional<double> cached_audio_duration(const VideoFile& video,
                                            std::size_t track_index) noexcept {
    if (!video.stream_index) {
        return std::nullopt;
    }
    const std::lock_guard<std::mutex> lock(video.stream_index->mutex);
    if (track_index < video.stream_index->audio.size() &&
        video.stream_index->audio[track_index].complete) {
        return video.stream_index->audio[track_index].duration;
    }
    return std::nullopt;
}

Result<StreamAudioIndex> ensure_audio_index(const VideoFile& video, std::size_t track_index) {
    if (track_index >= video.audio.size()) {
        return make_error(ErrorCode::InvalidArgument, "audio track index out of range");
    }
    if (video.stream_index) {
        const std::lock_guard<std::mutex> lock(video.stream_index->mutex);
        if (track_index < video.stream_index->audio.size()) {
            const auto& cached = video.stream_index->audio[track_index];
            if (cached.error) {
                return *cached.error;
            }
            if (cached.complete) {
                return cached;
            }
        }
    }

    const AudioTrack& track = video.audio[track_index];
    StreamAudioIndex built;
    if (video.container == VideoFile::Container::Ivf) {
        built.complete = true;
        return built;
    }

    auto demux_res = DemuxStream::open(video);
    if (!demux_res) {
        if (video.stream_index) {
            const std::lock_guard<std::mutex> lock(video.stream_index->mutex);
            if (video.stream_index->audio.size() <= track_index) {
                video.stream_index->audio.resize(track_index + 1);
            }
            video.stream_index->audio[track_index].error = demux_res.error();
        }
        return demux_res.error();
    }
    auto& impl = detail::DemuxInternals::impl(*demux_res.value());
    impl.src.set_refill_limit(kHeaderOnlyBufferSize);
    const bool is_opus = track.codec == AudioTrack::Codec::Opus;
    const bool is_pcm =
        track.codec == AudioTrack::Codec::Pcm || track.codec == AudioTrack::Codec::Float;
    const std::size_t frame_bytes = is_pcm
                                        ? (static_cast<std::size_t>(std::max(0, track.bits) / 8) *
                                           static_cast<std::size_t>(std::max(0, track.channels)))
                                        : 0;
    const auto pre_skip = static_cast<std::uint64_t>(std::max<std::int64_t>(0, track.pre_skip));
    const std::uint64_t stride = is_opus ? kOpusAnchorStrideSamples : kPcmAnchorStrideFrames;

    std::uint64_t raw_samples = 0;
    std::uint64_t pkt_index = 0;
    std::uint64_t last_anchor_raw = 0;
    bool have_first = false;
    std::uint64_t last_cluster = 0;

    for (;;) {
        if (impl.pending_cursor >= impl.pending.size()) {
            auto filled = impl.fill_next_block_headers();
            if (!filled) {
                if (video.stream_index) {
                    const std::lock_guard<std::mutex> lock(video.stream_index->mutex);
                    if (video.stream_index->audio.size() <= track_index) {
                        video.stream_index->audio.resize(track_index + 1);
                    }
                    video.stream_index->audio[track_index].error = filled.error();
                }
                return filled.error();
            }
            if (!filled.value()) {
                break;
            }
        }
        while (impl.pending_cursor < impl.pending.size()) {
            const SubPacket& sub = impl.pending[impl.pending_cursor++];
            if (sub.is_video || sub.track_index != track_index) {
                continue;
            }
            std::uint64_t out_before = raw_samples;
            if (is_opus) {
                out_before = raw_samples > pre_skip ? raw_samples - pre_skip : 0;
            }
            if (!have_first || impl.cluster_offset != last_cluster ||
                (raw_samples - last_anchor_raw) >= stride) {
                have_first = true;
                last_cluster = impl.cluster_offset;
                last_anchor_raw = raw_samples;
                built.anchors.push_back(StreamAudioAnchor{
                    .raw_sample_ordinal = raw_samples,
                    .out_sample_ordinal = out_before,
                    .packet_index = pkt_index,
                    .pts_ticks = sub.pts_ticks,
                    .cursor = impl.cursor_for_sub(sub, 0, false),
                });
            }
            if (is_opus) {
                auto pkt_samples_res = probe_opus_packet_samples(impl.src, sub.offset, sub.size);
                if (!pkt_samples_res) {
                    if (video.stream_index) {
                        const std::lock_guard<std::mutex> lock(video.stream_index->mutex);
                        if (video.stream_index->audio.size() <= track_index) {
                            video.stream_index->audio.resize(track_index + 1);
                        }
                        video.stream_index->audio[track_index].error = pkt_samples_res.error();
                    }
                    return pkt_samples_res.error();
                }
                const int pkt_samples = pkt_samples_res.value();
                if (sub.size > 0 && pkt_samples == 0) {
                    Error err = make_error(ErrorCode::InvalidArgument,
                                           "the video's Opus packet " + std::to_string(pkt_index) +
                                               " has an invalid header");
                    if (video.stream_index) {
                        const std::lock_guard<std::mutex> lock(video.stream_index->mutex);
                        if (video.stream_index->audio.size() <= track_index) {
                            video.stream_index->audio.resize(track_index + 1);
                        }
                        video.stream_index->audio[track_index].error = err;
                    }
                    return err;
                }
                const auto padding = static_cast<std::int64_t>(
                    ((sub.discard_padding * 48000) + 500000000) / 1000000000);
                const auto kept = static_cast<std::uint64_t>(std::max<std::int64_t>(
                    0, pkt_samples - std::min<std::int64_t>(padding, pkt_samples)));
                raw_samples += kept;
            } else if (is_pcm && frame_bytes > 0) {
                raw_samples += sub.size / frame_bytes;
            }
            ++pkt_index;
        }
    }

    built.raw_samples = raw_samples;
    if (is_opus) {
        built.total_frames = raw_samples > pre_skip ? raw_samples - pre_skip : 0;
        built.duration = static_cast<double>(built.total_frames) / 48000.0;
    } else if (is_pcm && track.sample_rate > 0) {
        built.total_frames = raw_samples;
        built.duration =
            static_cast<double>(built.total_frames) / static_cast<double>(track.sample_rate);
    }
    built.complete = true;

    if (video.stream_index) {
        const std::lock_guard<std::mutex> lock(video.stream_index->mutex);
        if (video.stream_index->audio.size() <= track_index) {
            video.stream_index->audio.resize(track_index + 1);
        }
        video.stream_index->audio[track_index] = built;
        video.stream_index->update_cached_locked();
    }
    return built;
}

Result<std::unique_ptr<DemuxStream>> open_demux_stream(const VideoFile& video,
                                                       DecodeCancel cancel) {
    if (cancel.cancelled()) {
        return make_error(ErrorCode::Conflict, "decode cancelled");
    }
    if (video.is_streamed()) {
        auto stream = video.open_stream();
        if (!stream) {
            return stream.error();
        }
        auto impl = DemuxInternals::make_impl(std::move(stream).value());
        if (auto ok = impl->open_auto(video.container, cancel); !ok) {
            return ok.error();
        }
        impl->file.stream_index = video.stream_index;
        return DemuxInternals::wrap(std::move(impl));
    }
    return DemuxStream::open(video);
}

Result<void> demux_seek_video_frame(DemuxStream& demux, std::size_t index, DecodeCancel cancel) {
    auto& impl = DemuxInternals::impl(demux);
    if (impl.file.container == VideoFile::Container::Ivf) {
        return impl.seek_video_frame_ivf(index, cancel);
    }
    return impl.seek_video_frame_matroska(index, cancel);
}

Result<bool> demux_read_next_packet(DemuxStream& demux, DemuxPacket& out, PacketFilter filter,
                                    std::optional<std::size_t> audio_track, DecodeCancel cancel) {
    auto& impl = DemuxInternals::impl(demux);
    BufferedSource::CancelGuard const guard(impl.src, cancel);
    if (impl.src.is_cancelled()) {
        return make_error(ErrorCode::Conflict, "decode cancelled");
    }
    if (impl.file.container == VideoFile::Container::Ivf) {
        return impl.read_next_ivf(out, filter);
    }
    return impl.read_next_matroska(out, filter, audio_track);
}

Result<void> demux_restore_cursor(DemuxStream& demux, const StreamPacketCursor& cursor) {
    return DemuxInternals::impl(demux).restore_cursor(cursor);
}

Result<void> demux_seek_cluster(DemuxStream& demux, std::uint64_t cluster_offset,
                                std::size_t video_frame_index, bool video_frame_index_valid) {
    return DemuxInternals::impl(demux).seek_cluster(cluster_offset, video_frame_index,
                                                    video_frame_index_valid);
}

}

VideoFile::StreamIndex::~StreamIndex() = default;

std::size_t VideoFile::index_bytes() const noexcept {
    return stream_index ? stream_index->cached_bytes.load(std::memory_order_relaxed) : 0;
}

bool VideoFile::is_index_complete() const noexcept {
    if (!is_streamed()) {
        return true;
    }
    return stream_index && stream_index->cached_complete.load(std::memory_order_acquire);
}

std::size_t VideoFile::total_frames() const {
    if (!frames.empty()) {
        return frames.size();
    }
    if (stream_index && is_streamed()) {
        auto res = detail::ensure_video_index_to_eof(*this);
        if (!res) {
            return 0;
        }
        return res.value();
    }
    return frame_count;
}

bool VideoFile::is_key_frame_at(std::size_t index) const {
    if (!frames.empty()) {
        return index < frames.size() && frames[index].key;
    }
    if (stream_index && is_streamed()) {
        auto res = detail::ensure_video_index_through(*this, index);
        if (!res) {
            return false;
        }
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
    if (stream_index && is_streamed() && rate > 0) {
        static_cast<void>(scan_video_index_range(*this, index, std::nullopt, false, {}));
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
    if (stream_index && is_streamed() && rate > 0) {
        auto res = detail::ensure_video_index_to_eof(*this);
        if (!res) {
            return 0.0;
        }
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

std::optional<std::size_t> VideoFile::try_frame_at_cached(double seconds) const noexcept {
    const double clamped = std::max(0.0, seconds);
    if (!frames.empty()) {
        if (rate == 0) {
            return std::size_t{0};
        }
        const std::uint64_t start = frames.front().pts;
        const auto it = std::upper_bound(
            frames.begin() + 1, frames.end(), clamped, [&](double sec, const Frame& f) {
                const double t = static_cast<double>(f.pts - start) * scale / rate;
                return t > sec;
            });
        return static_cast<std::size_t>((it - frames.begin()) - 1);
    }
    if (stream_index && is_streamed() && rate > 0) {
        const std::unique_lock<std::mutex> lock(stream_index->mutex, std::try_to_lock);
        if (!lock.owns_lock() || stream_index->error.has_value()) {
            return std::nullopt;
        }
        const auto& entries = stream_index->frames;
        if (entries.empty()) {
            return std::nullopt;
        }
        const std::uint64_t start = entries.front().pts;
        if (!stream_index->complete) {
            const double last_t = static_cast<double>(entries.back().pts - start) * scale / rate;
            if (!(last_t > clamped)) {
                return std::nullopt;
            }
        }
        const auto it = std::upper_bound(entries.begin() + 1, entries.end(), clamped,
                                         [&](double sec, const detail::StreamFrameEntry& e) {
                                             const double t =
                                                 static_cast<double>(e.pts - start) * scale / rate;
                                             return t > sec;
                                         });
        return static_cast<std::size_t>((it - entries.begin()) - 1);
    }
    return std::size_t{0};
}

std::size_t VideoFile::frame_at(double seconds) const {
    if (!frames.empty()) {
        if (rate == 0) {
            return 0;
        }
        const std::uint64_t start = frames.front().pts;
        const auto it = std::upper_bound(
            frames.begin() + 1, frames.end(), seconds, [&](double sec, const Frame& f) {
                const double t = static_cast<double>(f.pts - start) * scale / rate;
                return t > sec;
            });
        return static_cast<std::size_t>((it - frames.begin()) - 1);
    }
    if (stream_index && is_streamed() && rate > 0) {
        static_cast<void>(
            scan_video_index_range(*this, std::nullopt, std::max(0.0, seconds), false, {}));
        const std::lock_guard<std::mutex> lock(stream_index->mutex);
        const auto& entries = stream_index->frames;
        if (entries.empty()) {
            return 0;
        }
        const std::uint64_t start = entries.front().pts;
        const auto it = std::upper_bound(entries.begin() + 1, entries.end(), seconds,
                                         [&](double sec, const detail::StreamFrameEntry& e) {
                                             const double t =
                                                 static_cast<double>(e.pts - start) * scale / rate;
                                             return t > sec;
                                         });
        return static_cast<std::size_t>((it - entries.begin()) - 1);
    }
    return 0;
}

#ifdef SLASH_VIDEO_TEST_HOOKS
namespace detail {
std::unique_lock<std::mutex> lock_stream_index_for_testing(const VideoFile& file) {
    if (!file.stream_index) {
        return {};
    }
    return std::unique_lock<std::mutex>(file.stream_index->mutex);
}
}
#endif

}
