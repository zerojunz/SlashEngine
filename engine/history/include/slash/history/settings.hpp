#pragma once

#include "slash/core/result.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Project history's settings in project.json's "history" object.
namespace slash::history {

struct Settings {
    enum class Mode : std::uint8_t { Off, Local, Shared };
    Mode mode = Mode::Local;
    std::string dir; // ".slash/history" for Local, "history" for Shared, unless set
    std::vector<std::string> ignore{".slash/", "build/", ".git/", "node_modules/"};
    std::int64_t max_mb = 1024;
    std::string server;
    std::string token_env = "SLASH_HISTORY_TOKEN";
};

// project.json's "history" object; no file or no key gives the defaults.
[[nodiscard]] Result<Settings> read_settings(std::string_view project_root);

} // namespace slash::history
