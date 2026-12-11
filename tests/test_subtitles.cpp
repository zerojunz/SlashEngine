// Subtitles and captions (slash/audio/subtitles.hpp): .subtitles.json, .srt and .vtt files read
// into cues, checked against subtitling guides, and shown on a SubtitleDisplay's Label while the
// sound plays, with the subtitles.check and subtitles.get commands.

#include "slash/audio/audio.hpp"
#include "slash/audio/subtitles.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/platform/file.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace audio = slash::audio;
namespace command = slash::command;
namespace json = slash::json;
namespace platform = slash::platform;
namespace world = slash::world;

namespace {

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE_MESSAGE(parsed.ok(), (parsed.ok() ? std::string() : parsed.error().message));
    return parsed.value();
}

audio::SubtitleFile read(std::string_view text, std::string_view path) {
    auto file = audio::parse_subtitles(text, path);
    REQUIRE_MESSAGE(file.ok(), (file.ok() ? std::string() : file.error().message));
    return file.value();
}

audio::SubtitleCue cue(double start, double end, std::string text, std::string speaker = {},
                       bool caption = false) {
    audio::SubtitleCue out;
    out.start = start;
    out.end = end;
    out.text = std::move(text);
    out.speaker = std::move(speaker);
    out.caption = caption;
    return out;
}

std::vector<std::string> problems_of(const audio::SubtitleFile& file) {
    std::vector<std::string> out;
    for (const audio::SubtitleProblem& problem : audio::check_subtitles(file)) {
        out.push_back(std::to_string(problem.cue) + ": " + problem.problem);
    }
    return out;
}

} // namespace

TEST_CASE("SubRip files read into cues, with tags dropped and bracketed cues as captions") {
    const audio::SubtitleFile file = read("\xEF\xBB\xBF"
                                          "1\r\n"
                                          "00:00:01,000 --> 00:00:03,500\r\n"
                                          "<i>Get down!</i>\r\n"
                                          "\r\n"
                                          "2\r\n"
                                          "00:00:04,250 --> 00:00:05,500\r\n"
                                          "{\\an8}[Glass shatters]\r\n"
                                          "\r\n"
                                          "3\r\n"
                                          "01:00:00,000 --> 01:00:02,000\r\n"
                                          "Two lines\r\n"
                                          "of text &amp; more\r\n",
                                          "lines.srt");
    REQUIRE(file.cues.size() == 3);
    CHECK(file.cues[0] == cue(1.0, 3.5, "Get down!"));
    CHECK(file.cues[1] == cue(4.25, 5.5, "Glass shatters", {}, true));
    CHECK(file.cues[2].start == 3600.0);
    CHECK(file.cues[2].text == "Two lines\nof text & more");

    auto broken = audio::parse_subtitles("1\n00:00:01 --> 00:00:02\nNo millis\n", "bad.srt");
    REQUIRE_FALSE(broken.ok());
    CHECK(broken.error().message ==
          "line 2: expected a timing such as 00:00:01,000 --> 00:00:02,500");
}

TEST_CASE("WebVTT files take the speaker from a voice span and skip notes and cue settings") {
    const audio::SubtitleFile file = read("WEBVTT - a scene\n"
                                          "Kind: captions\n"
                                          "\n"
                                          "NOTE written for the test\n"
                                          "\n"
                                          "intro\n"
                                          "00:01.000 --> 00:02.500 align:start line:0\n"
                                          "<v Mara>Over here!</v>\n"
                                          "\n"
                                          "00:00:03.000 --> 00:00:04.000\n"
                                          "(door slams)\n",
                                          "scene.vtt");
    REQUIRE(file.cues.size() == 2);
    CHECK(file.cues[0] == cue(1.0, 2.5, "Over here!", "Mara"));
    CHECK(file.cues[1] == cue(3.0, 4.0, "door slams", {}, true));
    CHECK_FALSE(audio::parse_subtitles("00:01.000 --> 00:02.000\nHi\n", "a.vtt").ok());
}

TEST_CASE(".subtitles.json files are checked against the schema") {
    const audio::SubtitleFile file =
        read(R"({"format": 1, "cues": [{"start": 0.5, "end": 2, "speaker": "Mara", "text": "Hi"},
                 {"start": 2, "end": 3, "text": "Thunder", "caption": true}]})",
             "lines.subtitles.json");
    REQUIRE(file.cues.size() == 2);
    CHECK(file.cues[0] == cue(0.5, 2.0, "Hi", "Mara"));
    CHECK(file.cues[1].caption);

    auto misspelled = audio::parse_subtitles(R"({"cues": [{"start": 0, "end": 1, "txt": "Hi"}]})",
                                             "a.subtitles.json");
    REQUIRE_FALSE(misspelled.ok());
    CHECK(misspelled.error().message.starts_with("/cues/0"));
    CHECK(audio::is_subtitles_path("a/b.subtitles.json"));
    CHECK(audio::is_subtitles_path("b.vtt"));
    CHECK_FALSE(audio::is_subtitles_path("b.json"));
}

