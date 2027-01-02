#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace slash::asset {

struct Guid {
    std::array<std::uint8_t, 16> bytes{};

    [[nodiscard]] constexpr bool is_zero() const noexcept {
        for (const std::uint8_t b : bytes) {
            if (b != 0) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] constexpr bool operator==(const Guid&) const noexcept = default;
    [[nodiscard]] constexpr auto operator<=>(const Guid&) const noexcept = default;

    [[nodiscard]] static Guid from_path(std::string_view canonical_path);
    [[nodiscard]] static Result<Guid> parse(std::string_view text);
    [[nodiscard]] std::string to_string() const;

    struct Hash {
        [[nodiscard]] std::size_t operator()(const Guid& guid) const noexcept;
    };
};

class GuidRegistry {
public:
    Result<Guid> register_path(std::string_view path);
    Result<void> register_mapping(const Guid& guid, std::string_view path);
    bool unregister_path(std::string_view path);
    bool unregister_guid(const Guid& guid);
    void clear();

    [[nodiscard]] std::optional<std::string_view> path_of(const Guid& guid) const;
    [[nodiscard]] std::optional<Guid> guid_of(std::string_view path) const;
    [[nodiscard]] std::size_t size() const noexcept { return by_path_.size(); }
    [[nodiscard]] bool empty() const noexcept { return by_path_.empty(); }

    [[nodiscard]] json::Value to_json() const;
    [[nodiscard]] static Result<GuidRegistry> from_json(const json::Value& doc);

private:
    std::map<std::string, Guid, std::less<>> by_path_;
    std::map<Guid, std::string> by_guid_;
};

}
