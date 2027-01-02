#pragma once

#include "slash/core/result.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace slash::l10n {

struct FormatArg {
    std::variant<std::string, std::int64_t, double> value;

    FormatArg() : value(std::string{}) {}
    FormatArg(std::string s) : value(std::move(s)) {}
    FormatArg(std::string_view s) : value(std::string(s)) {}
    FormatArg(const char* s) : value(std::string(s != nullptr ? s : "")) {}
    FormatArg(int v) : value(static_cast<std::int64_t>(v)) {}
    FormatArg(std::int64_t v) : value(v) {}
    FormatArg(double v) : value(v) {}

    [[nodiscard]] bool is_number() const noexcept {
        return std::holds_alternative<std::int64_t>(value) || std::holds_alternative<double>(value);
    }
    [[nodiscard]] double as_number() const noexcept {
        if (const auto* i = std::get_if<std::int64_t>(&value)) {
            return static_cast<double>(*i);
        }
        if (const auto* d = std::get_if<double>(&value)) {
            return *d;
        }
        return 0.0;
    }
    [[nodiscard]] std::int64_t as_int() const noexcept {
        if (const auto* i = std::get_if<std::int64_t>(&value)) {
            return *i;
        }
        if (const auto* d = std::get_if<double>(&value)) {
            return static_cast<std::int64_t>(*d);
        }
        return 0;
    }
    [[nodiscard]] std::string as_string() const;
};

using FormatArgs = std::map<std::string, FormatArg, std::less<>>;

[[nodiscard]] std::string_view cldr_cardinal_category(std::string_view locale, double n) noexcept;
[[nodiscard]] std::string_view cldr_ordinal_category(std::string_view locale,
                                                     std::int64_t n) noexcept;

[[nodiscard]] std::string format_number(std::string_view locale, double value,
                                        std::string_view style = {});
[[nodiscard]] std::string format_date(std::string_view locale, std::string_view iso_or_epoch,
                                      std::string_view style = "medium");

[[nodiscard]] Result<std::string> format_icu_message(std::string_view pattern,
                                                     const FormatArgs& args,
                                                     std::string_view locale = "en");

}
