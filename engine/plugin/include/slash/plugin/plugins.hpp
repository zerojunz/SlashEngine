#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"
#include "slash/plugin/slash_plugin.h"
#include "slash/world/component_registry.hpp"
#include "slash/world/world.hpp"

#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::plugin {

struct PluginSystem {
    std::string name;
    std::string doc;
    std::int32_t priority = 0;
    void (*run)(void* userdata, SlashWorld* world, double tick_seconds) = nullptr;
    void* userdata = nullptr;
};

struct PluginFile {
    std::string path;
    std::string entry;
    std::uint32_t abi = SLASH_PLUGIN_ABI_VERSION;
    std::map<std::string, std::string, std::less<>> libraries;
    std::vector<std::string> sources;
};

struct LoadOptions {
    std::map<std::string, SlashPluginEntry, std::less<>> linked;
    std::vector<std::string> library_folders;
};

[[nodiscard]] json::Value plugin_file_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_plugin_file(const json::Value& file);
[[nodiscard]] Result<PluginFile> parse_plugin_file(const json::Value& file, std::string path);

[[nodiscard]] std::string library_for(const PluginFile& file, std::string_view os,
                                      std::string_view arch);
[[nodiscard]] std::string_view cpu_name();

[[nodiscard]] SlashProc get_proc(const char* name);

class Plugins {
public:
    explicit Plugins(world::ComponentRegistry& components);
    Plugins(const Plugins&) = delete;
    Plugins& operator=(const Plugins&) = delete;
    Plugins(Plugins&&) = delete;
    Plugins& operator=(Plugins&&) = delete;
    ~Plugins();

    Result<void> load(const std::string& library, const std::string& entry, std::string name);
    Result<void> load_linked(SlashPluginEntry entry, std::string name);
    std::map<std::string, std::string, std::less<>> load_project(const std::string& root,
                                                                 std::span<const std::string> files,
                                                                 const LoadOptions& options = {});

    void attach(world::World& world);
    void detach(world::World& world);

    [[nodiscard]] json::Value status() const;
    [[nodiscard]] std::size_t size() const noexcept { return loaded_.size(); }

private:
    struct Loaded {
        std::string name;
        std::vector<std::string> components;
        std::vector<PluginSystem> systems;
        SlashPluginInit init{};
    };

    Result<void> enter(SlashPluginEntry entry, std::string name);
    void add_systems(world::World& world, const Loaded& plugin) const;

    world::ComponentRegistry* components_;
    std::vector<Loaded> loaded_;
    std::vector<world::World*> worlds_;
};

}
