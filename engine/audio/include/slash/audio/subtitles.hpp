#pragma once

// Subtitles and captions: timed lines for what a sound or video says, from .subtitles.json, .srt
// or .vtt files, shown in a Label while the sound plays (world::Subtitles, world::SubtitleDisplay).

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

// One timed line. A caption describes a sound ("Glass shatters") rather than words said, and
// shows only on displays that show captions.
struct SubtitleCue {
    double start = 0.0; // seconds into the sound
    double end = 0.0;
    std::string text; // lines break at "\n"
    std::string speaker;
    bool caption = false;

    friend bool operator==(const SubtitleCue&, const SubtitleCue&) = default;
};

struct SubtitleFile {
    std::vector<SubtitleCue> cues; // in the file's order
};

// Reads a subtitles file by its path's extension: .subtitles.json, .srt (SubRip) or .vtt
// (WebVTT). In .srt and .vtt files a cue in brackets or parentheses is a caption, and a WebVTT
// voice span (<v Mara>) names the speaker; other tags are dropped.
[[nodiscard]] Result<SubtitleFile> parse_subtitles(std::string_view text, std::string_view path);
[[nodiscard]] Result<SubtitleFile> parse_subtitles_json(const json::Value& document);
[[nodiscard]] Result<SubtitleFile> parse_srt(std::string_view text);
[[nodiscard]] Result<SubtitleFile> parse_vtt(std::string_view text);
// Whether a path names a subtitles file parse_subtitles reads.
[[nodiscard]] bool is_subtitles_path(std::string_view path);

// What makes a cue hard to read, after common subtitling guides: one that ends before it starts,
// overlaps the one of its kind (line or caption) before, shows for under 0.8 seconds or over 7,
// reads faster than 20 characters a second, has a line over 42 characters or more than 2 lines.
struct SubtitleProblem {
    int cue = 0; // index in the file
    double start = 0.0;
    std::string problem;
};
[[nodiscard]] std::vector<SubtitleProblem> check_subtitles(const SubtitleFile& file);

// A line playing now, as the subtitles system last saw it.
struct ShownSubtitle {
    std::string id; // the entity playing it
    std::string file;
    int cue = 0;
    SubtitleCue line;
};
// Every line playing at the last tick, oldest first, captions included.
[[nodiscard]] std::vector<ShownSubtitle> shown_subtitles(const world::World& world);

// Adds the subtitles asset type and the "subtitles" system, which runs after the audio and video
// systems; audio::install calls it.
void install_subtitles(world::World& world, asset::Assets& assets);

} // namespace slash::audio
