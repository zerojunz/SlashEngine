#include "slash/audio/audio.hpp"
#include "slash/audio/sound_graph.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/platform/file.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <filesystem>
#include <map>
#include <memory>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace slash;

constexpr int kRate = 48000;

json::Value parse(std::string_view text) {
    auto value = json::parse(text);
    REQUIRE_MESSAGE(value, std::string(text));
    return std::move(value).value();
}

// The stream a .audio.json document with a graph plays.
std::shared_ptr<const audio::Stream> graph(std::string_view text) {
    auto file = audio::parse_stream_file(parse(text));
    REQUIRE_MESSAGE(file, file.error().message);
    REQUIRE(file.value().kind == audio::StreamFile::Kind::Graph);
    return audio::graph_stream(file.value().graph, {});
}

std::vector<audio::Frame> play(std::string_view text, double seconds,
                               const std::map<std::string, json::Value>& parameters = {}) {
    return audio::render_stream(*graph(text), kRate, seconds, parameters);
}

// Times the left channel rises through 0.
int rising(const std::vector<audio::Frame>& frames, std::size_t from = 0, std::size_t to = 0) {
    int count = 0;
    to = to == 0 ? frames.size() : to;
    for (std::size_t i = std::max<std::size_t>(from, 1); i < to; ++i) {
        if (frames[i - 1].left < 0.0F && frames[i].left >= 0.0F) {
            ++count;
        }
    }
    return count;
}

float peak(const std::vector<audio::Frame>& frames, std::size_t from, std::size_t to) {
    float out = 0.0F;
    for (std::size_t i = from; i < std::min(to, frames.size()); ++i) {
        out = std::max({out, std::abs(frames[i].left), std::abs(frames[i].right)});
    }
    return out;
}

float rms(const std::vector<audio::Frame>& frames) {
    double sum = 0.0;
    for (const audio::Frame& frame : frames) {
        sum += static_cast<double>(frame.left) * static_cast<double>(frame.left);
    }
    return static_cast<float>(std::sqrt(sum / static_cast<double>(frames.size())));
}

std::vector<std::string> messages(std::string_view text) {
    std::vector<std::string> out;
    for (const auto& error : audio::validate_stream_file(parse(text))) {
        out.push_back(error.path + ": " + error.message);
    }
    return out;
}

} // namespace

TEST_CASE("a sound graph makes its oscillators' waves, with inputs a player sets") {
    constexpr std::string_view kTone = R"({"format": 1, "graph": {
        "inputs": {"pitch": 440},
        "nodes": {"tone": {"type": "sine", "frequency": "pitch", "amplitude": 0.5}},
        "output": "tone", "length": 1}})";
    const auto frames = play(kTone, 2.0);
    // It ends at its length.
    CHECK(frames.size() == static_cast<std::size_t>(kRate));
    CHECK(rising(frames) == doctest::Approx(440).epsilon(0.01));
    CHECK(peak(frames, 0, frames.size()) == doctest::Approx(0.5F).epsilon(0.001));
    CHECK(frames[100].left == frames[100].right);

    // A player's parameter sets the input.
    const auto lower = play(kTone, 1.0, {{"pitch", json::Value(220.0)}});
    CHECK(rising(lower) == doctest::Approx(220).epsilon(0.01));

    // Set as it plays, at the next mix.
    const auto playback = graph(kTone)->instantiate(kRate, 1);
    playback->start(0.0);
    std::vector<audio::Frame> half(kRate / 2);
    CHECK(playback->mix(half.data(), 1.0F, kRate / 2) == kRate / 2);
    CHECK(rising(half) == doctest::Approx(220).epsilon(0.01));
    playback->set_parameter("pitch", json::Value(880.0));
    CHECK(playback->parameter("pitch").as_double() == 880.0);
    CHECK(playback->mix(half.data(), 1.0F, kRate / 2) == kRate / 2);
    CHECK(rising(half) == doctest::Approx(440).epsilon(0.01));
    CHECK_FALSE(playback->is_playing());

    // Square, saw and triangle waves; an oscillator's frequency can be another's output.
    const auto shapes = play(R"({"format": 1, "graph": {"nodes": {
        "a": {"type": "square", "frequency": 100, "width": 0.25},
        "b": {"type": "saw", "frequency": 100},
        "c": {"type": "triangle", "frequency": 100}},
        "output": {"left": "a", "right": "b"}, "length": 0.1}})",
                             1.0);
    REQUIRE(shapes.size() == kRate / 10);
    int high = 0;
    for (const audio::Frame& frame : shapes) {
        high += frame.left > 0.0F ? 1 : 0;
    }
    CHECK(static_cast<double>(high) / static_cast<double>(shapes.size()) ==
          doctest::Approx(0.25).epsilon(0.01));
    CHECK(shapes[240].right == doctest::Approx(0.0F).epsilon(0.01)); // half way up the saw
    const auto vibrato = play(R"({"format": 1, "graph": {"nodes": {
        "wobble": {"type": "sine", "frequency": 2, "amplitude": 100, "offset": 300},
        "tone": {"type": "sine", "frequency": "wobble"}}, "output": "tone", "length": 1}})",
                              1.0);
    CHECK(rising(vibrato) == doctest::Approx(300).epsilon(0.02));
    CHECK(rising(vibrato, 0, kRate / 4) > rising(vibrato, kRate / 4, kRate / 2));
}