TEST_CASE("check_subtitles flags cues that are hard to read") {
    audio::SubtitleFile file;
    file.cues = {
        cue(0.0, 2.0, "Fine."),
        cue(1.5, 2.0, "Too soon"),
        cue(3.0, 2.0, "Backwards"),
        cue(4.0, 12.0, "Long"),
        cue(13.0, 14.0, "Far too many words to read in one second"),
        cue(15.0, 21.0, "One\nTwo\nThree"),
        cue(22.0, 27.0, "A line that runs well past forty-two characters"),
    };
    CHECK(problems_of(file) ==
          std::vector<std::string>{
              "1: starts before cue 0 ends", "1: shows for 0.5 s; 0.8 at least",
              "2: ends before it starts", "3: shows for 8.0 s; 7 at most",
              "4: reads at 40.0 characters a second; 20 at most", "5: has 3 lines; 2 at most",
              "6: has a line of 47 characters; 42 at most"});
}

TEST_CASE("a SubtitleDisplay shows the lines of the sounds playing, and the commands report them") {
    const std::string root = "subtitles_project";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    // A second of sound, with three lines over it.
    const std::vector<audio::Frame> silence(44100, audio::Frame{0.0F, 0.0F});
    REQUIRE(platform::write_file(root + "/voice.wav", audio::encode_wav(silence, 44100)).ok());
    REQUIRE(platform::write_file(root + "/voice.subtitles.json",
                                 R"({"cues": [
                                       {"start": 0, "end": 0.5, "speaker": "Mara", "text": "Hi"},
                                       {"start": 0.2, "end": 0.6, "text": "Wind", "caption": true},
                                       {"start": 0.5, "end": 0.9, "text": "Run"}]})")
                .ok());
    REQUIRE(platform::write_file(root + "/project.json", R"({"format": 1, "name": "Lines"})").ok());
    REQUIRE(platform::write_file(root + "/main.scene.json", R"({"format": 1, "entities": {
        "voice": {"components": {"SoundPlayer": {"stream": "voice.wav", "autoplay": true},
                                 "Subtitles": {"file": "voice.subtitles.json"}}},
        "lines": {"components": {"Label": {}, "SubtitleDisplay": {}, "Widget": {}}},
        "captions": {"components": {"Label": {},
                                    "SubtitleDisplay": {"captions": true, "max_lines": 1},
                                    "Widget": {}}}}})")
                .ok());

    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::Session session(components, commands, {.project_root = root});
    const auto call = [&](std::string_view name, std::string_view params) {
        command::Reply reply = session.call(name, parse(params));
        REQUIRE_MESSAGE(reply.ok, reply.message);
        return reply.value;
    };
    const auto text = [&](std::string_view id) {
        return call("entity.get",
                    R"({"id": ")" + std::string(id) + R"(", "components": ["Label"]})")
            .find("components")
            ->find("Label")
            ->find("text")
            ->as_string();
    };
    (void)call("scene.open", R"({"path": "main.scene.json"})");

    (void)call("step", R"({"ticks": 18})"); // about 0.3 s in
    CHECK(text("lines") == "Mara: Hi");
    CHECK(text("captions") == "[Wind]");
    const json::Value shown = call("subtitles.get", "{}");
    CHECK(shown == parse(R"({"lines": [
        {"cue": 0, "end": 0.5, "file": "voice.subtitles.json", "id": "voice", "speaker": "Mara",
         "start": 0.0, "text": "Hi"},
        {"caption": true, "cue": 1, "end": 0.6, "file": "voice.subtitles.json", "id": "voice",
         "start": 0.2, "text": "Wind"}]})"));

    (void)call("step", R"({"ticks": 18})"); // about 0.6 s in
    CHECK(text("lines") == "Run");
    (void)call("step", R"({"ticks": 30})"); // past the end of the sound
    CHECK(text("lines").empty());
    CHECK(text("captions").empty());

    const json::Value checked = call("subtitles.check", "{}");
    CHECK(checked == parse(R"({"cues": 3, "files": 1, "problems": [
        {"cue": 0, "file": "voice.subtitles.json", "problem": "shows for 0.5 s; 0.8 at least",
         "start": 0.0},
        {"cue": 1, "file": "voice.subtitles.json", "problem": "shows for 0.4 s; 0.8 at least",
         "start": 0.2},
        {"cue": 2, "file": "voice.subtitles.json", "problem": "shows for 0.4 s; 0.8 at least",
         "start": 0.5}]})"));
    const json::Value missing = call("subtitles.check", R"({"paths": ["gone.srt", "a.txt"]})");
    CHECK(missing == parse(R"({"cues": 0, "files": 2, "problems": [
        {"file": "gone.srt", "problem": "no such file"},
        {"file": "a.txt", "problem": "not a .subtitles.json, .srt or .vtt file"}]})"));
}

