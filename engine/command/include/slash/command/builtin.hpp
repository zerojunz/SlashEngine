#pragma once

#include "slash/command/command.hpp"

#include <optional>
#include <string_view>

namespace slash::platform {
class Loop;
class Platform;
}

namespace slash::render {
class RenderDevice;
struct PathTrace3D;
}

namespace slash::canvas {
class CanvasRenderer;
}

namespace slash::command {

class Session;

void register_builtin_commands(Registry& registry);

void register_run_commands(Registry& registry);

struct LiveGame {
    platform::Platform* platform = nullptr;
    platform::Loop* loop = nullptr;
    render::RenderDevice* renderer = nullptr;
    const canvas::CanvasRenderer* canvas = nullptr;
    std::optional<render::PathTrace3D>* path_trace = nullptr;
};

void register_live_commands(Registry& registry, const LiveGame& game);

Reply open_or_new_scene(Session& session, std::string_view path);

}
