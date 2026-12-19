#pragma once

#include "slash/core/json.hpp"

#include <string>
#include <vector>

namespace slash::command {

struct ReferencePage {
    std::string path;
    std::string text;
};

[[nodiscard]] std::vector<ReferencePage> reference_pages(const json::Value& describe);

[[nodiscard]] std::vector<std::string> undocumented(const json::Value& describe);

}