TEST_CASE("a subtitles file that is written after it failed to load is shown once it exists") {
    const std::string root = "subtitles_late_project";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    const std::vector<audio::Frame> silence(44100 * 5, audio::Frame{0.0F, 0.0F});
    REQUIRE(platform::write_file(root + "/voice.wav", audio::encode_wav(silence, 44100)).ok());
    REQUIRE(platform::write_file(root + "/project.json", R"({"format": 1, "name": "Late"})").ok());
    REQUIRE(platform::write_file(root + "/main.scene.json", R"({"format": 1, "entities": {
        "voice": {"components": {"SoundPlayer": {"stream": "voice.wav", "autoplay": true},
                                 "Subtitles": {"file": "late.subtitles.json"}}}}})")
                .ok());

    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::Session session(components, commands, {.project_root = root});
    const auto call = [&](std::string_view name, std::string_view params) {
        command::Reply reply = session.call(name, parse(params));
        REQUIRE_MESSAGE(reply.ok, reply.message);
        return reply.value;
    };
    (void)call("scene.open", R"({"path": "main.scene.json"})");
    (void)call("step", R"({"ticks": 10})");
    const json::Value before = call("subtitles.get", "{}");
    CHECK((before.find("lines") == nullptr || before.find("lines")->as_array().empty()));

    REQUIRE(platform::write_file(root + "/late.subtitles.json",
                                 R"({"cues": [{"start": 0, "end": 4, "text": "Hello"}]})")
                .ok());
    (void)call("step", R"({"ticks": 70})");
    const json::Value shown = call("subtitles.get", "{}");
    REQUIRE(shown.find("lines") != nullptr);
    REQUIRE(shown.find("lines")->as_array().size() == 1);
    CHECK(shown.find("lines")->as_array()[0].find("text")->as_string() == "Hello");
    std::filesystem::remove_all(root);
}

TEST_CASE("a subtitles file that failed to load is tried again when the world starts over") {
    const std::string root = "subtitles_reset_project";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    const std::vector<audio::Frame> silence(44100 * 5, audio::Frame{0.0F, 0.0F});
    REQUIRE(platform::write_file(root + "/voice.wav", audio::encode_wav(silence, 44100)).ok());
    REQUIRE(platform::write_file(root + "/project.json", R"({"format": 1, "name": "Reset"})").ok());
    REQUIRE(platform::write_file(root + "/main.scene.json", R"({"format": 1, "entities": {
        "voice": {"components": {"SoundPlayer": {"stream": "voice.wav", "autoplay": true},
                                 "Subtitles": {"file": "late.subtitles.json"}}}}})")
                .ok());

    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::Session session(components, commands, {.project_root = root});
    const auto call = [&](std::string_view name, std::string_view params) {
        command::Reply reply = session.call(name, parse(params));
        REQUIRE_MESSAGE(reply.ok, reply.message);
        return reply.value;
    };
    (void)call("scene.open", R"({"path": "main.scene.json"})");
    // The file fails to load twice, so the next try waits for a tick well past the start.
    (void)call("step", R"({"ticks": 70})");
    REQUIRE(platform::write_file(root + "/late.subtitles.json",
                                 R"({"cues": [{"start": 0, "end": 4, "text": "Hello"}]})")
                .ok());

    // A replay puts the world back to its start, ticks included: the wait must not outlast it.
    world::World& world = session.world();
    world.reset_state();
    world::World::Counters counters = world.counters();
    counters.tick = 0;
    world.set_counters(counters);
    (void)call("step", R"({"ticks": 5})");
    const json::Value shown = call("subtitles.get", "{}");
    REQUIRE(shown.find("lines") != nullptr);
    REQUIRE(shown.find("lines")->as_array().size() == 1);
    CHECK(shown.find("lines")->as_array()[0].find("text")->as_string() == "Hello");
    std::filesystem::remove_all(root);
}
