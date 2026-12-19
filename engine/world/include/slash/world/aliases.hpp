#pragma once

#include "slash/core/json.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::world {

struct NameAlias {
    std::string_view old_name;
    std::string_view name;
};

struct FieldAlias {
    std::string_view component;
    std::string_view old_name;
    std::string_view name;
};

[[nodiscard]] std::span<const NameAlias> component_aliases();
[[nodiscard]] std::span<const FieldAlias> field_aliases();

[[nodiscard]] std::string_view current_component_name(std::string_view name);

[[nodiscard]] std::string_view current_field_name(std::string_view component,
                                                  std::string_view field);

struct Renamed {
    std::string path;
    std::string old_name;
    std::string name;
};

std::vector<Renamed> upgrade_components(json::Value& components, std::string_view path = "");

std::vector<Renamed> upgrade_scene(json::Value& scene);

[[nodiscard]] bool has_old_names(const json::Value& scene);

[[nodiscard]] const json::Value& current_names(const json::Value& scene, json::Value& copy);

bool upgrade_params(json::Value& params);

[[nodiscard]] bool params_have_old_names(const json::Value& params);

[[nodiscard]] std::string current_field_path(std::string_view path);

struct SettingAlias {
    std::string_view old_path;
    std::string_view path;
};

[[nodiscard]] std::span<const SettingAlias> setting_aliases();

std::vector<Renamed> upgrade_settings(json::Value& project);

struct SettingValueAlias {
    std::string_view path;
    std::string_view old_value;
    std::string_view value;
};

[[nodiscard]] std::span<const SettingValueAlias> setting_value_aliases();

[[nodiscard]] std::string_view current_setting_value(std::string_view path, std::string_view value);

[[nodiscard]] bool has_old_settings(const json::Value& project);

[[nodiscard]] const json::Value& current_settings(const json::Value& project, json::Value& copy);

struct SuffixAlias {
    std::string_view old_suffix;
    std::string_view suffix;
};

[[nodiscard]] std::span<const SuffixAlias> suffix_aliases();

[[nodiscard]] bool has_suffix(std::string_view path, std::string_view suffix);

[[nodiscard]] std::vector<std::string> suffixes_of(std::string_view suffix);

[[nodiscard]] std::span<const NameAlias> command_aliases();

[[nodiscard]] std::string_view current_command_name(std::string_view name);

struct ParamValueAlias {
    std::string_view command;
    std::string_view param;
    std::string_view old_value;
    std::string_view value;
};

[[nodiscard]] std::span<const ParamValueAlias> param_value_aliases();

[[nodiscard]] std::string_view current_param_value(std::string_view command, std::string_view param,
                                                   std::string_view value);

bool upgrade_param_values(std::string_view command, json::Value& params);

struct ParamNameAlias {
    std::string_view command;
    std::string_view old_path;
    std::string_view path;
};

[[nodiscard]] std::span<const ParamNameAlias> param_name_aliases();

bool upgrade_param_names(std::string_view command, json::Value& params);

}
