#pragma once

#include "slash/audio/audio.hpp"

#include <cstddef>
#include <memory>

namespace slash::video {
struct VideoFile;
class AudioStream;
}

namespace slash::audio::detail {

[[nodiscard]] std::shared_ptr<const Stream>
make_video_audio_stream(std::shared_ptr<const Sound> sound,
                        std::shared_ptr<const video::VideoFile> video, std::size_t track,
                        std::unique_ptr<video::AudioStream> initial);

}
