#include "stun.hpp"

#include <algorithm>
#include <cstddef>
#include <mbedtls/md.h>

namespace slash::net::stun {
namespace {

constexpr std::size_t kHeader = 20;
constexpr std::uint16_t kMappedAddress = 0x0001;
constexpr std::uint16_t kUsername = 0x0006;
constexpr std::uint16_t kMessageIntegrity = 0x0008;
constexpr std::uint16_t kErrorCode = 0x0009;
constexpr std::uint16_t kXorMappedAddress = 0x0020;
constexpr std::uint16_t kPriority = 0x0024;
constexpr std::uint16_t kUseCandidate = 0x0025;
constexpr std::uint16_t kFingerprint = 0x8028;
constexpr std::uint16_t kIceControlled = 0x8029;
constexpr std::uint16_t kIceControlling = 0x802A;
constexpr std::uint32_t kFingerprintXor = 0x5354554EU;
constexpr std::size_t kIntegritySize = 20;

std::uint16_t read16(std::span<const std::uint8_t> bytes, std::size_t at) {
    return static_cast<std::uint16_t>((bytes[at] << 8U) | bytes[at + 1]);
}

std::uint32_t read32(std::span<const std::uint8_t> bytes, std::size_t at) {
    return (std::uint32_t{bytes[at]} << 24U) | (std::uint32_t{bytes[at + 1]} << 16U) |
           (std::uint32_t{bytes[at + 2]} << 8U) | std::uint32_t{bytes[at + 3]};
}

std::uint64_t read64(std::span<const std::uint8_t> bytes, std::size_t at) {
    return (std::uint64_t{read32(bytes, at)} << 32U) | read32(bytes, at + 4);
}

void put16(std::vector<std::uint8_t>& out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value >> 8U));
    out.push_back(static_cast<std::uint8_t>(value));
}

void put32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    put16(out, static_cast<std::uint16_t>(value >> 16U));
    put16(out, static_cast<std::uint16_t>(value));
}

void put64(std::vector<std::uint8_t>& out, std::uint64_t value) {
    put32(out, static_cast<std::uint32_t>(value >> 32U));
    put32(out, static_cast<std::uint32_t>(value));
}

void set_length(std::vector<std::uint8_t>& out, std::size_t length) {
    out[2] = static_cast<std::uint8_t>(length >> 8U);
    out[3] = static_cast<std::uint8_t>(length);
}

// Starts an attribute; its value follows, then pad() rounds it to four bytes.
void attribute(std::vector<std::uint8_t>& out, std::uint16_t type, std::size_t length) {
    put16(out, type);
    put16(out, static_cast<std::uint16_t>(length));
}

void pad(std::vector<std::uint8_t>& out) {
    while (out.size() % 4 != 0) {
        out.push_back(0);
    }
}

std::array<std::uint8_t, kIntegritySize> hmac(std::string_view key,
                                              std::span<const std::uint8_t> bytes) {
    std::array<std::uint8_t, kIntegritySize> out{};
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    const auto* key_bytes = reinterpret_cast<const unsigned char*>(key.data());
    (void)mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA1), key_bytes, key.size(),
                          bytes.data(), bytes.size(), out.data());
    return out;
}

std::optional<Address> read_address(std::span<const std::uint8_t> value, bool xored) {
    // Reserved, family (1: IPv4), port, address.
    if (value.size() < 8 || value[1] != 1) {
        return std::nullopt;
    }
    Address address;
    address.port = read16(value, 2);
    address.host = read32(value, 4);
    if (xored) {
        address.port ^= static_cast<std::uint16_t>(kMagicCookie >> 16U);
        address.host ^= kMagicCookie;
    }
    return address;
}

} // namespace

bool is_stun(std::span<const std::uint8_t> packet) {
    return packet.size() >= kHeader && packet[0] < 4 && read32(packet, 4) == kMagicCookie;
}

std::uint32_t crc32(std::span<const std::uint8_t> bytes) {
    static const std::array<std::uint32_t, 256> table = [] {
        std::array<std::uint32_t, 256> made{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1U) != 0 ? 0xEDB88320U ^ (c >> 1U) : c >> 1U;
            }
            made.at(i) = c;
        }
        return made;
    }();
    std::uint32_t crc = 0xFFFFFFFFU;
    for (const std::uint8_t byte : bytes) {
        crc = table.at((crc ^ byte) & 0xFFU) ^ (crc >> 8U);
    }
    return crc ^ 0xFFFFFFFFU;
}

