#include "slash/audio/subtitles.hpp"

#include "slash/asset/assets.hpp"
#include "slash/audio/audio.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/log.hpp"
#include "slash/core/text.hpp"
#include "slash/l10n/l10n.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::audio {
namespace {

// Common subtitling guides' limits.
constexpr double kShortestSeconds = 0.8;
constexpr double kLongestSeconds = 7.0;
constexpr double kMostCharactersPerSecond = 20.0;
constexpr std::size_t kLongestLine = 42;
constexpr std::size_t kMostLines = 2;

Error bad(std::string message) {
    return make_error(ErrorCode::InvalidArgument, std::move(message));
}

json::Value subtitles_schema() {
    json::Value number;
    number["type"] = "number";
    number["minimum"] = 0;
    json::Value cue;
    cue["type"] = "object";
    cue["additionalProperties"] = false;
    cue["required"] = json::Array{"start", "end", "text"};
    cue["properties"]["start"] = number;
    cue["properties"]["end"] = number;
    cue["properties"]["text"]["type"] = "string";
    cue["properties"]["text"]["minLength"] = 1;
    cue["properties"]["speaker"]["type"] = "string";
    cue["properties"]["caption"]["type"] = "boolean";
    json::Value schema;
    schema["type"] = "object";
    schema["additionalProperties"] = false;
    schema["required"] = json::Array{"cues"};
    schema["properties"]["format"]["const"] = 1;
    schema["properties"]["cues"]["type"] = "array";
    schema["properties"]["cues"]["items"] = std::move(cue);
    return schema;
}

std::string_view trim(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) {
        text.remove_suffix(1);
    }
    return text;
}

// The file's lines, without line ends and a leading byte order mark.
std::vector<std::string_view> lines_of(std::string_view text) {
    if (text.starts_with("\xEF\xBB\xBF")) {
        text.remove_prefix(3);
    }
    std::vector<std::string_view> lines;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        lines.push_back(line);
        if (end == std::string_view::npos) {
            break;
        }
        text.remove_prefix(end + 1);
    }
    return lines;
}

// "01:02:03,450", "01:02:03.450" or, in WebVTT, "02:03.450", as seconds.
std::optional<double> parse_time(std::string_view text) {
    std::vector<std::int64_t> parts;
    std::int64_t value = 0;
    int digits = 0;
    std::optional<std::int64_t> millis;
    for (std::size_t i = 0; i <= text.size(); ++i) {
        const char c = i < text.size() ? text[i] : ':';
        if (c >= '0' && c <= '9') {
            value = (value * 10) + (c - '0');
            ++digits;
            if (digits > 9) {
                return std::nullopt;
            }
            continue;
        }
        if (digits == 0) {
            return std::nullopt;
        }
        if (c == ',' || c == '.') {
            parts.push_back(value);
            // The fraction: up to three digits, read as thousandths.
            std::int64_t fraction = 0;
            int fraction_digits = 0;
            std::size_t j = i + 1;
            for (; j < text.size() && text[j] >= '0' && text[j] <= '9'; ++j) {
                if (fraction_digits < 3) {
                    fraction = (fraction * 10) + (text[j] - '0');
                }
                ++fraction_digits;
            }
            if (fraction_digits == 0 || j != text.size()) {
                return std::nullopt;
            }
            for (int k = std::min(fraction_digits, 3); k < 3; ++k) {
                fraction *= 10;
            }
            millis = fraction;
            break;
        }
        if (c != ':') {
            return std::nullopt;
        }
        parts.push_back(value);
        value = 0;
        digits = 0;
    }
    if (!millis.has_value() || parts.size() < 2 || parts.size() > 3) {
        return std::nullopt;
    }
    std::int64_t seconds = 0;
    for (const std::int64_t part : parts) {
        seconds = (seconds * 60) + part;
    }
    return static_cast<double>((seconds * 1000) + *millis) / 1000.0;
}

// "start --> end", with WebVTT's cue settings after the end ignored.
std::optional<std::pair<double, double>> parse_timing(std::string_view line) {
    const std::size_t arrow = line.find("-->");
    if (arrow == std::string_view::npos) {
        return std::nullopt;
    }
    std::string_view rest = trim(line.substr(arrow + 3));
    rest = rest.substr(0, rest.find_first_of(" \t"));
    const auto start = parse_time(trim(line.substr(0, arrow)));
    const auto end = parse_time(rest);
    if (!start || !end) {
        return std::nullopt;
    }
    return std::pair{*start, *end};
}

void replace_all(std::string& text, std::string_view from, std::string_view to) {
    for (std::size_t at = text.find(from); at != std::string::npos;
         at = text.find(from, at + to.size())) {
        text.replace(at, from.size(), to);
    }
}

