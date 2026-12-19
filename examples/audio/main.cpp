
#include "slash/audio/audio.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/platform/file.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace audio = slash::audio;
namespace command = slash::command;
namespace json = slash::json;
namespace world = slash::world;

constexpr int kRate = 44100;

std::vector<audio::Frame> square(int hz, float amplitude, int frames, bool fade) {
    std::vector<audio::Frame> out(static_cast<std::size_t>(frames));
    for (int i = 0; i < frames; ++i) {
        const bool high = (i * 2 * hz / kRate) % 2 == 0;
        float value = high ? amplitude : -amplitude;
        if (fade) {
            value *= 1.0F - (static_cast<float>(i) / static_cast<float>(frames));
        }
        out[static_cast<std::size_t>(i)] = {value, value};
    }
    return out;
}

void write_sound(const std::string& path, const std::vector<audio::Frame>& frames) {
    if (!slash::platform::write_file(path, audio::encode_wav(frames, kRate))) {
        std::printf("could not write %s\n", path.c_str());
    }
}

void call(command::Session& session, std::string_view name, std::string_view params) {
    const json::Value value = json::parse(params).value();
    std::printf("%.*s %s\n", static_cast<int>(name.size()), name.data(),
                json::write(value, json::Style::Compact).c_str());
    const command::Reply reply = session.call(name, value);
    std::puts(json::write(reply.ok ? reply.value : json::Value(reply.message), json::Style::Compact)
                  .c_str());
}

}

int main() {
    write_sound("audio/theme.wav", square(220, 0.5F, 2 * kRate, false));
    write_sound("audio/step_left.wav", square(880, 0.8F, kRate / 10, true));
    write_sound("audio/step_right.wav", square(660, 0.8F, kRate / 10, true));
    std::puts("wrote audio/theme.wav, audio/step_left.wav and audio/step_right.wav");

    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::SessionOptions options;
    options.project_root = ".";
    options.capture_logs = false;
    command::Session session(components, commands, options);

    call(session, "scene.open", R"({"path": "main.scene.json"})");
    call(session, "events.subscribe", R"({"kinds": ["finished"]})");
    call(session, "step", R"({"ticks": 6})");
    call(session, "audio.state", "{}");

    call(session, "audio.play", R"({"id": "footsteps"})");
    call(session, "step", R"({"ticks": 3})");
    call(session, "audio.state", R"({"ids": ["footsteps"]})");
    call(session, "audio.capture", R"({"bus": "Sfx", "seconds": 0.05, "slices": 5})");

    call(session, "step", R"({"ticks": 6})");
    call(session, "events.read", R"({"subscription": "events_1"})");
    call(session, "component.set",
         R"({"id": "footsteps", "components": {"Transform2D": {"position": [520, 180]}}})");
    call(session, "audio.play", R"({"id": "footsteps"})");
    call(session, "step", R"({"ticks": 1})");
    call(session, "audio.state", R"({"ids": ["footsteps"]})");

    call(session, "audio.set_bus", R"({"bus": "Music", "mute": true})");
    call(session, "step", R"({"ticks": 2})");
    call(session, "audio.capture", R"({"seconds": 0.01, "slices": 0})");
    call(session, "audio.set_bus", R"({"bus": "Music", "mute": false})");
    call(session, "step", R"({"ticks": 30})");

    call(session, "audio.capture", R"({"seconds": 0.5, "path": "build/master.wav"})");
    return 0;
}
