#pragma once

#include "slash/core/result.hpp"
#include "slash/video/video.hpp"

#include <span>
#include <vector>

namespace slash::video::detail {

Result<std::vector<float>> decode_opus(const VideoFile& video, const AudioTrack& track);

[[nodiscard]] std::span<const int> wav_from_vorbis(int channels);

}