TEST_CASE("a sound graph's envelopes, sums, filters and delays shape its sound") {
    const auto note = play(R"({"format": 1, "graph": {"nodes": {
        "tone": {"type": "square", "frequency": 200},
        "env": {"type": "envelope", "attack": 0.05, "decay": 0.05, "sustain": 0.5,
                "release": 0.1, "duration": 0.2},
        "voice": {"type": "multiply", "inputs": ["tone", "env"]}},
        "output": "voice", "length": 0.5}})",
                           1.0);
    REQUIRE(note.size() == kRate / 2);
    const auto at = [](double seconds) { return static_cast<std::size_t>(seconds * kRate); };
    CHECK(peak(note, at(0.0), at(0.02)) < 0.45F);                                   // rising
    CHECK(peak(note, at(0.045), at(0.055)) == doctest::Approx(1.0F).epsilon(0.05)); // at the top
    CHECK(peak(note, at(0.12), at(0.19)) == doctest::Approx(0.5F).epsilon(0.01));   // sustained
    CHECK(peak(note, at(0.26), at(0.29)) < 0.25F);                                  // released
    CHECK(peak(note, at(0.31), at(0.5)) == 0.0F);

    // A gate input opens and closes it.
    constexpr std::string_view kGated = R"({"format": 1, "graph": {"inputs": {"gate": 0},
        "nodes": {"tone": {"type": "sine", "frequency": 300},
                  "env": {"type": "envelope", "gate": "gate", "attack": 0, "release": 0},
                  "voice": {"type": "multiply", "inputs": ["tone", "env"]}},
        "output": "voice"}})";
    CHECK(peak(play(kGated, 0.1), 0, kRate) == 0.0F);
    CHECK(peak(play(kGated, 0.1, {{"gate", json::Value(true)}}), 0, kRate) ==
          doctest::Approx(1.0F).epsilon(0.01));

    // Sums, and filters that keep the low or the high.
    const auto sum = play(R"({"format": 1, "graph": {"nodes": {
        "a": {"type": "sine", "frequency": 100, "amplitude": 0.25},
        "b": {"type": "sine", "frequency": 100, "amplitude": 0.25},
        "both": {"type": "add", "inputs": ["a", "b", 0.1]}}, "output": "both"}})",
                          0.1);
    CHECK(peak(sum, 0, sum.size()) == doctest::Approx(0.6F).epsilon(0.001));
    const auto filtered = [](std::string_view type, int frequency) {
        return rms(play(R"({"format": 1, "graph": {"nodes": {
            "tone": {"type": "sine", "frequency": )" +
                            std::to_string(frequency) + R"(},
            "filter": {"type": ")" +
                            std::string(type) +
                            R"(", "input": "tone", "cutoff": 1000}}, "output": "filter"}})",
                        0.5));
    };
    const float full = std::sqrt(0.5F);
    CHECK(filtered("low_pass", 100) == doctest::Approx(full).epsilon(0.02));
    CHECK(filtered("low_pass", 8000) < full * 0.05F);
    CHECK(filtered("high_pass", 100) < full * 0.05F);
    CHECK(filtered("high_pass", 8000) == doctest::Approx(full).epsilon(0.02));
    CHECK(filtered("band_pass", 1000) == doctest::Approx(full).epsilon(0.05));
    CHECK(filtered("band_pass", 100) < full * 0.2F);

    // A click, then its echo 0.1 seconds on, at half.
    const auto echo = play(R"({"format": 1, "graph": {"nodes": {
        "click": {"type": "envelope", "attack": 0, "decay": 0.01, "sustain": 0, "release": 0},
        "echo": {"type": "delay", "input": "click", "time": 0.1, "feedback": 0, "mix": 0.5}},
        "output": "echo", "length": 0.3}})",
                           1.0);
    CHECK(peak(echo, 0, at(0.02)) == doctest::Approx(0.5F).epsilon(0.02));
    CHECK(peak(echo, at(0.03), at(0.09)) == 0.0F);
    CHECK(peak(echo, at(0.1), at(0.12)) == doctest::Approx(0.5F).epsilon(0.02));

    // Noise from a seed: the same for the same seed and player.
    constexpr std::string_view kNoise = R"({"format": 1, "graph": {"nodes": {
        "hiss": {"type": "noise", "amplitude": 0.3, "seed": 7}}, "output": "hiss"}})";
    const auto hiss = play(kNoise, 0.1);
    CHECK(hiss == play(kNoise, 0.1));
    CHECK(peak(hiss, 0, hiss.size()) <= 0.3F);
    CHECK(rms(hiss) == doctest::Approx(0.3F / std::sqrt(3.0F)).epsilon(0.05));
}