// A cue's text with its tags and SubRip's {\an8} placement codes dropped, a WebVTT voice span's
// name taken as the speaker, entities decoded, and a whole cue in brackets made a caption.
SubtitleCue clean_cue(double start, double end, std::string_view raw) {
    SubtitleCue cue;
    cue.start = start;
    cue.end = end;
    std::string text;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const char c = raw[i];
        if (c == '<' || c == '{') {
            const std::size_t close = raw.find(c == '<' ? '>' : '}', i);
            if (close != std::string_view::npos) {
                const std::string_view tag = raw.substr(i + 1, close - i - 1);
                if (c == '<' && tag.starts_with("v ") && cue.speaker.empty()) {
                    cue.speaker = std::string(trim(tag.substr(2)));
                }
                i = close;
                continue;
            }
        }
        text.push_back(c);
    }
    replace_all(text, "&lt;", "<");
    replace_all(text, "&gt;", ">");
    replace_all(text, "&nbsp;", " ");
    replace_all(text, "&amp;", "&");
    std::string_view whole = trim(text);
    if (whole.size() >= 2 && ((whole.front() == '[' && whole.back() == ']') ||
                              (whole.front() == '(' && whole.back() == ')'))) {
        cue.caption = true;
        whole = trim(whole.substr(1, whole.size() - 2));
    }
    cue.text = std::string(whole);
    return cue;
}

Result<SubtitleFile> parse_blocks(const std::vector<std::string_view>& lines, std::size_t from,
                                  bool vtt) {
    SubtitleFile file;
    std::size_t i = from;
    while (i < lines.size()) {
        if (trim(lines[i]).empty()) {
            ++i;
            continue;
        }
        // A block runs to the next empty line.
        std::size_t end = i;
        while (end < lines.size() && !trim(lines[end]).empty()) {
            ++end;
        }
        const std::string_view first = trim(lines[i]);
        if (vtt && (first.starts_with("NOTE") || first == "STYLE" || first == "REGION")) {
            i = end;
            continue;
        }
        // The timing is the block's first line, or its second after a cue number or name.
        std::size_t timing_line = i;
        if (lines[i].find("-->") == std::string_view::npos && i + 1 < end) {
            timing_line = i + 1;
        }
        const std::optional<std::pair<double, double>> timing = parse_timing(lines[timing_line]);
        if (!timing.has_value()) {
            return bad("line " + std::to_string(timing_line + 1) +
                       ": expected a timing such as 00:00:01" + (vtt ? "." : ",") +
                       "000 --> 00:00:02" + (vtt ? "." : ",") + "500");
        }
        std::string text;
        for (std::size_t k = timing_line + 1; k < end; ++k) {
            if (!text.empty()) {
                text.push_back('\n');
            }
            text += trim(lines[k]);
        }
        const auto [start, finish] = timing.value_or(std::pair{0.0, 0.0});
        SubtitleCue cue = clean_cue(start, finish, text);
        if (!cue.text.empty()) {
            file.cues.push_back(std::move(cue));
        }
        i = end;
    }
    return file;
}

std::size_t characters(std::string_view text) {
    std::size_t count = 0;
    for (std::size_t i = 0; i < text.size();) {
        (void)next_utf8(text, i);
        ++count;
    }
    return count;
}

// A number to two decimals, as JSON writes it: "0.5", "23.25".
std::string seconds_text(double value) {
    return json::write(json::Value(std::round(value * 100.0) / 100.0), json::Style::Compact);
}

// ---- The system.

struct Source {
    std::string file;
    asset::Handle<SubtitleFile> handle;
    std::string error;
    std::uint64_t retry_tick = 0; // when a file that failed to load is read again
};

// Ticks between reads of a subtitles file that could not be loaded.
constexpr std::uint64_t kRetryTicks = 60;

struct State {
    asset::Assets* assets = nullptr;
    std::map<std::string, Source, std::less<>> sources; // by file
    std::vector<ShownSubtitle> shown;

    const SubtitleFile* file(const std::string& path, std::uint64_t tick) {
        Source& source = sources[path];
        if (!source.handle && assets != nullptr && tick >= source.retry_tick) {
            auto loaded = assets->load<SubtitleFile>(path);
            if (loaded) {
                source.handle = std::move(loaded).value();
                source.error.clear();
            } else {
                source.retry_tick = tick + kRetryTicks;
                if (loaded.error().message != source.error) {
                    source.error = loaded.error().message;
                    log::warn("could not read the subtitles",
                              {{"file", path}, {"detail", source.error}});
                }
            }
        }
        return source.handle ? source.handle.get() : nullptr;
    }
};

