#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::platform {

[[nodiscard]] std::string system_ca_certificates();

[[nodiscard]] bool system_trusts(std::span<const std::span<const std::uint8_t>> chain,
                                 std::string_view host);

[[nodiscard]] bool system_trust_available();

}
