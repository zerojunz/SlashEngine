#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::storyboard {

struct Swatch {
    std::array<std::uint8_t, 3> color{};
    double share = 0.0;
};

struct Fingerprint {
    std::vector<Swatch> palette;
    std::array<double, 3> value{};
    double contrast = 0.0;
    double saturation = 0.0;
    double warmth = 0.0;
    double edges = 0.0;
    double line_weight = 0.0;
    double flat = 0.0;
    std::optional<double> texel_density;
    std::size_t pixels = 0;
};

inline constexpr std::size_t kMaxSwatches = 8;

[[nodiscard]] Fingerprint fingerprint(std::span<const std::uint8_t> rgba, std::uint32_t width,
                                      std::uint32_t height);

[[nodiscard]] const std::vector<std::string_view>& fingerprint_measures();
[[nodiscard]] double default_tolerance(std::string_view measure);

[[nodiscard]] json::Value to_json(const Fingerprint& fingerprint);
[[nodiscard]] Result<Fingerprint> fingerprint_from_json(const json::Value& value);
[[nodiscard]] json::Value fingerprint_schema();
[[nodiscard]] json::Value tolerances_schema();

[[nodiscard]] json::Object drift(const Fingerprint& reference, const Fingerprint& now);
[[nodiscard]] std::string describe_measure(const Fingerprint& fingerprint,
                                           std::string_view measure);

[[nodiscard]] std::string describe_look(const Fingerprint& fingerprint);

}