std::vector<std::uint8_t> encode(const Message& message, std::string_view integrity_key) {
    std::vector<std::uint8_t> out;
    out.reserve(128);
    put16(out, message.type);
    put16(out, 0);
    put32(out, kMagicCookie);
    out.insert(out.end(), message.transaction.begin(), message.transaction.end());
    if (message.username) {
        attribute(out, kUsername, message.username->size());
        out.insert(out.end(), message.username->begin(), message.username->end());
        pad(out);
    }
    if (message.error_code) {
        const int code = *message.error_code;
        attribute(out, kErrorCode, 4);
        put16(out, 0);
        out.push_back(static_cast<std::uint8_t>(code / 100));
        out.push_back(static_cast<std::uint8_t>(code % 100));
    }
    if (message.mapped) {
        attribute(out, kXorMappedAddress, 8);
        out.push_back(0);
        out.push_back(1);
        put16(out, static_cast<std::uint16_t>(message.mapped->port ^ (kMagicCookie >> 16U)));
        put32(out, message.mapped->host ^ kMagicCookie);
    }
    if (message.priority) {
        attribute(out, kPriority, 4);
        put32(out, *message.priority);
    }
    if (message.use_candidate) {
        attribute(out, kUseCandidate, 0);
    }
    if (message.ice_controlling) {
        attribute(out, kIceControlling, 8);
        put64(out, *message.ice_controlling);
    }
    if (message.ice_controlled) {
        attribute(out, kIceControlled, 8);
        put64(out, *message.ice_controlled);
    }
    if (!integrity_key.empty()) {
        // The length counts the integrity attribute, but not the fingerprint after it.
        set_length(out, out.size() - kHeader + 4 + kIntegritySize);
        const auto digest = hmac(integrity_key, out);
        attribute(out, kMessageIntegrity, kIntegritySize);
        out.insert(out.end(), digest.begin(), digest.end());
    }
    set_length(out, out.size() - kHeader + 8);
    const std::uint32_t fingerprint = crc32(out) ^ kFingerprintXor;
    attribute(out, kFingerprint, 4);
    put32(out, fingerprint);
    return out;
}

std::optional<Message> decode(std::span<const std::uint8_t> packet) {
    if (!is_stun(packet)) {
        return std::nullopt;
    }
    const std::size_t length = read16(packet, 2);
    if (length % 4 != 0 || kHeader + length > packet.size()) {
        return std::nullopt;
    }
    packet = packet.first(kHeader + length);
    Message message;
    message.type = read16(packet, 0);
    std::copy_n(packet.begin() + 8, message.transaction.size(), message.transaction.begin());
    std::size_t at = kHeader;
    while (at + 4 <= packet.size()) {
        const std::uint16_t type = read16(packet, at);
        const std::size_t size = read16(packet, at + 2);
        if (at + 4 + size > packet.size()) {
            return std::nullopt;
        }
        const auto value = packet.subspan(at + 4, size);
        switch (type) {
        case kUsername:
            message.username = std::string(value.begin(), value.end());
            break;
        case kErrorCode:
            if (size >= 4) {
                message.error_code = ((value[2] & 7) * 100) + value[3];
            }
            break;
        case kMappedAddress:
            if (!message.mapped) {
                message.mapped = read_address(value, false);
            }
            break;
        case kXorMappedAddress:
            message.mapped = read_address(value, true);
            break;
        case kPriority:
            if (size == 4) {
                message.priority = read32(value, 0);
            }
            break;
        case kUseCandidate:
            message.use_candidate = true;
            break;
        case kIceControlling:
            if (size == 8) {
                message.ice_controlling = read64(value, 0);
            }
            break;
        case kIceControlled:
            if (size == 8) {
                message.ice_controlled = read64(value, 0);
            }
            break;
        case kMessageIntegrity:
            message.has_integrity = true;
            break;
        case kFingerprint: {
            if (size != 4) {
                return std::nullopt;
            }
            std::vector<std::uint8_t> before(packet.begin(),
                                             packet.begin() + static_cast<std::ptrdiff_t>(at));
            set_length(before, at - kHeader + 8);
            if ((crc32(before) ^ kFingerprintXor) != read32(value, 0)) {
                return std::nullopt;
            }
            break;
        }
        default:
            break; // attributes ICE doesn't use (SOFTWARE and others)
        }
        at += 4 + ((size + 3) / 4 * 4);
    }
    return message;
}

bool check_integrity(std::span<const std::uint8_t> packet, std::string_view key) {
    if (!is_stun(packet)) {
        return false;
    }
    const std::size_t length = std::min<std::size_t>(read16(packet, 2), packet.size() - kHeader);
    std::size_t at = kHeader;
    while (at + 4 <= kHeader + length) {
        const std::uint16_t type = read16(packet, at);
        const std::size_t size = read16(packet, at + 2);
        if (type == kMessageIntegrity) {
            if (size != kIntegritySize || at + 4 + size > packet.size()) {
                return false;
            }
            std::vector<std::uint8_t> before(packet.begin(),
                                             packet.begin() + static_cast<std::ptrdiff_t>(at));
            set_length(before, at - kHeader + 4 + kIntegritySize);
            const auto digest = hmac(key, before);
            return std::equal(digest.begin(), digest.end(),
                              packet.begin() + static_cast<std::ptrdiff_t>(at + 4));
        }
        at += 4 + ((size + 3) / 4 * 4);
    }
    return false;
}

} // namespace slash::net::stun
