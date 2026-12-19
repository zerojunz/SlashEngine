// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#pragma once

#include <string>
#include <string_view>

namespace slash::l10n {

struct Locale {
    std::string language;
    std::string script;
    std::string country;
    std::string variant;

    [[nodiscard]] static Locale parse(std::string_view text, bool add_defaults);
    [[nodiscard]] std::string str() const;

    friend bool operator==(const Locale&, const Locale&) = default;
};

[[nodiscard]] std::string standardize_locale(std::string_view locale, bool add_defaults = false);

[[nodiscard]] bool is_locale(std::string_view locale);

[[nodiscard]] int compare_locales(std::string_view a, std::string_view b);

[[nodiscard]] std::string plural_rules_for(std::string_view locale);

[[nodiscard]] bool is_locale_right_to_left(std::string_view locale);

}
