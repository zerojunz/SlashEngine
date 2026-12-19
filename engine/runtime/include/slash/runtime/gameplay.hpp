#pragma once

#include "slash/gameplay/host.hpp"
#include "slash/runtime/project.hpp"
#include "slash/world/component_registry.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace slash::runtime {

struct DeclaredComponent {
    std::string name;
    std::vector<std::string> fields;
};

[[nodiscard]] std::vector<DeclaredComponent> declared_components(std::string_view folder,
                                                                 const Project& project);

[[nodiscard]] std::vector<DeclaredComponent> declared_in(std::string_view text);

enum class GameplayTypes : std::uint8_t {
    None,
    Loaded,
    Declared,
};

GameplayTypes add_gameplay_types(world::ComponentRegistry& registry, std::string_view folder,
                                 const Project& project, bool load_library);

void add_stand_ins(gameplay::Host& host, std::string_view folder);

}