struct Handle {
    std::shared_ptr<State> state;
};

// Where the entity's sound or video is, in seconds, while it plays.
std::optional<double> playing_at(const world::World& world, entt::entity entity) {
    const auto& ecs = world.ecs();
    if (const auto* video = ecs.try_get<world::Video>(entity); video != nullptr) {
        return video->playing && !video->paused ? std::optional(video->stream_position)
                                                : std::nullopt;
    }
    bool playing = false;
    if (const auto* player = ecs.try_get<world::SoundPlayer>(entity)) {
        playing = player->playing && !player->stream_paused;
    } else if (const auto* player_2d = ecs.try_get<world::SoundPlayer2D>(entity)) {
        playing = player_2d->playing && !player_2d->stream_paused;
    } else if (const auto* player_3d = ecs.try_get<world::SoundPlayer3D>(entity)) {
        playing = player_3d->playing && !player_3d->stream_paused;
    }
    if (!playing) {
        return std::nullopt;
    }
    return playback_position(world, entity);
}

std::string display_text(const world::World& world, const world::SubtitleDisplay& display,
                         const std::vector<ShownSubtitle>& shown) {
    std::vector<std::string> lines;
    for (const ShownSubtitle& item : shown) {
        if (item.line.caption && !display.captions) {
            continue;
        }
        std::string text = l10n::tr(world, item.line.text);
        if (item.line.caption) {
            text.insert(0, "[");
            text += ']';
        } else if (display.speaker_names && !item.line.speaker.empty()) {
            text.insert(0, l10n::tr(world, item.line.speaker) + ": ");
        }
        lines.push_back(std::move(text));
    }
    const std::size_t most = static_cast<std::size_t>(std::max(display.max_lines, 1));
    const std::size_t first = lines.size() > most ? lines.size() - most : 0;
    std::string out;
    for (std::size_t i = first; i < lines.size(); ++i) {
        if (!out.empty()) {
            out.push_back('\n');
        }
        out += lines[i];
    }
    return out;
}

void run(State& state, world::World& world) {
    auto& ecs = world.ecs();
    state.shown.clear();
    for (const entt::entity entity : ecs.view<world::Subtitles>()) {
        const auto& subtitles = ecs.get<world::Subtitles>(entity);
        if (subtitles.file.empty()) {
            continue;
        }
        const std::optional<double> playing = playing_at(world, entity);
        if (!playing.has_value()) {
            continue;
        }
        const double at = *playing;
        const SubtitleFile* file = state.file(subtitles.file, world.tick());
        if (file == nullptr) {
            continue;
        }
        for (std::size_t i = 0; i < file->cues.size(); ++i) {
            const SubtitleCue& cue = file->cues[i];
            if (at >= cue.start && at < cue.end) {
                state.shown.push_back({.id = std::string(world.id_of(entity)),
                                       .file = subtitles.file,
                                       .cue = static_cast<int>(i),
                                       .line = cue});
            }
        }
    }
    std::stable_sort(
        state.shown.begin(), state.shown.end(),
        [](const ShownSubtitle& a, const ShownSubtitle& b) { return a.line.start < b.line.start; });
    for (const entt::entity entity : ecs.view<world::SubtitleDisplay, world::Label>()) {
        const auto& display = ecs.get<world::SubtitleDisplay>(entity);
        std::string text = display_text(world, display, state.shown);
        auto& label = ecs.get<world::Label>(entity);
        if (label.text != text) {
            ecs.patch<world::Label>(entity,
                                    [&](world::Label& changed) { changed.text = std::move(text); });
        }
    }
}

} // namespace

bool is_subtitles_path(std::string_view path) {
    return path.ends_with(kSubtitlesSuffix) || path.ends_with(".srt") || path.ends_with(".vtt");
}

Result<SubtitleFile> parse_subtitles_json(const json::Value& document) {
    if (auto errors = json::validate(document, subtitles_schema()); !errors.empty()) {
        return bad((errors.front().path.empty() ? std::string() : errors.front().path + ": ") +
                   errors.front().message);
    }
    SubtitleFile file;
    for (const json::Value& item : document.find("cues")->as_array()) {
        SubtitleCue cue;
        cue.start = item.find("start")->as_double();
        cue.end = item.find("end")->as_double();
        cue.text = item.find("text")->as_string();
        if (const json::Value* speaker = item.find("speaker"); speaker != nullptr) {
            cue.speaker = speaker->as_string();
        }
        if (const json::Value* caption = item.find("caption"); caption != nullptr) {
            cue.caption = caption->as_bool();
        }
        file.cues.push_back(std::move(cue));
    }
    return file;
}

