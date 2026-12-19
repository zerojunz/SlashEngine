#pragma once

#include <cstring>
#include <type_traits>

namespace slash {

template <typename To, typename From>
    requires(sizeof(To) == sizeof(From) && std::is_trivially_copyable_v<To> &&
             std::is_trivially_copyable_v<From>)
[[nodiscard]] To bit_cast(const From& value) noexcept {
    To out{};
    std::memcpy(&out, &value, sizeof(out));
    return out;
}

}
