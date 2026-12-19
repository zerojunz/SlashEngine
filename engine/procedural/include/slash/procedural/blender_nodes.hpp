#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace slash::procedural {

struct BlenderGraph {
    json::Value graph;
    std::string material;
    std::vector<std::string> warnings;
};

[[nodiscard]] Result<BlenderGraph>
texture_graph_from_blender(const json::Value& dump, std::string_view material, std::uint32_t size);

[[nodiscard]] std::vector<std::string> blender_materials(const json::Value& dump);

}
