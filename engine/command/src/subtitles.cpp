#include "slash/command/subtitles.hpp"

#include "slash/audio/subtitles.hpp"
#include "slash/command/session.hpp"
#include "slash/platform/file.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace slash::command {
namespace {

json::Value params_schema(json::Object properties) {
    json::Value schema;
    schema["type"] = "object";
    schema["additionalProperties"] = false;
    schema["properties"] = std::move(properties);
    return schema;
}

json::Value cue_json(const audio::SubtitleCue& cue) {
    json::Value out;
    out["start"] = cue.start;
    out["end"] = cue.end;
    if (!cue.speaker.empty()) {
        out["speaker"] = cue.speaker;
    }
    out["text"] = cue.text;
    if (cue.caption) {
        out["caption"] = true;
    }
    return out;
}

Reply subtitles_check(Session& session, const json::Value& params) {
    std::vector<std::string> paths;
    if (const json::Value* given = params.find("paths"); given != nullptr) {
        for (const json::Value& path : given->as_array()) {
            paths.push_back(path.as_string());
        }
    } else {
        auto listed =
            platform::list_files(session.options().project_root,
                                 [](std::string_view folder) { return folder != "build/"; });
        if (!listed) {
            return Reply::failure(listed.error());
        }
        for (std::string& path : listed.value()) {
            if (audio::is_subtitles_path(path)) {
                paths.push_back(std::move(path));
            }
        }
    }
    std::int64_t cues = 0;
    json::Array problems;
    for (const std::string& path : paths) {
        const auto add = [&](std::optional<int> cue, std::optional<double> start,
                             std::string problem) {
            json::Value item;
            item["file"] = path;
            if (cue.has_value()) {
                item["cue"] = *cue;
                item["start"] = *start;
            }
            item["problem"] = std::move(problem);
            problems.push_back(std::move(item));
        };
        if (!audio::is_subtitles_path(path)) {
            add(std::nullopt, std::nullopt, "not a .subtitles.json, .srt or .vtt file");
            continue;
        }
        auto text = session.read_project_file(path);
        if (!text) {
            return Reply::failure(text.error());
        }
        const std::optional<std::string>& contents = text.value();
        if (!contents.has_value()) {
            add(std::nullopt, std::nullopt, "no such file");
            continue;
        }
        auto file = audio::parse_subtitles(*contents, path);
        if (!file) {
            add(std::nullopt, std::nullopt, file.error().message);
            continue;
        }
        cues += static_cast<std::int64_t>(file.value().cues.size());
        for (audio::SubtitleProblem& problem : audio::check_subtitles(file.value())) {
            add(problem.cue, problem.start, std::move(problem.problem));
        }
    }
    json::Value out;
    out["files"] = static_cast<std::int64_t>(paths.size());
    out["cues"] = cues;
    out["problems"] = std::move(problems);
    return Reply::success(std::move(out));
}

Reply subtitles_get(Session& session, const json::Value& /*params*/) {
    json::Array lines;
    for (const audio::ShownSubtitle& shown : audio::shown_subtitles(session.world())) {
        json::Value item = cue_json(shown.line);
        item["id"] = shown.id;
        item["file"] = shown.file;
        item["cue"] = shown.cue;
        lines.push_back(std::move(item));
    }
    json::Value out;
    out["lines"] = std::move(lines);
    return Reply::success(std::move(out));
}

} // namespace

void register_subtitle_commands(Registry& registry) {
    using enum Capability;
    json::Value paths;
    paths["type"] = "array";
    paths["items"]["type"] = "string";
    paths["minItems"] = 1;
    paths["description"] = "Project paths of .subtitles.json, .srt or .vtt files; with none, "
                           "every one in the project.";
    registry.add({
        .name = "subtitles.check",
        .description = "Checks subtitles files against common subtitling guides and lists each "
                       "cue's problems: ending before it starts, overlapping the cue before, "
                       "showing under 0.8 s or over 7 s, reading faster than 20 characters a "
                       "second, a line over 42 characters or more than 2 lines; and files that "
                       "don't read.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({{"paths", std::move(paths)}}),
        .handler = subtitles_check,
    });
    registry.add({
        .name = "subtitles.get",
        .description = "Lists the subtitle lines playing at the last tick, oldest first, "
                       "captions included: the entity playing each, its file and cue, times, "
                       "speaker and text.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({}),
        .handler = subtitles_get,
    });
}

} // namespace slash::command
