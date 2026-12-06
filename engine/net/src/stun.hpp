#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// STUN messages (RFC 8489) as ICE uses them (RFC 8445): binding requests, responses and
// indications with the attributes connectivity checks carry, short-term credentials' message
// integrity and the fingerprint. IPv4 addresses only.
namespace slash::net::stun {

inline constexpr std::uint32_t kMagicCookie = 0x2112A442U;
inline constexpr std::uint16_t kBindingRequest = 0x0001;
inline constexpr std::uint16_t kBindingIndication = 0x0011;
inline constexpr std::uint16_t kBindingSuccess = 0x0101;
inline constexpr std::uint16_t kBindingError = 0x0111;

// An IPv4 address and port, the address in host order (127.0.0.1 is 0x7F000001).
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
    // XOR-MAPPED-ADDRESS (or a plain MAPPED-ADDRESS from an old server).
    std::optional<Address> mapped;
    // ERROR-CODE: 400 to 699.
    std::optional<int> error_code;
    // Whether a decoded message carried MESSAGE-INTEGRITY.
    bool has_integrity = false;
};

// Whether a datagram looks like STUN: its first byte below 4, as RFC 7983 tells STUN from DTLS.
[[nodiscard]] bool is_stun(std::span<const std::uint8_t> packet);

// The message's bytes, with MESSAGE-INTEGRITY keyed by integrity_key when it isn't empty and a
// FINGERPRINT last.
[[nodiscard]] std::vector<std::uint8_t> encode(const Message& message,
                                               std::string_view integrity_key = {});

// A message, or nullopt for one that isn't STUN, is cut short or fails its fingerprint.
[[nodiscard]] std::optional<Message> decode(std::span<const std::uint8_t> packet);

// Whether a message's MESSAGE-INTEGRITY is the HMAC-SHA1 of key (a short-term password).
[[nodiscard]] bool check_integrity(std::span<const std::uint8_t> packet, std::string_view key);

// CRC-32 (ISO 3309, as zlib's).
[[nodiscard]] std::uint32_t crc32(std::span<const std::uint8_t> bytes);

} // namespace slash::net::stun
