#pragma once

#include <span>
#include <string_view>

namespace slash::scene3d::detail {

struct PropKindText {
    std::string_view name;
    std::string_view text;
};

[[nodiscard]] std::span<const PropKindText> prop_kind_texts();

}
