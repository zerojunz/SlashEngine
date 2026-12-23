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
    bool key = false;
};

[[nodiscard]] Result<std::vector<StreamFrameEntry>>
scan_matroska_video_index(const VideoFile& video);

[[nodiscard]] Result<double> scan_matroska_audio_duration(const VideoFile& video,
                                                          std::size_t track_index);

}
