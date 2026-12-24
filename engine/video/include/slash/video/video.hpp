#pragma once

#include "slash/asset/assets.hpp"
#include "slash/core/result.hpp"
#include "slash/render/device.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#ifdef SLASH_VIDEO_TEST_HOOKS
#include <mutex>
#endif
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::world {
class World;
}

namespace slash::video {

struct AudioTrack {
    enum class Codec : std::uint8_t {
        Pcm,
        Float,
        Opus,
        Other,
    };
    struct Packet {
        std::size_t offset = 0;
        std::size_t size = 0;
        std::int64_t discard_padding = 0;
    };

    Codec codec = Codec::Other;
    std::string codec_id;
    std::string name;
    std::string language;
    int sample_rate = 0;
    int channels = 0;
    int bits = 0;
    std::int64_t pre_skip = 0;
    std::uint64_t track_number = 0;
    std::size_t private_offset = 0;
    std::size_t private_size = 0;
    std::vector<std::uint8_t> codec_private;
    std::vector<Packet> packets;
};

[[nodiscard]] std::uint64_t next_video_identity() noexcept;

struct VideoFile {
    enum class Container : std::uint8_t { Unknown, Ivf, Matroska };

    struct Frame {
        std::size_t offset = 0;
        std::size_t size = 0;
        std::uint64_t pts = 0;
        bool key = false;
    };

    struct CuePoint {
        std::uint64_t pts = 0;
        std::uint64_t cluster_offset = 0;
    };

    struct StreamIndex;

    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t rate = 0;
    std::uint32_t scale = 0;
    std::vector<Frame> frames;
    std::vector<std::uint8_t> data;
    std::vector<std::uint8_t> config;
    double duration = 0.0;
    std::vector<AudioTrack> audio;
    Container container = Container::Unknown;
    std::uint64_t file_bytes = 0;
    std::size_t frame_count = 0;
    std::uint64_t first_cluster_offset = 0;
    std::int64_t first_pts_ticks = 0;
    bool has_first_pts = false;
    std::uint64_t segment_data_offset = 0;
    std::uint64_t segment_data_end = 0;
    std::vector<CuePoint> cues;
    std::function<Result<std::unique_ptr<platform::ReadStream>>()> open_stream;
    std::size_t opener_bytes = 0;
    std::shared_ptr<StreamIndex> stream_index;
    std::uint64_t identity = next_video_identity();

    VideoFile() = default;
    VideoFile(const VideoFile& other)
        : width(other.width), height(other.height), rate(other.rate), scale(other.scale),
          frames(other.frames), data(other.data), config(other.config), duration(other.duration),
          audio(other.audio), container(other.container), file_bytes(other.file_bytes),
          frame_count(other.frame_count), first_cluster_offset(other.first_cluster_offset),
          first_pts_ticks(other.first_pts_ticks), has_first_pts(other.has_first_pts),
          segment_data_offset(other.segment_data_offset), segment_data_end(other.segment_data_end),
          cues(other.cues), open_stream(other.open_stream), opener_bytes(other.opener_bytes),
          stream_index(other.stream_index), identity(next_video_identity()) {}
    VideoFile& operator=(const VideoFile& other) {
        if (this != &other) {
            width = other.width;
            height = other.height;
            rate = other.rate;
            scale = other.scale;
            frames = other.frames;
            data = other.data;
            config = other.config;
            duration = other.duration;
            audio = other.audio;
            container = other.container;
            file_bytes = other.file_bytes;
            frame_count = other.frame_count;
            first_cluster_offset = other.first_cluster_offset;
            first_pts_ticks = other.first_pts_ticks;
            has_first_pts = other.has_first_pts;
            segment_data_offset = other.segment_data_offset;
            segment_data_end = other.segment_data_end;
            cues = other.cues;
            open_stream = other.open_stream;
            opener_bytes = other.opener_bytes;
            stream_index = other.stream_index;
            identity = next_video_identity();
        }
        return *this;
    }
    VideoFile(VideoFile&&) noexcept = default;
    VideoFile& operator=(VideoFile&&) noexcept = default;
    ~VideoFile() = default;

