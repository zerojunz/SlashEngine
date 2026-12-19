#pragma once

#include "slash/core/json.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/library.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/game_module.hpp"
#include "slash/world/world.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::gameplay {

[[nodiscard]] std::string library_path(std::string_view project_root);

struct Load {
    std::string error;
    std::vector<std::string> added;
    std::vector<std::string> removed;
    std::vector<std::string> changed;
    std::vector<std::string> dropped;

    [[nodiscard]] json::Value to_json() const;
};

struct StandIn {
    std::string name;
    std::vector<std::string> fields;
};

class Host {
public:
    Host(world::ComponentRegistry& components, std::string library);
    Host(world::ComponentRegistry& components, world::GameModuleFunction linked);

    Host(const Host&) = delete;
    Host& operator=(const Host&) = delete;
    Host(Host&&) = delete;
    Host& operator=(Host&&) = delete;
    ~Host() = default;

    Load attach(world::World& world);
    void detach(world::World& world);

    std::optional<Load> poll();
    [[nodiscard]] bool changed() const;

    void add_stand_ins(std::vector<StandIn> components);

    [[nodiscard]] json::Value status() const;
    [[nodiscard]] bool loaded() const noexcept { return loaded_; }
    [[nodiscard]] const std::string& library() const noexcept { return library_; }

private:
    Load load_library();
    Load install(world::GameModule& module, const void* image);

    world::ComponentRegistry* components_;
    std::vector<world::World*> worlds_;
    std::string library_;
    world::GameModuleFunction linked_ = nullptr;
    std::vector<std::string> types_;
    std::vector<std::string> stand_ins_;
    std::vector<world::GameModule::SystemEntry> systems_;
    std::optional<platform::FileStamp> stamp_;
    std::vector<platform::SharedLibrary> libraries_;
    const void* image_ = nullptr;
    std::string error_;
    std::uint64_t copies_ = 0;
    bool loaded_ = false;
};

}
