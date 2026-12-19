#pragma once

#include "slash/core/result.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace slash::history {

struct Settings {
    enum class Mode : std::uint8_t { Off, Local, Shared };
    Mode mode = Mode::Local;
    std::string dir;
    std::vector<std::string> ignore{".slash/", "build/", ".git/", "node_modules/"};
    std::int64_t max_mb = 1024;
    std::string server;
    std::string token_env = "SLASH_HISTORY_TOKEN";
};

[[nodiscard]] Result<Settings> read_settings(std::string_view project_root);

}
