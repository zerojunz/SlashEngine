#pragma once

#include "slash/core/result.hpp"
#include "slash/render/device.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace slash::runtime {

inline constexpr std::uint32_t kIconSize = 1024;
inline constexpr std::uint32_t kWindowIconSize = 256;

[[nodiscard]] render::Image default_icon(std::uint32_t size);

[[nodiscard]] Result<render::Image> decode_icon(std::string_view bytes);

[[nodiscard]] render::Image
window_icon(std::string_view path,
            const std::function<Result<std::string>(std::string_view path)>& read);

}
