#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace slash::platform {

[[nodiscard]] std::vector<std::string>
system_fonts_for(std::string_view text, std::string_view language, std::string_view script);

}
