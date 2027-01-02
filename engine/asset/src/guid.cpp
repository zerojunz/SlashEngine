#include "slash/asset/guid.hpp"

#include "slash/core/sha256.hpp"
#include "slash/core/text.hpp"

#include <cctype>
#include <cstring>

namespace slash::asset {

namespace {

constexpr int hex_nibble(char c) noexcept {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return 10 + (c - 'a');
    }
    if (c >= 'A' && c <= 'F') {
        return 10 + (c - 'A');
    }
    return -1;
}

}

Guid Guid::from_path(std::string_view canonical_path) {
    const std::string digest = sha256_hex(canonical_path);
    Guid guid;
    for (std::size_t i = 0; i < guid.bytes.size(); ++i) {
        const int hi = hex_nibble(digest[2 * i]);
        const int lo = hex_nibble(digest[(2 * i) + 1]);
        guid.bytes[i] = static_cast<std::uint8_t>((hi << 4) | lo);
    }
    guid.bytes[6] = static_cast<std::uint8_t>((guid.bytes[6] & 0x0FU) | 0x50U);
    guid.bytes[8] = static_cast<std::uint8_t>((guid.bytes[8] & 0x3FU) | 0x80U);
    return guid;
}

Result<Guid> Guid::parse(std::string_view text) {
    if (text.size() != 36 || text[8] != '-' || text[13] != '-' || text[18] != '-' ||
        text[23] != '-') {
        return make_error(ErrorCode::InvalidArgument,
                          "expected a 36-character UUID (8-4-4-4-12 hex); got " + quoted(text));
    }
    Guid guid;
    std::size_t byte_index = 0;
    for (std::size_t i = 0; i < text.size();) {
        if (text[i] == '-') {
            ++i;
            continue;
        }
        const int hi = hex_nibble(text[i]);
        const int lo = hex_nibble(text[i + 1]);
        if (hi < 0 || lo < 0) {
            return make_error(ErrorCode::InvalidArgument,
                              "UUID contains non-hexadecimal characters: " + quoted(text));
        }
        guid.bytes[byte_index++] = static_cast<std::uint8_t>((hi << 4) | lo);
        i += 2;
    }
    return guid;
}

std::string Guid::to_string() const {
    constexpr std::string_view kDigits = "0123456789abcdef";
    std::string out;
    out.reserve(36);
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) {
            out += '-';
        }
        out += kDigits[(bytes[i] >> 4) & 0x0FU];
        out += kDigits[bytes[i] & 0x0FU];
    }
    return out;
}

std::size_t Guid::Hash::operator()(const Guid& guid) const noexcept {
    std::uint64_t lo = 0;
    std::uint64_t hi = 0;
    std::memcpy(&lo, guid.bytes.data(), sizeof(lo));
    std::memcpy(&hi, guid.bytes.data() + sizeof(lo), sizeof(hi));
    const std::uint64_t mixed = lo ^ (hi + 0x9e3779b97f4a7c15ULL + (lo << 6) + (lo >> 2));
    return static_cast<std::size_t>(mixed);
}

Result<Guid> GuidRegistry::register_path(std::string_view path) {
    if (!is_project_path(path)) {
        return make_error(ErrorCode::InvalidArgument,
                          "asset paths are relative to the project folder and separated by '/', "
                          "with no \".\" or \"..\" parts; got " +
                              quoted(path));
    }
    if (const auto it = by_path_.find(path); it != by_path_.end()) {
        return it->second;
    }
    const Guid guid = Guid::from_path(path);
    auto r = register_mapping(guid, path);
    if (!r) {
        return r.error();
    }
    return guid;
}

Result<void> GuidRegistry::register_mapping(const Guid& guid, std::string_view path) {
    if (guid.is_zero()) {
        return make_error(ErrorCode::InvalidArgument, "asset GUID cannot be all zeros");
    }
    if (!is_project_path(path)) {
        return make_error(ErrorCode::InvalidArgument,
                          "asset paths are relative to the project folder and separated by '/', "
                          "with no \".\" or \"..\" parts; got " +
                              quoted(path));
    }
    if (const auto existing = by_guid_.find(guid);
        existing != by_guid_.end() && existing->second != path) {
        return make_error(ErrorCode::Conflict, "GUID " + guid.to_string() +
                                                   " is already mapped to " +
                                                   quoted(existing->second));
    }
    if (const auto existing = by_path_.find(path);
        existing != by_path_.end() && existing->second != guid) {
        by_guid_.erase(existing->second);
    }
    std::string owned_path(path);
    by_path_[owned_path] = guid;
    by_guid_[guid] = std::move(owned_path);
    return {};
}

bool GuidRegistry::unregister_path(std::string_view path) {
    const auto it = by_path_.find(path);
    if (it == by_path_.end()) {
        return false;
    }
    by_guid_.erase(it->second);
    by_path_.erase(it);
    return true;
}

bool GuidRegistry::unregister_guid(const Guid& guid) {
    const auto it = by_guid_.find(guid);
    if (it == by_guid_.end()) {
        return false;
    }
    by_path_.erase(it->second);
    by_guid_.erase(it);
    return true;
}

void GuidRegistry::clear() {
    by_path_.clear();
    by_guid_.clear();
}

std::optional<std::string_view> GuidRegistry::path_of(const Guid& guid) const {
    const auto it = by_guid_.find(guid);
    if (it == by_guid_.end()) {
        return std::nullopt;
    }
    return it->second;
}

std::optional<Guid> GuidRegistry::guid_of(std::string_view path) const {
    const auto it = by_path_.find(path);
    if (it == by_path_.end()) {
        return std::nullopt;
    }
    return it->second;
}

json::Value GuidRegistry::to_json() const {
    json::Object entries;
    for (const auto& [path, guid] : by_path_) {
        entries.emplace(path, json::Value(guid.to_string()));
    }
    json::Object root;
    root.emplace("version", json::Value(1));
    root.emplace("entries", json::Value(std::move(entries)));
    return json::Value(std::move(root));
}

Result<GuidRegistry> GuidRegistry::from_json(const json::Value& doc) {
    if (!doc.is_object()) {
        return make_error(ErrorCode::InvalidArgument, "GUID registry must be a JSON object");
    }
    const json::Value* version = doc.find("version");
    if (version == nullptr || !version->is_number() || version->as_double() != 1.0) {
        return make_error(ErrorCode::InvalidArgument, "unsupported GUID registry version");
    }
    const json::Value* entries = doc.find("entries");
    if (entries == nullptr || !entries->is_object()) {
        return make_error(ErrorCode::InvalidArgument,
                          "GUID registry is missing an \"entries\" object");
    }
    GuidRegistry registry;
    for (const auto& [path, val] : entries->as_object()) {
        if (!val.is_string()) {
            return make_error(ErrorCode::InvalidArgument,
                              "GUID registry entry for " + quoted(path) + " must be a UUID string");
        }
        auto guid = Guid::parse(val.as_string());
        if (!guid) {
            return guid.error();
        }
        auto mapped = registry.register_mapping(guid.value(), path);
        if (!mapped) {
            return mapped.error();
        }
    }
    return registry;
}

}
