#pragma once

#include "slash/core/result.hpp"
#include "slash/video/video.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace slash::video::detail {

inline constexpr std::uint32_t kEbml = 0x1A45DFA3;
inline constexpr std::uint32_t kEbmlVersion = 0x4286;
inline constexpr std::uint32_t kEbmlReadVersion = 0x42F7;
inline constexpr std::uint32_t kEbmlMaxIdLength = 0x42F2;
inline constexpr std::uint32_t kEbmlMaxSizeLength = 0x42F3;
inline constexpr std::uint32_t kDocType = 0x4282;
inline constexpr std::uint32_t kDocTypeVersion = 0x4287;
inline constexpr std::uint32_t kDocTypeReadVersion = 0x4285;
inline constexpr std::uint32_t kSegment = 0x18538067;
inline constexpr std::uint32_t kSeekHead = 0x114D9B74;
inline constexpr std::uint32_t kSeek = 0x4DBB;
inline constexpr std::uint32_t kSeekId = 0x53AB;
inline constexpr std::uint32_t kSeekPosition = 0x53AC;
inline constexpr std::uint32_t kInfo = 0x1549A966;
inline constexpr std::uint32_t kTimestampScale = 0x2AD7B1;
inline constexpr std::uint32_t kDuration = 0x4489;
inline constexpr std::uint32_t kMuxingApp = 0x4D80;
inline constexpr std::uint32_t kWritingApp = 0x5741;
inline constexpr std::uint32_t kTracks = 0x1654AE6B;
inline constexpr std::uint32_t kTrackEntry = 0xAE;
inline constexpr std::uint32_t kTrackNumber = 0xD7;
inline constexpr std::uint32_t kTrackUid = 0x73C5;
inline constexpr std::uint32_t kTrackType = 0x83;
inline constexpr std::uint32_t kFlagLacing = 0x9C;
inline constexpr std::uint32_t kCodecId = 0x86;
inline constexpr std::uint32_t kCodecPrivate = 0x63A2;
inline constexpr std::uint32_t kCodecDelay = 0x56AA;
inline constexpr std::uint32_t kSeekPreRoll = 0x56BB;
inline constexpr std::uint32_t kName = 0x536E;
inline constexpr std::uint32_t kLanguage = 0x22B59C;
inline constexpr std::uint32_t kContentEncodings = 0x6D80;
inline constexpr std::uint32_t kVideo = 0xE0;
inline constexpr std::uint32_t kPixelWidth = 0xB0;
inline constexpr std::uint32_t kPixelHeight = 0xBA;
inline constexpr std::uint32_t kAudio = 0xE1;
inline constexpr std::uint32_t kSamplingFrequency = 0xB5;
inline constexpr std::uint32_t kChannels = 0x9F;
inline constexpr std::uint32_t kBitDepth = 0x6264;
inline constexpr std::uint32_t kCluster = 0x1F43B675;
inline constexpr std::uint32_t kTimestamp = 0xE7;
inline constexpr std::uint32_t kSimpleBlock = 0xA3;
inline constexpr std::uint32_t kBlockGroup = 0xA0;
inline constexpr std::uint32_t kBlock = 0xA1;
inline constexpr std::uint32_t kDiscardPadding = 0x75A2;
inline constexpr std::uint32_t kCues = 0x1C53BB6B;
inline constexpr std::uint32_t kCuePoint = 0xBB;
inline constexpr std::uint32_t kCueTime = 0xB3;
inline constexpr std::uint32_t kCueTrackPositions = 0xB7;
inline constexpr std::uint32_t kCueTrack = 0xF7;
inline constexpr std::uint32_t kCueClusterPosition = 0xF1;
inline constexpr std::uint32_t kTags = 0x1254C367;
inline constexpr std::uint32_t kChapters = 0x1043A770;
inline constexpr std::uint32_t kAttachments = 0x1941A469;

inline constexpr std::uint64_t kTrackTypeVideo = 1;
inline constexpr std::uint64_t kTrackTypeAudio = 2;
inline constexpr std::uint64_t kDefaultTimestampScale = 1000000;
inline constexpr double kNanoseconds = 1e9;
inline constexpr std::size_t kAv1cHeader = 4;
inline constexpr std::size_t kOpusHeadSize = 19;

[[nodiscard]] inline bool is_segment_level_id(std::uint32_t id) noexcept {
    return id == kCluster || id == kCues || id == kTags || id == kChapters || id == kAttachments ||
           id == kInfo || id == kTracks || id == kSeekHead;
}

