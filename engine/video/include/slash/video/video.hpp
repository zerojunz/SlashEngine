#pragma once

#include "slash/asset/assets.hpp"
#include "slash/core/result.hpp"
#include "slash/render/device.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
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
    std::size_t private_offset = 0;
    std::size_t private_size = 0;
    std::vector<Packet> packets;
};

[[nodiscard]] std::uint64_t next_video_identity() noexcept;

struct VideoFile {
    struct Frame {
        std::size_t offset = 0;
        std::size_t size = 0;
        std::uint64_t pts = 0;
        bool key = false;
    };

    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t rate = 0;
    std::uint32_t scale = 0;
    std::vector<Frame> frames;
    std::vector<std::uint8_t> data;
    std::vector<std::uint8_t> config;
    double duration = 0.0;
    std::vector<AudioTrack> audio;
    std::uint64_t identity = next_video_identity();

    VideoFile() = default;
    VideoFile(const VideoFile& other)
        : width(other.width), height(other.height), rate(other.rate), scale(other.scale),
          frames(other.frames), data(other.data), config(other.config), duration(other.duration),
          audio(other.audio), identity(next_video_identity()) {}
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
            identity = next_video_identity();
        }
        return *this;
    }
    VideoFile(VideoFile&&) noexcept = default;
    VideoFile& operator=(VideoFile&&) noexcept = default;
    ~VideoFile() = default;

    [[nodiscard]] double frame_time(std::size_t index) const;
    [[nodiscard]] double length() const;
    [[nodiscard]] std::size_t frame_at(double seconds) const;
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
    [[nodiscard]] std::optional<std::size_t> decoded() const;
    [[nodiscard]] int threads() const;
    [[nodiscard]] std::uint64_t context_opens() const;
    [[nodiscard]] std::uint64_t flushes() const;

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
    std::uint64_t version = 0;
    std::size_t frame = 0;
    std::string error;
    bool player = false;
};
[[nodiscard]] Shown shown(const world::World& world, std::string_view entity);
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
}
#endif

}
