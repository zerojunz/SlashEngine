#pragma once

#include "slash/core/assert.hpp"
#include "slash/core/json.hpp"
#include "slash/core/reflect.hpp"
#include "slash/core/result.hpp"
#include "slash/world/serialize.hpp"
#include "slash/world/world.hpp"

#include <cstdint>
#include <entt/core/type_info.hpp>
#include <entt/entity/registry.hpp>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace slash::world {

struct FieldMeta {
    std::string doc{};                        // NOLINT(readability-redundant-member-init)
    std::optional<double> min = std::nullopt;
    std::optional<double> max = std::nullopt;
    std::vector<std::string> choices{}; // NOLINT(readability-redundant-member-init)
};

class ComponentType {
public:
    struct Ops {
        bool (*has)(const entt::registry& registry, entt::id_type type, entt::entity entity);
        void (*remove)(entt::registry& registry, entt::id_type type, entt::entity entity);
        json::Value (*save)(const World& world, entt::id_type type, entt::entity entity);
        Result<void> (*assign)(World& world, entt::id_type type, entt::entity entity,
                               const json::Value& fields, std::string& path);
        json::Value (*schema)(SchemaBuilder& builder, entt::id_type type);
        void (*rename)(entt::id_type type, json::Value& fields, const EntityRename& rename);
        void (*assure)(entt::registry& registry, entt::id_type type);
        std::size_t (*bytes)(const entt::registry& registry, entt::id_type type);
    };

    ComponentType(std::string type_name, entt::id_type hash, std::vector<std::string> field_names,
                  json::Value default_values, Ops ops);

    [[nodiscard]] const std::string& name() const noexcept { return name_; }
    [[nodiscard]] entt::id_type type_hash() const noexcept { return type_hash_; }
    [[nodiscard]] std::span<const std::string> fields() const noexcept { return fields_; }
    [[nodiscard]] const std::string& doc() const noexcept { return doc_; }
    [[nodiscard]] const FieldMeta* field_meta(std::string_view field) const;

    [[nodiscard]] const json::Value& defaults() const noexcept { return defaults_; }

    ComponentType& set_doc(std::string text);

    ComponentType& describe(std::string_view field, FieldMeta meta);

    [[nodiscard]] bool has(const World& world, entt::entity entity) const;
    void remove(World& world, entt::entity entity) const;
    void assure(World& world) const;

    [[nodiscard]] MemoryItem memory(const World& world) const;

    [[nodiscard]] json::Value get(const World& world, entt::entity entity) const;

    [[nodiscard]] json::Value save(const World& world, entt::entity entity) const;

    [[nodiscard]] Result<void> assign(World& world, entt::entity entity, const json::Value& values,
                                      std::string& path) const;

    [[nodiscard]] json::Value schema(SchemaBuilder& builder) const;

    void rename_entities(json::Value& fields, const EntityRename& rename) const {
        ops_.rename(type_hash_, fields, rename);
    }

private:
    std::string name_;
    entt::id_type type_hash_;
    std::vector<std::string> fields_;
    json::Value defaults_;
    Ops ops_;
    std::string doc_;
    std::map<std::string, FieldMeta, std::less<>> field_meta_;
};

class ComponentRegistry {
public:
    template <reflect::Component T>
    ComponentType& add();

    [[nodiscard]] const ComponentType* find(std::string_view name) const;
    [[nodiscard]] ComponentType* find_mutable(std::string_view name);

    [[nodiscard]] std::span<const std::unique_ptr<ComponentType>> types() const noexcept {
        return types_;
    }

    ComponentType& add_stand_in(std::string name, std::vector<std::string> fields);

    ComponentType& adopt(std::unique_ptr<ComponentType> type);
    std::unique_ptr<ComponentType> take(std::string_view name);

    [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }

private:
    ComponentType& insert(std::unique_ptr<ComponentType> type);

    std::vector<std::unique_ptr<ComponentType>> types_;
    std::uint64_t revision_ = 0;
};

template <reflect::Component T>
ComponentType& ComponentRegistry::add() {
    static_assert(std::is_default_constructible_v<T> && std::is_copy_constructible_v<T>,
                  "components must be default-constructible and copyable");

    const ComponentType::Ops ops{
        .has = [](const entt::registry& registry, entt::id_type /*type*/,
                  entt::entity entity) { return registry.all_of<T>(entity); },
        .remove = [](entt::registry& registry, entt::id_type /*type*/,
                     entt::entity entity) { registry.remove<T>(entity); },
        .save = [](const World& world [[maybe_unused]], entt::id_type /*type*/,
                   entt::entity entity [[maybe_unused]]) -> json::Value {
            if constexpr (std::is_empty_v<T>) {
                return json::Object{};
            } else {
                return to_json(world, world.ecs().get<T>(entity));
            }
        },
        .assign = [](World& world, entt::id_type /*type*/, entt::entity entity,
                     const json::Value& fields, std::string& path) -> Result<void> {
            entt::registry& registry = world.ecs();
            T value{};
            if constexpr (!std::is_empty_v<T>) {
                if (registry.all_of<T>(entity)) {
                    value = registry.get<T>(entity);
                }
            }
            if (auto status = from_json(world, fields, value, path); !status) {
                return status;
            }
            if constexpr (std::is_empty_v<T>) {
                if (!registry.all_of<T>(entity)) {
                    registry.emplace<T>(entity);
                }
            } else {
                registry.emplace_or_replace<T>(entity, std::move(value));
            }
            return {};
        },
        .schema = [](SchemaBuilder& builder, entt::id_type /*type*/) { return builder.ref<T>(); },
        .rename = [](entt::id_type /*type*/, json::Value& fields,
                     const EntityRename& rename) { world::rename_entities<T>(fields, rename); },
        .assure = [](entt::registry& registry,
                     entt::id_type /*type*/) { static_cast<void>(registry.storage<T>()); },
        .bytes = [](const entt::registry& registry [[maybe_unused]],
                    entt::id_type /*type*/) -> std::size_t {
            if constexpr (std::is_empty_v<T>) {
                return 0;
            } else {
                const auto* storage = registry.storage<T>();
                if (storage == nullptr) {
                    return 0;
                }
                std::size_t bytes = storage->capacity() * sizeof(T);
                for (const T& value : *storage) {
                    bytes += heap_bytes(value);
                }
                return bytes;
            }
        },
    };

    std::vector<std::string> fields;
    reflect::for_each_field<T>([&](const auto& field) { fields.emplace_back(field.name); });

    const World scratch(*this);
    json::Value defaults = to_json(scratch, T{});

    return insert(std::make_unique<ComponentType>(std::string(reflect::type_name<T>()),
                                                  entt::type_hash<T>::value(), std::move(fields),
                                                  std::move(defaults), ops));
}

}
