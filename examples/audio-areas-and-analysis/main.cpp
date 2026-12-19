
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

std::vector<audio::Frame> square(int hz, float amplitude, int frames) {
    std::vector<audio::Frame> out(static_cast<std::size_t>(frames));
    for (int i = 0; i < frames; ++i) {
        const float value = (i * 2 * hz / kRate) % 2 == 0 ? amplitude : -amplitude;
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
    write_sound("audio/hum.wav", square(220, 0.5F, 3 * kRate));
    write_sound("audio/chirp.wav", square(880, 0.25F, 3 * kRate));
    std::puts("wrote audio/hum.wav and audio/chirp.wav");

    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::SessionOptions options;
    options.project_root = ".";
    options.capture_logs = false;
    command::Session session(components, commands, options);

    call(session, "scene.open", R"({"path": "main.scene.json"})");
    call(session, "step", R"({"ticks": 12})");
    call(session, "audio.spectrum", "{}");
    call(session, "audio.set_bus", R"({"bus": "Voice", "effect": 0, "enabled": false})");
    call(session, "step", R"({"ticks": 6})");
    call(session, "audio.spectrum", R"({"ranges": [[200, 240], [420, 460]]})");
    call(session, "audio.set_bus", R"({"bus": "Voice", "mute": true})");

    call(session, "audio.play", R"({"id": "bat"})");
    call(session, "step", R"({"ticks": 2})");
    call(session, "audio.state", R"({"ids": ["bat"]})");
    call(session, "component.set",
         R"({"id": "bat", "components": {"Transform2D": {"position": [480, 180]}}})");
    call(session, "step", R"({"ticks": 2})");
    call(session, "audio.state", R"({"ids": ["bat"]})");

    call(session, "audio.record", R"({"recording": true})");
    call(session, "step", R"({"ticks": 30})");
    call(session, "audio.record", R"({"recording": false, "path": "build/take.wav"})");
    call(session, "audio.state", "{}");
    return 0;
}
