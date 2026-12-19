#pragma once


#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace slash::asset {
class Assets;
}
namespace slash::world {
class World;
}

namespace slash::audio {

inline constexpr std::string_view kSubtitlesSuffix = ".subtitles.json";

struct SubtitleCue {
    double start = 0.0;
    double end = 0.0;
    std::string text;
    std::string speaker;
    bool caption = false;

    friend bool operator==(const SubtitleCue&, const SubtitleCue&) = default;
};

struct SubtitleFile {
    std::vector<SubtitleCue> cues;
};

[[nodiscard]] Result<SubtitleFile> parse_subtitles(std::string_view text, std::string_view path);
[[nodiscard]] Result<SubtitleFile> parse_subtitles_json(const json::Value& document);
[[nodiscard]] Result<SubtitleFile> parse_srt(std::string_view text);
[[nodiscard]] Result<SubtitleFile> parse_vtt(std::string_view text);
[[nodiscard]] bool is_subtitles_path(std::string_view path);

struct SubtitleProblem {
    int cue = 0;
    double start = 0.0;
    std::string problem;
};
[[nodiscard]] std::vector<SubtitleProblem> check_subtitles(const SubtitleFile& file);

struct ShownSubtitle {
    std::string id;
    std::string file;
    int cue = 0;
    SubtitleCue line;
};
[[nodiscard]] std::vector<ShownSubtitle> shown_subtitles(const world::World& world);

void install_subtitles(world::World& world, asset::Assets& assets);

}