    [[nodiscard]] bool is_streamed() const noexcept {
        return data.empty() && static_cast<bool>(open_stream);
    }
    [[nodiscard]] std::size_t total_frames() const;
    [[nodiscard]] bool is_key_frame_at(std::size_t index) const;
    [[nodiscard]] double frame_time(std::size_t index) const;
    [[nodiscard]] double length() const;
    [[nodiscard]] std::size_t frame_at(double seconds) const;
    [[nodiscard]] std::optional<std::size_t> try_frame_at_cached(double seconds) const noexcept;
    [[nodiscard]] std::size_t index_bytes() const noexcept;
    [[nodiscard]] bool is_index_complete() const noexcept;
};

struct DemuxPacket {
    enum class Kind : std::uint8_t { Video, Audio };
    Kind kind = Kind::Video;
    std::size_t track_index = 0;
    std::size_t video_frame_index = 0;
    std::uint64_t pts = 0;
    std::int64_t pts_ticks = 0;
    std::int64_t discard_padding = 0;
    bool key = false;
    std::vector<std::uint8_t> data;
};

enum class PacketFilter : std::uint8_t { All, VideoOnly, AudioOnly };

namespace detail {
struct DemuxInternals;
}

class DemuxStream {
public:
    [[nodiscard]] static Result<std::unique_ptr<DemuxStream>>
    open(std::unique_ptr<platform::ReadStream> stream,
         VideoFile::Container hint = VideoFile::Container::Unknown);
    [[nodiscard]] static Result<std::unique_ptr<DemuxStream>>
    open(std::shared_ptr<const VideoFile> video);
    [[nodiscard]] static Result<std::unique_ptr<DemuxStream>> open(const VideoFile& video);
    static Result<std::unique_ptr<DemuxStream>> open(const VideoFile&&) = delete;
    ~DemuxStream();
    DemuxStream(const DemuxStream&) = delete;
    DemuxStream& operator=(const DemuxStream&) = delete;
    DemuxStream(DemuxStream&&) noexcept;
    DemuxStream& operator=(DemuxStream&&) noexcept;

    [[nodiscard]] const VideoFile& header() const noexcept;
    [[nodiscard]] bool eof() const noexcept;
    [[nodiscard]] std::size_t packet_buffer_bytes() const noexcept;
    [[nodiscard]] std::size_t index_bytes() const noexcept;

