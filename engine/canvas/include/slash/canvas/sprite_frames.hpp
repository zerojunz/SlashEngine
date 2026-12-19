#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace slash::canvas {

inline constexpr std::string_view kSpriteFramesSuffix = ".frames.json";

struct SpriteFrame {
    std::string texture;
    int hframes = 1;
    int vframes = 1;
    int frame = 0;
    double duration = 1.0;
};

struct Animation {
    std::vector<SpriteFrame> frames;
    double fps = 5.0;
    bool loop = true;
};

struct SpriteFrames {
    std::map<std::string, Animation, std::less<>> animations;
};

[[nodiscard]] json::Value sprite_frames_schema();

[[nodiscard]] std::vector<json::ValidationError> validate_sprite_frames(const json::Value& doc);

[[nodiscard]] Result<SpriteFrames> parse_sprite_frames(const json::Value& doc);

}
