#pragma once

#include "slash/core/result.hpp"

#include <cstdint>
#include <string>
#include <string_view>

// Crash reports: a game catches its own crashes (a fatal signal such as SIGSEGV or SIGABRT, or on
// Windows an unhandled exception) and writes a report before it dies: why, the stack (each
// frame's module, offset in it and, where the module exports it, symbol), the last log lines,
// the game's name and version, the engine's version and the platform. The crash.analyze command
// groups reports and names the likely cause in the game's code. A running game's reports go in
// the player's folder for the game (crashes/), headless runs' and tests' in the project's
// .slash/crashes/.
namespace slash::platform {

// The format reports are written in, as files named crash-<time>-<process>.crash.json.
inline constexpr std::int64_t kCrashFormat = 1;

// What every report records about the game.
struct CrashSettings {
    std::string folder; // where reports go; made when the first is written
    std::string game;   // the project's name
    std::string game_version;
    std::size_t log_lines = 32; // the last log lines kept, at most 64
};

// Catches crashes in this process from now on, for the whole process: each writes a report, then
// the process dies as it would have. Again replaces the settings; does nothing on the web.
void install_crash_handler(CrashSettings settings);
// Stops catching crashes.
void uninstall_crash_handler();
// Whether crashes are caught.
[[nodiscard]] bool crash_handler_installed();

// Writes a report now, as a crash would, giving reason as its cause (such as "test"), and returns
// its path. Fails before install_crash_handler.
Result<std::string> write_crash_report(std::string_view reason);

// The player's crash folder for a game of that name: the system's folder for the game's data,
// then crashes/. Empty where the system has none.
[[nodiscard]] std::string user_crash_folder(std::string_view game_name);
// The crash folder in a project's folder: <project>/.slash/crashes/.
[[nodiscard]] std::string project_crash_folder(std::string_view project_folder);

} // namespace slash::platform
