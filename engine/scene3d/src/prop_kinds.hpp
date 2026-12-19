#pragma once

#include <span>
#include <string_view>

namespace slash::scene3d::detail {

// A built-in prop kind: its name and its recipe as canonical JSON text (prop_kinds.cpp).
struct PropKindText {
    std::string_view name;
    std::string_view text;
};

// The 16 built-in kinds, in the order prop.hpp lists them.
[[nodiscard]] std::span<const PropKindText> prop_kind_texts();

} // namespace slash::scene3d::detail
