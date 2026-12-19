#pragma once

#include "slash/core/result.hpp"
#include "slash/render/device.hpp"

#include <string_view>
#include <vector>

namespace slash::render {

struct IesProfile {
    std::vector<float> vertical;
    std::vector<float> horizontal;
    std::vector<float> candela;
    float lumens = 0.0F;
};

[[nodiscard]] Result<IesProfile> parse_ies(std::string_view text);

[[nodiscard]] float ies_candela(const IesProfile& profile, float vertical, float horizontal);

[[nodiscard]] Image bake_ies_spot(const IesProfile& profile, float spot_angle, std::uint32_t size);
[[nodiscard]] Image bake_ies_omni(const IesProfile& profile, std::uint32_t size);

}
