
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/library/commands.hpp"
#include "slash/platform/file.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <cstdio>
#include <string>
#include <string_view>

namespace {

namespace command = slash::command;
namespace json = slash::json;

json::Value call(command::Session& session, std::string_view name, std::string_view params) {
    const json::Value value = json::parse(params).value();
    std::printf("%.*s %s\n", static_cast<int>(name.size()), name.data(),
                json::write(value, json::Style::Compact).c_str());
    const command::Reply reply = session.call(name, value);
    const json::Value shown = reply.ok ? reply.value : json::Value(reply.message);
    std::puts(json::write(shown, json::Style::Compact).c_str());
    return shown;
}

void edit(const std::string& path, std::string_view from, std::string_view to) {
    std::string text = slash::platform::read_file(path).value();
    for (std::size_t at = text.find(from); at != std::string::npos;
         at = text.find(from, at + to.size())) {
        text.replace(at, from.size(), to);
    }
    (void)slash::platform::write_file(path, text);
    std::printf("edit %s\n", path.c_str());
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

    const json::Value crate = call(game, "asset.add", R"({"path": "props/crate.obj",
        "description": "A wooden shipping crate.", "tags": ["crate", "prop"], "author": "Ana",
        "license": "CC-BY-4.0", "review": true,
        "cleanup": {"up": "z", "scale": 0.01, "pivot": [0.5, 0, 0.5], "collision": "convex"}})");
    const std::string id = crate.find("id")->as_string();
    call(game, "asset.info", R"({"id": ")" + id + R"("})");
    std::printf("game/library.json %s\n",
                json::write(json::parse(slash::platform::read_file("game/library.json").value())
                                .value()["assets"]["props/crate.obj"],
                            json::Style::Compact)
                    .c_str());

    edit("game/props/crate.obj", " 80\n", " 120\n");
    call(game, "asset.check", "{}");
    const json::Value taller = call(game, "asset.add", R"({"path": "props/crate.obj"})");
    call(game, "asset.info", R"({"id": ")" + taller.find("id")->as_string() + R"("})");
    call(game, "asset.check", "{}");

    options.project_root = "town";
    command::Session town(components, commands, options);
    call(town, "asset.search", R"({"text": "crate"})");
    call(town, "asset.use",
         R"({"id": ")" + taller.find("id")->as_string() + R"(", "path": "props/crate.glb"})");
    call(town, "model.inspect", R"({"path": "props/crate.glb", "brief": true})");
    return 0;
}
