#pragma once

#include "slash/core/result.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace slash::importer {

[[nodiscard]] Result<std::string> gunzip(std::string_view bytes);

[[nodiscard]] Result<std::string> inflate(std::string_view bytes, std::size_t& consumed);

[[nodiscard]] Result<std::string> unbrotli(std::string_view bytes);

[[nodiscard]] std::uint32_t crc32(std::string_view bytes);

}
