#pragma once

#include "slash/core/json.hpp"

#include <string_view>

namespace slash::importer::unreal_text {

[[nodiscard]] std::string_view trimmed(std::string_view text);

[[nodiscard]] json::Value text_tree(std::string_view text);

[[nodiscard]] json::Value niagara_from_text(std::string_view text, const json::Value& enums);

}