Result<SubtitleFile> parse_srt(std::string_view text) {
    return parse_blocks(lines_of(text), 0, false);
}

Result<SubtitleFile> parse_vtt(std::string_view text) {
    const std::vector<std::string_view> lines = lines_of(text);
    if (lines.empty() || !lines.front().starts_with("WEBVTT")) {
        return bad("a WebVTT file starts with WEBVTT");
    }
    // The header runs to the first empty line.
    std::size_t from = 1;
    while (from < lines.size() && !trim(lines[from]).empty()) {
        ++from;
    }
    return parse_blocks(lines, from, true);
}

Result<SubtitleFile> parse_subtitles(std::string_view text, std::string_view path) {
    if (path.ends_with(".srt")) {
        return parse_srt(text);
    }
    if (path.ends_with(".vtt")) {
        return parse_vtt(text);
    }
    auto document = json::parse(text);
    if (!document) {
        return document.error();
    }
    return parse_subtitles_json(document.value());
}

std::vector<SubtitleProblem> check_subtitles(const SubtitleFile& file) {
    std::vector<SubtitleProblem> problems;
    for (std::size_t i = 0; i < file.cues.size(); ++i) {
        const SubtitleCue& cue = file.cues[i];
        const auto add = [&](std::string problem) {
            problems.push_back(
                {.cue = static_cast<int>(i), .start = cue.start, .problem = std::move(problem)});
        };
        const double seconds = cue.end - cue.start;
        if (seconds <= 0.0) {
            add("ends before it starts");
            continue;
        }
        // Lines overlap lines, and captions captions; a caption may sound under a line.
        for (std::size_t before = i; before-- > 0;) {
            if (file.cues[before].caption == cue.caption) {
                if (cue.start < file.cues[before].end) {
                    add("starts before cue " + std::to_string(before) + " ends");
                }
                break;
            }
        }
        if (seconds < kShortestSeconds) {
            add("shows for " + seconds_text(seconds) + " s; 0.8 at least");
        } else if (seconds > kLongestSeconds) {
            add("shows for " + seconds_text(seconds) + " s; 7 at most");
        }
        std::size_t total = 0;
        std::size_t count = 0;
        std::size_t longest = 0;
        std::string_view rest = cue.text;
        while (true) {
            const std::size_t end = rest.find('\n');
            const std::size_t length = characters(rest.substr(0, end));
            total += length;
            longest = std::max(longest, length);
            ++count;
            if (end == std::string_view::npos) {
                break;
            }
            rest.remove_prefix(end + 1);
        }
        const double speed = static_cast<double>(total) / seconds;
        if (speed > kMostCharactersPerSecond) {
            add("reads at " + seconds_text(speed) + " characters a second; 20 at most");
        }
        if (longest > kLongestLine) {
            add("has a line of " + std::to_string(longest) + " characters; 42 at most");
        }
        if (count > kMostLines) {
            add("has " + std::to_string(count) + " lines; 2 at most");
        }
    }
    return problems;
}

std::vector<ShownSubtitle> shown_subtitles(const world::World& world) {
    const auto* handle = world.ecs().ctx().find<Handle>();
    return handle != nullptr ? handle->state->shown : std::vector<ShownSubtitle>{};
}

void install_subtitles(world::World& world, asset::Assets& assets) {
    assets.add_type<SubtitleFile>(
        "subtitles", {std::string(kSubtitlesSuffix), ".srt", ".vtt"},
        [](std::string_view text, std::string_view path) { return parse_subtitles(text, path); },
        [](const SubtitleFile& file) {
            std::size_t bytes = sizeof(SubtitleFile);
            for (const SubtitleCue& cue : file.cues) {
                bytes += sizeof(SubtitleCue) + cue.text.capacity() + cue.speaker.capacity();
            }
            return bytes;
        });
    if (auto* existing = world.ecs().ctx().find<Handle>(); existing != nullptr) {
        existing->state->assets = &assets;
        return;
    }
    auto state = std::make_shared<State>();
    state->assets = &assets;
    world.ecs().ctx().emplace<Handle>(Handle{state});
    // Ticks start over with the world, so a file that failed to load is tried again at once.
    world.add_reset([state](world::World& /*world*/) {
        state->shown.clear();
        for (auto& [path, source] : state->sources) {
            source.retry_tick = 0;
        }
    });
    world.add_system(
        "subtitles", [state](world::World& w, double /*tick_seconds*/) { run(*state, w); },
        {.doc = "Shows the subtitle lines of each playing sound or video with Subtitles on every "
                "SubtitleDisplay's Label.",
         .priority = 1210});
}

} // namespace slash::audio
