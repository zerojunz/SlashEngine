#pragma once

#include "slash/runtime/project.hpp"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace slash::exporter {

struct ShippedPlugin {
    std::string file;
    std::string name;
    std::string entry;
    std::vector<std::filesystem::path> sources;
    std::filesystem::path library;
    std::string library_path;
    [[nodiscard]] bool linked() const { return !sources.empty() || library_path.ends_with(".a"); }
};

struct PluginProblem {
    std::string file;
    std::string path;
    std::string message;
};

[[nodiscard]] std::vector<ShippedPlugin> plan_plugins(const std::filesystem::path& project_dir,
                                                      const runtime::Project& project,
                                                      std::string_view platform,
                                                      std::string_view arch,
                                                      std::vector<PluginProblem>& problems);

[[nodiscard]] std::vector<std::string> plugins_to_check(const std::filesystem::path& project_dir,
                                                        const runtime::Project& project,
                                                        std::vector<PluginProblem>& unchecked);

[[nodiscard]] std::string_view plugin_arch(std::string_view platform, std::string_view arch);

[[nodiscard]] std::string plugins_register_source(const std::vector<ShippedPlugin>& plugins);

[[nodiscard]] std::string plugins_cmake(const std::vector<ShippedPlugin>& plugins,
                                        const std::string& register_file);

}
