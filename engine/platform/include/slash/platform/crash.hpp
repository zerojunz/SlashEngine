#pragma once

#include "slash/core/result.hpp"

#include <cstdint>
#include <string>
#include <string_view>

namespace slash::platform {

inline constexpr std::int64_t kCrashFormat = 1;

struct CrashSettings {
    std::string folder;
    std::string game;
    std::string game_version;
    std::size_t log_lines = 32;
};

void install_crash_handler(CrashSettings settings);
void uninstall_crash_handler();
[[nodiscard]] bool crash_handler_installed();

Result<std::string> write_crash_report(std::string_view reason);

[[nodiscard]] std::string user_crash_folder(std::string_view game_name);
[[nodiscard]] std::string project_crash_folder(std::string_view project_folder);

}
