// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/l10n/icu.hpp"
#include "slash/l10n/translation.hpp"
#include "slash/l10n/xliff.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace slash::asset {
class Assets;
}

namespace slash::world {
class World;
}

namespace slash::l10n {

struct Pseudolocalization {
    bool use_pseudolocalization = false;
    bool replace_with_accents = true;
    bool double_vowels = false;
    bool fake_bidi = false;
    bool override = false;
    double expansion_ratio = 0.0;
    std::string prefix = "[";
    std::string suffix = "]";
    bool skip_placeholders = true;
};

enum class RootDirection : std::uint8_t { ApplicationLocale, Ltr, Rtl, SystemLocale };

struct Settings {
    std::vector<std::string> translations;
    std::string fallback = "en";
    std::string test;
    Pseudolocalization pseudolocalization;
    RootDirection root_node_layout_direction = RootDirection::ApplicationLocale;
    bool force_right_to_left_layout_direction = false;
    std::map<std::string, std::map<std::string, std::string, std::less<>>, std::less<>>
        remaps{}; // NOLINT(readability-redundant-member-init)
};

[[nodiscard]] json::Value settings_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_settings(const json::Value& settings,
                                                                   std::string_view at);
[[nodiscard]] Settings parse_settings(const json::Value& settings);
[[nodiscard]] std::string_view direction_name(RootDirection direction);

[[nodiscard]] std::string preferred_locale();

void add_asset_types(asset::Assets& assets);

void install(world::World& world, asset::Assets& assets, const Settings& settings,
             std::string_view system_locale = {});
[[nodiscard]] Settings settings(const world::World& world);

[[nodiscard]] std::string locale(const world::World& world);
[[nodiscard]] std::string system_locale(const world::World& world);
void set_locale(world::World& world, std::string_view locale);

[[nodiscard]] std::string text_language(const world::World& world);

[[nodiscard]] std::string tr(const world::World& world, std::string_view message,
                             std::string_view context = {});
[[nodiscard]] std::string tr_n(const world::World& world, std::string_view message,
                               std::string_view plural, int n, std::string_view context = {});
[[nodiscard]] std::string tr_format(const world::World& world, std::string_view message,
                                    const FormatArgs& args, std::string_view context = {});

[[nodiscard]] std::string remap_asset_path(const Settings& settings, std::string_view active_locale,
                                           std::string_view path);
[[nodiscard]] std::string remap_asset_path(const world::World& world, std::string_view path);

[[nodiscard]] std::vector<std::string> loaded_locales(const world::World& world);
[[nodiscard]] std::vector<Translation> translations(const world::World& world);
[[nodiscard]] std::uint64_t revision(const world::World& world);
[[nodiscard]] std::uint64_t source_scans(const world::World& world);

struct FileProblem {
    std::string file;
    int line = 0;
    std::string message;
};
[[nodiscard]] std::vector<FileProblem> problems(const world::World& world);

[[nodiscard]] bool is_layout_rtl(const world::World& world, std::string_view direction,
                                 const bool* parent);

[[nodiscard]] std::string pseudolocalize(const Pseudolocalization& settings,
                                         std::string_view message);

}
