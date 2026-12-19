
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/log.hpp"
#include "slash/platform/crash.hpp"
#include "slash/platform/file.hpp"
#include "slash/runtime/game.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <cstdio>
#include <string>
#include <string_view>

namespace {

namespace json = slash::json;
namespace platform = slash::platform;

json::Value parse(std::string_view text) {
    return json::parse(text).value();
}

std::string text_of(const json::Value& value) {
    return json::write(value, json::Style::Compact);
}

void print_groups(const json::Value& analysis, bool details) {
    std::printf("reports: %lld in %lld groups\n",
                static_cast<long long>(analysis.find("reports")->as_int()),
                static_cast<long long>(analysis.find("group_count")->as_int()));
    for (const json::Value& group : analysis.find("groups")->as_array()) {
        std::printf("  %s x%lld, versions %s\n", group.find("reason")->as_string().c_str(),
                    static_cast<long long>(group.find("count")->as_int()),
                    text_of(*group.find("game_versions")).c_str());
        if (const json::Value* cause = group.find("cause"); cause != nullptr) {
            std::printf("    cause: %s at %s:%lld (frame %lld)\n",
                        cause->find("function")->as_string().c_str(),
                        cause->find("file")->as_string().c_str(),
                        static_cast<long long>(cause->find("line")->as_int()),
                        static_cast<long long>(cause->find("frame")->as_int()));
        } else {
            std::printf("    cause: not in the game's code\n");
        }
        if (details) {
            std::printf("    last: %s, log: %s\n", group.find("last")->as_string().c_str(),
                        group.find("log")->as_array().back().as_string().c_str());
        }
    }
}

}

int main() {
    const std::string folder = platform::project_crash_folder(".");
    if (auto old = platform::list_files(folder); old) {
        for (const std::string& file : old.value()) {
            (void)platform::remove_file(folder + file);
        }
    }

    auto game = slash::runtime::Game::start({.data_dir = ".", .headless = true, .max_ticks = 1});
    if (!game) {
        std::fprintf(stderr, "%s\n", game.error().message.c_str());
        return 1;
    }
    std::printf("handler: %s, reports in .slash/crashes/ (headless)\n",
                platform::crash_handler_installed() ? "installed" : "off");

    slash::log::info("loading level", {{"level", 3}});
    auto written = platform::write_crash_report("example");
    if (!written) {
        std::fprintf(stderr, "%s\n", written.error().message.c_str());
        return 1;
    }
    const json::Value report = parse(platform::read_file(written.value()).value());
    std::printf(
        "report: reason %s, game %s %s, %s frames, last log line has \"loading level\": "
        "%s\n",
        report.find("reason")->as_string().c_str(), report.find("game")->as_string().c_str(),
        report.find("game_version")->as_string().c_str(),
        report.find("frames")->as_array().empty() ? "no" : "some",
        report.find("log")->as_array().back().as_string().find("loading level") != std::string::npos
            ? "yes"
            : "no");

    slash::world::ComponentRegistry components;
    slash::world::register_builtin_components(components);
    slash::command::Registry commands;
    slash::command::register_builtin_commands(commands);

    std::printf("crash.analyze in this project:\n");
    slash::command::Session session(components, commands, {.project_root = "."});
    print_groups(session.call("crash.analyze", parse("{}")).value, false);

    std::printf("crash.analyze of a player's reports for player-game/:\n");
    slash::command::Session player(components, commands, {.project_root = "player-game"});
    print_groups(player.call("crash.analyze", parse(R"({"folder": "crashes"})")).value, true);
    return 0;
}
