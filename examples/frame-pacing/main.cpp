
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/platform/platform.hpp"
#include "slash/platform/run.hpp"
#include "slash/render/device.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <cstdio>
#include <string>
#include <string_view>

namespace {

namespace command = slash::command;
namespace json = slash::json;

void call(command::Session& session, std::string_view name, std::string_view params) {
    const command::Reply reply = session.call(name, json::parse(params).value());
    const std::string shown =
        reply.ok ? json::write(reply.value, json::Style::Compact) : "error: " + reply.message;
    std::printf("%.*s %.*s\n  -> %s\n", static_cast<int>(name.size()), name.data(),
                static_cast<int>(params.size()), params.data(), shown.c_str());
}

}

int main() {
    auto platform = slash::platform::Platform::create({.headless = true});
    auto loop = slash::platform::Loop::create(platform.value(),
                                              {.tick_hz = 60.0, .max_ticks = 600, .max_fps = 60});
    const auto renderer = slash::render::create_null_device();
    renderer->set_vsync(slash::render::VsyncMode::Enabled);

    slash::world::ComponentRegistry components;
    slash::world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::register_live_commands(
        commands,
        {.platform = &platform.value(), .loop = &loop.value(), .renderer = renderer.get()});
    command::SessionOptions options;
    options.capture_logs = false;
    command::Session session(components, commands, options);

    call(session, "display.list", "{}");

    call(session, "display.set", R"({"vsync": "mailbox", "max_fps": 120})");
    call(session, "display.set", R"({"max_fps": 5000})");

    for (int frame = 0; frame < 90; ++frame) {
        loop.value().frame(nullptr);
    }
    const command::Reply stats = session.call("perf.stats", json::Value());
    std::printf("perf.stats {}\n  -> frames %lld, ticks %lld, catch-up frames %lld, vsync %s, "
                "max_fps %lld, renderer %s\n",
                static_cast<long long>(stats.value.find("frames")->as_int()),
                static_cast<long long>(stats.value.find("ticks")->as_int()),
                static_cast<long long>(stats.value.find("catch_up_frames")->as_int()),
                stats.value.find("vsync")->as_string().c_str(),
                static_cast<long long>(stats.value.find("max_fps")->as_int()),
                stats.value.find("renderer")->as_string().c_str());
    return 0;
}
