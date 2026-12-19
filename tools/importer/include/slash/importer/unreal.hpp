#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::importer::unreal {

[[nodiscard]] std::optional<std::filesystem::path>
find_project(const std::filesystem::path& folder);

struct Editor {
    std::string program;
    std::string version;
};

[[nodiscard]] Result<Editor> find_editor(const std::filesystem::path& project,
                                         const std::string& given);

[[nodiscard]] std::string_view export_script();

[[nodiscard]] std::vector<std::string> export_command(const Editor& editor,
                                                      const std::filesystem::path& project,
                                                      const std::filesystem::path& script);

[[nodiscard]] Result<json::Value> run_export(const Editor& editor,
                                             const std::filesystem::path& project,
                                             const std::filesystem::path& work,
                                             const json::Value& request = {});

struct Config {
    struct Entry {
        std::string key;
        std::vector<std::string> values;
    };
    struct Section {
        std::string name;
        std::vector<Entry> entries;
    };
    std::vector<Section> sections;

    [[nodiscard]] std::string value(std::string_view section, std::string_view key) const;
    [[nodiscard]] std::vector<std::string> values(std::string_view section,
                                                  std::string_view key) const;
};
[[nodiscard]] Config parse_config(std::string_view text);

[[nodiscard]] std::vector<std::pair<std::string, std::string>> parse_struct(std::string_view value);

}