[[nodiscard]] Result<void> validate_audio_track(const VideoFile& video, std::size_t track);

void decode_pcm_bytes(const AudioTrack& source, std::span<const std::uint8_t> data,
                      std::vector<float>& out);

void downmix_interleaved_to_stereo(std::span<const float> input, std::size_t channels,
                                   std::vector<float>& out);

struct StreamFrameEntry {
    std::uint64_t pts = 0;
    std::int64_t pts_ticks = 0;
    bool key = false;
};

struct StreamPacketCursor {
    std::uint64_t cluster_offset = 0;
    std::uint64_t cluster_end = 0;
    bool cluster_unknown_size = false;
    std::int64_t cluster_ticks = 0;
    std::uint64_t block_offset = 0;
    std::uint64_t block_end = 0;
    std::uint64_t next_elem_offset = 0;
    std::size_t lace_index = 0;
    std::int64_t discard_padding = 0;
    std::int64_t block_discard_padding = 0;
    std::size_t video_frame_index = 0;
    bool video_frame_index_valid = false;
};

struct StreamClusterAnchor {
    std::uint64_t offset = 0;
    std::int64_t ticks = 0;
    bool has_ticks = false;
    bool has_first_video = false;
    std::size_t first_video_frame = 0;
};

struct StreamTimedCluster {
    std::int64_t ticks = 0;
    std::uint64_t offset = 0;
};

struct StreamKeyframeEntry {
    std::size_t frame_index = 0;
    std::uint64_t pts = 0;
    std::int64_t pts_ticks = 0;
    StreamPacketCursor cursor;
};

struct StreamAudioAnchor {
    std::uint64_t raw_sample_ordinal = 0;
    std::uint64_t out_sample_ordinal = 0;
    std::uint64_t packet_index = 0;
    std::int64_t pts_ticks = 0;
    StreamPacketCursor cursor;
};

struct StreamAudioIndex {
    bool complete = false;
    std::uint64_t raw_samples = 0;
    std::uint64_t total_frames = 0;
    double duration = 0.0;
    std::vector<StreamAudioAnchor> anchors;
    std::optional<Error> error;
};

[[nodiscard]] Result<std::size_t> ensure_video_index_through(const VideoFile& video,
                                                             std::size_t target_index,
                                                             DecodeCancel cancel = {});

[[nodiscard]] Result<std::size_t> ensure_video_index_to_eof(const VideoFile& video,
                                                            DecodeCancel cancel = {});

[[nodiscard]] std::optional<std::size_t> known_video_frame_count(const VideoFile& video) noexcept;

[[nodiscard]] bool has_cached_video_frames(const VideoFile& video) noexcept;

[[nodiscard]] std::optional<double> known_video_length(const VideoFile& video) noexcept;

[[nodiscard]] Result<std::size_t>
resolve_video_key_start(const VideoFile& video, std::size_t target_index, DecodeCancel cancel = {});

[[nodiscard]] Result<std::size_t> resolve_video_frame_at(const VideoFile& video, double seconds,
                                                         DecodeCancel cancel = {});

[[nodiscard]] std::optional<Error> video_index_error(const VideoFile& video);

[[nodiscard]] Result<StreamAudioIndex> ensure_audio_index(const VideoFile& video,
                                                          std::size_t track_index);

[[nodiscard]] std::optional<double> cached_audio_duration(const VideoFile& video,
                                                          std::size_t track_index) noexcept;

[[nodiscard]] Result<std::unique_ptr<DemuxStream>> open_demux_stream(const VideoFile& video,
                                                                     DecodeCancel cancel = {});

[[nodiscard]] Result<void> demux_seek_video_frame(DemuxStream& demux, std::size_t index,
                                                  DecodeCancel cancel = {});

[[nodiscard]] Result<bool> demux_read_next_packet(DemuxStream& demux, DemuxPacket& out,
                                                  PacketFilter filter,
                                                  std::optional<std::size_t> audio_track,
                                                  DecodeCancel cancel = {});

[[nodiscard]] Result<void> demux_restore_cursor(DemuxStream& demux,
                                                const StreamPacketCursor& cursor);

[[nodiscard]] Result<void> demux_seek_cluster(DemuxStream& demux, std::uint64_t cluster_offset,
                                              std::size_t video_frame_index,
                                              bool video_frame_index_valid);

}
