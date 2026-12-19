#pragma once

#include "slash/core/result.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace slash::render::detail {

[[nodiscard]] Result<std::vector<std::uint8_t>> compile_hlsl(std::string_view source,
                                                             const char* entry, const char* target);

}