TEST_CASE("a sound graph says what is wrong with it, at each place") {
    CHECK(messages(R"({"format": 1, "graph": {"nodes": {
        "tone": {"type": "sine", "frequncy": 300}}, "output": "tone"}})") ==
          std::vector<std::string>{"/graph/nodes/tone/frequncy: a sine node has no "
                                   "\"frequncy\"; did you mean \"frequency\"?"});
    CHECK(messages(R"({"format": 1, "graph": {"inputs": {"pitch": 1}, "nodes": {
        "tone": {"type": "sine", "frequency": "ptich"}}, "output": "tones"}})") ==
          std::vector<std::string>{
              "/graph/nodes/tone/frequency: no input or node is named \"ptich\"; did you mean "
              "\"pitch\"?",
              "/graph/output: no input or node is named \"tones\"; did you mean \"tone\"?"});
    CHECK(messages(R"({"format": 1, "graph": {"nodes": {
        "a": {"type": "add", "inputs": ["b"]}, "b": {"type": "low_pass", "input": "a"}},
        "output": "a"}})") ==
          std::vector<std::string>{"/graph/nodes/a: the nodes read each other round: \"a\" reads "
                                   "\"b\" reads \"a\""});
    CHECK(messages(R"({"format": 1, "graph": {"inputs": {"a": 1}, "nodes": {
        "a": {"type": "multiply"}, "w": {"type": "wave", "stream": "song.audio.json"}},
        "output": {"left": "a"}}})") ==
          std::vector<std::string>{
              "/graph/nodes/a: an input already has this name",
              "/graph/nodes/a: a multiply node needs inputs",
              "/graph/nodes/w/stream: expected a .wav, .ogg or .mp3 file in the project",
              "/graph/output: an output object needs \"left\" and \"right\""});
    CHECK(messages(R"({"format": 1, "graph": {"nodes": {"t": {"type": "wobble"}},
        "output": "t"}})")
              .front()
              .starts_with("/graph/nodes/t/type:"));
    CHECK(messages(R"({"format": 1, "source": "a.wav", "graph": {"nodes": {
        "t": {"type": "sine"}}, "output": "t"}})") ==
          std::vector<std::string>{": has both \"source\" and \"graph\"; a file is one sound, "
                                   "randomizer, piece of music, generator, polyphonic stream, "
                                   "microphone or sound graph"});
}

