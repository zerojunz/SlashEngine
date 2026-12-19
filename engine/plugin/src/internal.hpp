#pragma once

#include "slash/plugin/plugins.hpp"
#include "slash/plugin/slash_plugin.h"
#include "slash/world/component_registry.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <entt/entity/registry.hpp>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace slash::plugin::detail {

struct Field {
    std::string name;
    SlashFieldType type = SLASH_FIELD_INT32;
    std::uint32_t offset = 0;
    std::uint32_t size = 0;
    std::string doc;
    std::optional<double> min;
    std::optional<double> max;
};

struct Layout {
    std::string name;
    SlashComponent id = 0;
    entt::id_type hash = 0;
    std::uint32_t size = 0;
    std::size_t size_class = 0;
    std::vector<Field> fields;
    std::vector<std::byte> defaults;
};

inline constexpr std::array<std::size_t, 9> kBlobSizes{16, 32, 64, 128, 256, 512, 1024, 2048, 4096};
inline constexpr std::uint32_t kMaxAlign = 16;

template <std::size_t N>
struct alignas(16) Blob {
    std::array<std::byte, N> bytes{};
};

const Layout* add_layout(Layout layout);
[[nodiscard]] const Layout* layout_by_id(SlashComponent id);
[[nodiscard]] const Layout* layout_by_hash(entt::id_type hash);
[[nodiscard]] const Layout* layout_by_name(std::string_view name);

[[nodiscard]] std::unique_ptr<world::ComponentType> component_type(const Layout& layout);

[[nodiscard]] void* get(world::World& world, const Layout& layout, entt::entity entity);
[[nodiscard]] void* add(world::World& world, const Layout& layout, entt::entity entity);
bool remove(world::World& world, const Layout& layout, entt::entity entity);
[[nodiscard]] entt::sparse_set& storage(world::World& world, const Layout& layout);

[[nodiscard]] SlashProc proc(const char* name);

struct Registration {
    world::ComponentRegistry* components = nullptr;
    std::vector<const Layout*> layouts;
    std::vector<PluginSystem> systems;
    std::vector<std::string> errors;
};

}

struct SlashPlugin {
    slash::plugin::detail::Registration* registration = nullptr;
};
