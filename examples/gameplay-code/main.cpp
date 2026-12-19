
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/exporter/commands.hpp"
#include "slash/gameplay/host.hpp"
#include "slash/platform/file.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <cstdio>
#include <string>
#include <string_view>

namespace {

namespace command = slash::command;
namespace json = slash::json;

constexpr const char* kSource = "src/game.cpp";

command::Reply call(command::Session& session, std::string_view name, std::string_view params) {
    const json::Value value = json::parse(params).value();
    std::printf("%.*s %s\n", static_cast<int>(name.size()), name.data(),
                json::write(value, json::Style::Compact).c_str());
    command::Reply reply = session.call(name, value);
    if (reply.ok) {
        std::puts(json::write(reply.value, json::Style::Compact).c_str());
    } else {
        std::printf("error: %s\n", reply.message.c_str());
    }
    return reply;
}

void rewrite(std::string_view from, std::string_view to) {
    std::string text = slash::platform::read_file(kSource).value();
    text.replace(text.find(from), from.size(), to);
    (void)slash::platform::write_file(kSource, text);
}

}

int main() {
    slash::world::ComponentRegistry components;
    slash::world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    slash::exporter::register_export_commands(commands);
    slash::gameplay::Host code(components, slash::gameplay::library_path("."));
    command::SessionOptions options;
    options.gameplay = &code;
    command::Session session(components, commands, options);

    call(session, "gameplay.build", "{}");
    call(session, "scene.open", R"({"path": "scenes/main.scene.json"})");
    call(session, "step", R"({"ticks": 60})");
    call(session, "world.query", R"({"include": ["Wallet"]})");

    rewrite("    int income = 1; // coins a tick\n",
            "    int income = 1; // coins a tick\n    int bonus = 10;\n");
    rewrite("SLASH_COMPONENT(Wallet, coins, income)",
            "SLASH_COMPONENT(Wallet, coins, income, bonus)");
    rewrite("wallet.coins += wallet.income;", "wallet.coins += wallet.income + wallet.bonus;");
    call(session, "gameplay.build", "{}");
    call(session, "step", R"({"ticks": 60})");
    call(session, "world.query", R"({"include": ["Wallet"]})");

    rewrite("wallet.income + wallet.bonus;", "wallet.income + wallet.bonsu;");
    const command::Reply failed = call(session, "gameplay.build", "{}");
    for (const json::Value& error : failed.data.find("errors")->as_array()) {
        std::printf("  %s:%s\n", error.find("file")->as_string().c_str(),
                    std::to_string(error.find("line")->as_int()).c_str());
    }
    call(session, "step", R"({"ticks": 1})");
    call(session, "world.query", R"({"include": ["Wallet"]})");
    return 0;
}
