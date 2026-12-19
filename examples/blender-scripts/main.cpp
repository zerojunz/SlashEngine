
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/library/commands.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <algorithm>
#include <cstdio>
#include <string>
#include <string_view>

namespace {

namespace command = slash::command;
namespace json = slash::json;

json::Value call(command::Session& session, std::string_view name, std::string_view params,
                 bool show = true) {
    const json::Value value = json::parse(params).value();
    std::printf("%.*s %s\n", static_cast<int>(name.size()), name.data(),
                json::write(value, json::Style::Compact).c_str());
    const command::Reply reply = session.call(name, value);
    const json::Value shown = reply.ok ? reply.value : json::Value(reply.message);
    if (show) {
        std::puts(json::write(shown, json::Style::Compact).c_str());
    }
    return shown;
}

}

int main() {
    slash::world::ComponentRegistry components;
    slash::world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    slash::library::register_commands(commands);

    command::SessionOptions options;
    options.capture_logs = false;
    options.library_dir = "library";
    options.project_root = "game";
    command::Session game(components, commands, options);

    const json::Value shelf = call(game, "asset.generate", R"({"type": "model",
        "prompt": "a wooden bookshelf", "script": "tools/shelf.py", "tags": ["furniture"],
        "parameters": {"name": "Shelf", "width": 0.8, "depth": 0.3, "height": 1.8, "boards": 5},
        "path": "props/shelf.glb"})");
    const std::string id = shelf.find("id")->as_string();
    const json::Value info = call(game, "asset.info", R"({"id": ")" + id + R"("})", false);
    std::printf("generator %s, model %s, script: %s...\n",
                info.find("generator")->as_string().c_str(),
                info.find("model")->as_string().c_str(),
                info.find("request")->find("script")->as_string().substr(0, 47).c_str());

    const json::Value wide = call(game, "asset.refine",
                                  R"({"id": ")" + id +
                                      R"(", "parameters": {"width": 1.6},
        "path": "props/wide_shelf.glb"})");
    call(game, "model.inspect", R"({"path": "props/wide_shelf.glb", "brief": true})");

    call(game, "asset.generate", R"({"type": "model", "prompt": "a wooden bookshelf",
        "script": "tools/shelf.py",
        "parameters": {"name": "Shelf", "width": 0.8, "depth": 0.3, "height": 1.8, "boards": 5}})");

    std::erase(options.capabilities, command::Capability::Build);
    command::Session served(components, commands, options);
    call(served, "asset.generate", R"({"type": "model", "prompt": "a low bookshelf",
        "script": "tools/shelf.py",
        "parameters": {"name": "Shelf", "width": 0.8, "depth": 0.3, "height": 0.9, "boards": 3}})");
    return 0;
}
