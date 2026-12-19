#pragma once

#include "slash/core/result.hpp"
#include "slash/world/world.hpp"

#include <cstdint>
#include <entt/entity/entity.hpp>
#include <functional>
#include <string_view>

namespace slash::world {

struct AudioTrackPlay {
    std::int64_t id = 0;
    double length = 0.0;
};

struct AudioTrackSound {
    std::function<Result<AudioTrackPlay>(World& world, entt::entity player, std::string_view stream,
                                         double from_seconds, int polyphony)>
        play;
    std::function<void(World& world, std::int64_t id)> stop;
    std::function<bool(const World& world, std::int64_t id)> playing;
    std::function<void(World& world, std::int64_t id, float volume_db)> set_volume;
};

void set_audio_track_sound(World& world, AudioTrackSound sound);
[[nodiscard]] const AudioTrackSound* audio_track_sound(const World& world);

}
