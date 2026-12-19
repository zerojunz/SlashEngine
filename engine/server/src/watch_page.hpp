#pragma once

#include <string>
#include <string_view>

namespace slash::server {

[[nodiscard]] std::string watch_page(std::string_view session);

}
