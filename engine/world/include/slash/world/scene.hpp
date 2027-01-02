#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"
#include "slash/world/world.hpp"

#include <cstddef>
#include <cstdint>
#include <entt/entity/fwd.hpp>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::world {

inline constexpr std::int64_t kSceneFormat = 1;
inline constexpr std::string_view kSceneSuffix = ".scene.json";
inline constexpr std::string_view kPrefabSuffix = ".prefab.json";
inline constexpr std::string_view kPrefabType = "prefab";

[[nodiscard]] json::Value scene_schema(const ComponentRegistry& components);

[[nodiscard]] json::Value prefab_schema(const ComponentRegistry& components);

[[nodiscard]] std::vector<json::ValidationError> validate_scene(const ComponentRegistry& components,
                                                                const json::Value& given,
                                                                const FileReader& reader = {});

[[nodiscard]] std::vector<json::ValidationError>
validate_prefab(const ComponentRegistry& components, const json::Value& given,
                const FileReader& reader = {});

[[nodiscard]] Result<std::size_t> load_scene(World& world, const json::Value& given,
                                             const PrefabLinks& links = {});

[[nodiscard]] Result<std::size_t> restore_scene(World& world, const json::Value& given,
                                                const PrefabLinks& links);

[[nodiscard]] json::Value save_scene(const World& world);

[[nodiscard]] Result<std::shared_ptr<const json::Value>> resolve_prefab(World& world,
                                                                        std::string_view path);

[[nodiscard]] Result<void> instantiate_prefab(World& world, entt::entity entity,
                                              std::string_view path);

struct PrefabReload {
    std::vector<std::string> changed;
    std::vector<json::ValidationError> errors;
};
[[nodiscard]] PrefabReload reload_prefabs(World& world);

[[nodiscard]] json::Value save_prefab(const World& world, entt::entity entity);

[[nodiscard]] json::Value diff_scenes(const ComponentRegistry& components,
                                      const json::Value& before, const json::Value& after,
                                      const PrefabLinks& before_links = {},
                                      const PrefabLinks& after_links = {});

struct ComponentPatch {
    std::optional<json::Value> before;
    std::optional<json::Value> after;
};

struct EntityDelta {
    bool existed_before = false;
    bool existed_after = false;
    std::optional<PrefabLink> prefab_before;
    std::optional<PrefabLink> prefab_after;
    std::map<std::string, ComponentPatch, std::less<>> components;
};

struct WorldDelta {
    std::map<std::string, EntityDelta, std::less<>> entities;
    std::string root_before;
    std::string root_after;

    [[nodiscard]] bool empty() const noexcept {
        return entities.empty() && root_before == root_after;
    }
};

[[nodiscard]] WorldDelta compute_world_delta(const ComponentRegistry& components,
                                             const json::Value& before,
                                             const PrefabLinks& before_links,
                                             const json::Value& after,
                                             const PrefabLinks& after_links);

[[nodiscard]] Result<void> apply_world_delta(World& world, const WorldDelta& delta, bool reverse);

[[nodiscard]] WorldDelta compose_world_deltas(const WorldDelta& first, const WorldDelta& second);

[[nodiscard]] Result<std::string> format_scene(const ComponentRegistry& components,
                                               std::string_view text,
                                               const FileReader& reader = {});

[[nodiscard]] Result<std::string> format_prefab(const ComponentRegistry& components,
                                                std::string_view text,
                                                const FileReader& reader = {});

}