TEST_CASE("a sound graph plays sounds, through a player and audio.analyze") {
    const std::string root = "sound_graph_project";
    std::filesystem::remove_all(root);
    REQUIRE(platform::create_directories(root + "/sfx").ok());
    // A tenth of a second of a 1 kHz tone at 44.1 kHz.
    std::vector<audio::Frame> beep(4410);
    for (std::size_t i = 0; i < beep.size(); ++i) {
        const auto v = static_cast<float>(
            0.5 * std::sin(2.0 * std::numbers::pi * 1000.0 * static_cast<double>(i) / 44100.0));
        beep[i] = {v, v};
    }
    REQUIRE(platform::write_file(root + "/sfx/beep.wav", audio::encode_wav(beep, 44100)).ok());
    REQUIRE(platform::write_file(root + "/sfx/chirp.audio.json", R"({"format": 1, "graph": {
        "inputs": {"pitch": 1},
        "nodes": {"beep": {"type": "wave", "stream": "sfx/beep.wav", "pitch": "pitch",
                           "loop": true}},
        "output": "beep", "length": 0.5}})")
                .ok());
    REQUIRE(platform::write_file(root + "/sfx/missing.audio.json", R"({"format": 1, "graph": {
        "nodes": {"beep": {"type": "wave", "stream": "sfx/gone.wav"}}, "output": "beep"}})")
                .ok());
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::Session session(components, commands,
                             command::SessionOptions{.project_root = root, .capture_logs = false});
    const auto call = [&](std::string_view name, std::string_view params) {
        return session.call(name, parse(params));
    };
    command::Reply reply = call("audio.analyze", R"({"path": "sfx/chirp.audio.json"})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    // Looped for its half second.
    CHECK(reply.value["seconds"].as_double() == doctest::Approx(0.5).epsilon(0.01));
    CHECK(reply.value["peak_db"].as_double() == doctest::Approx(-6.0).epsilon(0.02));
    reply = call("audio.analyze",
                 R"({"path": "sfx/chirp.audio.json", "parameters": {"pitch": 2}, "seconds": 0.2})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(reply.value["seconds"].as_double() == doctest::Approx(0.2).epsilon(0.01));
    reply = call("audio.analyze", R"({"path": "sfx/chirp.audio.json", "parameters": {"pich": 2}})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.message == "/parameters/pich: \"sfx/chirp.audio.json\" has no input \"pich\"; did "
                           "you mean \"pitch\"?");
    reply = call("audio.analyze", R"({"path": "sfx/missing.audio.json"})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.message.find("sfx/gone.wav") != std::string::npos);

    // A player plays it with its parameters.
    reply = call("entity.create", R"({"id": "chirp", "components": {"SoundPlayer": {
        "stream": "sfx/chirp.audio.json", "autoplay": true, "parameters": {"pitch": 1}}}})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    reply = call("step", R"({"ticks": 12})");
    REQUIRE(reply.ok);
    reply = call("audio.analyze", R"({"bus": "Master", "seconds": 0.2})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(reply.value["peak_db"].as_double() == doctest::Approx(-6.0).epsilon(0.05));
    reply = call("step", R"({"ticks": 60})");
    REQUIRE(reply.ok);
    CHECK_FALSE(
        session.world().ecs().get<world::SoundPlayer>(session.world().find("chirp")).playing);
    std::filesystem::remove_all(root);
}