    Result<bool> read_next_packet(DemuxPacket& out, PacketFilter filter = PacketFilter::All,
                                  std::optional<std::size_t> audio_track = std::nullopt);
    Result<void> seek_time(double seconds);
    Result<void> seek_video_frame(std::size_t index);
    Result<void> seek_audio_time(std::size_t track_index, double seconds);

private:
    friend struct detail::DemuxInternals;
    struct Impl;
    explicit DemuxStream(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

[[nodiscard]] Result<VideoFile> probe_stream(std::unique_ptr<platform::ReadStream> stream,
                                             std::string_view path);

class AudioStream {
public:
    [[nodiscard]] static Result<std::unique_ptr<AudioStream>>
    open(std::shared_ptr<const VideoFile> video, std::size_t track);
    ~AudioStream();
    AudioStream(const AudioStream&) = delete;
    AudioStream& operator=(const AudioStream&) = delete;
    AudioStream(AudioStream&&) noexcept;
    AudioStream& operator=(AudioStream&&) noexcept;

    [[nodiscard]] int sample_rate() const noexcept;
    [[nodiscard]] int channels() const noexcept;
    [[nodiscard]] double length() const noexcept;
    [[nodiscard]] bool eof() const noexcept;
    [[nodiscard]] std::size_t buffer_bytes() const noexcept;

    Result<void> seek(double seconds);
    Result<void> seek_frame(std::uint64_t target_frame);
    Result<std::size_t> read(std::span<float> out_interleaved);

private:
    struct Impl;
    explicit AudioStream(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

[[nodiscard]] Result<VideoFile> read_ivf(std::span<const std::uint8_t> bytes);
[[nodiscard]] std::vector<std::uint8_t>
write_ivf(std::uint32_t width, std::uint32_t height, std::uint32_t rate, std::uint32_t scale,
          std::span<const std::vector<std::uint8_t>> frames);
[[nodiscard]] Result<VideoFile> read_matroska(std::span<const std::uint8_t> bytes);

struct PcmAudio {
    int sample_rate = 48000;
    int channels = 2;
    std::vector<std::int16_t> samples;
};
struct OpusAudio {
    int channels = 2;
    int pre_skip = 0;
    int end_padding = 0;
    std::vector<std::uint8_t> head;
    std::vector<std::vector<std::uint8_t>> packets;
};
[[nodiscard]] Result<OpusAudio> encode_opus(const PcmAudio& audio, int bitrate = 96000);
[[nodiscard]] std::vector<std::uint8_t>
write_matroska(std::uint32_t width, std::uint32_t height, std::uint32_t rate, std::uint32_t scale,
               std::span<const std::vector<std::uint8_t>> frames, const PcmAudio* audio = nullptr,
               const OpusAudio* opus = nullptr);
struct DecodedAudio {
    int sample_rate = 0;
    int channels = 0;
    std::vector<float> samples;
};
[[nodiscard]] Result<DecodedAudio> decode_audio(const VideoFile& video, std::size_t track);

[[nodiscard]] bool is_key_frame(std::span<const std::uint8_t> temporal_unit);

enum class Matrix : std::uint8_t { Bt709, Bt601, Bt2020, Identity };

struct YuvPicture {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    int bits = 8;
    bool ss_x = true;
    bool ss_y = true;
    bool monochrome = false;
    bool full_range = false;
    Matrix matrix = Matrix::Bt709;
    const void* planes[3] = {nullptr, nullptr, nullptr};
    std::ptrdiff_t strides[2] = {0, 0};
};

struct YuvFrame {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    int bits = 8;
    bool ss_x = true;
    bool ss_y = true;
    bool monochrome = false;
    bool full_range = false;
    Matrix matrix = Matrix::Bt709;
    std::ptrdiff_t strides[2] = {0, 0};
    std::vector<std::uint8_t> y;
    std::vector<std::uint8_t> u;
    std::vector<std::uint8_t> v;

    [[nodiscard]] YuvPicture picture() const noexcept;
    [[nodiscard]] std::uint64_t bytes() const noexcept {
        return y.capacity() + u.capacity() + v.capacity();
    }
    [[nodiscard]] bool empty() const noexcept { return width == 0 || height == 0 || y.empty(); }
    void clear() noexcept {
        width = 0;
        height = 0;
        y.clear();
        u.clear();
        v.clear();
    }
};

void to_rgba(const YuvPicture& picture, render::Image& out);
struct Yuv420 {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> y;
    std::vector<std::uint8_t> u;
    std::vector<std::uint8_t> v;
};
[[nodiscard]] Yuv420 to_yuv420(const render::Image& image, Matrix matrix = Matrix::Bt709);

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_frame(const Yuv420& picture);
[[nodiscard]] Result<std::vector<std::uint8_t>>
encode_ivf(std::span<const render::Image> frames, std::uint32_t rate, std::uint32_t scale = 1);
[[nodiscard]] Result<std::vector<std::uint8_t>>
encode_matroska(std::span<const render::Image> frames, std::uint32_t rate, std::uint32_t scale = 1,
                const PcmAudio* audio = nullptr, const OpusAudio* opus = nullptr);

struct DecodeCancel {
    const std::atomic<std::uint64_t>* generation = nullptr;
    std::uint64_t expected = 0;

    [[nodiscard]] bool cancelled() const noexcept {
        return generation != nullptr && generation->load(std::memory_order_acquire) != expected;
    }
};

class Decoder {
public:
    explicit Decoder(int threads = 1);
    ~Decoder();
    Decoder(const Decoder&) = delete;
    Decoder& operator=(const Decoder&) = delete;

    Result<void> decode(const VideoFile& video, std::size_t index, render::Image& out,
                        DecodeCancel cancel = {});
    Result<void> decode_yuv(const VideoFile& video, std::size_t index, YuvFrame& out,
                            DecodeCancel cancel = {});
    [[nodiscard]] std::optional<std::size_t> decoded() const;
    [[nodiscard]] int threads() const;
    [[nodiscard]] std::uint64_t context_opens() const;
    [[nodiscard]] std::uint64_t flushes() const;
    [[nodiscard]] std::size_t buffer_bytes() const noexcept;

private:
    struct State;
    std::unique_ptr<State> state_;
};

[[nodiscard]] bool simd_enabled();

void add_asset_types(asset::Assets& assets);

void install(world::World& world, asset::Assets& assets);
void set_real_time(world::World& world, bool enabled);
[[nodiscard]] bool real_time(const world::World& world);

struct AudioClockQuery {
    std::string_view entity;
    std::string_view stream;
    std::uint64_t source_id = 0;
    std::uint64_t version = 0;
    int audio_track = 0;
    std::uint64_t seek_serial = 0;
    bool seek_pending = false;
};

struct AudioClock {
    double position = 0.0;
    bool active = false;
    bool paused = false;
    bool live = false;
    bool hold = false;
};
using AudioClockFn = std::function<AudioClock(const AudioClockQuery& query)>;
void set_audio_clock(world::World& world, AudioClockFn fn);

struct Shown {
    const render::Image* image = nullptr;
    const YuvFrame* yuv = nullptr;
    std::uint64_t generation = 0;
    std::uint64_t version = 0;
    std::size_t frame = 0;
    std::string error;
    bool player = false;

    [[nodiscard]] bool has_frame() const noexcept { return yuv != nullptr || image != nullptr; }
};
[[nodiscard]] Shown shown(const world::World& world, std::string_view entity,
                          bool materialize_image = true);
struct Playing {
    std::shared_ptr<const VideoFile> file;
    std::uint64_t version = 0;
    std::uint64_t seek_serial = 0;
};
[[nodiscard]] Playing playing(const world::World& world, std::string_view entity);
[[nodiscard]] double stream_length(const world::World& world, std::string_view entity);

inline constexpr std::string_view kTexturePrefix = "video:";

#ifdef SLASH_VIDEO_TEST_HOOKS
namespace detail {
struct WorkerInFlightHook {
    void (*fn)(void*) = nullptr;
    void* ctx = nullptr;
};
void set_worker_launch_fail_mask_for_testing(std::uint32_t mask) noexcept;
[[nodiscard]] std::uint32_t worker_launch_fail_hits_for_testing() noexcept;
void set_worker_in_flight_hook_for_testing(const WorkerInFlightHook* hook) noexcept;
void set_after_send_packet_hook_for_testing(void (*fn)(void*, std::size_t), void* ctx) noexcept;
[[nodiscard]] std::unique_lock<std::mutex> lock_stream_index_for_testing(const VideoFile& file);
}
#endif

}
