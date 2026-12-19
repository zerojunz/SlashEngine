#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace slash::history {

struct OpenScene {
    std::string session;
    std::string scene;
    std::string client;
    std::int64_t pid = 0;
    bool unsaved = false;
};

[[nodiscard]] std::vector<OpenScene> open_scenes(std::string_view project_root);

}
