#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::net::stun {

inline constexpr std::uint32_t kMagicCookie = 0x2112A442U;
inline constexpr std::uint16_t kBindingRequest = 0x0001;
inline constexpr std::uint16_t kBindingSuccess = 0x0101;
inline constexpr std::uint16_t kBindingError = 0x0111;

struct Address {
    std::uint32_t host = 0;
    std::uint16_t port = 0;

    friend bool operator==(const Address&, const Address&) = default;
};

struct Message {
    std::uint16_t type = kBindingRequest;
    std::array<std::uint8_t, 12> transaction{};
    std::optional<std::string> username;
    std::optional<std::uint32_t> priority;
    bool use_candidate = false;
    std::optional<std::uint64_t> ice_controlling;
    std::optional<std::uint64_t> ice_controlled;
    std::optional<Address> mapped;
    std::optional<int> error_code;
    bool has_integrity = false;
};

[[nodiscard]] bool is_stun(std::span<const std::uint8_t> packet);

[[nodiscard]] std::vector<std::uint8_t> encode(const Message& message,
                                               std::string_view integrity_key = {});

[[nodiscard]] std::optional<Message> decode(std::span<const std::uint8_t> packet);

[[nodiscard]] bool check_integrity(std::span<const std::uint8_t> packet, std::string_view key);

[[nodiscard]] std::uint32_t crc32(std::span<const std::uint8_t> bytes);

}
